#pragma once
#include "Clipboard.h"
#include "Config.h"
#include "Crypto.h"
#include "Discovery.h"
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
#include <utility>
#include <vector>

namespace osyn {

// Unknown or untrusted client awaiting one-click host approval in GUI (P2).
struct PendingClientRequest {
  std::string name;
  std::string ip;
  std::string fingerprint;  // Display short fingerprint (AAAA:BBBB:CCCC:DDDD)
  std::string keyHash;      // Full 64-hex SHA-256 public key hash (when encrypted)
  int screenW = 1920;
  int screenH = 1080;
  bool unknownScreen = true;
  bool untrustedKey = false;
  int64_t requestedAtMs = 0;
};

// Metadata of a lazy clipboard offer waiting to be pulled on demand (P2).
struct PendingClipOffer {
  bool available = false;
  uint32_t metaId = 0;
  uint64_t totalBytes = 0;
  uint8_t flags = 0;
  std::string from;
  std::string summary;
};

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
  int boundPort() const { return boundPort_.load(std::memory_order_acquire); }
  bool connected() const;
  bool connectionEncrypted() const;
  std::string localFingerprint() const;
  std::string activePairingPin() const;
  std::string peerFingerprint(const std::string& clientName = "") const;

  std::vector<std::string> connectedClients() const;
  std::string activeScreen() const;  // "" = this machine is the active (host) screen
  std::pair<int, int> parkPoint() const;
  std::pair<int, int> localCursorTarget() const;
  std::vector<ScreenRect> screensSnapshot() const;
  void updateScreens(const std::vector<ScreenRect>& screens);

  // Thread-safe snapshots and live option updates (safe to call while Engine is running).
  std::map<std::string, std::string> trustedPeersSnapshot() const;
  LiveEngineOptions liveOptionsSnapshot() const;
  void updateLiveOptions(const LiveEngineOptions& opts);
  std::pair<std::string, int> connectedServerEndpoint() const;
  std::string boundLocalAddress() const;
  void resetHostHeldKeys();
  void recenterRemoteParkIfActive();

  // Live runtime controls (P1/P2):
  void switchToScreen(const std::string& name);
  void returnToHost();
  void setClipboardSyncLive(bool enabled);
  void cancelClipboardTransfer();
  ClipTransferProgress clipboardProgress() const;
  PendingClipOffer pendingClipboardOffer() const;
  void pullPendingClipboard();

  // Discovery & One-click client approval (P2):
  std::vector<DiscoveredServer> discoveredServers() const;
  void refreshDiscovery();
  std::vector<PendingClientRequest> pendingClientRequests() const;
  bool approvePendingClient(const std::string& name, bool trustKey = true,
                            const std::string& expectedFingerprint = "");
  void rejectPendingClient(const std::string& name);

  // Only safe to access when Engine is stopped (or for read-only immutable fields like role/backend).
  AppConfig& config() { return cfg_; }
  const AppConfig& config() const { return cfg_; }
  NullInjector* nullInjector() { return dynamic_cast<NullInjector*>(injector_.get()); }
  NullClipboard* nullClipboard() { return dynamic_cast<NullClipboard*>(clipboard_.get()); }

  // Local input entry points (called by platform capture, and by tests/demo).
  bool localMouseMove(int x, int y);
  bool localMouseDelta(int dx, int dy);
  bool localMouseButton(int button, bool down);
  bool localMouseWheel(int dx, int dy);
  bool localMouseWheelSmooth(int dx120, int dy120);
  bool localKey(uint16_t hid, bool down);
  bool localKeyUnicode(uint32_t codepoint, bool down);

 private:
  struct ClientInfo {
    std::shared_ptr<TcpConnection> conn;
    std::string name;
    std::string ip;
    std::string fingerprint;
    std::string keyHash;
    bool encrypted = false;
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
    uint64_t seq = 0;
  };
  struct ClipEvent {
    enum Kind {
      Deliver,
      ClientLeave,
      RemoteBlob,
      RemoteContent,
      RemoteMeta,
      PeerRequest,
      PullOffer,
      ClientConnected,
      ClientGone,
      CheckDragFiles,
      DragFiles,
    } kind = Deliver;
    std::string name;
    std::shared_ptr<std::vector<uint8_t>> blob;
    std::shared_ptr<ClipboardContent> content;
    uint32_t metaId = 0;
    uint64_t totalBytes = 0;
    uint8_t flags = 0;
    std::string summary;
    std::vector<std::string> dragPaths;
    int dropX = 0, dropY = 0;
  };

  void acceptLoop();
  void reapFinishedClientThreads();
  void clientRecvLoop(std::shared_ptr<TcpConnection> conn, std::shared_ptr<std::atomic<bool>> done);
  void serverRecvLoop(std::shared_ptr<TcpConnection> conn);  // client role
  void connectLoop();                                        // client role (reconnect)
  void heartbeatLoop();
  void onClientDisconnected(const std::string& name, const std::shared_ptr<TcpConnection>& conn);
  bool dispatchClientFrame(const Frame& f, ClipStreamDecoder& streamDec, ClipStreamDecoder& dragDec);
  bool sendTo(const std::string& screenName, MsgType t, const std::vector<uint8_t>& payload);
  void broadcast(MsgType t, const std::vector<uint8_t>& payload);
  TransitionAction makeTransitionLocked(TransitionKind kind, int x, int y);
  void switchToClientLocked(const std::string& name, int virtualX, int virtualY, TransitionAction& act);
  void switchToHostLocked(Direction exitDir, int virtualX, int virtualY, TransitionAction& act);
  bool applyRemoteDeltaLocked(int dx, int dy, bool warpEachMove, TransitionAction& act);
  void executeTransition(const TransitionAction& act);
  void releaseAllLocked();
  std::pair<int, int> parkPointLocked() const;
  bool handleServerHotkeyLocked(uint16_t hid, bool down, TransitionAction& act);
  bool checkEdgeGuardsLocked(const ScreenRect& host, int x, int y, Direction dir);
  void sendLocalGeometry(const std::shared_ptr<TcpConnection>& conn);
  void handleScreenGeometryFrame(const Frame& f, const std::string& clientName);
  bool isIpRateLimited(const std::string& ip);
  void recordIpAuthFailure(const std::string& ip);

  // Clipboard & Drag-Drop sync (EngineClipboard.cpp).
  void clipboardLoop();
  void postClipEvent(ClipEvent ev);
  void onClipboardChunk(const Frame& f, ClipAssembler& assembler, const std::string& origin);
  void onClipboardStreamFrame(const Frame& f, ClipStreamDecoder& dec, const std::string& origin);
  void onDragDropFrame(const Frame& f, ClipStreamDecoder& dec);
  bool sendClipboardStream(const std::shared_ptr<TcpConnection>& conn, const ClipboardContent& content,
                           const std::string& peerName, uint64_t& outHash);
  bool sendDragDropFiles(const std::shared_ptr<TcpConnection>& conn, const std::vector<std::string>& paths,
                         const std::string& peerName, int dropX, int dropY);
  void updateClipProgress(bool active, bool sending, const std::string& peer,
                          const std::string& summary, uint64_t done, uint64_t total,
                          uint32_t transferId = 0);
  size_t clipMaxBytes() const;

  std::mutex lifecycleMu_;
  AppConfig cfg_;
  crypto::KeyPair identity_;
  std::string runtimePin_;
  std::unique_ptr<IScreenInfo> screen_;
  std::unique_ptr<IInputInjector> injector_;
  std::unique_ptr<IInputCapture> capture_;
  std::unique_ptr<IClipboard> clipboard_;
  LanDiscovery discovery_;

  std::thread clipThread_;
  std::mutex clipMu_;
  std::deque<ClipEvent> clipEvents_;
  std::atomic<bool> clipRunning_{false};
  std::atomic<bool> clipEnabledLive_{true};
  std::atomic<bool> clipCancelFlag_{false};
  uint32_t clipNextId_ = 0;  // clipboard worker thread only
  mutable std::mutex clipProgressMu_;
  ClipTransferProgress clipProgress_;
  uint64_t activeClipProgressKey_ = 0;
  PendingClipOffer pendingOffer_;

  std::atomic<bool> running_{false};
  std::atomic<bool> captureOk_{false};
  std::atomic<bool> permissionOk_{true};
  std::atomic<bool> remoteActive_{false};
  std::atomic<int> boundPort_{24800};
  std::shared_ptr<TcpConnection> listener_;
  std::shared_ptr<TcpConnection> serverConn_;  // client role
  std::string serverFingerprint_;
  std::string activeLocalIp_;
  bool serverEncrypted_ = false;
  mutable std::mutex serverConnMu_;
  std::string boundListenTarget_;
  std::string lastInterfaceSig_;

  std::mutex transitionMu_;
  uint64_t appliedTransitionSeq_ = 0;
  std::atomic<uint64_t> latestTransitionSeq_{0};

  std::thread acceptThread_, netThread_, heartbeatThread_;
  std::vector<ClientWorker> clientWorkers_;
  std::mutex threadsMu_;

  mutable std::mutex clientsMu_;
  std::map<std::string, ClientInfo> clients_;  // server role, by screen name
  mutable std::mutex pendingMu_;
  std::map<std::string, PendingClientRequest> pendingClients_;
  std::mutex authFailMu_;
  std::map<std::string, std::deque<int64_t>> authFailures_;

  mutable std::mutex stateMu_;
  LiveEngineOptions liveOpts_;
  std::string activeServerHost_;
  int activeServerPort_ = 24800;
  uint64_t transitionSeq_ = 0;
  std::string active_;                        // server role: "" = host, else client screen name
  int virtualX_ = 0, virtualY_ = 0;           // server role: cursor pos in layout coords
  double scaleFracX_ = 0.0, scaleFracY_ = 0.0;// fractional delta accumulator for mouseScale
  std::set<uint16_t> hostHeldKeys_;           // physical keys currently held on host (for hotkeys/mod guards)
  std::set<uint16_t> hostOriginKeys_;         // keys held on host before switching to client (never swallow UP)
  bool hostLeftBtnDown_ = false;              // primary mouse button held on host (for drag-drop detection)
  std::map<uint16_t, uint16_t> pressedKeys_;  // physical HID -> remapped HID sent to active client
  std::set<int> pressedButtons_;
  int64_t lastFrameMs_ = 0;                   // client role: last frame received from server
  int64_t lastReturnToHostMs_ = 0;
  int64_t lastEnterClientMs_ = 0;
  // Edge switch delay / double-tap tracking
  Direction edgeDwellDir_ = Direction::None;
  int64_t edgeDwellStartMs_ = 0;
  Direction doubleTapDir_ = Direction::None;
  int64_t doubleTapFirstMs_ = 0;
  bool doubleTapLeftEdge_ = false;
  // Last reported virtual geometry (to detect hot monitor/resolution changes; guarded by stateMu_)
  MonitorRect lastReportedBounds_{0, 0, 0, 0, true};
  size_t lastReportedMonCount_ = 0;
};

int64_t nowMs();

}  // namespace osyn
