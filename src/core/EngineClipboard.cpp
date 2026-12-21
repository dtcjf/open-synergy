// Clipboard sharing between server and clients.
//
// Model (Synergy-like, transfer only when needed):
//  * Every machine polls its own clipboard change counter on a worker thread.
//  * Server: when focus enters client X, the host's current clipboard (or the
//    latest one received from another client) is sent to X unless X already
//    has it. While a client is focused, new content is pushed to it right away.
//  * Client: when focus leaves it (Leave frame), anything copied on it since
//    the last sync is sent to the server, which applies it to the host
//    clipboard and relays it to whichever client is focused.
//  * Content written because of a remote update is never echoed back.
// Transfers travel as low-priority chunk frames so they never delay input.
#include "Engine.h"
#include "Logger.h"
#include <algorithm>

namespace osyn {

size_t Engine::clipMaxBytes() const {
  int mb = std::min(std::max(cfg_.clipboardMaxMB, 1), 1024);
  return size_t(mb) * 1024 * 1024;
}

void Engine::postClipEvent(ClipEvent ev) {
  if (!clipRunning_.load(std::memory_order_acquire)) return;
  std::lock_guard<std::mutex> lk(clipMu_);
  if (clipEvents_.size() > 256) clipEvents_.pop_front();
  clipEvents_.push_back(std::move(ev));
}

void Engine::onClipboardChunk(const Frame& f, ClipAssembler& assembler, const std::string& origin) {
  if (!clipRunning_.load(std::memory_order_acquire)) return;
  std::vector<uint8_t> blob;
  std::string err;
  bool done = assembler.feed(f.payload, clipMaxBytes(), blob, err);
  if (!err.empty()) OSYN_LOGW("clipboard: " + err);
  if (!done) return;
  postClipEvent(ClipEvent{ClipEvent::Remote, origin, std::make_shared<std::vector<uint8_t>>(std::move(blob))});
}

bool Engine::sendClipboardBlob(const std::shared_ptr<TcpConnection>& conn, const std::vector<uint8_t>& blob) {
  if (!conn || !conn->isOpen() || blob.empty() || blob.size() > 0xFFFFFFF0u) return false;
  conn->clearBulk();  // a newer clipboard supersedes any transfer still queued
  uint32_t id = ++clipNextId_;
  uint32_t total = uint32_t(blob.size());
  for (size_t off = 0; off < blob.size(); off += kClipChunkBytes) {
    size_t n = std::min(kClipChunkBytes, blob.size() - off);
    if (!conn->sendBulkFrame(MsgType::Clipboard, payloadClipChunk(id, total, uint32_t(off), blob.data() + off, n))) {
      conn->clearBulk();
      return false;
    }
  }
  return true;
}

void Engine::clipboardLoop() {
  IClipboard* clip = clipboard_.get();
  if (!clip) return;
  const bool isServer = (cfg_.role == Role::Server);
  const size_t maxBytes = clipMaxBytes();
  constexpr int64_t kDebounceMs = 150;

  uint64_t lastSeen = clip->changeCount();
  uint64_t ignoreSeq = lastSeen;
  bool pendingChange = false;
  int64_t changedAt = 0;
  // Server: share whatever is already on the host clipboard on first entry.
  // Client: don't push a stale local clipboard until something is copied here.
  bool dirty = isServer;

  // Server state.
  std::shared_ptr<std::vector<uint8_t>> current;
  uint64_t currentHash = 0;
  std::string currentOrigin;  // "" = host
  std::map<std::string, uint64_t> delivered;
  // Client state.
  uint64_t lastSyncedHash = 0;

  auto readLocal = [&](std::shared_ptr<std::vector<uint8_t>>& blob, uint64_t& h, std::string& summary) -> bool {
    ClipboardContent c;
    std::string note;
    bool ok = clip->read(c, maxBytes, note);
    if (!note.empty()) OSYN_LOGW("clipboard: " + note);
    if (!ok || c.empty()) return false;
    auto b = std::make_shared<std::vector<uint8_t>>(serializeClipboard(c));
    if (b->size() > maxBytes) {
      OSYN_LOGW("clipboard: content (" + formatBytes(b->size()) + ") exceeds the size limit (" +
                formatBytes(maxBytes) + "), not synced");
      return false;
    }
    h = hashBytes(*b);
    summary = c.summary();
    blob = std::move(b);
    return true;
  };

  auto applyRemote = [&](const std::vector<uint8_t>& blob, const std::string& from) {
    ClipboardContent c;
    if (!deserializeClipboard(blob, c)) {
      OSYN_LOGW("clipboard: received malformed data, ignored");
      return;
    }
    std::string note;
    bool ok = clip->write(c, note);
    if (!note.empty()) OSYN_LOGW("clipboard: " + note);
    // Our own write must not be detected as a local copy.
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

  auto refreshHostClipboard = [&]() {
    if (!dirty && !pendingChange) return;
    dirty = false;
    pendingChange = false;
    std::shared_ptr<std::vector<uint8_t>> b;
    uint64_t h = 0;
    std::string summary;
    if (readLocal(b, h, summary)) {
      if (h != currentHash) {
        current = std::move(b);
        currentHash = h;
        currentOrigin.clear();
      }
    } else {
      // Nothing shareable on the host now: don't hand out stale content.
      current.reset();
      currentHash = 0;
      currentOrigin.clear();
    }
  };

  auto deliverTo = [&](const std::string& name) {
    if (name.empty()) return;
    refreshHostClipboard();
    if (!current || currentOrigin == name) return;
    auto it = delivered.find(name);
    if (it != delivered.end() && it->second == currentHash) return;
    auto conn = connFor(name);
    if (!conn) return;
    if (sendClipboardBlob(conn, *current)) {
      delivered[name] = currentHash;
      OSYN_LOGI("clipboard sent to " + name + " (" + formatBytes(current->size()) + ")");
    }
  };

  auto handle = [&](const ClipEvent& ev) {
    switch (ev.kind) {
      case ClipEvent::Deliver:
        if (isServer) deliverTo(ev.name);
        break;
      case ClipEvent::ClientLeave: {
        if (isServer || (!dirty && !pendingChange)) break;
        dirty = false;
        pendingChange = false;
        std::shared_ptr<std::vector<uint8_t>> b;
        uint64_t h = 0;
        std::string summary;
        if (!readLocal(b, h, summary) || h == lastSyncedHash) break;
        if (sendClipboardBlob(connFor(""), *b)) {
          lastSyncedHash = h;
          OSYN_LOGI("clipboard sent to server: " + summary);
        }
        break;
      }
      case ClipEvent::Remote: {
        if (!ev.blob || ev.blob->empty()) break;
        uint64_t h = hashBytes(*ev.blob);
        applyRemote(*ev.blob, ev.name);
        dirty = false;
        if (!isServer) {
          lastSyncedHash = h;
          break;
        }
        current = ev.blob;
        currentHash = h;
        currentOrigin = ev.name;
        delivered[ev.name] = h;
        std::string active = activeScreen();
        if (!active.empty() && active != ev.name) deliverTo(active);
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

    std::deque<ClipEvent> evs;
    {
      std::lock_guard<std::mutex> lk(clipMu_);
      evs.swap(clipEvents_);
    }
    for (auto& ev : evs) {
      if (!running_.load(std::memory_order_acquire)) break;
      handle(ev);
    }

    uint64_t cc = clip->changeCount();
    if (cc != lastSeen) {
      lastSeen = cc;
      if (cc != ignoreSeq) {
        pendingChange = true;
        changedAt = nowMs();
      }
    }
    if (pendingChange && nowMs() - changedAt >= kDebounceMs) {
      pendingChange = false;
      dirty = true;
      if (isServer) {
        // Something was copied on the host while a client is focused: push it now.
        std::string active = activeScreen();
        if (!active.empty()) deliverTo(active);
      }
    }
  }
  clip->threadShutdown();
}

}  // namespace osyn
