#pragma once
#include "Clipboard.h"
#include "Config.h"
#include "Layout.h"
#include "Net.h"
#include "Platform.h"
#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace osyn {

class Engine {
 public:
  explicit Engine(AppConfig cfg);
  ~Engine();
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  bool start();
  void stop();
  bool running() const { return running_.load(std::memory_order_acquire); }
  bool captureActive() const { return captureOk_.load(std::memory_order_acquire); }
  bool permissionOk() const { return permissionOk_.load(std::memory_order_acquire); }
  bool isRemoteActive() const { return remoteActive_.load(std::memory_order_acquire); }
  int boundPort() const { return listener_ ? listener_->boundPort() : cfg_.port; }
  bool connected() const;
  std::vector<std::string> connectedClients() const;
  std::string activeScreen() const;  // "" = this machine is the active (host) screen
  std::pair<int, int> parkPoint() const;
  // Where the host's real cursor must sit right now: the park point while a
  // client is controlled, otherwise the last host cursor position.
  std::pair<int, int> localCursorTarget() const;
  std::vector<ScreenRect> screensSnapshot() const;
  void updateScreens(const std::vector<ScreenRect>& screens);
  AppConfig& config() { return cfg_; }
  const AppConfig& config() const { return cfg_; }
  NullInjector* nullInjector() { return dynamic_cast<NullInjector*>(injector_.get()); }
  NullClipboard* nullClipboard() { return dynamic_cast<NullClipboard*>(clipboard_.get()); }

  // Local input entry points (called by platform capture, and by tests/demo).
  // Coordinates are host-screen pixels (top-left origin, y down).
  // Return true when the event was consumed (forwarded, not applied locally).
  bool localMouseMove(int x, int y);
  // Relative mouse movement entry point used while controlling a remote client
  // (macOS disassociated delta / Windows WH_MOUSE_LL relative delta).
  bool localMouseDelta(int dx, int dy);
  bool localMouseButton(int button, bool down);
  bool localMouseWheel(int dx, int dy);
  bool localKey(uint16_t hid, bool down);

 private:
  struct ClientInfo {
    std::shared_ptr<TcpConnection> conn;
    std::string name;
    int64_t lastSeenMs = 0;
  };
  struct ClientWorker {
    std::thread thread;
    std::shared_ptr<std::atomic<bool>> done;
    std::shared_ptr<TcpConnection> conn;
  };
  enum class TransitionKind { None, BeginRemote, EndRemote, WarpPark };
  struct TransitionAction {
    TransitionKind kind = TransitionKind::None;
    int x = 0, y = 0;
  };
  // Work items for the clipboard worker thread (see EngineClipboard.cpp).
  struct ClipEvent {
    enum Kind { Deliver, ClientLeave, Remote, ClientConnected, ClientGone } kind = Deliver;
    std::string name;                               // client screen name (server role)
    std::shared_ptr<std::vector<uint8_t>> blob;     // Remote: serialized content
  };

  void acceptLoop();
  void reapFinishedClientThreads();
  void clientRecvLoop(std::shared_ptr<TcpConnection> conn, std::shared_ptr<std::atomic<bool>> done);
  void serverRecvLoop(std::shared_ptr<TcpConnection> conn);  // client role
  void connectLoop();                                        // client role (reconnect)
  void heartbeatLoop();
  void onClientDisconnected(const std::string& name, const std::shared_ptr<TcpConnection>& conn);
  bool dispatchClientFrame(const Frame& f);                  // client role: inject; false = Bye/close
  bool sendTo(const std::string& screenName, MsgType t, const std::vector<uint8_t>& payload);
  void broadcast(MsgType t, const std::vector<uint8_t>& payload);
  void switchToClientLocked(const std::string& name, int virtualX, int virtualY, TransitionAction& act);
  void switchToHostLocked(Direction exitDir, int virtualX, int virtualY, TransitionAction& act);
  bool applyRemoteDeltaLocked(int dx, int dy, bool warpEachMove, TransitionAction& act);
  void executeTransition(const TransitionAction& act);
  void releaseAllLocked();
  std::pair<int, int> parkPointLocked() const;

  // Clipboard sync (EngineClipboard.cpp).
  void clipboardLoop();
  void postClipEvent(ClipEvent ev);
  void onClipboardChunk(const Frame& f, ClipAssembler& assembler, const std::string& origin);
  bool sendClipboardBlob(const std::shared_ptr<TcpConnection>& conn, const std::vector<uint8_t>& blob);
  size_t clipMaxBytes() const;

  AppConfig cfg_;
  std::unique_ptr<IScreenInfo> screen_;
  std::unique_ptr<IInputInjector> injector_;
  std::unique_ptr<IInputCapture> capture_;
  std::unique_ptr<IClipboard> clipboard_;
  std::thread clipThread_;
  std::mutex clipMu_;
  std::deque<ClipEvent> clipEvents_;
  std::atomic<bool> clipRunning_{false};
  uint32_t clipNextId_ = 0;  // clipboard worker thread only

  std::atomic<bool> running_{false};
  std::atomic<bool> captureOk_{false};
  std::atomic<bool> permissionOk_{true};
  std::atomic<bool> remoteActive_{false};
  std::shared_ptr<TcpConnection> listener_;
  std::shared_ptr<TcpConnection> serverConn_;  // client role
  mutable std::mutex serverConnMu_;

  std::thread acceptThread_, netThread_, heartbeatThread_;
  std::vector<ClientWorker> clientWorkers_;
  std::mutex threadsMu_;

  mutable std::mutex clientsMu_;
  std::map<std::string, ClientInfo> clients_;  // server role, by screen name

  mutable std::mutex stateMu_;
  std::string active_;              // server role: "" = host, else client screen name
  int virtualX_ = 0, virtualY_ = 0; // server role: cursor pos in layout coords
  std::set<uint16_t> pressedKeys_;
  std::set<int> pressedButtons_;
  int64_t lastFrameMs_ = 0;         // client role: last frame received from server
  int64_t lastReturnToHostMs_ = 0;  // server role: anti-bounce guard after returning to host
  int64_t lastEnterClientMs_ = 0;   // server role: anti-bounce guard after entering a client
};

int64_t nowMs();

}  // namespace osyn
