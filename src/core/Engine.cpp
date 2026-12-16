#include "Engine.h"
#include "KeyMap.h"
#include "Layout.h"
#include "Logger.h"
#include <algorithm>
#include <chrono>
#include <cstring>

namespace osyn {

int64_t nowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch()).count();
}

Engine::Engine(AppConfig cfg) : cfg_(std::move(cfg)) {}

Engine::~Engine() { stop(); }

bool Engine::start() {
  if (running_) return true;
  if (!netInit()) { OSYN_LOGE("network init failed"); return false; }
  const ScreenRect* host = cfg_.hostScreen();
  int hw = host ? host->w : 1920, hh = host ? host->h : 1080;
  screen_ = createScreenInfo(cfg_.backend, hw, hh);
  injector_ = createInjector(cfg_.backend);
  if (!screen_ || !injector_) { OSYN_LOGE("platform create failed"); return false; }
  if (cfg_.backend == Backend::Real) {
    if (ScreenRect* h = cfg_.hostScreen()) { h->w = screen_->width(); h->h = screen_->height(); }
  }
  running_ = true;
  if (cfg_.role == Role::Server) {
    std::string err;
    listener_ = TcpConnection::listenOn(cfg_.listenHost, cfg_.port, err);
    if (!listener_) { OSYN_LOGE("listen failed: " + err); running_ = false; return false; }
    OSYN_LOGI("listening on port " + std::to_string(listener_->boundPort()));
    capture_ = createCapture(cfg_.backend, *this);
    if (capture_ && !capture_->start()) {
      OSYN_LOGE("input capture failed to start (grant Accessibility / run as administrator, see README)");
      // Keep networking up so the failure is visible to the user but non-fatal for the client side.
    }
    acceptThread_ = std::thread(&Engine::acceptLoop, this);
  } else {
    capture_.reset();
    netThread_ = std::thread(&Engine::connectLoop, this);
  }
  heartbeatThread_ = std::thread(&Engine::heartbeatLoop, this);
  return true;
}

void Engine::stop() {
  if (!running_.exchange(false)) {
    if (capture_) capture_->stop();
    return;
  }
  if (capture_) capture_->stop();
  {
    std::lock_guard<std::mutex> lk(serverConnMu_);
    if (serverConn_) { serverConn_->sendFrame(MsgType::Bye, {}); serverConn_->close(); serverConn_.reset(); }
  }
  if (listener_) listener_->close();
  {
    std::lock_guard<std::mutex> lk(clientsMu_);
    for (auto& [n, ci] : clients_) { ci.conn->sendFrame(MsgType::Bye, {}); ci.conn->close(); }
    clients_.clear();
  }
  if (injector_) injector_->releaseAll();
  if (acceptThread_.joinable()) acceptThread_.join();
  if (netThread_.joinable()) netThread_.join();
  if (heartbeatThread_.joinable()) heartbeatThread_.join();
  {
    std::lock_guard<std::mutex> lk(threadsMu_);
    for (auto& t : clientThreads_) if (t.joinable()) t.join();
    clientThreads_.clear();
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

std::string Engine::activeScreen() const {
  std::lock_guard<std::mutex> lk(stateMu_);
  return active_;
}

std::pair<int,int> Engine::parkPointLocked() const {
  const ScreenRect* h = cfg_.hostScreen();
  if (!h) return {0, 0};
  return {h->w / 2, h->h / 2};
}

void Engine::warpPark() {
  auto [px, py] = parkPointLocked();
  if (injector_) injector_->warpLocal(px, py);
}

bool Engine::sendTo(const std::string& screenName, MsgType t, const std::vector<uint8_t>& payload) {
  std::shared_ptr<TcpConnection> conn;
  { std::lock_guard<std::mutex> lk(clientsMu_); auto it = clients_.find(screenName); if (it != clients_.end()) conn = it->second.conn; }
  return conn && conn->sendFrame(t, payload);
}

void Engine::broadcast(MsgType t, const std::vector<uint8_t>& payload) {
  std::vector<std::shared_ptr<TcpConnection>> conns;
  { std::lock_guard<std::mutex> lk(clientsMu_); for (auto& [n, ci] : clients_) conns.push_back(ci.conn); }
  for (auto& c : conns) c->sendFrame(t, payload);
}

// Caller holds stateMu_. Sends ReleaseAll+Leave to the previous client (if any), Enter to `name`.
void Engine::switchToClientLocked(const std::string& name, int vx, int vy, bool& needWarpPark) {
  const ScreenRect* target = cfg_.findScreen(name);
  if (!target) return;
  releaseAllLocked();
  if (!active_.empty()) sendTo(active_, MsgType::Leave, payloadLeave(1));
  active_ = name;
  virtualX_ = vx; virtualY_ = vy;
  int cx = vx - target->x, cy = vy - target->y;
  sendTo(name, MsgType::Enter, payloadEnter(name, cx, cy));
  needWarpPark = true;
  OSYN_LOGI("switch to " + name);
}

void Engine::switchToHostLocked(int vx, int vy, int& warpX, int& warpY, bool& needWarp) {
  const ScreenRect* h = cfg_.hostScreen();
  if (!h) return;
  releaseAllLocked();
  if (!active_.empty()) sendTo(active_, MsgType::Leave, payloadLeave(0));
  active_.clear();
  virtualX_ = vx; virtualY_ = vy;
  warpX = vx - h->x; warpY = vy - h->y;
  needWarp = true;
  OSYN_LOGI("switch back to host");
}

void Engine::releaseAllLocked() {
  if (!active_.empty()) sendTo(active_, MsgType::ReleaseAll, {});
  pressedKeys_.clear();
  pressedButtons_.clear();
}

bool Engine::localMouseMove(int x, int y) {
  if (cfg_.role != Role::Server || !running_) return false;
  const ScreenRect* host = cfg_.hostScreen();
  if (!host) return false;
  std::lock_guard<std::mutex> lk(stateMu_);
  if (active_.empty()) {
    int vx = host->x + x, vy = host->y + y;
    // The OS clamps the physical cursor to the edge pixel, so a move
    // "past" the screen never reports out-of-range coordinates. Treat
    // touching the edge pixel on a side with a neighbour as a crossing.
    int adjx = vx, adjy = vy;
    if (x >= host->w - 1) adjx = vx + 1; else if (x <= 0) adjx = vx - 1;
    if (y >= host->h - 1) adjy = vy + 1; else if (y <= 0) adjy = vy - 1;
    Crossing c = checkCrossing(cfg_.screens, host->name, adjx, adjy);
    if (c.crossed) {
      bool known = false;
      { std::lock_guard<std::mutex> ck(clientsMu_); known = clients_.count(c.neighbor) != 0; }
      if (known) {
        bool warp = false;
        switchToClientLocked(c.neighbor, c.virtualX, c.virtualY, warp);
        if (warp) warpPark();
        return true;
      }
      return true;  // neighbour configured but not connected: swallow at the edge
    }
    virtualX_ = vx; virtualY_ = vy;
    return false;
  }
  // In a client: local cursor is parked; deltas from the park point advance the virtual cursor.
  auto [px, py] = parkPointLocked();
  int dx = x - px, dy = y - py;
  if (dx == 0 && dy == 0) return true;  // warp echo
  int nvx = virtualX_ + dx, nvy = virtualY_ + dy;
  Crossing c = checkCrossing(cfg_.screens, active_, nvx, nvy);
  if (c.crossed) {
    const ScreenRect* cur = cfg_.findScreen(active_);
    if (c.neighbor == host->name) {
      int wx = 0, wy = 0; bool warp = false;
      switchToHostLocked(c.virtualX, c.virtualY, wx, wy, warp);
      if (warp && injector_) injector_->warpLocal(wx, wy);
      return true;
    }
    bool known = false;
    { std::lock_guard<std::mutex> ck(clientsMu_); known = clients_.count(c.neighbor) != 0; }
    if (known) {
      bool warp = false;
      switchToClientLocked(c.neighbor, c.virtualX, c.virtualY, warp);
      if (warp) warpPark();
      return true;
    }
    // No such neighbour connected: clamp inside current client.
    if (cur) {
      nvx = std::min(std::max(nvx, cur->x), cur->x + cur->w - 1);
      nvy = std::min(std::max(nvy, cur->y), cur->y + cur->h - 1);
      virtualX_ = nvx; virtualY_ = nvy;
      sendTo(active_, MsgType::MouseMove, payloadMove(nvx - cur->x, nvy - cur->y));
    }
    warpPark();
    return true;
  }
  virtualX_ = nvx; virtualY_ = nvy;
  const ScreenRect* cur = cfg_.findScreen(active_);
  if (cur) sendTo(active_, MsgType::MouseMove, payloadMove(nvx - cur->x, nvy - cur->y));
  warpPark();
  return true;
}

bool Engine::localMouseButton(int button, bool down) {
  if (cfg_.role != Role::Server || !running_) return false;
  std::lock_guard<std::mutex> lk(stateMu_);
  if (active_.empty()) return false;
  if (down) pressedButtons_.insert(button); else pressedButtons_.erase(button);
  sendTo(active_, MsgType::MouseButton, payloadButton(button, down));
  return true;
}

bool Engine::localMouseWheel(int dx, int dy) {
  if (cfg_.role != Role::Server || !running_) return false;
  std::lock_guard<std::mutex> lk(stateMu_);
  if (active_.empty()) return false;
  sendTo(active_, MsgType::MouseWheel, payloadWheel(dx, dy));
  return true;
}

bool Engine::localKey(uint16_t hid, bool down) {
  if (cfg_.role != Role::Server || !running_ || hid == hid::kNone) return false;
  std::lock_guard<std::mutex> lk(stateMu_);
  if (active_.empty()) return false;
  if (down) pressedKeys_.insert(hid); else pressedKeys_.erase(hid);
  uint16_t mods = 0;
  for (uint16_t h : pressedKeys_) mods |= modifierBit(h);
  if (down) mods |= modifierBit(hid);
  sendTo(active_, MsgType::Key, payloadKey(hid, mods, down));
  return true;
}

void Engine::acceptLoop() {
  while (running_) {
    bool failed = false;
    auto conn = listener_->acceptNext(500, failed);
    if (!conn) { if (failed && running_) OSYN_LOGW("accept failed"); continue; }
    std::lock_guard<std::mutex> lk(threadsMu_);
    clientThreads_.push_back(std::thread(&Engine::clientRecvLoop, this, conn, std::string()));
  }
}

void Engine::clientRecvLoop(std::shared_ptr<TcpConnection> conn, std::string remoteName) {
  FrameParser parser;
  uint8_t buf[4096];
  bool greeted = false;
  while (running_ && conn->isOpen()) {
    bool timedOut = false;
    int n = conn->recvSome(buf, sizeof(buf), timedOut);
    if (timedOut) continue;
    if (n <= 0) break;
    if (!parser.feed(buf, size_t(n))) break;
    Frame f;
    while (parser.next(f)) {
      if (parser.bad()) break;
      if (!greeted) {
        if (f.type != MsgType::Hello) { OSYN_LOGW("expected HELLO, closing"); conn->close(); break; }
        Reader r(f.payload); uint8_t role = 0; std::string name; uint16_t w = 0, h = 0;
        if (!r.u8(role) || !r.str(name) || !r.u16(w) || !r.u16(h)) { conn->close(); break; }
        if (!cfg_.findScreen(name) || cfg_.findScreen(name)->isHost) {
          OSYN_LOGW("unknown client '" + name + "', rejecting");
          conn->close(); break;
        }
        remoteName = name;
        {
          std::lock_guard<std::mutex> lk(clientsMu_);
          clients_[name] = ClientInfo{conn, name, nowMs()};
        }
        if (ScreenRect* s = const_cast<ScreenRect*>(cfg_.findScreen(name))) { s->w = w; s->h = h; }
        conn->sendFrame(MsgType::Hello, payloadHello(0, cfg_.name, cfg_.hostScreen()->w, cfg_.hostScreen()->h));
        greeted = true;
        OSYN_LOGI("client connected: " + name + " (" + std::to_string(w) + "x" + std::to_string(h) + ")");
        continue;
      }
      if (f.type == MsgType::Heartbeat) {
        std::lock_guard<std::mutex> lk(clientsMu_);
        auto it = clients_.find(remoteName);
        if (it != clients_.end()) it->second.lastSeenMs = nowMs();
      } else if (f.type == MsgType::Bye) {
        conn->close(); break;
      }
    }
    if (parser.bad() || !conn->isOpen()) break;
  }
  if (!remoteName.empty()) onClientDisconnected(remoteName);
  conn->close();
}

void Engine::onClientDisconnected(const std::string& name) {
  {
    std::lock_guard<std::mutex> lk(clientsMu_);
    clients_.erase(name);
  }
  {
    std::lock_guard<std::mutex> lk(stateMu_);
    if (active_ == name) {
      active_.clear();
      pressedKeys_.clear(); pressedButtons_.clear();
      const ScreenRect* h = cfg_.hostScreen();
      if (h && injector_) {
        virtualX_ = h->x + h->w / 2; virtualY_ = h->y + h->h / 2;
        injector_->warpLocal(h->w / 2, h->h / 2);
      }
    }
  }
  OSYN_LOGW("client disconnected: " + name);
}

void Engine::connectLoop() {
  int backoffMs = 500;
  while (running_) {
    std::string err;
    auto conn = TcpConnection::connectTo(cfg_.serverHost, cfg_.serverPort, err);
    if (!conn) {
      OSYN_LOGW("connect failed (" + err + "), retry in " + std::to_string(backoffMs) + "ms");
      for (int i = 0; i < backoffMs / 100 && running_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
      backoffMs = std::min(backoffMs * 2, 5000);
      continue;
    }
    backoffMs = 500;
    {
      std::lock_guard<std::mutex> lk(serverConnMu_);
      serverConn_ = conn;
    }
    int sw = screen_ ? screen_->width() : 1920, sh = screen_ ? screen_->height() : 1080;
    conn->sendFrame(MsgType::Hello, payloadHello(1, cfg_.name, sw, sh));
    OSYN_LOGI("connected to server " + cfg_.serverHost + ":" + std::to_string(cfg_.serverPort));
    { std::lock_guard<std::mutex> lk(stateMu_); lastFrameMs_ = nowMs(); }
    serverRecvLoop(conn);
    if (injector_) injector_->releaseAll();
    {
      std::lock_guard<std::mutex> lk(serverConnMu_);
      if (serverConn_ == conn) serverConn_.reset();
    }
    conn->close();
    if (running_) OSYN_LOGW("server connection lost, reconnecting...");
  }
}

void Engine::serverRecvLoop(std::shared_ptr<TcpConnection> conn) {
  FrameParser parser;
  uint8_t buf[4096];
  while (running_ && conn->isOpen()) {
    bool timedOut = false;
    int n = conn->recvSome(buf, sizeof(buf), timedOut);
    if (timedOut) {
      std::lock_guard<std::mutex> lk(stateMu_);
      if (nowMs() - lastFrameMs_ > 6000) { OSYN_LOGW("server heartbeat timeout"); break; }
      continue;
    }
    if (n <= 0) break;
    { std::lock_guard<std::mutex> lk(stateMu_); lastFrameMs_ = nowMs(); }
    if (!parser.feed(buf, size_t(n))) break;
    Frame f;
    while (parser.next(f)) {
      if (parser.bad()) break;
      dispatchClientFrame(f);
    }
    if (parser.bad()) break;
  }
}

void Engine::dispatchClientFrame(const Frame& f) {
  if (!injector_) return;
  Reader r(f.payload);
  switch (f.type) {
    case MsgType::Hello: break;  // server greeting: informational
    case MsgType::Enter: {
      std::string name; int32_t x = 0, y = 0;
      if (r.str(name) && r.i32(x) && r.i32(y)) injector_->moveTo(int(x), int(y));
      break;
    }
    case MsgType::Leave: injector_->releaseAll(); break;
    case MsgType::MouseMove: {
      int32_t x = 0, y = 0;
      if (r.i32(x) && r.i32(y)) {
        int mx = screen_ ? screen_->width() - 1 : INT32_MAX;
        int my = screen_ ? screen_->height() - 1 : INT32_MAX;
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
      uint16_t h = 0, m = 0; uint8_t d = 0;
      if (r.u16(h) && r.u16(m) && r.u8(d)) injector_->key(h, d != 0);
      break;
    }
    case MsgType::ReleaseAll: injector_->releaseAll(); break;
    case MsgType::Heartbeat: break;
    case MsgType::Bye: break;
  }
}

void Engine::heartbeatLoop() {
  while (running_) {
    for (int i = 0; i < 20 && running_; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (!running_) break;
    if (cfg_.role == Role::Server) {
      broadcast(MsgType::Heartbeat, {});
      int64_t now = nowMs();
      std::vector<std::string> dead;
      {
        std::lock_guard<std::mutex> lk(clientsMu_);
        for (auto& [n, ci] : clients_) if (now - ci.lastSeenMs > 6000) dead.push_back(n);
      }
      for (auto& n : dead) {
        std::shared_ptr<TcpConnection> conn;
        { std::lock_guard<std::mutex> lk(clientsMu_); auto it = clients_.find(n); if (it != clients_.end()) conn = it->second.conn; }
        if (conn) conn->close();
      }
    } else {
      std::lock_guard<std::mutex> lk(serverConnMu_);
      if (serverConn_) serverConn_->sendFrame(MsgType::Heartbeat, {});
    }
  }
}

}  // namespace osyn
