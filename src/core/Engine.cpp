#include "Engine.h"
#include "KeyMap.h"
#include "Layout.h"
#include "Logger.h"
#include <algorithm>
#include <chrono>
#include <climits>
#include <cstring>

namespace osyn {

namespace {
constexpr int kReturnEdgeInset = 4;
constexpr int64_t kReturnBounceGuardMs = 120;
constexpr int64_t kEnterBounceGuardMs = 100;
constexpr int kMaxRemoteDeltaPx = 128;
}  // namespace

int64_t nowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

Engine::Engine(AppConfig cfg) : cfg_(std::move(cfg)) {}

Engine::~Engine() { stop(); }

bool Engine::start() {
  if (running_.load(std::memory_order_acquire)) return true;
  if (!netInit()) { OSYN_LOGE("network init failed"); return false; }

  int hw = 1920, hh = 1080;
  {
    std::lock_guard<std::mutex> lk(stateMu_);
    if (const ScreenRect* host = cfg_.hostScreen()) { hw = host->w; hh = host->h; }
  }
  screen_ = createScreenInfo(cfg_.backend, hw, hh);
  injector_ = createInjector(cfg_.backend);
  if (!screen_ || !injector_) { OSYN_LOGE("platform create failed"); return false; }

  if (cfg_.backend == Backend::Real) {
    int realW = screen_->width();
    int realH = screen_->height();
    std::lock_guard<std::mutex> lk(stateMu_);
    if (const ScreenRect* h = cfg_.hostScreen()) {
      std::string hostName = h->name;
      updateScreenSizePreserveAdjacency(cfg_.screens, hostName, realW, realH);
    }
    OSYN_LOGI("local display size: " + std::to_string(realW) + "x" + std::to_string(realH));
  }

  std::string permReason;
  bool permOk = injector_->checkPermission(permReason);
  permissionOk_.store(permOk, std::memory_order_release);
  if (!permOk) {
    OSYN_LOGE(permReason);
  }

  captureOk_.store(false, std::memory_order_release);
  remoteActive_.store(false, std::memory_order_release);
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
    OSYN_LOGI("listening on " + cfg_.listenHost + ":" + std::to_string(listener_->boundPort()) + lanNote);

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
    netThread_ = std::thread(&Engine::connectLoop, this);
  }
  heartbeatThread_ = std::thread(&Engine::heartbeatLoop, this);
  if (cfg_.clipboardSync) {
    clipboard_ = createClipboard(cfg_.backend);
    if (clipboard_) {
      {
        std::lock_guard<std::mutex> lk(clipMu_);
        clipEvents_.clear();
      }
      clipRunning_.store(true, std::memory_order_release);
      clipThread_ = std::thread(&Engine::clipboardLoop, this);
      OSYN_LOGI("clipboard sync enabled (limit " + std::to_string(cfg_.clipboardMaxMB) + "MB)");
    }
  }
  return true;
}

void Engine::stop() {
  if (!running_.exchange(false, std::memory_order_acq_rel)) {
    if (capture_) capture_->stop();
    return;
  }

  // Always restore local cursor association on server before stopping capture.
  if (remoteActive_.exchange(false, std::memory_order_acq_rel) && injector_) {
    auto [px, py] = parkPoint();
    injector_->endRemoteCapture(px, py);
  }

  if (capture_) {
    capture_->stop();
    capture_.reset();
  }
  captureOk_.store(false, std::memory_order_release);

  // Copy connections out of locks before sending Bye / closing.
  std::shared_ptr<TcpConnection> sconn;
  {
    std::lock_guard<std::mutex> lk(serverConnMu_);
    sconn = std::move(serverConn_);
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

  // Also close any un-greeted connections still in clientWorkers_.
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

  // Safe to releaseAll AFTER all network/capture threads have stopped.
  if (injector_) injector_->releaseAll();
  {
    std::lock_guard<std::mutex> lk(stateMu_);
    active_.clear();
    pressedKeys_.clear();
    pressedButtons_.clear();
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
  std::lock_guard<std::mutex> lk(stateMu_);
  cfg_.screens = screens;
  if (cfg_.backend == Backend::Real && screen_) {
    if (const ScreenRect* h = cfg_.hostScreen()) {
      std::string hostName = h->name;
      updateScreenSizePreserveAdjacency(cfg_.screens, hostName, screen_->width(), screen_->height());
    }
  }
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

// Caller holds stateMu_. Sends ReleaseAll+Leave to previous client (if any), Enter to `name`.
void Engine::switchToClientLocked(const std::string& name, int vx, int vy, TransitionAction& act) {
  const ScreenRect* target = cfg_.findScreen(name);
  if (!target) return;
  bool wasHost = active_.empty();
  releaseAllLocked();
  if (!wasHost) sendTo(active_, MsgType::Leave, payloadLeave(1));
  active_ = name;
  remoteActive_.store(true, std::memory_order_release);
  lastEnterClientMs_ = nowMs();
  virtualX_ = vx;
  virtualY_ = vy;
  int cx = std::min(std::max(vx - target->x, 0), std::max(0, target->w - 1));
  int cy = std::min(std::max(vy - target->y, 0), std::max(0, target->h - 1));
  sendTo(name, MsgType::Enter, payloadEnter(name, cx, cy));
  postClipEvent(ClipEvent{ClipEvent::Deliver, name, nullptr});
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

  int wx = std::min(std::max(vx - h->x, 0), std::max(0, h->w - 1));
  int wy = std::min(std::max(vy - h->y, 0), std::max(0, h->h - 1));
  // Inset return cursor away from the crossed edge so it doesn't land on the
  // trigger pixel (0 or w-1/h-1) and immediately bounce back to the client!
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

bool Engine::applyRemoteDeltaLocked(int dx, int dy, bool warpEachMove, TransitionAction& act) {
  const ScreenRect* host = cfg_.hostScreen();
  if (!host || active_.empty()) return false;
  // Clamp single-event jumps so a corrupted delta (e.g. a cursor-warp echo)
  // cannot traverse the whole client screen in one event.
  dx = std::clamp(dx, -kMaxRemoteDeltaPx, kMaxRemoteDeltaPx);
  dy = std::clamp(dy, -kMaxRemoteDeltaPx, kMaxRemoteDeltaPx);
  if (dx == 0 && dy == 0) return true;

  int nvx = virtualX_ + dx;
  int nvy = virtualY_ + dy;
  const ScreenRect* cur = cfg_.findScreen(active_);
  Crossing c = checkCrossing(cfg_.screens, active_, nvx, nvy);
  if (c.crossed) {
    if (c.neighbor == host->name) {
      bool justEntered = (nowMs() - lastEnterClientMs_) < kEnterBounceGuardMs;
      if (!justEntered) {
        switchToHostLocked(c.dir, c.virtualX, c.virtualY, act);
        return true;
      }
      // Enter guard: ignore a transient bounce back to host right after
      // entering a client (warp residue / trackpad jitter). Fall through and
      // clamp at the entry edge instead.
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
    // Neighbour not connected (or bounce blocked): clamp inside current client.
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

  // Clamp if exited an outer edge with no neighbour.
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
      // On real backends, briefly ignore edge re-crossing right after returning to host
      // in case a stale edge event was already queued by the OS.
      bool bounceGuarded = (cfg_.backend == Backend::Real) &&
                           (lastReturnToHostMs_ > 0) &&
                           (nowMs() - lastReturnToHostMs_ < kReturnBounceGuardMs);
      if (!bounceGuarded) {
        int adjx = vx, adjy = vy;
        if (x >= host->w - 1) adjx = vx + 1;
        else if (x <= 0) adjx = vx - 1;
        if (y >= host->h - 1) adjy = vy + 1;
        else if (y <= 0) adjy = vy - 1;
        Crossing c = checkCrossing(cfg_.screens, host->name, adjx, adjy);
        if (c.crossed) {
          bool known = false;
          {
            std::lock_guard<std::mutex> ck(clientsMu_);
            known = clients_.count(c.neighbor) != 0;
          }
          if (known) {
            switchToClientLocked(c.neighbor, c.virtualX, c.virtualY, act);
            consumed = true;
          }
          // If neighbour is configured but NOT connected, do NOT swallow local host mouse!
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
      if (dx == 0 && dy == 0) return true;  // warp echo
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
  if (!down && pressedButtons_.count(button) == 0) {
    // Button was pressed on Host before switching; let Host receive its release to avoid stuck button.
    return false;
  }
  if (down) pressedButtons_.insert(button);
  else pressedButtons_.erase(button);
  sendTo(active_, MsgType::MouseButton, payloadButton(button, down));
  return true;
}

bool Engine::localMouseWheel(int dx, int dy) {
  if (cfg_.role != Role::Server || !running_.load(std::memory_order_acquire)) return false;
  std::lock_guard<std::mutex> lk(stateMu_);
  if (active_.empty()) return false;
  if (dx != 0 || dy != 0) {
    sendTo(active_, MsgType::MouseWheel, payloadWheel(dx, dy));
  }
  return true;
}

bool Engine::localKey(uint16_t hid, bool down) {
  if (cfg_.role != Role::Server || !running_.load(std::memory_order_acquire) || hid == hid::kNone) return false;
  std::lock_guard<std::mutex> lk(stateMu_);
  if (active_.empty()) return false;
  if (!down && pressedKeys_.count(hid) == 0) {
    // Key was pressed on Host before switching; let Host receive its release to avoid stuck keys.
    return false;
  }
  if (down) pressedKeys_.insert(hid);
  else pressedKeys_.erase(hid);
  uint16_t mods = 0;
  for (uint16_t h : pressedKeys_) mods |= modifierBit(h);
  if (down) mods |= modifierBit(hid);
  sendTo(active_, MsgType::Key, payloadKey(hid, mods, down));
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

void Engine::clientRecvLoop(std::shared_ptr<TcpConnection> conn, std::shared_ptr<std::atomic<bool>> done) {
  FrameParser parser;
  uint8_t buf[4096];
  bool greeted = false;
  std::string remoteName;
  ClipAssembler clipAsm;
  int64_t connectStartMs = nowMs();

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
        {
          std::lock_guard<std::mutex> lk(stateMu_);
          const ScreenRect* sc = cfg_.findScreen(name);
          if (sc && !sc->isHost) {
            validClient = true;
            if (w > 0 && h > 0) {
              updateScreenSizePreserveAdjacency(cfg_.screens, name, int(w), int(h));
            }
          }
          if (const ScreenRect* hs = cfg_.hostScreen()) {
            hostW = hs->w;
            hostH = hs->h;
            hostName = hs->name;
          } else {
            hostName = cfg_.name;
          }
        }
        if (!validClient) {
          std::string reason = "unknown client '" + name + "' (add '" + name + "' on Server or match This PC name)";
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
          clients_[name] = ClientInfo{conn, name, nowMs()};
        }
        if (replacedConn) replacedConn->close();

        conn->sendFrame(MsgType::Hello, payloadHello(0, hostName, hostW, hostH));
        greeted = true;
        postClipEvent(ClipEvent{ClipEvent::ClientConnected, name, nullptr});
        OSYN_LOGI("client connected: " + name + " (" + std::to_string(w) + "x" + std::to_string(h) + ")");
        continue;
      }
      if (f.type == MsgType::Heartbeat) {
        std::lock_guard<std::mutex> lk(clientsMu_);
        auto it = clients_.find(remoteName);
        if (it != clients_.end() && it->second.conn == conn) it->second.lastSeenMs = nowMs();
      } else if (f.type == MsgType::Clipboard) {
        onClipboardChunk(f, clipAsm, remoteName);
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
  postClipEvent(ClipEvent{ClipEvent::ClientGone, name, nullptr});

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

void Engine::connectLoop() {
  int backoffMs = 500;
  while (running_.load(std::memory_order_acquire)) {
    std::string err;
    auto conn = TcpConnection::connectTo(cfg_.serverHost, cfg_.serverPort, err, 2000, &running_);
    if (!conn) {
      if (!running_.load(std::memory_order_acquire)) break;
      OSYN_LOGW("connect failed (" + err + "), retry in " + std::to_string(backoffMs) + "ms");
      for (int i = 0; i < backoffMs / 100 && running_.load(std::memory_order_acquire); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
      backoffMs = std::min(backoffMs * 2, 5000);
      continue;
    }
    backoffMs = 500;
    {
      std::lock_guard<std::mutex> lk(serverConnMu_);
      serverConn_ = conn;
    }
    int sw = screen_ ? screen_->width() : 1920;
    int sh = screen_ ? screen_->height() : 1080;
    conn->sendFrame(MsgType::Hello, payloadHello(1, cfg_.name, sw, sh));
    OSYN_LOGI("connected to server " + cfg_.serverHost + ":" + std::to_string(cfg_.serverPort));
    {
      std::lock_guard<std::mutex> lk(stateMu_);
      lastFrameMs_ = nowMs();
    }
    serverRecvLoop(conn);
    if (injector_) injector_->releaseAll();
    {
      std::lock_guard<std::mutex> lk(serverConnMu_);
      if (serverConn_ == conn) serverConn_.reset();
    }
    conn->close();
    if (running_.load(std::memory_order_acquire)) {
      OSYN_LOGW("server connection lost, reconnecting...");
      for (int i = 0; i < 5 && running_.load(std::memory_order_acquire); ++i) {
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
      if (!dispatchClientFrame(f)) { keepGoing = false; break; }
    }
    if (!keepGoing || parser.bad()) break;
  }
  if (!serverGreeted && !gotBye && running_.load(std::memory_order_acquire)) {
    OSYN_LOGW("server closed connection before handshake (check that This PC name '" +
              cfg_.name + "' is added on the Server)");
  }
}

bool Engine::dispatchClientFrame(const Frame& f) {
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
        int mx = screen_ ? std::max(0, screen_->width() - 1) : INT_MAX;
        int my = screen_ ? std::max(0, screen_->height() - 1) : INT_MAX;
        injector_->moveTo(std::min(std::max(int(x), 0), mx), std::min(std::max(int(y), 0), my));
      }
      break;
    }
    case MsgType::Leave:
      injector_->releaseAll();
      // Focus left this machine: share what was copied here with the server.
      postClipEvent(ClipEvent{ClipEvent::ClientLeave, "", nullptr});
      break;
    case MsgType::MouseMove: {
      int32_t x = 0, y = 0;
      if (r.i32(x) && r.i32(y)) {
        int mx = screen_ ? std::max(0, screen_->width() - 1) : INT_MAX;
        int my = screen_ ? std::max(0, screen_->height() - 1) : INT_MAX;
        injector_->moveTo(std::min(std::max(int(x), 0), mx), std::min(std::max(int(y), 0), my));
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
    case MsgType::Key: {
      uint16_t h = 0, m = 0;
      uint8_t d = 0;
      if (r.u16(h) && r.u16(m) && r.u8(d)) injector_->key(h, d != 0);
      break;
    }
    case MsgType::ReleaseAll:
      injector_->releaseAll();
      break;
    case MsgType::Heartbeat:
    case MsgType::Clipboard:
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
          if (now - ci.lastSeenMs > 6000) deadConns.push_back(ci.conn);
        }
      }
      for (auto& conn : deadConns) {
        if (conn) conn->close();
      }
    } else {
      std::shared_ptr<TcpConnection> conn;
      {
        std::lock_guard<std::mutex> lk(serverConnMu_);
        conn = serverConn_;
      }
      if (conn) conn->sendFrame(MsgType::Heartbeat, {});
    }
  }
}

}  // namespace osyn
