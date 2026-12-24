#include "Engine.h"
#include "KeyMap.h"
#include "Layout.h"
#include "Logger.h"
#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstring>

namespace osyn {

namespace {
constexpr int kReturnEdgeInset = 4;
constexpr int64_t kReturnBounceGuardMs = 120;
constexpr int64_t kEnterBounceGuardMs = 100;
constexpr int kMaxRemoteDeltaPx = 128;
constexpr int64_t kDoubleTapWindowMs = 450;

bool isModHeld(const std::set<uint16_t>& keys, uint16_t left, uint16_t right) {
  return keys.count(left) != 0 || keys.count(right) != 0;
}
}  // namespace

int64_t nowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

Engine::Engine(AppConfig cfg) : cfg_(std::move(cfg)) {
  clipEnabledLive_.store(cfg_.clipboardSync, std::memory_order_release);
}

Engine::~Engine() { stop(); }

bool Engine::start() {
  if (running_.load(std::memory_order_acquire)) return true;
  if (!netInit()) { OSYN_LOGE("network init failed"); return false; }

  // Load or generate persistent X25519 identity keypair for Noise_XX encryption.
  {
    std::string idErr;
    crypto::loadOrCreateIdentity(cfg_.identityKeyPath, identity_, idErr);
    if (!idErr.empty()) OSYN_LOGW(idErr);
    if (cfg_.requirePairing) {
      runtimePin_ = cfg_.pairingPin.empty() ? crypto::generatePairingPin() : cfg_.pairingPin;
    } else {
      runtimePin_ = cfg_.pairingPin;
    }
  }

  int hw = 1920, hh = 1080;
  {
    std::lock_guard<std::mutex> lk(stateMu_);
    if (const ScreenRect* host = cfg_.hostScreen()) { hw = host->w; hh = host->h; }
  }
  screen_ = createScreenInfo(cfg_.backend, hw, hh);
  injector_ = createInjector(cfg_.backend);
  if (!screen_ || !injector_) { OSYN_LOGE("platform create failed"); return false; }

  if (cfg_.backend == Backend::Real) {
    MonitorRect vb = screen_->virtualBounds();
    auto mons = screen_->monitors();
    int realW = vb.w > 0 ? vb.w : screen_->width();
    int realH = vb.h > 0 ? vb.h : screen_->height();
    std::lock_guard<std::mutex> lk(stateMu_);
    if (ScreenRect* h = cfg_.hostScreen()) {
      std::string hostName = h->name;
      h->monitors = mons;
      updateScreenSizePreserveAdjacency(cfg_.screens, hostName, realW, realH);
    }
    OSYN_LOGI("local display size: " + std::to_string(realW) + "x" + std::to_string(realH) +
              " (" + std::to_string(mons.size()) + " monitor(s))");
  }

  std::string permReason;
  bool permOk = injector_->checkPermission(permReason);
  permissionOk_.store(permOk, std::memory_order_release);
  if (!permOk) OSYN_LOGE(permReason);

  captureOk_.store(false, std::memory_order_release);
  remoteActive_.store(false, std::memory_order_release);
  screenLocked_.store(false, std::memory_order_release);
  clipEnabledLive_.store(cfg_.clipboardSync, std::memory_order_release);
  running_.store(true, std::memory_order_release);

  if (cfg_.role == Role::Server) {
    std::string err;
    listener_ = TcpConnection::listenOn(cfg_.listenHost, cfg_.port, err);
    if (!listener_) {
      OSYN_LOGE("listen failed: " + err);
      running_.store(false, std::memory_order_release);
      return false;
    }
    std::string lanNote;
    auto ips = localIPv4Addresses();
    if (!ips.empty()) {
      lanNote = " (LAN IP: ";
      for (size_t i = 0; i < ips.size(); ++i) {
        if (i) lanNote += ", ";
        lanNote += ips[i];
      }
      lanNote += ")";
    }
    std::string secNote = cfg_.encryptionEnabled
                              ? (" [E2E Noise_XX, FP: " + identity_.fingerprint() +
                                 (cfg_.requirePairing ? (", PIN: " + runtimePin_) : "") + "]")
                              : " [plaintext]";
    OSYN_LOGI("listening on " + cfg_.listenHost + ":" + std::to_string(listener_->boundPort()) + lanNote + secNote);

    if (cfg_.discoveryEnabled && cfg_.backend == Backend::Real) {
      int sw = screen_->virtualBounds().w;
      int sh = screen_->virtualBounds().h;
      discovery_.startServerBeacon(cfg_.discoveryPort, cfg_.name, listener_->boundPort(),
                                   cfg_.encryptionEnabled, cfg_.requirePairing,
                                   identity_.fingerprint(), sw, sh);
    }

    capture_ = createCapture(cfg_.backend, *this);
    if (capture_) {
      bool capOk = capture_->start();
      captureOk_.store(capOk, std::memory_order_release);
      if (!capOk) {
        permissionOk_.store(false, std::memory_order_release);
        OSYN_LOGE("input capture failed to start (grant Accessibility / run as administrator, see README)");
      }
    }
    acceptThread_ = std::thread(&Engine::acceptLoop, this);
  } else {
    capture_.reset();
    if (cfg_.discoveryEnabled && cfg_.backend == Backend::Real) {
      discovery_.startClientBrowser(cfg_.discoveryPort);
    }
    netThread_ = std::thread(&Engine::connectLoop, this);
  }
  heartbeatThread_ = std::thread(&Engine::heartbeatLoop, this);

  // Always start clipboard worker so user can hot-toggle clipboardSync live in GUI.
  clipboard_ = createClipboard(cfg_.backend);
  if (clipboard_) {
    {
      std::lock_guard<std::mutex> lk(clipMu_);
      clipEvents_.clear();
    }
    clipCancelFlag_.store(false, std::memory_order_release);
    clipRunning_.store(true, std::memory_order_release);
    clipThread_ = std::thread(&Engine::clipboardLoop, this);
    if (cfg_.clipboardSync) {
      OSYN_LOGI("clipboard sync enabled (streaming, limit " + std::to_string(cfg_.clipboardMaxMB) + "MB)");
    }
  }
  return true;
}

void Engine::stop() {
  if (!running_.exchange(false, std::memory_order_acq_rel)) {
    if (capture_) capture_->stop();
    return;
  }

  discovery_.stop();
  clipCancelFlag_.store(true, std::memory_order_release);

  if (remoteActive_.exchange(false, std::memory_order_acq_rel) && injector_) {
    auto [px, py] = parkPoint();
    injector_->endRemoteCapture(px, py);
  }

  if (capture_) {
    capture_->stop();
    capture_.reset();
  }
  captureOk_.store(false, std::memory_order_release);

  std::shared_ptr<TcpConnection> sconn;
  {
    std::lock_guard<std::mutex> lk(serverConnMu_);
    sconn = std::move(serverConn_);
    serverEncrypted_ = false;
    serverFingerprint_.clear();
  }
  if (sconn) sconn->sendByeAndClose();

  if (listener_) listener_->close();

  std::vector<std::shared_ptr<TcpConnection>> clientConns;
  {
    std::lock_guard<std::mutex> lk(clientsMu_);
    for (auto& [n, ci] : clients_) clientConns.push_back(ci.conn);
    clients_.clear();
  }
  for (auto& c : clientConns) {
    c->sendFrame(MsgType::ReleaseAll, {});
    c->sendByeAndClose();
  }

  std::vector<std::shared_ptr<TcpConnection>> pending;
  {
    std::lock_guard<std::mutex> lk(threadsMu_);
    for (auto& w : clientWorkers_) if (w.conn) pending.push_back(w.conn);
  }
  for (auto& c : pending) c->close();

  if (acceptThread_.joinable()) acceptThread_.join();
  if (netThread_.joinable()) netThread_.join();
  if (heartbeatThread_.joinable()) heartbeatThread_.join();
  clipRunning_.store(false, std::memory_order_release);
  if (clipThread_.joinable()) clipThread_.join();
  {
    std::lock_guard<std::mutex> lk(threadsMu_);
    for (auto& w : clientWorkers_) {
      if (w.thread.joinable()) w.thread.join();
    }
    clientWorkers_.clear();
  }
  listener_.reset();

  if (injector_) injector_->releaseAll();
  {
    std::lock_guard<std::mutex> lk(stateMu_);
    active_.clear();
    hostHeldKeys_.clear();
    pressedKeys_.clear();
    pressedButtons_.clear();
    scaleFracX_ = scaleFracY_ = 0.0;
    edgeDwellDir_ = Direction::None;
    doubleTapDir_ = Direction::None;
  }
  {
    std::lock_guard<std::mutex> lk(pendingMu_);
    pendingClients_.clear();
  }
}

void Engine::setScreenLocked(bool locked) {
  bool prev = screenLocked_.exchange(locked, std::memory_order_acq_rel);
  if (prev != locked) {
    OSYN_LOGI(locked ? "cursor locked to current screen" : "cursor unlocked (edge switching resumed)");
  }
}

bool Engine::connected() const {
  if (cfg_.role == Role::Server) {
    std::lock_guard<std::mutex> lk(clientsMu_);
    return !clients_.empty();
  }
  std::lock_guard<std::mutex> lk(serverConnMu_);
  return serverConn_ && serverConn_->isOpen();
}

bool Engine::connectionEncrypted() const {
  if (cfg_.role == Role::Server) {
    std::lock_guard<std::mutex> lk(clientsMu_);
    for (const auto& [_, ci] : clients_) if (ci.encrypted) return true;
    return false;
  }
  std::lock_guard<std::mutex> lk(serverConnMu_);
  return serverConn_ && serverConn_->isOpen() && serverEncrypted_;
}

std::string Engine::activePairingPin() const { return runtimePin_; }

std::string Engine::peerFingerprint(const std::string& clientName) const {
  if (cfg_.role == Role::Client) {
    std::lock_guard<std::mutex> lk(serverConnMu_);
    return serverFingerprint_;
  }
  std::lock_guard<std::mutex> lk(clientsMu_);
  auto it = clients_.find(clientName);
  return it != clients_.end() ? it->second.fingerprint : "";
}

std::vector<std::string> Engine::connectedClients() const {
  std::lock_guard<std::mutex> lk(clientsMu_);
  std::vector<std::string> out;
  out.reserve(clients_.size());
  for (auto& [n, _] : clients_) out.push_back(n);
  return out;
}

std::string Engine::activeScreen() const {
  std::lock_guard<std::mutex> lk(stateMu_);
  return active_;
}

std::pair<int, int> Engine::parkPointLocked() const {
  const ScreenRect* h = cfg_.hostScreen();
  if (!h) return {0, 0};
  return {h->w / 2, h->h / 2};
}

std::pair<int, int> Engine::parkPoint() const {
  std::lock_guard<std::mutex> lk(stateMu_);
  return parkPointLocked();
}

std::pair<int, int> Engine::localCursorTarget() const {
  std::lock_guard<std::mutex> lk(stateMu_);
  const ScreenRect* h = cfg_.hostScreen();
  if (!h) return {0, 0};
  if (!active_.empty()) return parkPointLocked();
  return {virtualX_ - h->x, virtualY_ - h->y};
}

std::vector<ScreenRect> Engine::screensSnapshot() const {
  std::lock_guard<std::mutex> lk(stateMu_);
  return cfg_.screens;
}

void Engine::updateScreens(const std::vector<ScreenRect>& screens) {
  TransitionAction act;
  {
    std::lock_guard<std::mutex> lk(stateMu_);
    cfg_.screens = screens;
    if (cfg_.backend == Backend::Real && screen_) {
      if (ScreenRect* h = cfg_.hostScreen()) {
        std::string hostName = h->name;
        MonitorRect vb = screen_->virtualBounds();
        h->monitors = screen_->monitors();
        updateScreenSizePreserveAdjacency(cfg_.screens, hostName, vb.w, vb.h);
      }
    }
    // If the currently active client was deleted from layout, return safely to host.
    if (!active_.empty() && !cfg_.findScreen(active_)) {
      const ScreenRect* h = cfg_.hostScreen();
      if (h) switchToHostLocked(Direction::None, h->x + h->w / 2, h->y + h->h / 2, act);
    }
  }
  executeTransition(act);
}

void Engine::switchToScreen(const std::string& name) {
  if (cfg_.role != Role::Server || !running_.load(std::memory_order_acquire)) return;
  TransitionAction act;
  {
    std::lock_guard<std::mutex> lk(stateMu_);
    const ScreenRect* h = cfg_.hostScreen();
    if (!h) return;
    if (name.empty() || name == h->name) {
      if (!active_.empty()) switchToHostLocked(Direction::None, h->x + h->w / 2, h->y + h->h / 2, act);
    } else {
      bool known = false;
      {
        std::lock_guard<std::mutex> ck(clientsMu_);
        known = clients_.count(name) != 0;
      }
      const ScreenRect* target = cfg_.findScreen(name);
      if (known && target && active_ != name) {
        switchToClientLocked(name, target->x + target->w / 2, target->y + target->h / 2, act);
      }
    }
  }
  executeTransition(act);
}

void Engine::returnToHost() { switchToScreen(""); }

void Engine::setClipboardSyncLive(bool enabled) {
  cfg_.clipboardSync = enabled;
  clipEnabledLive_.store(enabled, std::memory_order_release);
  OSYN_LOGI(enabled ? "clipboard sync enabled" : "clipboard sync paused");
}

std::vector<DiscoveredServer> Engine::discoveredServers() const {
  return discovery_.servers();
}

void Engine::refreshDiscovery() {
  discovery_.sendProbeNow();
}

std::vector<PendingClientRequest> Engine::pendingClientRequests() const {
  int64_t now = nowMs();
  std::lock_guard<std::mutex> lk(pendingMu_);
  std::vector<PendingClientRequest> out;
  for (const auto& [_, req] : pendingClients_) {
    if (now - req.requestedAtMs < 60000) out.push_back(req);
  }
  return out;
}

bool Engine::approvePendingClient(const std::string& name, bool trustKey) {
  PendingClientRequest req;
  {
    std::lock_guard<std::mutex> lk(pendingMu_);
    auto it = pendingClients_.find(name);
    if (it == pendingClients_.end()) return false;
    req = it->second;
    pendingClients_.erase(it);
  }
  {
    std::lock_guard<std::mutex> lk(stateMu_);
    if (trustKey && !req.fingerprint.empty()) {
      cfg_.trustedPeers[req.name] = req.fingerprint;
    }
    if (!cfg_.findScreen(req.name)) {
      const ScreenRect* h = cfg_.hostScreen();
      ScreenRect s;
      s.name = req.name;
      s.ip = req.ip;
      s.w = req.screenW > 0 ? req.screenW : 1920;
      s.h = req.screenH > 0 ? req.screenH : 1080;
      s.x = h ? (h->x + h->w) : 1920;
      s.y = h ? h->y : 0;
      s.port = cfg_.port;
      s.isHost = false;
      cfg_.screens.push_back(s);
      snapScreenToNeighbors(cfg_.screens, cfg_.screens.size() - 1, 120, true);
    }
  }
  OSYN_LOGI("approved client '" + req.name + "' (FP: " + req.fingerprint + "); waiting for reconnect");
  return true;
}

void Engine::rejectPendingClient(const std::string& name) {
  std::lock_guard<std::mutex> lk(pendingMu_);
  pendingClients_.erase(name);
}

void Engine::executeTransition(const TransitionAction& act) {
  if (!injector_) return;
  switch (act.kind) {
    case TransitionKind::BeginRemote:
      injector_->beginRemoteCapture(act.x, act.y);
      break;
    case TransitionKind::EndRemote:
      injector_->endRemoteCapture(act.x, act.y);
      break;
    case TransitionKind::WarpPark:
      injector_->warpLocal(act.x, act.y);
      break;
    case TransitionKind::None:
      break;
  }
}

bool Engine::sendTo(const std::string& screenName, MsgType t, const std::vector<uint8_t>& payload) {
  std::shared_ptr<TcpConnection> conn;
  {
    std::lock_guard<std::mutex> lk(clientsMu_);
    auto it = clients_.find(screenName);
    if (it != clients_.end()) conn = it->second.conn;
  }
  return conn && conn->sendFrame(t, payload);
}

void Engine::broadcast(MsgType t, const std::vector<uint8_t>& payload) {
  std::vector<std::shared_ptr<TcpConnection>> conns;
  {
    std::lock_guard<std::mutex> lk(clientsMu_);
    for (auto& [n, ci] : clients_) conns.push_back(ci.conn);
  }
  for (auto& c : conns) c->sendFrame(t, payload);
}

void Engine::switchToClientLocked(const std::string& name, int vx, int vy, TransitionAction& act) {
  const ScreenRect* target = cfg_.findScreen(name);
  if (!target) return;
  bool wasHost = active_.empty();
  bool dragActive = wasHost && cfg_.dragDropEnabled && clipboard_ != nullptr;

  releaseAllLocked();
  if (!wasHost) sendTo(active_, MsgType::Leave, payloadLeave(1));
  active_ = name;
  remoteActive_.store(true, std::memory_order_release);
  lastEnterClientMs_ = nowMs();
  virtualX_ = vx;
  virtualY_ = vy;
  scaleFracX_ = scaleFracY_ = 0.0;
  edgeDwellDir_ = Direction::None;
  doubleTapDir_ = Direction::None;

  int cx = std::min(std::max(vx - target->x, 0), std::max(0, target->w - 1));
  int cy = std::min(std::max(vy - target->y, 0), std::max(0, target->h - 1));
  if (cfg_.wakeOnEnter) sendTo(name, MsgType::WakeUp, {});
  sendTo(name, MsgType::Enter, payloadEnter(name, cx, cy));
  postClipEvent(ClipEvent{ClipEvent::Deliver, name, nullptr, nullptr, 0, 0, 0, "", {}, 0, 0});

  if (dragActive) {
    std::vector<std::string> dragPaths;
    if (clipboard_->readDragFiles(dragPaths) && !dragPaths.empty()) {
      ClipEvent dev;
      dev.kind = ClipEvent::DragFiles;
      dev.name = name;
      dev.dragPaths = std::move(dragPaths);
      dev.dropX = cx;
      dev.dropY = cy;
      postClipEvent(std::move(dev));
    }
  }

  auto [px, py] = parkPointLocked();
  act = {wasHost ? TransitionKind::BeginRemote : TransitionKind::WarpPark, px, py};
  OSYN_LOGI("switch to " + name);
}

void Engine::switchToHostLocked(Direction exitDir, int vx, int vy, TransitionAction& act) {
  const ScreenRect* h = cfg_.hostScreen();
  if (!h) return;
  releaseAllLocked();
  if (!active_.empty()) sendTo(active_, MsgType::Leave, payloadLeave(0));
  active_.clear();
  remoteActive_.store(false, std::memory_order_release);
  lastReturnToHostMs_ = nowMs();
  scaleFracX_ = scaleFracY_ = 0.0;
  edgeDwellDir_ = Direction::None;
  doubleTapDir_ = Direction::None;

  int wx = std::min(std::max(vx - h->x, 0), std::max(0, h->w - 1));
  int wy = std::min(std::max(vy - h->y, 0), std::max(0, h->h - 1));
  int insetX = std::min(kReturnEdgeInset, std::max(0, h->w / 4));
  int insetY = std::min(kReturnEdgeInset, std::max(0, h->h / 4));
  switch (exitDir) {
    case Direction::Left:  wx = std::min(wx, std::max(0, h->w - 1 - insetX)); break;
    case Direction::Right: wx = std::max(wx, insetX); break;
    case Direction::Up:    wy = std::min(wy, std::max(0, h->h - 1 - insetY)); break;
    case Direction::Down:  wy = std::max(wy, insetY); break;
    default: break;
  }
  virtualX_ = h->x + wx;
  virtualY_ = h->y + wy;
  act = {TransitionKind::EndRemote, wx, wy};
  OSYN_LOGI("switch back to host");
}

void Engine::releaseAllLocked() {
  if (!active_.empty()) sendTo(active_, MsgType::ReleaseAll, {});
  pressedKeys_.clear();
  pressedButtons_.clear();
}

bool Engine::checkEdgeGuardsLocked(const ScreenRect& host, int x, int y, Direction dir) {
  // 1. Dead corners guard: ignore crossings near corners (protect close button, menu bar, dock).
  int dc = std::clamp(cfg_.deadCornerPx, 0, std::min(host.w, host.h) / 3);
  if (dc > 0) {
    if (dir == Direction::Left || dir == Direction::Right) {
      if (y < dc || y >= host.h - dc) return false;
    } else if (dir == Direction::Up || dir == Direction::Down) {
      if (x < dc || x >= host.w - dc) return false;
    }
  }

  // 2. Require modifier guard (Alt or Ctrl held on host).
  if (cfg_.switchRequireMod) {
    bool modDown = isModHeld(hostHeldKeys_, hid::kLAlt, hid::kRAlt) ||
                   isModHeld(hostHeldKeys_, hid::kLCtrl, hid::kRCtrl);
    if (!modDown) return false;
  }

  int64_t now = nowMs();

  // 3. Double-tap edge guard.
  if (cfg_.doubleTapEdge) {
    if (doubleTapDir_ == dir && doubleTapLeftEdge_ && (now - doubleTapFirstMs_) <= kDoubleTapWindowMs) {
      doubleTapDir_ = Direction::None;
      doubleTapLeftEdge_ = false;
      return true;
    }
    if (doubleTapDir_ != dir || (now - doubleTapFirstMs_) > kDoubleTapWindowMs) {
      doubleTapDir_ = dir;
      doubleTapFirstMs_ = now;
      doubleTapLeftEdge_ = false;
    }
    return false;
  }

  // 4. Switch delay dwell guard.
  if (cfg_.switchDelayMs > 0) {
    if (edgeDwellDir_ != dir) {
      edgeDwellDir_ = dir;
      edgeDwellStartMs_ = now;
      return false;
    }
    if (now - edgeDwellStartMs_ < cfg_.switchDelayMs) {
      return false;
    }
  }
  return true;
}

bool Engine::applyRemoteDeltaLocked(int dx, int dy, bool warpEachMove, TransitionAction& act) {
  const ScreenRect* host = cfg_.hostScreen();
  if (!host || active_.empty()) return false;
  dx = std::clamp(dx, -kMaxRemoteDeltaPx, kMaxRemoteDeltaPx);
  dy = std::clamp(dy, -kMaxRemoteDeltaPx, kMaxRemoteDeltaPx);
  if (dx == 0 && dy == 0) return true;

  const ScreenRect* cur = cfg_.findScreen(active_);
  if (cur && std::abs(cur->mouseScale - 1.0) > 1e-3) {
    scaleFracX_ += double(dx) * cur->mouseScale;
    scaleFracY_ += double(dy) * cur->mouseScale;
    dx = int(std::trunc(scaleFracX_));
    dy = int(std::trunc(scaleFracY_));
    scaleFracX_ -= dx;
    scaleFracY_ -= dy;
    if (dx == 0 && dy == 0) return true;
  }

  int nvx = virtualX_ + dx;
  int nvy = virtualY_ + dy;
  bool locked = screenLocked_.load(std::memory_order_acquire);
  Crossing c = locked ? Crossing{} : checkCrossing(cfg_.screens, active_, nvx, nvy);
  if (c.crossed) {
    if (c.neighbor == host->name) {
      bool justEntered = (nowMs() - lastEnterClientMs_) < kEnterBounceGuardMs;
      if (!justEntered) {
        switchToHostLocked(c.dir, c.virtualX, c.virtualY, act);
        return true;
      }
    } else {
      bool known = false;
      {
        std::lock_guard<std::mutex> ck(clientsMu_);
        known = clients_.count(c.neighbor) != 0;
      }
      if (known) {
        switchToClientLocked(c.neighbor, c.virtualX, c.virtualY, act);
        return true;
      }
    }
    if (cur) {
      nvx = std::min(std::max(nvx, cur->x), cur->x + cur->w - 1);
      nvy = std::min(std::max(nvy, cur->y), cur->y + cur->h - 1);
      virtualX_ = nvx;
      virtualY_ = nvy;
      sendTo(active_, MsgType::MouseMove, payloadMove(nvx - cur->x, nvy - cur->y));
    }
    if (warpEachMove) {
      auto [px, py] = parkPointLocked();
      act = {TransitionKind::WarpPark, px, py};
    }
    return true;
  }

  if (cur) {
    nvx = std::min(std::max(nvx, cur->x), cur->x + cur->w - 1);
    nvy = std::min(std::max(nvy, cur->y), cur->y + cur->h - 1);
    virtualX_ = nvx;
    virtualY_ = nvy;
    sendTo(active_, MsgType::MouseMove, payloadMove(nvx - cur->x, nvy - cur->y));
  } else {
    virtualX_ = nvx;
    virtualY_ = nvy;
  }
  if (warpEachMove) {
    auto [px, py] = parkPointLocked();
    act = {TransitionKind::WarpPark, px, py};
  }
  return true;
}

bool Engine::localMouseDelta(int dx, int dy) {
  if (cfg_.role != Role::Server || !running_.load(std::memory_order_acquire)) return false;
  TransitionAction act;
  bool consumed = false;
  {
    std::lock_guard<std::mutex> lk(stateMu_);
    if (active_.empty()) return false;
    consumed = applyRemoteDeltaLocked(dx, dy, false, act);
  }
  executeTransition(act);
  return consumed;
}

bool Engine::localMouseMove(int x, int y) {
  if (cfg_.role != Role::Server || !running_.load(std::memory_order_acquire)) return false;
  TransitionAction act;
  bool consumed = false;
  {
    std::lock_guard<std::mutex> lk(stateMu_);
    const ScreenRect* host = cfg_.hostScreen();
    if (!host) return false;
    if (active_.empty()) {
      int vx = host->x + x;
      int vy = host->y + y;
      bool onEdge = (x >= host->w - 1 || x <= 0 || y >= host->h - 1 || y <= 0);
      if (!onEdge) {
        edgeDwellDir_ = Direction::None;
        if (doubleTapDir_ != Direction::None) doubleTapLeftEdge_ = true;
      }

      bool locked = screenLocked_.load(std::memory_order_acquire);
      bool bounceGuarded = (cfg_.backend == Backend::Real) &&
                           (lastReturnToHostMs_ > 0) &&
                           (nowMs() - lastReturnToHostMs_ < kReturnBounceGuardMs);
      if (!locked && !bounceGuarded && onEdge) {
        int adjx = vx, adjy = vy;
        if (x >= host->w - 1) adjx = vx + 1;
        else if (x <= 0) adjx = vx - 1;
        if (y >= host->h - 1) adjy = vy + 1;
        else if (y <= 0) adjy = vy - 1;
        Crossing c = checkCrossing(cfg_.screens, host->name, adjx, adjy);
        if (c.crossed && checkEdgeGuardsLocked(*host, x, y, c.dir)) {
          bool known = false;
          {
            std::lock_guard<std::mutex> ck(clientsMu_);
            known = clients_.count(c.neighbor) != 0;
          }
          if (known) {
            switchToClientLocked(c.neighbor, c.virtualX, c.virtualY, act);
            consumed = true;
          }
        }
      }
      if (!consumed) {
        virtualX_ = vx;
        virtualY_ = vy;
      }
    } else {
      auto [px, py] = parkPointLocked();
      int dx = x - px;
      int dy = y - py;
      if (dx == 0 && dy == 0) return true;
      consumed = applyRemoteDeltaLocked(dx, dy, true, act);
    }
  }
  executeTransition(act);
  return consumed;
}

bool Engine::localMouseButton(int button, bool down) {
  if (cfg_.role != Role::Server || !running_.load(std::memory_order_acquire)) return false;
  std::lock_guard<std::mutex> lk(stateMu_);
  if (active_.empty()) return false;
  if (!down && pressedButtons_.count(button) == 0) return false;
  if (down) pressedButtons_.insert(button);
  else pressedButtons_.erase(button);
  sendTo(active_, MsgType::MouseButton, payloadButton(button, down));
  return true;
}

bool Engine::localMouseWheel(int dx, int dy) {
  if (cfg_.role != Role::Server || !running_.load(std::memory_order_acquire)) return false;
  std::lock_guard<std::mutex> lk(stateMu_);
  if (active_.empty()) return false;
  if (const ScreenRect* cur = cfg_.findScreen(active_)) {
    if (cur->invertScrollV) dy = -dy;
    if (cur->invertScrollH) dx = -dx;
  }
  if (dx != 0 || dy != 0) {
    sendTo(active_, MsgType::MouseWheel, payloadWheel(dx, dy));
  }
  return true;
}

bool Engine::localMouseWheelSmooth(int dx120, int dy120) {
  if (cfg_.role != Role::Server || !running_.load(std::memory_order_acquire)) return false;
  std::lock_guard<std::mutex> lk(stateMu_);
  if (active_.empty()) return false;
  if (const ScreenRect* cur = cfg_.findScreen(active_)) {
    if (cur->invertScrollV) dy120 = -dy120;
    if (cur->invertScrollH) dx120 = -dx120;
  }
  if (dx120 != 0 || dy120 != 0) {
    sendTo(active_, MsgType::MouseWheelSmooth, payloadWheelSmooth(dx120, dy120, 0));
  }
  return true;
}

bool Engine::handleServerHotkeyLocked(uint16_t hid, bool down, TransitionAction& act) {
  if (!cfg_.hotkeysEnabled || !down) return false;

  // ScrollLock toggles locking cursor to current screen (host or active client).
  if (hid == hid::kScrollLock) {
    setScreenLocked(!screenLocked_.load(std::memory_order_acquire));
    return true;
  }

  bool ctrlAlt = isModHeld(hostHeldKeys_, hid::kLCtrl, hid::kRCtrl) &&
                 isModHeld(hostHeldKeys_, hid::kLAlt, hid::kRAlt);
  if (!ctrlAlt) return false;

  // Ctrl+Alt+Escape: emergency return to host & release all keys.
  if (hid == hid::kEscape) {
    if (!active_.empty()) {
      const ScreenRect* h = cfg_.hostScreen();
      if (h) switchToHostLocked(Direction::None, h->x + h->w / 2, h->y + h->h / 2, act);
    }
    return true;
  }

  // Ctrl+Alt+Arrow: jump to adjacent screen in that direction.
  Direction dir = Direction::None;
  if (hid == hid::kLeft) dir = Direction::Left;
  else if (hid == hid::kRight) dir = Direction::Right;
  else if (hid == hid::kUp) dir = Direction::Up;
  else if (hid == hid::kDown) dir = Direction::Down;
  if (dir != Direction::None) {
    const ScreenRect* h = cfg_.hostScreen();
    if (!h) return false;
    std::string curName = active_.empty() ? h->name : active_;
    auto nb = neighborInDirection(cfg_.screens, curName, dir);
    if (nb) {
      if (*nb == h->name) {
        if (!active_.empty()) switchToHostLocked(dir, h->x + h->w / 2, h->y + h->h / 2, act);
      } else {
        bool known = false;
        {
          std::lock_guard<std::mutex> ck(clientsMu_);
          known = clients_.count(*nb) != 0;
        }
        const ScreenRect* target = cfg_.findScreen(*nb);
        if (known && target) {
          switchToClientLocked(*nb, target->x + target->w / 2, target->y + target->h / 2, act);
        }
      }
      return true;
    }
    return false;
  }

  // Ctrl+Alt+1..9: jump to Nth screen (1 = host, 2..9 = clients in order).
  if (hid >= hid::k1 && hid <= hid::k9) {
    size_t idx = size_t(hid - hid::k1);
    if (idx < cfg_.screens.size()) {
      const ScreenRect& target = cfg_.screens[idx];
      if (target.isHost) {
        if (!active_.empty()) switchToHostLocked(Direction::None, target.x + target.w / 2, target.y + target.h / 2, act);
      } else {
        bool known = false;
        {
          std::lock_guard<std::mutex> ck(clientsMu_);
          known = clients_.count(target.name) != 0;
        }
        if (known && active_ != target.name) {
          switchToClientLocked(target.name, target.x + target.w / 2, target.y + target.h / 2, act);
        }
      }
      return true;
    }
  }
  return false;
}

bool Engine::localKey(uint16_t hid, bool down) {
  if (cfg_.role != Role::Server || !running_.load(std::memory_order_acquire) || hid == hid::kNone) return false;
  TransitionAction act;
  bool consumed = false;
  {
    std::lock_guard<std::mutex> lk(stateMu_);
    if (down) hostHeldKeys_.insert(hid);
    else hostHeldKeys_.erase(hid);

    if (handleServerHotkeyLocked(hid, down, act)) {
      consumed = true;
    } else if (!active_.empty()) {
      if (!down && pressedKeys_.count(hid) == 0) {
        // Key was pressed on Host before switching; let Host receive its release.
        return false;
      }
      uint16_t wireHid = hid;
      if (down) {
        if (const ScreenRect* cur = cfg_.findScreen(active_); cur && cur->swapCmdCtrl) {
          wireHid = swapCmdCtrlHid(hid);
        }
        pressedKeys_[hid] = wireHid;
      } else {
        auto it = pressedKeys_.find(hid);
        wireHid = (it != pressedKeys_.end()) ? it->second : hid;
        pressedKeys_.erase(hid);
      }
      uint16_t mods = 0;
      for (const auto& [_, mapped] : pressedKeys_) mods |= modifierBit(mapped);
      if (down) mods |= modifierBit(wireHid);
      sendTo(active_, MsgType::Key, payloadKey(wireHid, mods, down));
      consumed = true;
    }
  }
  executeTransition(act);
  return consumed;
}

bool Engine::localKeyUnicode(uint32_t codepoint, bool down) {
  if (cfg_.role != Role::Server || !running_.load(std::memory_order_acquire) || codepoint == 0) return false;
  std::lock_guard<std::mutex> lk(stateMu_);
  if (active_.empty()) return false;
  sendTo(active_, MsgType::KeyUnicode, payloadKeyUnicode(codepoint, down));
  return true;
}

void Engine::reapFinishedClientThreads() {
  std::lock_guard<std::mutex> lk(threadsMu_);
  for (auto it = clientWorkers_.begin(); it != clientWorkers_.end();) {
    if (it->done && it->done->load(std::memory_order_acquire)) {
      if (it->thread.joinable()) it->thread.join();
      it = clientWorkers_.erase(it);
    } else {
      ++it;
    }
  }
}

void Engine::acceptLoop() {
  while (running_.load(std::memory_order_acquire)) {
    reapFinishedClientThreads();
    bool failed = false;
    auto conn = listener_->acceptNext(250, failed);
    if (!conn) {
      if (failed && running_.load(std::memory_order_acquire)) OSYN_LOGW("accept failed");
      continue;
    }
    auto done = std::make_shared<std::atomic<bool>>(false);
    std::lock_guard<std::mutex> lk(threadsMu_);
    clientWorkers_.push_back(ClientWorker{
        std::thread(&Engine::clientRecvLoop, this, conn, done),
        done,
        conn,
    });
  }
}

void Engine::handleScreenGeometryFrame(const Frame& f, const std::string& clientName) {
  Reader r(f.payload);
  int32_t vx = 0, vy = 0;
  uint32_t vw = 0, vh = 0;
  uint8_t count = 0;
  if (!r.i32(vx) || !r.i32(vy) || !r.u32(vw) || !r.u32(vh) || !r.u8(count)) return;
  std::vector<MonitorRect> mons;
  for (uint8_t i = 0; i < count; ++i) {
    int32_t mx = 0, my = 0;
    uint32_t mw = 0, mh = 0;
    uint8_t pri = 0;
    if (!r.i32(mx) || !r.i32(my) || !r.u32(mw) || !r.u32(mh) || !r.u8(pri)) break;
    mons.push_back(MonitorRect{int(mx), int(my), int(mw), int(mh), pri != 0});
  }
  if (vw == 0 || vh == 0) return;
  std::lock_guard<std::mutex> lk(stateMu_);
  if (ScreenRect* sc = cfg_.findScreen(clientName)) {
    sc->monitors = std::move(mons);
    updateScreenSizePreserveAdjacency(cfg_.screens, clientName, int(vw), int(vh));
    OSYN_LOGI("updated geometry for '" + clientName + "': " + std::to_string(vw) + "x" +
              std::to_string(vh) + " (" + std::to_string(sc->monitors.size()) + " monitor(s))");
  }
}

void Engine::clientRecvLoop(std::shared_ptr<TcpConnection> conn, std::shared_ptr<std::atomic<bool>> done) {
  FrameParser parser;
  uint8_t buf[4096];
  bool greeted = false;
  std::string remoteName;
  ClipAssembler clipAsm;
  ClipStreamDecoder clipDec;
  int64_t connectStartMs = nowMs();

  // Perform Noise_XX transport handshake (or plaintext fallback if encryption disabled).
  std::vector<uint8_t> initialPlain;
  HandshakeResult hs = performServerHandshake(*conn, identity_, runtimePin_,
                                              !cfg_.encryptionEnabled, initialPlain, &running_);
  if (!hs.ok) {
    if (running_.load(std::memory_order_acquire)) {
      OSYN_LOGW("handshake failed from " + conn->peerAddress() + ": " + hs.error);
    }
    conn->close();
    if (done) done->store(true, std::memory_order_release);
    return;
  }
  if (!initialPlain.empty()) {
    parser.feed(initialPlain.data(), initialPlain.size());
  }

  while (running_.load(std::memory_order_acquire) && conn->isOpen()) {
    bool timedOut = false;
    int n = conn->recvSome(buf, sizeof(buf), timedOut, 250);
    if (timedOut) {
      if (!greeted && nowMs() - connectStartMs > 5000) {
        OSYN_LOGW("client handshake timed out, closing");
        break;
      }
      continue;
    }
    if (n <= 0) break;
    if (!parser.feed(buf, size_t(n))) break;
    Frame f;
    while (parser.next(f)) {
      if (parser.bad()) break;
      if (!greeted) {
        if (f.type != MsgType::Hello) {
          OSYN_LOGW("expected HELLO, closing");
          conn->sendByeAndClose("protocol error: expected HELLO");
          break;
        }
        Reader r(f.payload);
        uint8_t role = 0;
        std::string name;
        uint16_t w = 0, h = 0;
        if (!r.u8(role) || !r.str(name) || !r.u16(w) || !r.u16(h)) {
          conn->close();
          break;
        }
        int hostW = 1920, hostH = 1080;
        std::string hostName;
        bool validClient = false;
        bool trustedOk = true;
        {
          std::lock_guard<std::mutex> lk(stateMu_);
          const ScreenRect* sc = cfg_.findScreen(name);
          if (sc && !sc->isHost) validClient = true;
          if (cfg_.requirePairing && hs.encrypted) {
            auto tit = cfg_.trustedPeers.find(name);
            if (tit != cfg_.trustedPeers.end()) {
              trustedOk = (tit->second == hs.peerFingerprint);
            } else if (hs.pinMatched) {
              cfg_.trustedPeers[name] = hs.peerFingerprint;
              trustedOk = true;
              OSYN_LOGI("paired new trusted client '" + name + "' via PIN (FP: " + hs.peerFingerprint + ")");
            } else {
              trustedOk = false;
            }
          }
          if (validClient && trustedOk && w > 0 && h > 0) {
            updateScreenSizePreserveAdjacency(cfg_.screens, name, int(w), int(h));
          }
          if (const ScreenRect* hsSc = cfg_.hostScreen()) {
            hostW = hsSc->w;
            hostH = hsSc->h;
            hostName = hsSc->name;
          } else {
            hostName = cfg_.name;
          }
        }
        if (!validClient || !trustedOk) {
          {
            std::lock_guard<std::mutex> pk(pendingMu_);
            pendingClients_[name] = PendingClientRequest{
                name, conn->peerAddress(), hs.peerFingerprint, int(w), int(h),
                !validClient, !trustedOk, nowMs()};
          }
          std::string reason = !validClient
                                   ? ("unknown client '" + name + "' (approve on Server or add '" + name + "')")
                                   : ("unpaired client '" + name + "' (enter pairing PIN or approve on Server)");
          OSYN_LOGW("rejecting connection: " + reason);
          conn->sendByeAndClose(reason);
          break;
        }
        remoteName = name;
        std::shared_ptr<TcpConnection> replacedConn;
        {
          std::lock_guard<std::mutex> lk(clientsMu_);
          auto it = clients_.find(name);
          if (it != clients_.end() && it->second.conn != conn) {
            replacedConn = it->second.conn;
          }
          clients_[name] = ClientInfo{conn, name, conn->peerAddress(), hs.peerFingerprint, hs.encrypted, nowMs()};
        }
        if (replacedConn) replacedConn->close();

        conn->sendFrame(MsgType::Hello, payloadHello(0, hostName, hostW, hostH));
        greeted = true;
        postClipEvent(ClipEvent{ClipEvent::ClientConnected, name, nullptr, nullptr, 0, 0, 0, "", {}, 0, 0});
        OSYN_LOGI("client connected: " + name + " (" + std::to_string(w) + "x" + std::to_string(h) +
                  (hs.encrypted ? (", E2E FP: " + hs.peerFingerprint) : ", plaintext") + ")");
        continue;
      }

      // P0 fix: refresh lastSeenMs on ANY valid frame so large clipboard streams never trigger false timeout!
      {
        std::lock_guard<std::mutex> lk(clientsMu_);
        auto it = clients_.find(remoteName);
        if (it != clients_.end() && it->second.conn == conn) it->second.lastSeenMs = nowMs();
      }

      if (f.type == MsgType::Heartbeat) {
        // already updated lastSeenMs above
      } else if (f.type == MsgType::ScreenGeometry) {
        handleScreenGeometryFrame(f, remoteName);
      } else if (f.type == MsgType::Clipboard) {
        onClipboardChunk(f, clipAsm, remoteName);
      } else if (f.type == MsgType::ClipboardStreamStart || f.type == MsgType::ClipboardStreamChunk ||
                 f.type == MsgType::ClipboardStreamEnd || f.type == MsgType::ClipboardMeta ||
                 f.type == MsgType::ClipboardRequest) {
        onClipboardStreamFrame(f, clipDec, remoteName);
      } else if (f.type == MsgType::Bye) {
        conn->close();
        break;
      }
    }
    if (parser.bad() || !conn->isOpen()) break;
  }

  if (!remoteName.empty()) onClientDisconnected(remoteName, conn);
  conn->close();
  if (done) done->store(true, std::memory_order_release);
}

void Engine::onClientDisconnected(const std::string& name, const std::shared_ptr<TcpConnection>& conn) {
  bool wasCurrent = false;
  {
    std::lock_guard<std::mutex> lk(clientsMu_);
    auto it = clients_.find(name);
    if (it != clients_.end() && it->second.conn == conn) {
      clients_.erase(it);
      wasCurrent = true;
    }
  }
  if (!wasCurrent) return;
  postClipEvent(ClipEvent{ClipEvent::ClientGone, name, nullptr, nullptr, 0, 0, 0, "", {}, 0, 0});

  TransitionAction act;
  {
    std::lock_guard<std::mutex> lk(stateMu_);
    if (active_ == name) {
      active_.clear();
      remoteActive_.store(false, std::memory_order_release);
      pressedKeys_.clear();
      pressedButtons_.clear();
      const ScreenRect* h = cfg_.hostScreen();
      if (h) {
        virtualX_ = h->x + h->w / 2;
        virtualY_ = h->y + h->h / 2;
        act = {TransitionKind::EndRemote, h->w / 2, h->h / 2};
      }
    }
  }
  executeTransition(act);
  OSYN_LOGW("client disconnected: " + name);
}

void Engine::sendLocalGeometry(const std::shared_ptr<TcpConnection>& conn) {
  if (!conn || !conn->isOpen() || !screen_) return;
  MonitorRect vb = screen_->virtualBounds();
  auto mons = screen_->monitors();
  Writer wr;
  wr.i32(vb.x);
  wr.i32(vb.y);
  wr.u32(uint32_t(std::max(1, vb.w)));
  wr.u32(uint32_t(std::max(1, vb.h)));
  uint8_t cnt = uint8_t(std::min<size_t>(mons.size(), 16));
  wr.u8(cnt);
  for (uint8_t i = 0; i < cnt; ++i) {
    wr.i32(mons[i].x);
    wr.i32(mons[i].y);
    wr.u32(uint32_t(std::max(1, mons[i].w)));
    wr.u32(uint32_t(std::max(1, mons[i].h)));
    wr.u8(mons[i].primary ? 1 : 0);
  }
  conn->sendFrame(MsgType::ScreenGeometry, wr.b);
  lastReportedBounds_ = vb;
  lastReportedMonCount_ = mons.size();
}

void Engine::connectLoop() {
  int backoffMs = 500;
  while (running_.load(std::memory_order_acquire)) {
    std::string targetHost = cfg_.serverHost;
    int targetPort = cfg_.serverPort;

    std::string err;
    auto conn = TcpConnection::connectTo(targetHost, targetPort, err, 2000, &running_);
    if (!conn) {
      if (!running_.load(std::memory_order_acquire)) break;
      // If LAN discovery found a server matching our trusted peer fingerprint after DHCP IP change, follow it.
      if (cfg_.discoveryEnabled && !cfg_.trustedPeers.empty()) {
        for (const auto& ds : discovery_.servers()) {
          for (const auto& [_, fp] : cfg_.trustedPeers) {
            if (!fp.empty() && fp == ds.fingerprint && ds.ip != cfg_.serverHost) {
              OSYN_LOGI("discovered trusted server '" + ds.name + "' at new IP " + ds.ip);
              cfg_.serverHost = ds.ip;
              cfg_.serverPort = ds.tcpPort;
              break;
            }
          }
        }
      }
      OSYN_LOGW("connect failed (" + err + "), retry in " + std::to_string(backoffMs) + "ms");
      for (int i = 0; i < backoffMs / 100 && running_.load(std::memory_order_acquire); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
      backoffMs = std::min(backoffMs * 2, 5000);
      continue;
    }

    // Perform Noise_XX client handshake when encryption is enabled.
    bool encOk = true;
    std::string peerFp;
    bool isEnc = false;
    if (cfg_.encryptionEnabled) {
      HandshakeResult hs = performClientHandshake(*conn, identity_, runtimePin_, &running_);
      if (!hs.ok) {
        OSYN_LOGW("encrypted handshake failed (" + hs.error + "), retrying...");
        conn->close();
        encOk = false;
      } else {
        peerFp = hs.peerFingerprint;
        isEnc = true;
      }
    }
    if (!encOk) {
      for (int i = 0; i < backoffMs / 100 && running_.load(std::memory_order_acquire); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
      backoffMs = std::min(backoffMs * 2, 5000);
      continue;
    }

    {
      std::lock_guard<std::mutex> lk(serverConnMu_);
      serverConn_ = conn;
      serverFingerprint_ = peerFp;
      serverEncrypted_ = isEnc;
    }
    MonitorRect vb = screen_ ? screen_->virtualBounds() : MonitorRect{0, 0, 1920, 1080, true};
    conn->sendFrame(MsgType::Hello, payloadHello(1, cfg_.name, vb.w, vb.h));
    sendLocalGeometry(conn);
    OSYN_LOGI("connected to server " + targetHost + ":" + std::to_string(targetPort) +
              (isEnc ? (" [E2E FP: " + peerFp + "]") : " [plaintext]"));
    {
      std::lock_guard<std::mutex> lk(stateMu_);
      lastFrameMs_ = nowMs();
    }
    int64_t sessionStart = nowMs();
    serverRecvLoop(conn);
    int64_t sessionDur = nowMs() - sessionStart;
    if (injector_) injector_->releaseAll();
    {
      std::lock_guard<std::mutex> lk(serverConnMu_);
      if (serverConn_ == conn) {
        serverConn_.reset();
        serverEncrypted_ = false;
        serverFingerprint_.clear();
      }
    }
    conn->close();
    if (running_.load(std::memory_order_acquire)) {
      // P0 fix: only reset backoff if connection lasted > 2s (prevents 500ms reconnect storm on rejection).
      if (sessionDur >= 2000) backoffMs = 500;
      else backoffMs = std::min(backoffMs * 2, 5000);
      OSYN_LOGW("server connection lost, reconnecting in " + std::to_string(backoffMs) + "ms...");
      for (int i = 0; i < backoffMs / 100 && running_.load(std::memory_order_acquire); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
    }
  }
}

void Engine::serverRecvLoop(std::shared_ptr<TcpConnection> conn) {
  FrameParser parser;
  uint8_t buf[4096];
  bool serverGreeted = false;
  bool gotBye = false;
  ClipAssembler clipAsm;
  ClipStreamDecoder clipDec;
  ClipStreamDecoder dragDec;
  while (running_.load(std::memory_order_acquire) && conn->isOpen()) {
    bool timedOut = false;
    int n = conn->recvSome(buf, sizeof(buf), timedOut, 250);
    if (timedOut) {
      std::lock_guard<std::mutex> lk(stateMu_);
      if (nowMs() - lastFrameMs_ > 6000) {
        OSYN_LOGW("server heartbeat timeout");
        break;
      }
      continue;
    }
    if (n <= 0) break;
    {
      std::lock_guard<std::mutex> lk(stateMu_);
      lastFrameMs_ = nowMs();
    }
    if (!parser.feed(buf, size_t(n))) break;
    Frame f;
    bool keepGoing = true;
    while (parser.next(f)) {
      if (parser.bad()) { keepGoing = false; break; }
      if (f.type == MsgType::Hello) serverGreeted = true;
      if (f.type == MsgType::Bye) gotBye = true;
      if (f.type == MsgType::Clipboard) {
        onClipboardChunk(f, clipAsm, "");
        continue;
      }
      if (f.type == MsgType::ClipboardStreamStart || f.type == MsgType::ClipboardStreamChunk ||
          f.type == MsgType::ClipboardStreamEnd || f.type == MsgType::ClipboardMeta ||
          f.type == MsgType::ClipboardRequest) {
        onClipboardStreamFrame(f, clipDec, "");
        continue;
      }
      if (f.type == MsgType::DragDropStart || f.type == MsgType::DragDropChunk ||
          f.type == MsgType::DragDropEnd) {
        onDragDropFrame(f, dragDec);
        continue;
      }
      if (!dispatchClientFrame(f, clipDec, dragDec)) { keepGoing = false; break; }
    }
    if (!keepGoing || parser.bad()) break;
  }
  if (!serverGreeted && !gotBye && running_.load(std::memory_order_acquire)) {
    OSYN_LOGW("server closed connection before handshake (check that This PC name '" +
              cfg_.name + "' is added on the Server)");
  }
}

bool Engine::dispatchClientFrame(const Frame& f, ClipStreamDecoder&, ClipStreamDecoder&) {
  if (!injector_) return true;
  Reader r(f.payload);
  switch (f.type) {
    case MsgType::Hello: {
      uint8_t role = 0;
      std::string name;
      uint16_t w = 0, h = 0;
      if (r.u8(role) && r.str(name) && r.u16(w) && r.u16(h)) {
        OSYN_LOGI("handshake complete with server '" + name + "' (" +
                  std::to_string(w) + "x" + std::to_string(h) + ")");
      }
      break;
    }
    case MsgType::Enter: {
      std::string name;
      int32_t x = 0, y = 0;
      if (r.str(name) && r.i32(x) && r.i32(y)) {
        MonitorRect vb = screen_ ? screen_->virtualBounds() : MonitorRect{0, 0, INT_MAX, INT_MAX, true};
        int cx = std::min(std::max(int(x), 0), std::max(0, vb.w - 1));
        int cy = std::min(std::max(int(y), 0), std::max(0, vb.h - 1));
        injector_->moveTo(cx, cy);
        if (cfg_.visualSwitchCue) injector_->showSwitchCue(cx, cy);
      }
      break;
    }
    case MsgType::Leave:
      injector_->releaseAll();
      postClipEvent(ClipEvent{ClipEvent::ClientLeave, "", nullptr, nullptr, 0, 0, 0, "", {}, 0, 0});
      break;
    case MsgType::MouseMove: {
      int32_t x = 0, y = 0;
      if (r.i32(x) && r.i32(y)) {
        MonitorRect vb = screen_ ? screen_->virtualBounds() : MonitorRect{0, 0, INT_MAX, INT_MAX, true};
        injector_->moveTo(std::min(std::max(int(x), 0), std::max(0, vb.w - 1)),
                          std::min(std::max(int(y), 0), std::max(0, vb.h - 1)));
      }
      break;
    }
    case MsgType::MouseButton: {
      uint8_t b = 0, d = 0;
      if (r.u8(b) && r.u8(d)) injector_->button(b, d != 0);
      break;
    }
    case MsgType::MouseWheel: {
      int32_t dx = 0, dy = 0;
      if (r.i32(dx) && r.i32(dy)) injector_->wheel(int(dx), int(dy));
      break;
    }
    case MsgType::MouseWheelSmooth: {
      int32_t dx120 = 0, dy120 = 0;
      uint8_t flags = 0;
      if (r.i32(dx120) && r.i32(dy120) && r.u8(flags)) injector_->wheelSmooth(int(dx120), int(dy120));
      break;
    }
    case MsgType::Key: {
      uint16_t h = 0, m = 0;
      uint8_t d = 0;
      if (r.u16(h) && r.u16(m) && r.u8(d)) injector_->key(h, d != 0);
      break;
    }
    case MsgType::KeyUnicode: {
      uint32_t cp = 0;
      uint8_t d = 0;
      if (r.u32(cp) && r.u8(d)) injector_->keyUnicode(cp, d != 0);
      break;
    }
    case MsgType::WakeUp:
      if (cfg_.wakeOnEnter) injector_->wakeDisplay();
      break;
    case MsgType::ReleaseAll:
      injector_->releaseAll();
      break;
    case MsgType::Heartbeat:
    case MsgType::Clipboard:
    case MsgType::ClipboardStreamStart:
    case MsgType::ClipboardStreamChunk:
    case MsgType::ClipboardStreamEnd:
    case MsgType::ClipboardMeta:
    case MsgType::ClipboardRequest:
    case MsgType::ScreenGeometry:
    case MsgType::DragDropStart:
    case MsgType::DragDropChunk:
    case MsgType::DragDropEnd:
      break;
    case MsgType::Bye: {
      std::string reason;
      if (!f.payload.empty() && r.str(reason) && !reason.empty()) {
        OSYN_LOGW("server disconnected: " + reason);
      } else {
        OSYN_LOGI("server sent Bye");
      }
      injector_->releaseAll();
      return false;
    }
  }
  return true;
}

void Engine::heartbeatLoop() {
  while (running_.load(std::memory_order_acquire)) {
    for (int i = 0; i < 20 && running_.load(std::memory_order_acquire); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (!running_.load(std::memory_order_acquire)) break;
    if (cfg_.role == Role::Server) {
      broadcast(MsgType::Heartbeat, {});
      int64_t now = nowMs();
      std::vector<std::shared_ptr<TcpConnection>> deadConns;
      {
        std::lock_guard<std::mutex> lk(clientsMu_);
        for (auto& [n, ci] : clients_) {
          if (now - ci.lastSeenMs > 8000) deadConns.push_back(ci.conn);
        }
      }
      for (auto& conn : deadConns) {
        if (conn) conn->close();
      }
      // Server hot-monitors its own display geometry changes too!
      if (cfg_.backend == Backend::Real && screen_) {
        MonitorRect vb = screen_->virtualBounds();
        auto mons = screen_->monitors();
        if (vb.w != lastReportedBounds_.w || vb.h != lastReportedBounds_.h ||
            mons.size() != lastReportedMonCount_) {
          lastReportedBounds_ = vb;
          lastReportedMonCount_ = mons.size();
          std::lock_guard<std::mutex> lk(stateMu_);
          if (ScreenRect* h = cfg_.hostScreen()) {
            h->monitors = mons;
            updateScreenSizePreserveAdjacency(cfg_.screens, h->name, vb.w, vb.h);
          }
        }
      }
    } else {
      std::shared_ptr<TcpConnection> conn;
      {
        std::lock_guard<std::mutex> lk(serverConnMu_);
        conn = serverConn_;
      }
      if (conn) {
        conn->sendFrame(MsgType::Heartbeat, {});
        // Hot-report display resolution / monitor changes to server (P2).
        if (cfg_.backend == Backend::Real && screen_) {
          MonitorRect vb = screen_->virtualBounds();
          auto mons = screen_->monitors();
          if (vb.w != lastReportedBounds_.w || vb.h != lastReportedBounds_.h ||
              vb.x != lastReportedBounds_.x || vb.y != lastReportedBounds_.y ||
              mons.size() != lastReportedMonCount_) {
            sendLocalGeometry(conn);
          }
        }
      }
    }
  }
}

}  // namespace osyn
