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
constexpr size_t kMaxAdvertisedIps = 8;
constexpr size_t kMaxBoundSenders = 24;

#ifdef _WIN32
SOCKET toSock(intptr_t s) { return static_cast<SOCKET>(s); }
intptr_t fromSock(SOCKET s) { return s == INVALID_SOCKET ? -1 : static_cast<intptr_t>(s); }
void closeSock(intptr_t s) { if (s != -1) closesocket(toSock(s)); }
void setNonBlockingUdp(intptr_t s) {
  u_long mode = 1;
  ioctlsocket(toSock(s), FIONBIO, &mode);
}
int pollMultiRead(const std::vector<intptr_t>& socks, int timeoutMs, std::vector<intptr_t>& readableOut) {
  readableOut.clear();
  if (socks.empty()) return 0;
  int ms = std::max(0, timeoutMs);
  fd_set rfds;
  FD_ZERO(&rfds);
  size_t count = std::min<size_t>(socks.size(), FD_SETSIZE);
  for (size_t i = 0; i < count; ++i) {
    if (socks[i] != -1) FD_SET(toSock(socks[i]), &rfds);
  }
  struct timeval tv{ms / 1000, (ms % 1000) * 1000};
  int rc = ::select(0, &rfds, nullptr, nullptr, &tv);
  if (rc <= 0) return rc == 0 ? 0 : -1;
  for (size_t i = 0; i < count; ++i) {
    if (socks[i] != -1 && FD_ISSET(toSock(socks[i]), &rfds)) readableOut.push_back(socks[i]);
  }
  return readableOut.empty() ? 0 : 1;
}
#else
int toSock(intptr_t s) { return static_cast<int>(s); }
intptr_t fromSock(int s) { return s < 0 ? -1 : static_cast<intptr_t>(s); }
void closeSock(intptr_t s) { if (s != -1) ::close(toSock(s)); }
void setNonBlockingUdp(intptr_t s) {
  int flags = fcntl(toSock(s), F_GETFL, 0);
  if (flags >= 0) fcntl(toSock(s), F_SETFL, flags | O_NONBLOCK);
}
int pollMultiRead(const std::vector<intptr_t>& socks, int timeoutMs, std::vector<intptr_t>& readableOut) {
  readableOut.clear();
  std::vector<struct pollfd> pfds;
  pfds.reserve(socks.size());
  for (intptr_t s : socks) {
    if (s != -1) {
      struct pollfd pfd{};
      pfd.fd = toSock(s);
      pfd.events = POLLIN;
      pfds.push_back(pfd);
    }
  }
  if (pfds.empty()) return 0;

  int ms = std::max(0, timeoutMs);
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (true) {
    int rc = ::poll(pfds.data(), nfds_t(pfds.size()), ms);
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
    for (const auto& p : pfds) {
      if (p.revents & POLLIN) readableOut.push_back(fromSock(p.fd));
    }
    return readableOut.empty() ? -1 : 1;
  }
}
#endif

intptr_t createUdpListenSocket(int bindPort) {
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

intptr_t createBoundSenderSocket(const NetworkInterface& iface) {
  if (!netInit()) return -1;
  intptr_t s = fromSock(::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
  if (s == -1) return -1;
  int one = 1;
  setsockopt(toSock(s), SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&one), sizeof(one));
  if (!bindSocketToInterface(s, iface, 0, true)) {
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

bool isValidAdvertisedIpv4(const std::string& ipStr) {
  uint32_t ip = 0;
  if (!parseIPv4HostOrder(ipStr, ip)) return false;
  if (ip == 0 || ip == 0xFFFFFFFFu) return false;
  uint8_t a = uint8_t((ip >> 24) & 0xFFu);
  uint8_t b = uint8_t((ip >> 16) & 0xFFu);
  if (a == 127 || a >= 224) return false;
  if (a == 198 && (b == 18 || b == 19)) return false;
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

void pushUniqueIp(std::vector<std::string>& dst, const std::string& ip) {
  if (ip.empty()) return;
  if (std::find(dst.begin(), dst.end(), ip) == dst.end()) dst.push_back(ip);
}

}  // namespace

LanDiscovery::~LanDiscovery() { stop(); }

std::vector<uint8_t> LanDiscovery::encodeBeacon(const std::string& name, int tcpPort, bool encrypted,
                                                bool requirePairing, const std::string& fingerprint,
                                                int screenW, int screenH,
                                                const std::vector<std::string>& extraIps) {
  Writer wr;
  wr.bytes(reinterpret_cast<const uint8_t*>(kBeaconMagic), 8);
  wr.str(name);
  wr.u16(uint16_t(std::clamp(tcpPort, 0, 65535)));
  uint8_t flags = (encrypted ? 1 : 0) | (requirePairing ? 2 : 0);
  wr.u8(flags);
  wr.str(fingerprint);
  wr.u16(uint16_t(std::clamp(screenW, 0, 65535)));
  wr.u16(uint16_t(std::clamp(screenH, 0, 65535)));

  // Optional backwards-compatible multi-NIC IP extension (ignored by v0.0.5 peers).
  std::vector<std::string> cleanIps;
  for (const auto& ip : extraIps) {
    if (cleanIps.size() >= kMaxAdvertisedIps) break;
    if (isValidAdvertisedIpv4(ip)) pushUniqueIp(cleanIps, ip);
  }
  if (!cleanIps.empty()) {
    wr.u8(uint8_t(cleanIps.size()));
    for (const auto& ip : cleanIps) wr.str(ip);
  }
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
  out.allIps.clear();
  if (!srcIp.empty()) out.allIps.push_back(srcIp);
  out.tcpPort = int(port);
  out.encrypted = (flags & 1) != 0;
  out.requirePairing = (flags & 2) != 0;
  out.fingerprint = fp;
  out.screenW = int(w);
  out.screenH = int(h);
  out.lastSeenMs = nowMs();

  // Parse optional trailing advertised IPv4 list if present.
  if (r.remaining() > 0) {
    uint8_t extraCount = 0;
    if (r.u8(extraCount) && extraCount <= 16) {
      size_t limit = std::min<size_t>(extraCount, kMaxAdvertisedIps);
      for (uint8_t i = 0; i < extraCount; ++i) {
        std::string altIp;
        if (!r.str(altIp)) break;
        if (out.allIps.size() < limit + 1 && isValidAdvertisedIpv4(altIp)) {
          pushUniqueIp(out.allIps, altIp);
        }
      }
    }
  }
  return true;
}

void LanDiscovery::closeSendersLocked() {
  for (auto& snd : senders_) {
    closeSock(snd.sock);
    snd.sock = -1;
  }
  senders_.clear();
  sendersSignature_.clear();
}

void LanDiscovery::refreshSendersLocked(std::vector<std::string>* advertisedIpsOut) {
  std::vector<NetworkInterface> targets;
  if (isWildcardInterfaceSelector(bindInterfaceOrIp_)) {
    targets = listNetworkInterfaces(false);
    if (targets.empty()) {
      for (auto& ni : listNetworkInterfaces(true)) {
        if (!ni.isFakeIpTun) targets.push_back(std::move(ni));
      }
    }
  } else {
    NetworkInterface resolved;
    if (resolveNetworkInterface(bindInterfaceOrIp_, resolved, true)) {
      targets.push_back(std::move(resolved));
    } else {
      uint32_t rawIp = 0;
      if (parseIPv4HostOrder(bindInterfaceOrIp_, rawIp) && rawIp != 0) {
        NetworkInterface synth;
        synth.id = bindInterfaceOrIp_;
        synth.displayName = bindInterfaceOrIp_;
        synth.ip = bindInterfaceOrIp_;
        synth.ipHostOrder = rawIp;
        targets.push_back(std::move(synth));
      }
    }
  }
  if (targets.size() > kMaxBoundSenders) targets.resize(kMaxBoundSenders);

  if (advertisedIpsOut) {
    advertisedIpsOut->clear();
    for (const auto& t : targets) {
      if (advertisedIpsOut->size() >= kMaxAdvertisedIps) break;
      if (isValidAdvertisedIpv4(t.ip)) pushUniqueIp(*advertisedIpsOut, t.ip);
    }
  }

  std::string sig;
  for (const auto& t : targets) {
    sig += t.id + "|" + t.ip + "|" + t.broadcast + "|" + std::to_string(t.ifIndex) + ";";
  }
  if (sig == sendersSignature_) return;

  closeSendersLocked();
  sendersSignature_ = std::move(sig);
  for (const auto& t : targets) {
    intptr_t s = createBoundSenderSocket(t);
    if (s != -1) {
      senders_.push_back(BoundUdpSender{t, s});
    }
  }
}

void LanDiscovery::sendBroadcastLocked(const uint8_t* data, size_t len) {
  if (discoveryPort_ <= 0 || discoveryPort_ > 65535 || !data || len == 0) return;

  struct sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_port = htons(uint16_t(discoveryPort_));

  if (!senders_.empty()) {
    for (const auto& snd : senders_) {
      if (snd.sock == -1) continue;
      // 1. Send directed subnet broadcast out this specific NIC (handles routed/multi-subnet & VPN/bridge NICs).
      if (!snd.iface.broadcast.empty()) {
        struct in_addr inAddr{};
        if (inet_pton(AF_INET, snd.iface.broadcast.c_str(), &inAddr) == 1) {
          dst.sin_addr = inAddr;
          ::sendto(toSock(snd.sock), reinterpret_cast<const char*>(data), int(len), 0,
                   reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
        }
      }
      // 2. Also send limited broadcast 255.255.255.255 via this NIC-bound socket (crucial for direct-cable/non-default NICs).
      dst.sin_addr.s_addr = htonl(INADDR_BROADCAST);
      ::sendto(toSock(snd.sock), reinterpret_cast<const char*>(data), int(len), 0,
               reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
    }
    return;
  }

  // Only fall back to the wildcard socket when no explicit NIC restriction is configured.
  if (sock_ != -1 && isWildcardInterfaceSelector(bindInterfaceOrIp_)) {
    dst.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    ::sendto(toSock(sock_), reinterpret_cast<const char*>(data), int(len), 0,
             reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
  }
}

bool LanDiscovery::startServerBeacon(int discoveryPort, const std::string& serverName, int tcpPort,
                                     bool encrypted, bool requirePairing, const std::string& fingerprint,
                                     int screenW, int screenH,
                                     const std::string& bindInterfaceOrIp) {
  stop();
  if (discoveryPort <= 0 || discoveryPort > 65535) return false;
  discoveryPort_ = discoveryPort;
  isServer_ = true;
  bindInterfaceOrIp_ = bindInterfaceOrIp;
  serverName_ = serverName;
  tcpPort_ = tcpPort;
  encrypted_ = encrypted;
  requirePairing_ = requirePairing;
  fingerprint_ = fingerprint;
  screenW_ = screenW;
  screenH_ = screenH;

  intptr_t s = createUdpListenSocket(discoveryPort_);
  if (s == -1) {
    s = createUdpListenSocket(0);
    if (s == -1) return false;
  }
  {
    std::lock_guard<std::mutex> lk(sockMu_);
    sock_ = s;
    refreshSendersLocked(nullptr);
  }
  running_.store(true, std::memory_order_release);
  thread_ = std::thread(&LanDiscovery::beaconLoop, this);
  return true;
}

bool LanDiscovery::startClientBrowser(int discoveryPort, const std::string& bindInterfaceOrIp) {
  stop();
  if (discoveryPort <= 0 || discoveryPort > 65535) return false;
  discoveryPort_ = discoveryPort;
  isServer_ = false;
  bindInterfaceOrIp_ = bindInterfaceOrIp;
  intptr_t s = createUdpListenSocket(discoveryPort_);
  if (s == -1) {
    s = createUdpListenSocket(0);
    if (s == -1) return false;
  }
  {
    std::lock_guard<std::mutex> lk(sockMu_);
    sock_ = s;
    refreshSendersLocked(nullptr);
  }
  running_.store(true, std::memory_order_release);
  thread_ = std::thread(&LanDiscovery::browserLoop, this);
  return true;
}

void LanDiscovery::sendProbeNow() {
  if (!running_.load(std::memory_order_acquire) || isServer_) return;
  std::lock_guard<std::mutex> lk(sockMu_);
  if (sock_ == -1 || !running_.load(std::memory_order_acquire)) return;
  sendBroadcastLocked(reinterpret_cast<const uint8_t*>(kProbeMagic), 8);
}

void LanDiscovery::stop() {
  running_.store(false, std::memory_order_release);
  // Join worker BEFORE closing any sockets to eliminate FD-reuse race conditions.
  if (thread_.joinable()) thread_.join();
  {
    std::lock_guard<std::mutex> lk(sockMu_);
    closeSendersLocked();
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
  std::vector<DiscoveredServer> out;
  {
    std::lock_guard<std::mutex> lk(mu_);
    for (const auto& s : discovered_) {
      if (now - s.lastSeenMs <= 12000) out.push_back(s);
    }
  }
  if (out.empty()) return out;

  auto localIfaces = listNetworkInterfaces(true);
  // Merge allIps across entries representing the same server instance (matching fingerprint + port, or name + port).
  for (size_t i = 0; i < out.size(); ++i) {
    pushUniqueIp(out[i].allIps, out[i].ip);
    for (size_t j = 0; j < out.size(); ++j) {
      if (i == j || out[i].tcpPort != out[j].tcpPort) continue;
      bool sameServer = (!out[i].fingerprint.empty() && out[i].fingerprint == out[j].fingerprint) ||
                        (out[i].fingerprint.empty() && out[j].fingerprint.empty() && out[i].name == out[j].name);
      if (sameServer) {
        pushUniqueIp(out[i].allIps, out[j].ip);
        for (const auto& alt : out[j].allIps) pushUniqueIp(out[i].allIps, alt);
      }
    }
    // Keep primary `ip` first, rank remaining alternate IPs by local subnet affinity.
    if (out[i].allIps.size() > 1) {
      const std::string primary = out[i].ip;
      std::sort(out[i].allIps.begin(), out[i].allIps.end(), [&](const std::string& a, const std::string& b) {
        if (a == primary) return true;
        if (b == primary) return false;
        int ra = rankAddressAgainstLocalInterfaces(a, localIfaces);
        int rb = rankAddressAgainstLocalInterfaces(b, localIfaces);
        if (ra != rb) return ra > rb;
        return a < b;
      });
    }
  }

  // Sort discovered endpoints so same-subnet wired NICs appear first deterministically.
  std::sort(out.begin(), out.end(), [&](const DiscoveredServer& a, const DiscoveredServer& b) {
    int ra = rankAddressAgainstLocalInterfaces(a.ip, localIfaces);
    int rb = rankAddressAgainstLocalInterfaces(b.ip, localIfaces);
    if (ra != rb) return ra > rb;
    if (a.name != b.name) return a.name < b.name;
    if (a.ip != b.ip) return a.ip < b.ip;
    return a.tcpPort < b.tcpPort;
  });
  return out;
}

void LanDiscovery::beaconLoop() {
  std::vector<std::string> lastAdvIps;
  std::vector<uint8_t> pkt = encodeBeacon(serverName_, tcpPort_, encrypted_, requirePairing_,
                                          fingerprint_, screenW_, screenH_);
  int64_t lastBcast = 0;
  int64_t rateWindowStart = nowMs();
  int globalReplies = 0;
  std::map<uint32_t, int64_t> lastReplyPerIp;
  uint8_t buf[512];

  intptr_t listenSock = -1;
  {
    std::lock_guard<std::mutex> lk(sockMu_);
    listenSock = sock_;
  }
  if (listenSock == -1) return;

  const bool restrictedBind = !isWildcardInterfaceSelector(bindInterfaceOrIp_);
  std::vector<intptr_t> pollList{listenSock};
  std::vector<intptr_t> readable;

  while (running_.load(std::memory_order_acquire)) {
    int64_t now = nowMs();
    if (now - lastBcast >= 2000) {
      std::lock_guard<std::mutex> lk(sockMu_);
      if (!running_.load(std::memory_order_acquire)) break;
      std::vector<std::string> advIps;
      refreshSendersLocked(&advIps);
      if (advIps != lastAdvIps) {
        lastAdvIps = advIps;
        pkt = encodeBeacon(serverName_, tcpPort_, encrypted_, requirePairing_,
                           fingerprint_, screenW_, screenH_, advIps);
      }
      sendBroadcastLocked(pkt.data(), pkt.size());
      lastBcast = now;
    }

    int r = pollMultiRead(pollList, 250, readable);
    if (r < 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }
    if (r > 0 && running_.load(std::memory_order_acquire)) {
      for (int burst = 0; burst < 16 && running_.load(std::memory_order_acquire); ++burst) {
        struct sockaddr_in from{};
        SockLen flen = sizeof(from);
        int n = int(::recvfrom(toSock(listenSock), reinterpret_cast<char*>(buf), sizeof(buf), 0,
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
            std::string fromIpStr = ipv4FromAddr(from);
            std::lock_guard<std::mutex> lk(sockMu_);
            intptr_t replySock = -1;
            if (restrictedBind) {
              // Only reply from the strictly bound interface when reachable on its subnet.
              if (!senders_.empty() && senders_[0].sock != -1) {
                const auto& bi = senders_[0].iface;
                bool okPeer = (bi.maskHostOrder == 0) || bi.isPointToPoint ||
                              (fromIpStr == bi.ip) || isSameSubnet(fromIpStr, bi);
                if (okPeer) replySock = senders_[0].sock;
              }
            } else {
              // Prefer replying via the NIC sharing the client's subnet so source IP matches cleanly.
              for (const auto& snd : senders_) {
                if (snd.sock != -1 && (fromIpStr == snd.iface.ip || isSameSubnet(fromIpStr, snd.iface))) {
                  replySock = snd.sock;
                  break;
                }
              }
              if (replySock == -1) replySock = listenSock;
            }
            if (replySock != -1) {
              lastReplyPerIp[srcIp] = now;
              ++globalReplies;
              ::sendto(toSock(replySock), reinterpret_cast<const char*>(pkt.data()), int(pkt.size()), 0,
                       reinterpret_cast<struct sockaddr*>(&from), flen);
            }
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

  intptr_t listenSock = -1;
  {
    std::lock_guard<std::mutex> lk(sockMu_);
    listenSock = sock_;
  }
  if (listenSock == -1) return;

  std::vector<intptr_t> pollList;
  std::vector<intptr_t> readable;

  while (running_.load(std::memory_order_acquire)) {
    int64_t now = nowMs();
    if (now - lastProbe >= 3000) {
      std::lock_guard<std::mutex> lk(sockMu_);
      if (!running_.load(std::memory_order_acquire)) break;
      refreshSendersLocked(nullptr);
      sendBroadcastLocked(reinterpret_cast<const uint8_t*>(kProbeMagic), 8);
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

    // Poll BOTH the main broadcast listener AND every per-NIC sender socket (which receives unicast replies).
    pollList.clear();
    {
      std::lock_guard<std::mutex> lk(sockMu_);
      if (sock_ != -1) pollList.push_back(sock_);
      for (const auto& snd : senders_) {
        if (snd.sock != -1) pollList.push_back(snd.sock);
      }
    }

    int r = pollMultiRead(pollList, 250, readable);
    if (r < 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }
    if (r > 0 && running_.load(std::memory_order_acquire)) {
      for (intptr_t rs : readable) {
        for (int burst = 0; burst < 32 && running_.load(std::memory_order_acquire); ++burst) {
          struct sockaddr_in from{};
          SockLen flen = sizeof(from);
          int n = int(::recvfrom(toSock(rs), reinterpret_cast<char*>(buf), sizeof(buf), 0,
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
}

}  // namespace osyn
