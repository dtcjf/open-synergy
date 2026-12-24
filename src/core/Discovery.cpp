#include "Discovery.h"
#include "Engine.h"
#include "Logger.h"
#include "Net.h"
#include "Protocol.h"
#include "Types.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using SockLen = int;
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
using SockLen = socklen_t;
#endif

namespace osyn {
namespace {

constexpr char kBeaconMagic[8] = {'O', 'S', 'Y', 'N', 'B', 'C', 'N', '1'};
constexpr char kProbeMagic[8]  = {'O', 'S', 'Y', 'N', 'P', 'R', 'B', '1'};
constexpr size_t kMaxDiscoveredServers = 128;
constexpr size_t kMaxServersPerIp = 8;

#ifdef _WIN32
SOCKET toSock(intptr_t s) { return static_cast<SOCKET>(s); }
intptr_t fromSock(SOCKET s) { return s == INVALID_SOCKET ? -1 : static_cast<intptr_t>(s); }
void closeSock(intptr_t s) { if (s != -1) closesocket(toSock(s)); }
void setNonBlockingUdp(intptr_t s) {
  u_long mode = 1;
  ioctlsocket(toSock(s), FIONBIO, &mode);
}
int pollRead(intptr_t s, int timeoutMs) {
  int ms = std::max(0, timeoutMs);
  fd_set rfds;
  FD_ZERO(&rfds);
  FD_SET(toSock(s), &rfds);
  struct timeval tv{ms / 1000, (ms % 1000) * 1000};
  int rc = ::select(0, &rfds, nullptr, nullptr, &tv);
  return rc > 0 ? 1 : (rc == 0 ? 0 : -1);
}
#else
int toSock(intptr_t s) { return static_cast<int>(s); }
intptr_t fromSock(int s) { return s < 0 ? -1 : static_cast<intptr_t>(s); }
void closeSock(intptr_t s) { if (s != -1) ::close(toSock(s)); }
void setNonBlockingUdp(intptr_t s) {
  int flags = fcntl(toSock(s), F_GETFL, 0);
  if (flags >= 0) fcntl(toSock(s), F_SETFL, flags | O_NONBLOCK);
}
int pollRead(intptr_t s, int timeoutMs) {
  int ms = std::max(0, timeoutMs);
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (true) {
    struct pollfd pfd{toSock(s), POLLIN, 0};
    int rc = ::poll(&pfd, 1, ms);
    if (rc < 0) {
      if (errno == EINTR) {
        auto now = std::chrono::steady_clock::now();
        if (now >= deadline) return 0;
        ms = int(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        continue;
      }
      return -1;
    }
    if (rc == 0) return 0;
    if (pfd.revents & (POLLERR | POLLNVAL)) return -1;
    return 1;
  }
}
#endif

intptr_t createUdpSocket(int bindPort) {
  if (bindPort < 0 || bindPort > 65535) return -1;
  if (!netInit()) return -1;
  intptr_t s = fromSock(::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
  if (s == -1) return -1;
  int one = 1;
  setsockopt(toSock(s), SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));
#ifdef SO_REUSEPORT
  setsockopt(toSock(s), SOL_SOCKET, SO_REUSEPORT, reinterpret_cast<const char*>(&one), sizeof(one));
#endif
  setsockopt(toSock(s), SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&one), sizeof(one));
  struct sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(uint16_t(bindPort));
  if (::bind(toSock(s), reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
    closeSock(s);
    return -1;
  }
  setNonBlockingUdp(s);
  return s;
}

std::string ipv4FromAddr(const struct sockaddr_in& sin) {
  uint32_t ip = ntohl(sin.sin_addr.s_addr);
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
  return buf;
}

bool isValidFingerprintStr(const std::string& fp) {
  if (fp.size() > 64) return false;
  for (unsigned char c : fp) {
    bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
              (c >= 'A' && c <= 'F') || c == ':';
    if (!ok) return false;
  }
  return true;
}

bool isValidProbeSource(const struct sockaddr_in& from) {
  if (from.sin_port == 0) return false;
  uint32_t ip = ntohl(from.sin_addr.s_addr);
  if (ip == 0 || ip == 0xFFFFFFFFu) return false;
  uint8_t first = uint8_t((ip >> 24) & 0xFFu);
  if (first >= 224) return false;  // multicast / broadcast / reserved
  return true;
}

}  // namespace

LanDiscovery::~LanDiscovery() { stop(); }

std::vector<uint8_t> LanDiscovery::encodeBeacon(const std::string& name, int tcpPort, bool encrypted,
                                                bool requirePairing, const std::string& fingerprint,
                                                int screenW, int screenH) {
  Writer wr;
  wr.bytes(reinterpret_cast<const uint8_t*>(kBeaconMagic), 8);
  wr.str(name);
  wr.u16(uint16_t(std::clamp(tcpPort, 0, 65535)));
  uint8_t flags = (encrypted ? 1 : 0) | (requirePairing ? 2 : 0);
  wr.u8(flags);
  wr.str(fingerprint);
  wr.u16(uint16_t(std::clamp(screenW, 0, 65535)));
  wr.u16(uint16_t(std::clamp(screenH, 0, 65535)));
  return wr.b;
}

bool LanDiscovery::decodeBeacon(const uint8_t* data, size_t len, const std::string& srcIp, DiscoveredServer& out) {
  if (!data || len < 12 || std::memcmp(data, kBeaconMagic, 8) != 0) return false;
  Reader r(data + 8, len - 8);
  std::string name, fp;
  uint16_t port = 0, w = 0, h = 0;
  uint8_t flags = 0;
  if (!r.str(name) || !r.u16(port) || !r.u8(flags) || !r.str(fp) || !r.u16(w) || !r.u16(h)) return false;
  if (!isValidScreenName(name) || port == 0 || !isValidFingerprintStr(fp)) return false;
  out.name = name;
  out.ip = srcIp;
  out.tcpPort = int(port);
  out.encrypted = (flags & 1) != 0;
  out.requirePairing = (flags & 2) != 0;
  out.fingerprint = fp;
  out.screenW = int(w);
  out.screenH = int(h);
  out.lastSeenMs = nowMs();
  return true;
}

void LanDiscovery::sendBroadcastPacket(intptr_t sock, int port, const uint8_t* data, size_t len) {
  if (sock == -1 || port <= 0 || port > 65535 || !data || len == 0) return;
  struct sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_port = htons(uint16_t(port));
  dst.sin_addr.s_addr = htonl(INADDR_BROADCAST);
  ::sendto(toSock(sock), reinterpret_cast<const char*>(data), int(len), 0,
           reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));

  // Broadcast to each interface's real directed subnet broadcast address.
  for (const auto& bcastStr : localBroadcastAddresses()) {
    struct in_addr inAddr{};
    if (inet_pton(AF_INET, bcastStr.c_str(), &inAddr) == 1) {
      dst.sin_addr = inAddr;
      ::sendto(toSock(sock), reinterpret_cast<const char*>(data), int(len), 0,
               reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
    }
  }
}

bool LanDiscovery::startServerBeacon(int discoveryPort, const std::string& serverName, int tcpPort,
                                     bool encrypted, bool requirePairing, const std::string& fingerprint,
                                     int screenW, int screenH) {
  stop();
  if (discoveryPort <= 0 || discoveryPort > 65535) return false;
  discoveryPort_ = discoveryPort;
  isServer_ = true;
  serverName_ = serverName;
  tcpPort_ = tcpPort;
  encrypted_ = encrypted;
  requirePairing_ = requirePairing;
  fingerprint_ = fingerprint;
  screenW_ = screenW;
  screenH_ = screenH;

  intptr_t s = createUdpSocket(discoveryPort_);
  if (s == -1) {
    s = createUdpSocket(0);
    if (s == -1) return false;
  }
  {
    std::lock_guard<std::mutex> lk(sockMu_);
    sock_ = s;
  }
  running_.store(true, std::memory_order_release);
  thread_ = std::thread(&LanDiscovery::beaconLoop, this);
  return true;
}

bool LanDiscovery::startClientBrowser(int discoveryPort) {
  stop();
  if (discoveryPort <= 0 || discoveryPort > 65535) return false;
  discoveryPort_ = discoveryPort;
  isServer_ = false;
  intptr_t s = createUdpSocket(discoveryPort_);
  if (s == -1) {
    s = createUdpSocket(0);
    if (s == -1) return false;
  }
  {
    std::lock_guard<std::mutex> lk(sockMu_);
    sock_ = s;
  }
  running_.store(true, std::memory_order_release);
  thread_ = std::thread(&LanDiscovery::browserLoop, this);
  return true;
}

void LanDiscovery::sendProbeNow() {
  if (!running_.load(std::memory_order_acquire) || isServer_) return;
  std::lock_guard<std::mutex> lk(sockMu_);
  if (sock_ == -1 || !running_.load(std::memory_order_acquire)) return;
  sendBroadcastPacket(sock_, discoveryPort_, reinterpret_cast<const uint8_t*>(kProbeMagic), 8);
}

void LanDiscovery::stop() {
  running_.store(false, std::memory_order_release);
  // Join worker BEFORE closing sock_ to eliminate FD-reuse race conditions.
  if (thread_.joinable()) thread_.join();
  {
    std::lock_guard<std::mutex> lk(sockMu_);
    if (sock_ != -1) {
      closeSock(sock_);
      sock_ = -1;
    }
  }
  std::lock_guard<std::mutex> lk(mu_);
  discovered_.clear();
}

std::vector<DiscoveredServer> LanDiscovery::servers() const {
  int64_t now = nowMs();
  std::lock_guard<std::mutex> lk(mu_);
  std::vector<DiscoveredServer> out;
  for (const auto& s : discovered_) {
    if (now - s.lastSeenMs <= 12000) out.push_back(s);
  }
  return out;
}

void LanDiscovery::beaconLoop() {
  auto pkt = encodeBeacon(serverName_, tcpPort_, encrypted_, requirePairing_, fingerprint_, screenW_, screenH_);
  int64_t lastBcast = 0;
  int64_t rateWindowStart = nowMs();
  int globalReplies = 0;
  std::map<uint32_t, int64_t> lastReplyPerIp;
  uint8_t buf[512];

  intptr_t s = -1;
  {
    std::lock_guard<std::mutex> lk(sockMu_);
    s = sock_;
  }
  if (s == -1) return;

  while (running_.load(std::memory_order_acquire)) {
    int64_t now = nowMs();
    if (now - lastBcast >= 2000) {
      sendBroadcastPacket(s, discoveryPort_, pkt.data(), pkt.size());
      lastBcast = now;
    }
    int r = pollRead(s, 250);
    if (r < 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }
    if (r > 0 && running_.load(std::memory_order_acquire)) {
      for (int burst = 0; burst < 16 && running_.load(std::memory_order_acquire); ++burst) {
        struct sockaddr_in from{};
        SockLen flen = sizeof(from);
        int n = int(::recvfrom(toSock(s), reinterpret_cast<char*>(buf), sizeof(buf), 0,
                               reinterpret_cast<struct sockaddr*>(&from), &flen));
        if (n <= 0) break;
        if (n >= 8 && std::memcmp(buf, kProbeMagic, 8) == 0 && isValidProbeSource(from)) {
          now = nowMs();
          if (now - rateWindowStart >= 1000) {
            rateWindowStart = now;
            globalReplies = 0;
            if (lastReplyPerIp.size() > 256) lastReplyPerIp.clear();
          }
          uint32_t srcIp = ntohl(from.sin_addr.s_addr);
          if (globalReplies < 20 && (now - lastReplyPerIp[srcIp] >= 500)) {
            lastReplyPerIp[srcIp] = now;
            ++globalReplies;
            ::sendto(toSock(s), reinterpret_cast<const char*>(pkt.data()), int(pkt.size()), 0,
                     reinterpret_cast<struct sockaddr*>(&from), flen);
          }
        }
      }
    }
  }
}

void LanDiscovery::browserLoop() {
  int64_t lastProbe = 0;
  int64_t lastPrune = 0;
  uint8_t buf[1024];

  intptr_t s = -1;
  {
    std::lock_guard<std::mutex> lk(sockMu_);
    s = sock_;
  }
  if (s == -1) return;

  while (running_.load(std::memory_order_acquire)) {
    int64_t now = nowMs();
    if (now - lastProbe >= 3000) {
      sendBroadcastPacket(s, discoveryPort_, reinterpret_cast<const uint8_t*>(kProbeMagic), 8);
      lastProbe = now;
    }
    if (now - lastPrune >= 2000) {
      lastPrune = now;
      std::lock_guard<std::mutex> lk(mu_);
      discovered_.erase(
          std::remove_if(discovered_.begin(), discovered_.end(),
                         [now](const DiscoveredServer& e) { return now - e.lastSeenMs > 12000; }),
          discovered_.end());
    }
    int r = pollRead(s, 250);
    if (r < 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }
    if (r > 0 && running_.load(std::memory_order_acquire)) {
      for (int burst = 0; burst < 32 && running_.load(std::memory_order_acquire); ++burst) {
        struct sockaddr_in from{};
        SockLen flen = sizeof(from);
        int n = int(::recvfrom(toSock(s), reinterpret_cast<char*>(buf), sizeof(buf), 0,
                               reinterpret_cast<struct sockaddr*>(&from), &flen));
        if (n <= 0) break;
        if (n > 8) {
          DiscoveredServer ds;
          if (decodeBeacon(buf, size_t(n), ipv4FromAddr(from), ds)) {
            std::lock_guard<std::mutex> lk(mu_);
            bool updated = false;
            size_t ipCount = 0;
            for (auto& e : discovered_) {
              if (e.ip == ds.ip) ++ipCount;
              if (e.name == ds.name && e.ip == ds.ip && e.tcpPort == ds.tcpPort) {
                e = ds;
                updated = true;
                break;
              }
            }
            if (!updated && discovered_.size() < kMaxDiscoveredServers && ipCount < kMaxServersPerIp) {
              discovered_.push_back(ds);
            }
          }
        }
      }
    }
  }
}

}  // namespace osyn
