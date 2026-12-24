#include "Net.h"
#include "Crypto.h"
#include "Logger.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
using SockLen = int;
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using SockLen = socklen_t;
#endif

namespace osyn {

namespace {

constexpr size_t kMaxQueuedFrames = 1024;
constexpr size_t kBulkHighWaterBytes = 2 * 1024 * 1024;  // 2 MB bounded window for streaming backpressure
constexpr size_t kMaxBulkBytes = 32 * 1024 * 1024;       // Hard cap for legacy non-blocking sendBulkFrame
constexpr size_t kMaxIoChunk = 1024 * 1024;              // Prevent size_t -> int truncation on Win32/POSIX

#ifndef _WIN32
std::string toLowerAscii(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool isVirtualOrIgnoredIfaceName(const std::string& name) {
  std::string l = toLowerAscii(name);
  const char* prefixes[] = {
      "lo", "utun", "tun", "tap", "ppp", "awdl", "llw", "bridge", "vmnet", "vnic",
      "vbox", "docker", "br-", "veth", "virbr", "wg", "tailscale", "zt", "anpi", "ap",
      "gif", "stf", "ipsec", "feth", "pktap", "xhc",
  };
  for (const char* p : prefixes) {
    if (l.rfind(p, 0) == 0) return true;
  }
  return false;
}
#endif

std::string ipv4ToString(uint32_t hostOrderIp) {
  char buf[32] = {};
  std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                (hostOrderIp >> 24) & 0xFFu, (hostOrderIp >> 16) & 0xFFu,
                (hostOrderIp >> 8) & 0xFFu, hostOrderIp & 0xFFu);
  return buf;
}

std::string sockaddrToString(const struct sockaddr* sa) {
  if (!sa) return "";
  char buf[INET6_ADDRSTRLEN] = {};
  if (sa->sa_family == AF_INET) {
    auto* sin = reinterpret_cast<const struct sockaddr_in*>(sa);
    return ipv4ToString(ntohl(sin->sin_addr.s_addr));
  }
  if (sa->sa_family == AF_INET6) {
    auto* sin6 = reinterpret_cast<const struct sockaddr_in6*>(sa);
    if (inet_ntop(AF_INET6, &sin6->sin6_addr, buf, sizeof(buf))) {
      std::string s(buf);
      if (s.rfind("::ffff:", 0) == 0 && s.find('.') != std::string::npos) {
        return s.substr(7);
      }
      return s;
    }
  }
  return "";
}

#ifdef _WIN32
SOCKET toNative(intptr_t s) { return static_cast<SOCKET>(s); }
intptr_t fromNative(SOCKET s) { return s == INVALID_SOCKET ? -1 : static_cast<intptr_t>(s); }
void closeNative(intptr_t s) {
  if (s != -1) closesocket(toNative(s));
}
void shutdownNative(intptr_t s) {
  if (s != -1) ::shutdown(toNative(s), SD_BOTH);
}
void setNonBlocking(intptr_t s, bool nb) {
  u_long mode = nb ? 1 : 0;
  ioctlsocket(toNative(s), FIONBIO, &mode);
}
void configureDataSocket(intptr_t s) {
  int one = 1;
  setsockopt(toNative(s), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one));
  setsockopt(toNative(s), SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&one), sizeof(one));
  DWORD sndMs = 5000;
  setsockopt(toNative(s), SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&sndMs), sizeof(sndMs));
}
int waitReadable(intptr_t s, int timeoutMs) {
  int ms = std::max(0, timeoutMs);
  fd_set rfds;
  FD_ZERO(&rfds);
  FD_SET(toNative(s), &rfds);
  struct timeval tv;
  tv.tv_sec = ms / 1000;
  tv.tv_usec = (ms % 1000) * 1000;
  int rc = ::select(0, &rfds, nullptr, nullptr, &tv);
  if (rc == SOCKET_ERROR) return -1;
  return rc > 0 ? 1 : 0;
}
int waitConnectable(intptr_t s, int timeoutMs) {
  int ms = std::max(0, timeoutMs);
  fd_set wfds, efds;
  FD_ZERO(&wfds);
  FD_ZERO(&efds);
  FD_SET(toNative(s), &wfds);
  FD_SET(toNative(s), &efds);
  struct timeval tv;
  tv.tv_sec = ms / 1000;
  tv.tv_usec = (ms % 1000) * 1000;
  int rc = ::select(0, nullptr, &wfds, &efds, &tv);
  if (rc == SOCKET_ERROR) return -1;
  if (rc == 0) return 0;
  if (FD_ISSET(toNative(s), &efds)) return -1;
  return 1;
}
#else
int toNative(intptr_t s) { return static_cast<int>(s); }
intptr_t fromNative(int s) { return s < 0 ? -1 : static_cast<intptr_t>(s); }
void closeNative(intptr_t s) {
  if (s != -1) ::close(toNative(s));
}
void shutdownNative(intptr_t s) {
  if (s != -1) ::shutdown(toNative(s), SHUT_RDWR);
}
void setNonBlocking(intptr_t s, bool nb) {
  int flags = fcntl(toNative(s), F_GETFL, 0);
  if (flags < 0) return;
  if (nb) flags |= O_NONBLOCK;
  else flags &= ~O_NONBLOCK;
  fcntl(toNative(s), F_SETFL, flags);
}
void configureDataSocket(intptr_t s) {
  int one = 1;
  setsockopt(toNative(s), IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  setsockopt(toNative(s), SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
  setsockopt(toNative(s), SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
  struct timeval tv;
  tv.tv_sec = 5;
  tv.tv_usec = 0;
  setsockopt(toNative(s), SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}
int waitReadable(intptr_t s, int timeoutMs) {
  int ms = std::max(0, timeoutMs);
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (true) {
    struct pollfd pfd{};
    pfd.fd = toNative(s);
    pfd.events = POLLIN;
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
    if (pfd.revents & POLLNVAL) return -1;
    return 1;
  }
}
int waitConnectable(intptr_t s, int timeoutMs) {
  int ms = std::max(0, timeoutMs);
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (true) {
    struct pollfd pfd{};
    pfd.fd = toNative(s);
    pfd.events = POLLOUT;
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
    if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) return -1;
    return 1;
  }
}
#endif

}  // namespace

bool netInit() {
#ifdef _WIN32
  static std::mutex initMu;
  static bool initialized = false;
  std::lock_guard<std::mutex> lk(initMu);
  if (initialized) return true;
  WSADATA wsa{};
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
  initialized = true;
  return true;
#else
  std::signal(SIGPIPE, SIG_IGN);
  return true;
#endif
}

std::vector<std::string> localIPv4Addresses() {
  std::vector<std::string> primaryLan, secondaryLan, other;
  auto classify = [&](uint32_t ip, const std::string& s, bool preferredPhysical) {
    uint8_t a = uint8_t((ip >> 24) & 0xFF);
    uint8_t b = uint8_t((ip >> 16) & 0xFF);
    if (a == 127 || ip == 0) return;
    if (a == 169 && b == 254) return;  // APIPA link-local
    if (a == 198 && (b == 18 || b == 19)) return;  // RFC 2544 / common VPN fake-IP TUN
    if (a == 100 && b >= 64 && b <= 127) return;   // CGNAT / Tailscale
    bool isLan = (a == 192 && b == 168) || (a == 10) || (a == 172 && b >= 16 && b <= 31);
    auto& dst = isLan ? (preferredPhysical ? primaryLan : secondaryLan) : other;
    if (std::find(primaryLan.begin(), primaryLan.end(), s) != primaryLan.end()) return;
    if (std::find(secondaryLan.begin(), secondaryLan.end(), s) != secondaryLan.end()) return;
    if (std::find(other.begin(), other.end(), s) != other.end()) return;
    dst.push_back(s);
  };
#ifdef _WIN32
  netInit();
  ULONG bufLen = 16 * 1024;
  std::vector<uint8_t> buf(bufLen);
  ULONG rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                  nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &bufLen);
  if (rc == ERROR_BUFFER_OVERFLOW) {
    buf.resize(bufLen);
    rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                              nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &bufLen);
  }
  if (rc == NO_ERROR) {
    auto isVirtualDesc = [](const wchar_t* w) -> bool {
      if (!w) return false;
      std::string s;
      for (; *w; ++w) s.push_back((*w < 128) ? char(std::tolower(static_cast<unsigned char>(*w))) : ' ');
      const char* bad[] = {"virtual", "vmware", "vbox", "hyper-v", "wsl", "docker", "tap-", "tun",
                           "wireguard", "tailscale", "zerotier", "loopback", "bluetooth", "npcap", "miniport"};
      for (const char* k : bad) if (s.find(k) != std::string::npos) return true;
      return false;
    };
    for (auto* a = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()); a; a = a->Next) {
      if (a->OperStatus != IfOperStatusUp) continue;
      if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->IfType == IF_TYPE_TUNNEL) continue;
      bool virt = isVirtualDesc(a->Description) || isVirtualDesc(a->FriendlyName);
      bool phys = !virt && (a->IfType == IF_TYPE_ETHERNET_CSMACD || a->IfType == IF_TYPE_IEEE80211);
      for (auto* ua = a->FirstUnicastAddress; ua; ua = ua->Next) {
        if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET) continue;
        auto* sin = reinterpret_cast<struct sockaddr_in*>(ua->Address.lpSockaddr);
        uint32_t ip = ntohl(sin->sin_addr.s_addr);
        if (!virt) classify(ip, ipv4ToString(ip), phys);
      }
    }
  }
  if (primaryLan.empty() && secondaryLan.empty() && other.empty()) {
    char host[256] = {};
    if (gethostname(host, sizeof(host) - 1) == 0) {
      struct addrinfo hints{};
      hints.ai_family = AF_INET;
      hints.ai_socktype = SOCK_STREAM;
      struct addrinfo* res = nullptr;
      if (getaddrinfo(host, nullptr, &hints, &res) == 0) {
        for (auto* ai = res; ai; ai = ai->ai_next) {
          auto* sin = reinterpret_cast<struct sockaddr_in*>(ai->ai_addr);
          uint32_t ip = ntohl(sin->sin_addr.s_addr);
          classify(ip, ipv4ToString(ip), true);
        }
        freeaddrinfo(res);
      }
    }
  }
#else
  struct ifaddrs* ifas = nullptr;
  if (getifaddrs(&ifas) == 0) {
    for (auto* ifa = ifas; ifa; ifa = ifa->ifa_next) {
      if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
      if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK)) continue;
      if (ifa->ifa_flags & IFF_POINTOPOINT) continue;
      std::string ifName = ifa->ifa_name ? ifa->ifa_name : "";
      if (isVirtualOrIgnoredIfaceName(ifName)) continue;
      auto* sin = reinterpret_cast<struct sockaddr_in*>(ifa->ifa_addr);
      uint32_t ip = ntohl(sin->sin_addr.s_addr);
      bool preferred = (ifName.rfind("en", 0) == 0 || ifName.rfind("eth", 0) == 0 ||
                        ifName.rfind("wl", 0) == 0);
      classify(ip, ipv4ToString(ip), preferred);
    }
    freeifaddrs(ifas);
  }
#endif
  primaryLan.insert(primaryLan.end(), secondaryLan.begin(), secondaryLan.end());
  primaryLan.insert(primaryLan.end(), other.begin(), other.end());
  return primaryLan;
}

std::vector<std::string> localBroadcastAddresses() {
  std::vector<std::string> out;
  auto pushUnique = [&](uint32_t bcast) {
    if (bcast == 0 || bcast == 0xFFFFFFFFu || ((bcast >> 24) & 0xFFu) == 127u) return;
    std::string s = ipv4ToString(bcast);
    if (std::find(out.begin(), out.end(), s) == out.end()) out.push_back(std::move(s));
  };
#ifdef _WIN32
  netInit();
  ULONG bufLen = 16 * 1024;
  std::vector<uint8_t> buf(bufLen);
  ULONG rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                  nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &bufLen);
  if (rc == ERROR_BUFFER_OVERFLOW) {
    buf.resize(bufLen);
    rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                              nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &bufLen);
  }
  if (rc == NO_ERROR) {
    for (auto* a = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()); a; a = a->Next) {
      if (a->OperStatus != IfOperStatusUp) continue;
      if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->IfType == IF_TYPE_TUNNEL) continue;
      for (auto* ua = a->FirstUnicastAddress; ua; ua = ua->Next) {
        if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET) continue;
        auto* sin = reinterpret_cast<struct sockaddr_in*>(ua->Address.lpSockaddr);
        uint32_t ip = ntohl(sin->sin_addr.s_addr);
        uint8_t aOct = uint8_t((ip >> 24) & 0xFFu);
        uint8_t bOct = uint8_t((ip >> 16) & 0xFFu);
        if (aOct == 127 || (aOct == 169 && bOct == 254)) continue;
        uint8_t prefix = ua->OnLinkPrefixLength;
        if (prefix == 0 || prefix >= 31) continue;
        uint32_t mask = (prefix == 32) ? 0xFFFFFFFFu : (~0u << (32 - prefix));
        pushUnique((ip & mask) | ~mask);
      }
    }
  }
#else
  struct ifaddrs* ifas = nullptr;
  if (getifaddrs(&ifas) == 0) {
    for (auto* ifa = ifas; ifa; ifa = ifa->ifa_next) {
      if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
      if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK) || (ifa->ifa_flags & IFF_POINTOPOINT)) continue;
      if (!(ifa->ifa_flags & IFF_BROADCAST)) continue;
      std::string ifName = ifa->ifa_name ? ifa->ifa_name : "";
      if (isVirtualOrIgnoredIfaceName(ifName)) continue;
      auto* sin = reinterpret_cast<struct sockaddr_in*>(ifa->ifa_addr);
      uint32_t ip = ntohl(sin->sin_addr.s_addr);
      uint8_t aOct = uint8_t((ip >> 24) & 0xFFu);
      uint8_t bOct = uint8_t((ip >> 16) & 0xFFu);
      if (aOct == 127 || (aOct == 169 && bOct == 254)) continue;
      if (ifa->ifa_broadaddr && ifa->ifa_broadaddr->sa_family == AF_INET) {
        auto* bsin = reinterpret_cast<struct sockaddr_in*>(ifa->ifa_broadaddr);
        pushUnique(ntohl(bsin->sin_addr.s_addr));
      } else if (ifa->ifa_netmask && ifa->ifa_netmask->sa_family == AF_INET) {
        auto* nsin = reinterpret_cast<struct sockaddr_in*>(ifa->ifa_netmask);
        uint32_t mask = ntohl(nsin->sin_addr.s_addr);
        if (mask != 0 && mask != 0xFFFFFFFFu) pushUnique((ip & mask) | ~mask);
      }
    }
    freeifaddrs(ifas);
  }
#endif
  return out;
}

TcpConnection::TcpConnection(intptr_t sock, int boundPort, bool startWriter, std::string peerAddr)
    : sock_(sock), boundPort_(boundPort), peerAddr_(std::move(peerAddr)) {
  if (startWriter) {
    sendThread_ = std::thread(&TcpConnection::sendLoop, this);
  }
}

TcpConnection::~TcpConnection() {
  close();
  if (sendThread_.joinable()) sendThread_.join();
  closeNative(sock_);
  sock_ = -1;
}

bool TcpConnection::installCipher(std::unique_ptr<TransportCipher> cipher) {
  if (!cipher) return false;
  std::lock_guard<std::mutex> lk(sendMu_);
  if (cipher_ != nullptr) return false;
  cipher_ = std::move(cipher);
  encrypted_.store(true, std::memory_order_release);
  return true;
}

void TcpConnection::close() {
  bool wasClosed = closed_.exchange(true, std::memory_order_acq_rel);
  if (!wasClosed) {
    std::lock_guard<std::mutex> lk(sockMu_);
    shutdownNative(sock_);
  }
  // Synchronize with sendMu_ so sendLoop() cannot miss the wakeup between checking
  // its predicate and sleeping on sendCv_.wait().
  {
    std::lock_guard<std::mutex> lk(sendMu_);
  }
  sendCv_.notify_all();
  bulkSpaceCv_.notify_all();
}

void TcpConnection::sendByeAndClose(const std::string& reason) {
  if (!isOpen()) return;
  {
    std::lock_guard<std::mutex> lk(sendMu_);
    if (!closed_.load(std::memory_order_acquire)) {
      std::vector<uint8_t> buf;
      if (encodeFrame(MsgType::Bye, payloadBye(reason), buf)) {
        sendQueue_.push_back(OutItem{MsgType::Bye, std::move(buf)});
      }
      // Drop pending bulk chunks so they are never sent after Bye.
      bulkQueue_.clear();
      bulkBytes_ = 0;
      drainOnClose_ = true;
    }
  }
  bulkSpaceCv_.notify_all();
  sendCv_.notify_all();
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(80);
  while (std::chrono::steady_clock::now() < deadline) {
    {
      std::lock_guard<std::mutex> lk(sendMu_);
      if ((sendQueue_.empty() && !sending_) || closed_.load(std::memory_order_acquire)) break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  close();
}

std::shared_ptr<TcpConnection> TcpConnection::connectTo(const std::string& host, int port, std::string& err,
                                                        int timeoutMs, const std::atomic<bool>* cancel) {
  if (!netInit()) {
    err = "network init failed";
    return nullptr;
  }
  if (port <= 0 || port > 65535) {
    err = "invalid port: " + std::to_string(port);
    return nullptr;
  }
  struct addrinfo hints{};
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_family = AF_UNSPEC;
  struct addrinfo* res = nullptr;
  std::string ps = std::to_string(port);
  if (getaddrinfo(host.c_str(), ps.c_str(), &hints, &res) != 0) {
    err = "getaddrinfo failed for " + host;
    return nullptr;
  }

  std::vector<struct addrinfo*> addrs;
  for (auto* ai = res; ai; ai = ai->ai_next) if (ai->ai_family == AF_INET) addrs.push_back(ai);
  for (auto* ai = res; ai; ai = ai->ai_next) if (ai->ai_family != AF_INET) addrs.push_back(ai);

  auto overallDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(timeoutMs, 100));
  intptr_t sock = -1;
  std::string peerIp = host;
  for (auto* ai : addrs) {
    if (cancel && !cancel->load(std::memory_order_acquire)) break;
    if (std::chrono::steady_clock::now() >= overallDeadline) break;
    intptr_t s = fromNative(::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol));
    if (s == -1) continue;
    setNonBlocking(s, true);
    int rc = ::connect(toNative(s), ai->ai_addr, SockLen(ai->ai_addrlen));
    bool connected = (rc == 0);
    if (!connected) {
#ifdef _WIN32
      int werr = WSAGetLastError();
      bool inProgress = (werr == WSAEWOULDBLOCK || werr == WSAEINPROGRESS);
#else
      bool inProgress = (errno == EINPROGRESS);
#endif
      if (inProgress) {
        while (true) {
          if (cancel && !cancel->load(std::memory_order_acquire)) break;
          auto now = std::chrono::steady_clock::now();
          if (now >= overallDeadline) break;
          int remMs = int(std::chrono::duration_cast<std::chrono::milliseconds>(overallDeadline - now).count());
          int slice = std::min(std::max(remMs, 1), 100);
          int w = waitConnectable(s, slice);
          if (w < 0) break;
          if (w > 0) {
            int soErr = 0;
            SockLen len = sizeof(soErr);
            if (getsockopt(toNative(s), SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &len) == 0 && soErr == 0) {
              connected = true;
            }
            break;
          }
        }
      }
    }
    if (connected) {
      setNonBlocking(s, false);
      configureDataSocket(s);
      std::string sAddr = sockaddrToString(ai->ai_addr);
      if (!sAddr.empty()) peerIp = sAddr;
      sock = s;
      break;
    }
    closeNative(s);
  }
  freeaddrinfo(res);
  if (sock == -1) {
    err = "connect to " + host + ":" + ps + " failed";
    return nullptr;
  }
  return std::shared_ptr<TcpConnection>(new TcpConnection(sock, port, true, peerIp));
}

std::shared_ptr<TcpConnection> TcpConnection::listenOn(const std::string& host, int port, std::string& err) {
  if (!netInit()) {
    err = "network init failed";
    return nullptr;
  }
  if (port < 0 || port > 65535) {
    err = "invalid listen port: " + std::to_string(port);
    return nullptr;
  }
  struct addrinfo hints{};
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_flags = AI_PASSIVE;
  std::string ps = std::to_string(port);

  const char* node = nullptr;
  if (host.empty() || host == "0.0.0.0") {
    hints.ai_family = AF_INET;
    node = "0.0.0.0";
  } else if (host == "::") {
    hints.ai_family = AF_INET6;
    node = "::";
  } else {
    hints.ai_family = AF_UNSPEC;
    node = host.c_str();
  }

  struct addrinfo* res = nullptr;
  if (getaddrinfo(node, ps.c_str(), &hints, &res) != 0) {
    err = "getaddrinfo(listen) failed for " + host;
    return nullptr;
  }

  std::vector<struct addrinfo*> addrs;
  for (auto* ai = res; ai; ai = ai->ai_next) if (ai->ai_family == AF_INET) addrs.push_back(ai);
  for (auto* ai = res; ai; ai = ai->ai_next) if (ai->ai_family != AF_INET) addrs.push_back(ai);

  intptr_t sock = -1;
  for (auto* ai : addrs) {
    intptr_t s = fromNative(::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol));
    if (s == -1) continue;
    int one = 1;
#ifdef _WIN32
    // Prevent local port hijacking by unprivileged processes on Windows.
    setsockopt(toNative(s), SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&one), sizeof(one));
#else
    setsockopt(toNative(s), SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#endif
    if (ai->ai_family == AF_INET6 && host == "::") {
      int zero = 0;
      setsockopt(toNative(s), IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&zero), sizeof(zero));
    }
    if (::bind(toNative(s), ai->ai_addr, SockLen(ai->ai_addrlen)) == 0 && ::listen(toNative(s), 16) == 0) {
      // Non-blocking listen socket avoids blocking forever if a client RSTs between poll() and accept().
      setNonBlocking(s, true);
      sock = s;
      break;
    }
    closeNative(s);
  }
  freeaddrinfo(res);
  if (sock == -1) {
    err = "listen on " + host + ":" + ps + " failed";
    return nullptr;
  }

  struct sockaddr_storage ss{};
  SockLen sl = SockLen(sizeof(ss));
  int actual = port;
  if (getsockname(toNative(sock), reinterpret_cast<struct sockaddr*>(&ss), &sl) == 0) {
    if (ss.ss_family == AF_INET) actual = ntohs(reinterpret_cast<struct sockaddr_in*>(&ss)->sin_port);
    else if (ss.ss_family == AF_INET6) actual = ntohs(reinterpret_cast<struct sockaddr_in6*>(&ss)->sin6_port);
  }
  return std::shared_ptr<TcpConnection>(new TcpConnection(sock, actual, false));
}

std::shared_ptr<TcpConnection> TcpConnection::acceptNext(int timeoutMs, bool& failed) {
  failed = false;
  if (closed_.load(std::memory_order_acquire) || sock_ == -1) return nullptr;

  int w = waitReadable(sock_, timeoutMs);
  if (closed_.load(std::memory_order_acquire)) return nullptr;
  if (w == 0) return nullptr;
  if (w < 0) { failed = true; return nullptr; }

  struct sockaddr_storage ss{};
  SockLen sl = SockLen(sizeof(ss));
  intptr_t csock = fromNative(::accept(toNative(sock_), reinterpret_cast<struct sockaddr*>(&ss), &sl));
  if (csock == -1) {
    if (!closed_.load(std::memory_order_acquire)) {
#ifdef _WIN32
      int e = WSAGetLastError();
      if (e != WSAEWOULDBLOCK && e != WSAEINTR && e != WSAECONNRESET) failed = true;
#else
      if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR && errno != ECONNABORTED) failed = true;
#endif
    }
    return nullptr;
  }
  // Explicitly clear O_NONBLOCK on accepted sockets (inherited from listen socket on macOS/BSD).
  setNonBlocking(csock, false);
  configureDataSocket(csock);
  std::string peer = sockaddrToString(reinterpret_cast<const struct sockaddr*>(&ss));
  return std::shared_ptr<TcpConnection>(new TcpConnection(csock, boundPort_, true, peer));
}

bool TcpConnection::sendRawBytes(const uint8_t* data, size_t len) {
  return sendAllRaw(data, len);
}

int TcpConnection::recvRawSome(uint8_t* buf, size_t cap, bool& timedOut, int timeoutMs) {
  timedOut = false;
  if (closed_.load(std::memory_order_acquire) || sock_ == -1 || !buf || cap == 0) return 0;

  int w = waitReadable(sock_, timeoutMs);
  if (closed_.load(std::memory_order_acquire)) return 0;
  if (w == 0) { timedOut = true; return -1; }
  if (w < 0) return -1;

  size_t req = std::min(cap, kMaxIoChunk);
  while (true) {
#ifdef _WIN32
    int n = ::recv(toNative(sock_), reinterpret_cast<char*>(buf), int(req), 0);
    if (n < 0) {
      int e = WSAGetLastError();
      if (e == WSAEINTR) continue;
      if (e == WSAETIMEDOUT || e == WSAEWOULDBLOCK) { timedOut = true; return -1; }
      return -1;
    }
    return n;
#else
    ssize_t n = ::recv(toNative(sock_), buf, req, 0);
    if (n < 0) {
      if (errno == EINTR) continue;
      if (errno == EAGAIN || errno == EWOULDBLOCK) { timedOut = true; return -1; }
      return -1;
    }
    return int(n);
#endif
  }
}

bool TcpConnection::recvRawExact(uint8_t* buf, size_t len, int timeoutMs, const std::atomic<bool>* keepGoing) {
  size_t got = 0;
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(timeoutMs, 1));
  while (got < len) {
    if (closed_.load(std::memory_order_acquire)) return false;
    if (keepGoing && !keepGoing->load(std::memory_order_acquire)) return false;
    auto now = std::chrono::steady_clock::now();
    if (now >= deadline) return false;
    int remMs = int(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
    bool timedOut = false;
    int n = recvRawSome(buf + got, len - got, timedOut, std::min(std::max(remMs, 1), 200));
    if (timedOut) continue;
    if (n <= 0) return false;
    got += size_t(n);
  }
  return true;
}

bool TcpConnection::sendFrame(MsgType type, const std::vector<uint8_t>& payload) {
  if (closed_.load(std::memory_order_acquire) || sock_ == -1) return false;
  std::vector<uint8_t> buf;
  buf.reserve(12 + payload.size());
  if (!encodeFrame(type, payload, buf)) return false;

  bool stalled = false;
  {
    std::lock_guard<std::mutex> lk(sendMu_);
    if (closed_.load(std::memory_order_acquire) || drainOnClose_) return false;
    if (type == MsgType::MouseMove && !sendQueue_.empty() && sendQueue_.back().type == MsgType::MouseMove) {
      sendQueue_.back().bytes = std::move(buf);
    } else {
      if (sendQueue_.size() >= kMaxQueuedFrames) {
        stalled = true;
      } else {
        sendQueue_.push_back(OutItem{type, std::move(buf)});
      }
    }
  }
  if (stalled) {
    OSYN_LOGW("outbound queue full (stalled peer), closing connection");
    close();
    return false;
  }
  sendCv_.notify_one();
  return true;
}

bool TcpConnection::sendBulkFrame(MsgType type, const std::vector<uint8_t>& payload) {
  if (closed_.load(std::memory_order_acquire) || sock_ == -1) return false;
  std::vector<uint8_t> buf;
  buf.reserve(12 + payload.size());
  if (!encodeFrame(type, payload, buf)) return false;
  {
    std::lock_guard<std::mutex> lk(sendMu_);
    if (closed_.load(std::memory_order_acquire) || drainOnClose_) return false;
    if (bulkBytes_ + buf.size() > kMaxBulkBytes) return false;
    bulkBytes_ += buf.size();
    bulkQueue_.push_back(OutItem{type, std::move(buf)});
  }
  sendCv_.notify_one();
  return true;
}

bool TcpConnection::sendBulkFrameBlocking(MsgType type, const std::vector<uint8_t>& payload,
                                          const std::atomic<bool>* keepGoing) {
  if (closed_.load(std::memory_order_acquire) || sock_ == -1) return false;
  std::vector<uint8_t> buf;
  buf.reserve(12 + payload.size());
  if (!encodeFrame(type, payload, buf)) return false;
  {
    std::unique_lock<std::mutex> lk(sendMu_);
    while (bulkBytes_ >= kBulkHighWaterBytes && !closed_.load(std::memory_order_acquire) && !drainOnClose_) {
      if (keepGoing && !keepGoing->load(std::memory_order_acquire)) return false;
      bulkSpaceCv_.wait_for(lk, std::chrono::milliseconds(50));
    }
    if (closed_.load(std::memory_order_acquire) || drainOnClose_) return false;
    if (keepGoing && !keepGoing->load(std::memory_order_acquire)) return false;
    bulkBytes_ += buf.size();
    bulkQueue_.push_back(OutItem{type, std::move(buf)});
  }
  sendCv_.notify_one();
  return true;
}

void TcpConnection::clearBulk() {
  {
    std::lock_guard<std::mutex> lk(sendMu_);
    bulkQueue_.clear();
    bulkBytes_ = 0;
  }
  bulkSpaceCv_.notify_all();
}

bool TcpConnection::sendAllRaw(const uint8_t* data, size_t len) {
  size_t sent = 0;
  while (sent < len) {
    if (closed_.load(std::memory_order_acquire)) return false;
    size_t chunk = std::min(len - sent, kMaxIoChunk);
#ifdef _WIN32
    int n = ::send(toNative(sock_), reinterpret_cast<const char*>(data + sent), int(chunk), 0);
    if (n <= 0) {
      if (n < 0 && WSAGetLastError() == WSAEINTR) continue;
      return false;
    }
#else
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags |= MSG_NOSIGNAL;
#endif
    ssize_t n = ::send(toNative(sock_), data + sent, chunk, flags);
    if (n <= 0) {
      if (n < 0 && errno == EINTR) continue;
      return false;
    }
#endif
    sent += size_t(n);
  }
  return true;
}

bool TcpConnection::sendPacket(const uint8_t* data, size_t len) {
  if (!encrypted_.load(std::memory_order_acquire) || !cipher_) {
    return sendAllRaw(data, len);
  }
  std::vector<uint8_t> packet;
  if (!cipher_->encryptPacket(data, len, packet)) return false;
  return sendAllRaw(packet.data(), packet.size());
}

void TcpConnection::sendLoop() {
  while (true) {
    OutItem item;
    bool wasBulk = false;
    {
      std::unique_lock<std::mutex> lk(sendMu_);
      sendCv_.wait(lk, [&] {
        return !sendQueue_.empty() || (!drainOnClose_ && !bulkQueue_.empty()) ||
               closed_.load(std::memory_order_acquire) || drainOnClose_;
      });
      bool closed = closed_.load(std::memory_order_acquire);
      if ((closed || drainOnClose_) && sendQueue_.empty()) break;
      if (!sendQueue_.empty()) {
        item = std::move(sendQueue_.front());
        sendQueue_.pop_front();
      } else if (!bulkQueue_.empty()) {
        item = std::move(bulkQueue_.front());
        bulkQueue_.pop_front();
        bulkBytes_ -= std::min(bulkBytes_, item.bytes.size());
        wasBulk = true;
      } else {
        continue;
      }
      sending_ = true;
    }
    if (wasBulk) bulkSpaceCv_.notify_one();
    bool ok = sendPacket(item.bytes.data(), item.bytes.size());
    {
      std::lock_guard<std::mutex> lk(sendMu_);
      sending_ = false;
    }
    if (!ok) {
      close();
      break;
    }
  }
}

int TcpConnection::recvSome(uint8_t* buf, size_t cap, bool& timedOut, int timeoutMs) {
  timedOut = false;
  if (closed_.load(std::memory_order_acquire) || sock_ == -1 || !buf || cap == 0) return 0;

  if (!encrypted_.load(std::memory_order_acquire) || !cipher_) {
    return recvRawSome(buf, cap, timedOut, timeoutMs);
  }

  while (true) {
    // Drain any buffered decrypted bytes from the previous AEAD record first.
    if (decPendingOff_ < decPending_.size()) {
      size_t n = std::min(cap, decPending_.size() - decPendingOff_);
      std::memcpy(buf, decPending_.data() + decPendingOff_, n);
      decPendingOff_ += n;
      if (decPendingOff_ == decPending_.size()) {
        decPending_.clear();
        decPendingOff_ = 0;
      }
      return int(n);
    }

    // Encrypted record format: [u32 BE recordLen][ciphertext + 16-byte Poly1305 tag].
    uint8_t lenBuf[4];
    size_t hdrGot = 0;
    while (hdrGot < 4) {
      bool to = false;
      int r = recvRawSome(lenBuf + hdrGot, 4 - hdrGot, to, hdrGot == 0 ? timeoutMs : 2000);
      if (to) {
        if (hdrGot == 0) { timedOut = true; return -1; }
        close();
        return -1;  // mid-header stall
      }
      if (r <= 0) return hdrGot == 0 ? r : -1;
      hdrGot += size_t(r);
    }
    uint32_t recLen = (uint32_t(lenBuf[0]) << 24) | (uint32_t(lenBuf[1]) << 16) |
                      (uint32_t(lenBuf[2]) << 8) | uint32_t(lenBuf[3]);
    if (recLen < 16 || recLen > kMaxPayload + 128) {
      OSYN_LOGW("encrypted record size invalid, closing");
      close();
      return -1;
    }
    std::vector<uint8_t> ct(recLen);
    if (!recvRawExact(ct.data(), recLen, 5000)) {
      close();
      return -1;
    }

    decPending_.clear();
    decPendingOff_ = 0;
    if (!cipher_->decryptPacket(ct.data(), ct.size(), decPending_)) {
      OSYN_LOGW("AEAD authentication failed (tampered or mismatched key), closing");
      close();
      return -1;
    }
    // If peer sent a valid empty encrypted record (recLen == 16), loop to read next record.
    if (!decPending_.empty()) {
      size_t n = std::min(cap, decPending_.size());
      std::memcpy(buf, decPending_.data(), n);
      decPendingOff_ = n;
      if (decPendingOff_ == decPending_.size()) {
        decPending_.clear();
        decPendingOff_ = 0;
      }
      return int(n);
    }
  }
}

}  // namespace osyn
