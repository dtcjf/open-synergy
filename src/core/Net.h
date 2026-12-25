#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "Protocol.h"

namespace osyn {

class TransportCipher;

enum class InterfaceKind : uint8_t {
  Ethernet = 0,
  Wifi = 1,
  Bridge = 2,
  Vpn = 3,
  Virtual = 4,
  Other = 5,
};

struct NetworkInterface {
  std::string id;             // Stable OS identifier (POSIX ifa_name, Windows AdapterName GUID)
  std::string displayName;    // Human-readable name (Windows FriendlyName, macOS localized name, Linux ifname)
  std::string description;    // Optional adapter hardware/driver description
  std::string ip;             // IPv4 address string
  uint32_t ipHostOrder = 0;   // IPv4 in host byte order
  uint32_t maskHostOrder = 0; // Subnet mask in host byte order
  uint8_t prefixLen = 0;      // CIDR prefix length (0..32)
  std::string broadcast;      // Directed subnet broadcast IPv4 (empty for point-to-point or /31+/32)
  uint32_t ifIndex = 0;       // OS IPv4 interface index (Windows IfIndex / POSIX if_nametoindex)
  uint32_t metric = 0;        // OS route/interface metric (lower = preferred)
  InterfaceKind kind = InterfaceKind::Other;
  bool isUp = true;
  bool isRunning = true;
  bool hasGateway = false;    // Has default IPv4 gateway / primary OS route
  bool isPointToPoint = false;
  bool isLinkLocal = false;   // 169.254.0.0/16 (direct Ethernet/Thunderbolt cable)
  bool isPrivateLan = false;  // RFC1918 (10/8, 172.16/12, 192.168/16)
  bool isCgnat = false;       // 100.64.0.0/10 (Tailscale / carrier-grade NAT)
  bool isFakeIpTun = false;   // 198.18.0.0/15 (proxy fake-IP TUN)
  int priorityScore = 0;      // Deterministic ranking score (higher = preferred)
};

bool netInit();  // Winsock init on Windows; ignores SIGPIPE on POSIX

// Multi-NIC enumeration, classification, resolution, and subnet utilities.
int scoreNetworkInterface(const NetworkInterface& iface);
std::vector<NetworkInterface> listNetworkInterfaces(bool includeVirtualAndVpn = false);
bool isWildcardInterfaceSelector(const std::string& selector);
bool resolveNetworkInterface(const std::string& selector, NetworkInterface& out,
                             bool includeVirtualAndVpn = true,
                             const std::vector<NetworkInterface>* cached = nullptr);
bool parseIPv4HostOrder(const std::string& ipStr, uint32_t& out);
bool isSameSubnet(const std::string& ipStr, const NetworkInterface& iface);
int rankAddressAgainstLocalInterfaces(const std::string& targetIp,
                                      const std::vector<NetworkInterface>& localIfaces);
std::vector<std::string> splitHostList(const std::string& raw);
bool bindSocketToInterface(intptr_t sock, const NetworkInterface& iface, int port, bool isUdp);

// Convenience wrappers backed by listNetworkInterfaces().
std::vector<std::string> localIPv4Addresses();
std::vector<std::string> localBroadcastAddresses();

class TcpConnection {
 public:
  ~TcpConnection();
  TcpConnection(const TcpConnection&) = delete;
  TcpConnection& operator=(const TcpConnection&) = delete;

  // Connect with bounded timeout, optional cancellation flag (*cancel == false aborts),
  // and optional outbound interface binding (bindIp + bindIfIndex). Supports comma/semicolon host lists.
  static std::shared_ptr<TcpConnection> connectTo(const std::string& host, int port, std::string& err,
                                                  int timeoutMs = 2000,
                                                  const std::atomic<bool>* cancel = nullptr,
                                                  const std::string& bindIp = "",
                                                  uint32_t bindIfIndex = 0);

  // Race non-blocking TCP connections across multiple candidate hosts/IPs (Happy-Eyeballs style)
  // so a blackholed NIC never starves a reachable NIC.
  static std::shared_ptr<TcpConnection> connectToAny(const std::vector<std::string>& hosts, int port, std::string& err,
                                                     int timeoutMs = 2000,
                                                     const std::atomic<bool>* cancel = nullptr,
                                                     const std::string& bindIp = "",
                                                     uint32_t bindIfIndex = 0,
                                                     std::string* connectedHostOut = nullptr);

  // Listen synchronously (so boundPort() is valid right after start). Port 0 = ephemeral.
  static std::shared_ptr<TcpConnection> listenOn(const std::string& host, int port, std::string& err);
  std::shared_ptr<TcpConnection> acceptNext(int timeoutMs, bool& failed);  // nullptr on timeout/closed

  // Install an authenticated AEAD cipher after handshake (before regular frames start).
  // Can only be called once; returns false if cipher is null or already installed.
  bool installCipher(std::unique_ptr<TransportCipher> cipher);
  bool isEncrypted() const { return encrypted_.load(std::memory_order_acquire); }

  // Raw synchronous helpers used exclusively during pre-frame crypto handshake.
  bool sendRawBytes(const uint8_t* data, size_t len);
  int recvRawSome(uint8_t* buf, size_t cap, bool& timedOut, int timeoutMs = 250);
  bool recvRawExact(uint8_t* buf, size_t len, int timeoutMs, const std::atomic<bool>* keepGoing = nullptr);

  // Non-blocking enqueue onto an internal writer thread (never blocks input hooks).
  bool sendFrame(MsgType type, const std::vector<uint8_t>& payload);
  // Low-priority enqueue for bulk data (clipboard/drag chunks): only written when no
  // regular (input/heartbeat) frame is waiting, so big transfers never add input lag.
  bool sendBulkFrame(MsgType type, const std::vector<uint8_t>& payload);
  // Bounded backpressure variant: waits if bulk queue exceeds low-water mark (keeps RAM < 2MB).
  bool sendBulkFrameBlocking(MsgType type, const std::vector<uint8_t>& payload,
                             const std::atomic<bool>* keepGoing = nullptr);
  void clearBulk();  // drop not-yet-sent bulk frames (superseded transfer)
  // Best-effort enqueue Bye, wait briefly for flush, then close.
  void sendByeAndClose(const std::string& reason = "");

  // Returns >0 bytes read, 0 on clean EOF/closed, -1 on error/timeout (distinguish via timedOut).
  // Automatically decrypts if a TransportCipher is installed.
  int recvSome(uint8_t* buf, size_t cap, bool& timedOut, int timeoutMs = 250);
  void close();
  bool isOpen() const { return !closed_.load(std::memory_order_acquire) && sock_ != -1; }
  int boundPort() const { return boundPort_; }
  std::string peerAddress() const { return peerAddr_; }
  std::string localAddress() const { return localAddr_; }
  intptr_t nativeHandle() const { return sock_; }

 private:
  struct OutItem {
    MsgType type;
    std::vector<uint8_t> bytes;
  };

  TcpConnection(intptr_t sock, int boundPort, bool startWriter,
                std::string peerAddr = "", std::string localAddr = "");
  void sendLoop();
  bool sendAllRaw(const uint8_t* data, size_t len);
  bool sendPacket(const uint8_t* data, size_t len);

  intptr_t sock_ = -1;
  int boundPort_ = 0;
  std::string peerAddr_;
  std::string localAddr_;
  std::atomic<bool> closed_{false};
  std::atomic<bool> encrypted_{false};
  std::mutex sockMu_;

  std::unique_ptr<TransportCipher> cipher_;
  std::vector<uint8_t> decPending_;
  size_t decPendingOff_ = 0;

  std::mutex sendMu_;
  std::condition_variable sendCv_;
  std::condition_variable bulkSpaceCv_;
  std::deque<OutItem> sendQueue_;
  std::deque<OutItem> bulkQueue_;
  size_t bulkBytes_ = 0;
  bool drainOnClose_ = false;
  bool sending_ = false;
  std::thread sendThread_;
};

}  // namespace osyn
