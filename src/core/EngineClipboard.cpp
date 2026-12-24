// Streaming clipboard & cross-machine drag-and-drop transfer worker.
//
// P0 improvement: replaces 3x-RAM in-memory file buffering with bounded
// streaming chunks (ClipStreamEncoder / ClipStreamDecoder + sendBulkFrameBlocking),
// keeping peak memory ~2MB even for 500MB-1GB transfers on 32-bit Windows 7.
//
// P2 improvement: supports optional metadata-first lazy transfer (ClipboardMeta /
// ClipboardRequest) for large payloads, plus per-type filtering (text/image/files)
// and live progress/cancellation reporting.
//
// P3 improvement: supports cross-machine file drag-and-drop via DragDropStart/Chunk/End.
#include "Engine.h"
#include "Logger.h"
#include <algorithm>
#include <cstddef>
#include <filesystem>

namespace osyn {

namespace {
uint64_t progressKey(bool sending, uint32_t transferId) {
  return (uint64_t(sending ? 1ULL : 0ULL) << 32) | uint64_t(transferId);
}
}  // namespace

size_t Engine::clipMaxBytes() const {
  int mb = std::clamp(liveOptionsSnapshot().clipboardMaxMB, 1, 1024);
  return size_t(mb) * 1024 * 1024;
}

void Engine::postClipEvent(ClipEvent ev) {
  if (!clipRunning_.load(std::memory_order_acquire)) return;
  std::lock_guard<std::mutex> lk(clipMu_);
  if (clipEvents_.size() > 256) clipEvents_.pop_front();
  clipEvents_.push_back(std::move(ev));
}

void Engine::updateClipProgress(bool active, bool sending, const std::string& peer,
                                const std::string& summary, uint64_t done, uint64_t total,
                                uint32_t transferId) {
  std::lock_guard<std::mutex> lk(clipProgressMu_);
  uint64_t key = (transferId == 0) ? 0ULL : progressKey(sending, transferId);
  if (!active) {
    // Only clear progress if it belongs to this transfer (or unconditional reset when transferId == 0).
    if (key == 0ULL || activeClipProgressKey_ == key) {
      clipProgress_ = ClipTransferProgress{};
      activeClipProgressKey_ = 0;
    }
    return;
  }
  activeClipProgressKey_ = key;
  clipProgress_.active = true;
  clipProgress_.sending = sending;
  clipProgress_.peer = peer;
  clipProgress_.summary = summary;
  clipProgress_.bytesDone = done;
  clipProgress_.bytesTotal = total;
}

ClipTransferProgress Engine::clipboardProgress() const {
  std::lock_guard<std::mutex> lk(clipProgressMu_);
  return clipProgress_;
}

PendingClipOffer Engine::pendingClipboardOffer() const {
  std::lock_guard<std::mutex> lk(clipProgressMu_);
  return pendingOffer_;
}

void Engine::cancelClipboardTransfer() {
  clipCancelFlag_.store(true, std::memory_order_release);
  OSYN_LOGI("clipboard transfer cancellation requested");
}

void Engine::pullPendingClipboard() {
  PendingClipOffer offer;
  {
    std::lock_guard<std::mutex> lk(clipProgressMu_);
    if (!pendingOffer_.available) return;
    offer = pendingOffer_;
    pendingOffer_.available = false;
  }
  ClipEvent ev;
  ev.kind = ClipEvent::PullOffer;
  ev.name = offer.from;
  ev.metaId = offer.metaId;
  postClipEvent(std::move(ev));
}

void Engine::onClipboardChunk(const Frame& f, ClipAssembler& assembler, const std::string& origin) {
  if (!clipRunning_.load(std::memory_order_acquire) || !clipEnabledLive_.load(std::memory_order_acquire)) return;
  std::vector<uint8_t> blob;
  std::string err;
  bool done = assembler.feed(f.payload, clipMaxBytes(), blob, err);
  if (!err.empty()) OSYN_LOGW("clipboard: " + err);
  if (!done) return;
  ClipEvent ev;
  ev.kind = ClipEvent::RemoteBlob;
  ev.name = origin;
  ev.blob = std::make_shared<std::vector<uint8_t>>(std::move(blob));
  postClipEvent(std::move(ev));
}

void Engine::onClipboardStreamFrame(const Frame& f, ClipStreamDecoder& dec, const std::string& origin) {
  if (!clipRunning_.load(std::memory_order_acquire) || !clipEnabledLive_.load(std::memory_order_acquire)) return;
  Reader r(f.payload);
  switch (f.type) {
    case MsgType::ClipboardStreamStart: {
      uint32_t id = 0;
      uint64_t total = 0;
      uint8_t flags = 0;
      if (!r.u32(id) || !r.u64(total) || !r.u8(flags)) return;
      std::string err;
      std::string root = clipboard_ ? clipboard_->receiveRoot() : "";
      if (!dec.begin(id, total, clipMaxBytes(), root, err)) {
        if (!err.empty()) OSYN_LOGW("clipboard: " + err);
        updateClipProgress(false, false, "", "", 0, 0, id);
        return;
      }
      updateClipProgress(true, false, origin.empty() ? "server" : origin, formatBytes(total), 0, total, id);
      break;
    }
    case MsgType::ClipboardStreamChunk: {
      uint32_t id = 0, seq = 0;
      if (!r.u32(id) || !r.u32(seq)) return;
      if (!dec.active() || dec.transferId() != id) return;
      std::string err;
      if (!dec.checkAndAdvanceSeq(seq, err) || !dec.feed(r.cur(), r.remaining(), err)) {
        if (!err.empty()) OSYN_LOGW("clipboard: " + err);
        dec.reset();
        updateClipProgress(false, false, "", "", 0, 0, id);
        return;
      }
      updateClipProgress(true, false, origin.empty() ? "server" : origin,
                         formatBytes(dec.totalBytes()), dec.bytesReceived(), dec.totalBytes(), id);
      break;
    }
    case MsgType::ClipboardStreamEnd: {
      uint32_t id = 0;
      uint64_t hash = 0;
      uint8_t status = 0;
      if (!r.u32(id) || !r.u64(hash) || !r.u8(status)) return;
      updateClipProgress(false, false, "", "", 0, 0, id);
      if (!dec.active() || dec.transferId() != id) return;
      if (status != 0) {
        dec.reset();
        OSYN_LOGI(status == 1 ? "clipboard stream cancelled by peer"
                              : "clipboard stream aborted due to peer read error");
        return;
      }
      ClipboardContent content;
      std::string err;
      bool ok = dec.finish(hash, content, err, true);
      if (!err.empty()) OSYN_LOGW("clipboard: " + err);
      if (!ok) return;
      ClipEvent ev;
      ev.kind = ClipEvent::RemoteContent;
      ev.name = origin;
      ev.content = std::make_shared<ClipboardContent>(std::move(content));
      ev.totalBytes = hash;
      postClipEvent(std::move(ev));
      break;
    }
    case MsgType::ClipboardMeta: {
      uint32_t metaId = 0;
      uint64_t total = 0;
      uint8_t flags = 0;
      std::string summary;
      if (!r.u32(metaId) || !r.u64(total) || !r.u8(flags) || !r.str(summary)) return;
      ClipEvent ev;
      ev.kind = ClipEvent::RemoteMeta;
      ev.name = origin;
      ev.metaId = metaId;
      ev.totalBytes = total;
      ev.flags = flags;
      ev.summary = summary;
      postClipEvent(std::move(ev));
      break;
    }
    case MsgType::ClipboardRequest: {
      uint32_t metaId = 0;
      if (!r.u32(metaId)) return;
      ClipEvent ev;
      ev.kind = ClipEvent::PeerRequest;
      ev.name = origin;
      ev.metaId = metaId;
      postClipEvent(std::move(ev));
      break;
    }
    default:
      break;
  }
}

void Engine::onDragDropFrame(const Frame& f, ClipStreamDecoder& dec) {
  if (!liveOptionsSnapshot().dragDropEnabled) return;
  Reader r(f.payload);
  switch (f.type) {
    case MsgType::DragDropStart: {
      uint32_t id = 0, fileCount = 0;
      uint64_t total = 0;
      if (!r.u32(id) || !r.u64(total) || !r.u32(fileCount)) return;
      std::string err;
      std::string root = clipboard_ ? clipboard_->dragReceiveRoot() : "";
      if (!dec.begin(id, total, clipMaxBytes(), root, err)) {
        if (!err.empty()) OSYN_LOGW("drag-drop: " + err);
        updateClipProgress(false, false, "", "", 0, 0, id);
        return;
      }
      updateClipProgress(true, false, "server", "drag-drop " + formatBytes(total), 0, total, id);
      break;
    }
    case MsgType::DragDropChunk: {
      uint32_t id = 0, seq = 0;
      if (!r.u32(id) || !r.u32(seq)) return;
      if (!dec.active() || dec.transferId() != id) return;
      std::string err;
      if (!dec.checkAndAdvanceSeq(seq, err) || !dec.feed(r.cur(), r.remaining(), err)) {
        if (!err.empty()) OSYN_LOGW("drag-drop: " + err);
        dec.reset();
        updateClipProgress(false, false, "", "", 0, 0, id);
        return;
      }
      updateClipProgress(true, false, "server", "drag-drop " + formatBytes(dec.totalBytes()),
                         dec.bytesReceived(), dec.totalBytes(), id);
      break;
    }
    case MsgType::DragDropEnd: {
      uint32_t id = 0;
      int32_t x = 0, y = 0;
      uint8_t status = 0;
      if (!r.u32(id) || !r.i32(x) || !r.i32(y) || !r.u8(status)) return;
      updateClipProgress(false, false, "", "", 0, 0, id);
      if (!dec.active() || dec.transferId() != id) return;
      if (status != 0) {
        dec.reset();
        OSYN_LOGI(status == 1 ? "drag-drop cancelled by peer" : "drag-drop aborted by peer");
        return;
      }
      ClipboardContent content;
      std::string err;
      bool ok = dec.finish(0, content, err, false);
      if (!err.empty()) OSYN_LOGW("drag-drop: " + err);
      if (!ok) return;
      std::vector<std::string> paths = content.filePaths;
      if (paths.empty()) {
        for (const auto& fe : content.files) paths.push_back(fe.relPath);
      }
      if (injector_) injector_->notifyDroppedFiles(paths, int(x), int(y));
      // Put dropped files on clipboard only when clipboard sync is enabled.
      if (clipEnabledLive_.load(std::memory_order_acquire)) {
        ClipEvent ev;
        ev.kind = ClipEvent::RemoteContent;
        ev.name = "";
        ev.content = std::make_shared<ClipboardContent>(std::move(content));
        postClipEvent(std::move(ev));
      }
      OSYN_LOGI("drag-drop received " + std::to_string(paths.size()) + " item(s)");
      break;
    }
    default:
      break;
  }
}

bool Engine::sendClipboardStream(const std::shared_ptr<TcpConnection>& conn,
                                 const ClipboardContent& content,
                                 const std::string& peerName,
                                 uint64_t& outHash) {
  if (!conn || !conn->isOpen() || content.empty()) return false;
  ClipStreamEncoder enc;
  std::string err;
  if (!enc.initFromContent(content, clipMaxBytes(), err)) {
    if (!err.empty()) OSYN_LOGW("clipboard: " + err);
    return false;
  }
  conn->clearBulk();
  clipCancelFlag_.store(false, std::memory_order_release);

  uint32_t id = ++clipNextId_;
  uint64_t total = enc.totalWireBytes();
  std::string sum = enc.summary();
  if (!conn->sendBulkFrameBlocking(MsgType::ClipboardStreamStart,
                                   payloadClipStreamStart(id, total, enc.flags()), &clipRunning_)) {
    return false;
  }

  updateClipProgress(true, true, peerName, sum, 0, total, id);
  std::vector<uint8_t> chunk;
  uint32_t seq = 0;
  uint64_t sent = 0;
  bool cancelled = false;
  while (enc.nextChunk(chunk, kClipChunkBytes)) {
    if (clipCancelFlag_.load(std::memory_order_acquire) || !running_.load(std::memory_order_acquire)) {
      cancelled = true;
      break;
    }
    if (!conn->sendBulkFrameBlocking(MsgType::ClipboardStreamChunk,
                                     payloadClipStreamChunk(id, seq++, chunk.data(), chunk.size()),
                                     &clipRunning_)) {
      updateClipProgress(false, true, "", "", 0, 0, id);
      conn->clearBulk();
      return false;
    }
    sent += chunk.size();
    updateClipProgress(true, true, peerName, sum, sent, total, id);
  }

  if (enc.failed()) {
    OSYN_LOGW("clipboard stream aborted: " + enc.lastError());
    conn->clearBulk();
    conn->sendFrame(MsgType::ClipboardStreamEnd, payloadClipStreamEnd(id, 0, 2));
    updateClipProgress(false, true, "", "", 0, 0, id);
    return false;
  }

  outHash = enc.runningHash();
  if (cancelled) {
    conn->clearBulk();
    conn->sendFrame(MsgType::ClipboardStreamEnd, payloadClipStreamEnd(id, 0, 1));
    updateClipProgress(false, true, "", "", 0, 0, id);
    return false;
  }
  bool ok = conn->sendBulkFrameBlocking(MsgType::ClipboardStreamEnd,
                                        payloadClipStreamEnd(id, outHash, 0), &clipRunning_);
  updateClipProgress(false, true, "", "", 0, 0, id);
  return ok;
}

bool Engine::sendDragDropFiles(const std::shared_ptr<TcpConnection>& conn,
                               const std::vector<std::string>& paths,
                               const std::string& peerName, int dropX, int dropY) {
  if (!conn || !conn->isOpen() || paths.empty()) return false;
  ClipStreamEncoder enc;
  std::string err;
  if (!enc.initFromFiles(paths, clipMaxBytes(), err)) {
    if (!err.empty()) OSYN_LOGW("drag-drop: " + err);
    return false;
  }
  clipCancelFlag_.store(false, std::memory_order_release);
  uint32_t id = ++clipNextId_;
  uint64_t total = enc.totalWireBytes();
  if (!conn->sendBulkFrameBlocking(MsgType::DragDropStart,
                                   payloadDragStart(id, total, enc.fileCount()), &clipRunning_)) {
    return false;
  }
  updateClipProgress(true, true, peerName, "drag-drop " + enc.summary(), 0, total, id);
  std::vector<uint8_t> chunk;
  uint32_t seq = 0;
  uint64_t sent = 0;
  bool cancelled = false;
  while (enc.nextChunk(chunk, kClipChunkBytes)) {
    if (clipCancelFlag_.load(std::memory_order_acquire) || !running_.load(std::memory_order_acquire)) {
      cancelled = true;
      break;
    }
    if (!conn->sendBulkFrameBlocking(MsgType::DragDropChunk,
                                     payloadDragChunk(id, seq++, chunk.data(), chunk.size()),
                                     &clipRunning_)) {
      updateClipProgress(false, true, "", "", 0, 0, id);
      conn->clearBulk();
      return false;
    }
    sent += chunk.size();
    updateClipProgress(true, true, peerName, "drag-drop " + enc.summary(), sent, total, id);
  }
  if (enc.failed()) {
    OSYN_LOGW("drag-drop aborted: " + enc.lastError());
    conn->clearBulk();
    conn->sendFrame(MsgType::DragDropEnd, payloadDragEnd(id, dropX, dropY, 2));
    updateClipProgress(false, true, "", "", 0, 0, id);
    return false;
  }
  if (cancelled) {
    conn->clearBulk();
    conn->sendFrame(MsgType::DragDropEnd, payloadDragEnd(id, dropX, dropY, 1));
    updateClipProgress(false, true, "", "", 0, 0, id);
    return false;
  }
  bool ok = conn->sendBulkFrameBlocking(MsgType::DragDropEnd,
                                        payloadDragEnd(id, dropX, dropY, 0), &clipRunning_);
  updateClipProgress(false, true, "", "", 0, 0, id);
  if (ok) OSYN_LOGI("drag-drop sent to " + peerName + ": " + enc.summary());
  return ok;
}

void Engine::clipboardLoop() {
  namespace fs = std::filesystem;
  IClipboard* clip = clipboard_.get();
  if (!clip) return;
  const bool isServer = (cfg_.role == Role::Server);
  constexpr int64_t kDebounceMs = 150;

  uint64_t lastSeen = clip->changeCount();
  uint64_t ignoreSeq = lastSeen;
  bool pendingChange = false;
  int64_t changedAt = 0;
  bool dirty = isServer;

  // Server state.
  std::shared_ptr<ClipboardContent> current;
  uint64_t currentSig = 0;
  uint32_t currentMetaId = 0;
  std::string currentOrigin;  // "" = host
  std::map<std::string, uint64_t> delivered;

  // Client state.
  uint64_t lastSyncedSig = 0;

  auto computeSig = [&](const ClipboardContent& c, size_t maxBytes,
                        uint64_t& outWireSize, uint8_t& outFlags, std::string& outSum) -> uint64_t {
    ClipStreamEncoder probe;
    std::string err;
    if (!probe.initFromContent(c, maxBytes, err)) {
      outWireSize = 0;
      outFlags = 0;
      outSum.clear();
      return 0;
    }
    outWireSize = probe.totalWireBytes();
    outFlags = probe.flags();
    outSum = probe.summary();
    // Cheap fingerprint for dedup without loading large disk files:
    // hash metadata + small content + file last_write_time/size.
    std::vector<uint8_t> key;
    key.insert(key.end(), c.text.begin(), c.text.end());
    size_t imgSample = std::min<size_t>(c.image.size(), 4096);
    key.insert(key.end(), c.image.begin(), c.image.begin() + std::ptrdiff_t(imgSample));
    for (const auto& p : c.filePaths) {
      key.insert(key.end(), p.begin(), p.end());
      key.push_back(0);
      std::error_code ec;
      fs::path fp;
      try { fp = fs::u8path(p); } catch (...) { fp = fs::path(p); }
      auto mtime = fs::last_write_time(fp, ec);
      if (!ec) {
        int64_t ticks = int64_t(mtime.time_since_epoch().count());
        const auto* b = reinterpret_cast<const uint8_t*>(&ticks);
        key.insert(key.end(), b, b + sizeof(ticks));
      }
      auto fsz = fs::file_size(fp, ec);
      if (!ec) {
        uint64_t sz = uint64_t(fsz);
        const auto* b = reinterpret_cast<const uint8_t*>(&sz);
        key.insert(key.end(), b, b + sizeof(sz));
      }
    }
    for (const auto& f : c.files) {
      key.insert(key.end(), f.relPath.begin(), f.relPath.end());
      size_t fsSample = std::min<size_t>(f.data.size(), 1024);
      key.insert(key.end(), f.data.begin(), f.data.begin() + std::ptrdiff_t(fsSample));
    }
    uint64_t h = hashBytes(key) ^ (outWireSize * 1099511628211ULL);
    return h ? h : 1ULL;
  };

  enum class ReadStatus { Ok, Empty, Failed };

  auto readLocal = [&](std::shared_ptr<ClipboardContent>& contentOut, uint64_t& sig,
                       uint64_t& wireSize, uint8_t& flags, std::string& summary) -> ReadStatus {
    if (!clipEnabledLive_.load(std::memory_order_acquire)) return ReadStatus::Empty;
    LiveEngineOptions opts = liveOptionsSnapshot();
    size_t maxBytes = size_t(std::clamp(opts.clipboardMaxMB, 1, 1024)) * 1024 * 1024;
    auto c = std::make_shared<ClipboardContent>();
    std::string note;
    bool ok = clip->readFiltered(*c, maxBytes, opts.clipSyncText, opts.clipSyncImage, opts.clipSyncFiles, note);
    if (!note.empty()) OSYN_LOGW("clipboard: " + note);
    if (!ok) return note.empty() ? ReadStatus::Empty : ReadStatus::Failed;
    if (c->empty()) return ReadStatus::Empty;
    sig = computeSig(*c, maxBytes, wireSize, flags, summary);
    if (sig == 0) return ReadStatus::Failed;
    contentOut = std::move(c);
    return ReadStatus::Ok;
  };

  auto applyRemoteContent = [&](const ClipboardContent& c, const std::string& from) {
    std::string note;
    bool ok = clip->write(c, note);
    if (!note.empty()) OSYN_LOGW("clipboard: " + note);
    lastSeen = ignoreSeq = clip->changeCount();
    pendingChange = false;
    if (ok) OSYN_LOGI("clipboard updated from " + (from.empty() ? std::string("server") : from) + ": " + c.summary());
  };

  auto connFor = [&](const std::string& name) -> std::shared_ptr<TcpConnection> {
    if (!isServer) {
      std::lock_guard<std::mutex> lk(serverConnMu_);
      return serverConn_;
    }
    std::lock_guard<std::mutex> lk(clientsMu_);
    auto it = clients_.find(name);
    return it != clients_.end() ? it->second.conn : nullptr;
  };

  auto pollLocalChange = [&](bool immediate) {
    if (!clipEnabledLive_.load(std::memory_order_acquire)) return;
    uint64_t cc = clip->changeCount();
    if (cc != lastSeen) {
      lastSeen = cc;
      if (cc != ignoreSeq) {
        if (immediate) {
          pendingChange = false;
          dirty = true;
        } else {
          pendingChange = true;
          changedAt = nowMs();
        }
      }
    }
  };

  uint64_t currentWireSize = 0;
  uint8_t currentFlags = 0;
  std::string currentSummary;

  auto refreshHostClipboard = [&]() {
    pollLocalChange(true);
    if (!dirty && !pendingChange) return;
    pendingChange = false;
    std::shared_ptr<ClipboardContent> c;
    uint64_t sig = 0, wsz = 0;
    uint8_t fl = 0;
    std::string sum;
    ReadStatus st = readLocal(c, sig, wsz, fl, sum);
    if (st == ReadStatus::Ok) {
      dirty = false;
      if (sig != currentSig) {
        current = std::move(c);
        currentSig = sig;
        currentWireSize = wsz;
        currentFlags = fl;
        currentSummary = sum;
        currentMetaId = ++clipNextId_;
        currentOrigin.clear();
      }
    } else if (st == ReadStatus::Empty) {
      dirty = false;
      current.reset();
      currentSig = 0;
      currentWireSize = 0;
      currentFlags = 0;
      currentSummary.clear();
      currentOrigin.clear();
    } else {
      // Transient read failure or oversize: preserve previous current and leave dirty=true for retry on next event.
      dirty = true;
    }
  };

  auto deliverTo = [&](const std::string& name, bool forceFull) {
    if (name.empty() || !clipEnabledLive_.load(std::memory_order_acquire)) return;
    refreshHostClipboard();
    if (!current || currentOrigin == name) return;
    auto it = delivered.find(name);
    if (!forceFull && it != delivered.end() && it->second == currentSig) return;
    auto conn = connFor(name);
    if (!conn) return;

    LiveEngineOptions opts = liveOptionsSnapshot();
    // P2 lazy transfer: announce metadata first for large payloads when clipLazy is enabled.
    size_t lazyThresh = size_t(std::max(16, opts.clipLazyThresholdKB)) * 1024;
    if (!forceFull && opts.clipLazy && currentWireSize > lazyThresh) {
      conn->sendFrame(MsgType::ClipboardMeta,
                      payloadClipMeta(currentMetaId, currentWireSize, currentFlags, currentSummary));
      delivered[name] = currentSig;
      OSYN_LOGI("clipboard offer sent to " + name + " (" + currentSummary + ", lazy)");
      return;
    }

    uint64_t h = 0;
    if (sendClipboardStream(conn, *current, name, h)) {
      delivered[name] = currentSig;
      OSYN_LOGI("clipboard sent to " + name + " (" + formatBytes(currentWireSize) + ")");
    }
  };

  auto handle = [&](const ClipEvent& ev) {
    switch (ev.kind) {
      case ClipEvent::Deliver:
        if (isServer) deliverTo(ev.name, false);
        break;
      case ClipEvent::ClientLeave: {
        if (isServer || !clipEnabledLive_.load(std::memory_order_acquire)) break;
        // Re-check clipboard right on leave so fast Copy -> immediate edge exit never misses a change!
        pollLocalChange(true);
        if (!dirty && !pendingChange) break;
        pendingChange = false;
        std::shared_ptr<ClipboardContent> c;
        uint64_t sig = 0, wsz = 0;
        uint8_t fl = 0;
        std::string sum;
        ReadStatus st = readLocal(c, sig, wsz, fl, sum);
        if (st == ReadStatus::Empty) {
          dirty = false;
          break;
        }
        if (st == ReadStatus::Failed) {
          dirty = true;
          break;
        }
        if (sig == lastSyncedSig) {
          dirty = false;
          break;
        }
        uint64_t h = 0;
        if (sendClipboardStream(connFor(""), *c, "server", h)) {
          dirty = false;
          lastSyncedSig = sig;
          OSYN_LOGI("clipboard sent to server: " + sum);
        } else {
          // Preserve dirty so next opportunity retries.
          dirty = true;
        }
        break;
      }
      case ClipEvent::RemoteBlob: {
        if (!ev.blob || ev.blob->empty()) break;
        auto c = std::make_shared<ClipboardContent>();
        if (!deserializeClipboard(*ev.blob, *c)) {
          OSYN_LOGW("clipboard: received malformed data, ignored");
          break;
        }
        uint64_t wsz = 0;
        uint8_t fl = 0;
        std::string sum;
        uint64_t sig = computeSig(*c, clipMaxBytes(), wsz, fl, sum);
        applyRemoteContent(*c, ev.name);
        dirty = false;
        if (!isServer) {
          lastSyncedSig = sig;
          break;
        }
        current = std::move(c);
        currentSig = sig;
        currentWireSize = wsz;
        currentFlags = fl;
        currentSummary = sum;
        currentMetaId = ++clipNextId_;
        currentOrigin = ev.name;
        delivered[ev.name] = sig;
        std::string active = activeScreen();
        if (!active.empty() && active != ev.name) deliverTo(active, false);
        break;
      }
      case ClipEvent::RemoteContent: {
        if (!ev.content || ev.content->empty()) break;
        uint64_t wsz = 0;
        uint8_t fl = 0;
        std::string sum;
        uint64_t sig = computeSig(*ev.content, clipMaxBytes(), wsz, fl, sum);
        applyRemoteContent(*ev.content, ev.name);
        dirty = false;
        if (!isServer) {
          lastSyncedSig = sig;
          break;
        }
        current = ev.content;
        currentSig = sig;
        currentWireSize = wsz;
        currentFlags = fl;
        currentSummary = sum;
        currentMetaId = ++clipNextId_;
        currentOrigin = ev.name;
        delivered[ev.name] = sig;
        std::string active = activeScreen();
        if (!active.empty() && active != ev.name) deliverTo(active, false);
        break;
      }
      case ClipEvent::RemoteMeta: {
        {
          std::lock_guard<std::mutex> lk(clipProgressMu_);
          pendingOffer_ = PendingClipOffer{true, ev.metaId, ev.totalBytes, ev.flags,
                                           ev.name.empty() ? "server" : ev.name, ev.summary};
        }
        OSYN_LOGI("clipboard offer available from " + (ev.name.empty() ? std::string("server") : ev.name) +
                  ": " + ev.summary + " (lazy — pull when needed)");
        break;
      }
      case ClipEvent::PeerRequest: {
        if (isServer && current && ev.metaId == currentMetaId) {
          deliverTo(ev.name, true);
        }
        break;
      }
      case ClipEvent::PullOffer: {
        auto conn = connFor(isServer ? ev.name : "");
        if (conn) conn->sendFrame(MsgType::ClipboardRequest, payloadClipRequest(ev.metaId));
        break;
      }
      case ClipEvent::CheckDragFiles: {
        if (isServer && liveOptionsSnapshot().dragDropEnabled) {
          std::vector<std::string> paths;
          if (clip->readDragFiles(paths) && !paths.empty()) {
            sendDragDropFiles(connFor(ev.name), paths, ev.name, ev.dropX, ev.dropY);
          }
        }
        break;
      }
      case ClipEvent::DragFiles: {
        if (isServer && !ev.dragPaths.empty()) {
          sendDragDropFiles(connFor(ev.name), ev.dragPaths, ev.name, ev.dropX, ev.dropY);
        }
        break;
      }
      case ClipEvent::ClientConnected:
      case ClipEvent::ClientGone:
        delivered.erase(ev.name);
        break;
    }
  };

  while (running_.load(std::memory_order_acquire) && clipRunning_.load(std::memory_order_acquire)) {
    clip->pump(40);

    // Poll clipboard changeCount BEFORE draining events so fast copy->switch is detected first.
    pollLocalChange(false);

    std::deque<ClipEvent> evs;
    {
      std::lock_guard<std::mutex> lk(clipMu_);
      evs.swap(clipEvents_);
    }
    for (auto& ev : evs) {
      if (!running_.load(std::memory_order_acquire)) break;
      handle(ev);
    }

    if (!clipEnabledLive_.load(std::memory_order_acquire)) continue;

    pollLocalChange(false);
    if (pendingChange && nowMs() - changedAt >= kDebounceMs) {
      pendingChange = false;
      dirty = true;
      if (isServer) {
        std::string active = activeScreen();
        if (!active.empty()) deliverTo(active, false);
      }
    }
  }
  updateClipProgress(false, false, "", "", 0, 0, 0);
  clip->threadShutdown();
}

}  // namespace osyn
