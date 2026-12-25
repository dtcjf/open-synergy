#include "Net.h"
#include "Crypto.h"
#include "Logger.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#ifndef IP_UNICAST_IF
#define IP_UNICAST_IF 31
#endif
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
#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <SystemConfiguration/SystemConfiguration.h>
#elif defined(__linux__)
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#endif
#endif

namespace osyn {

namespace {

constexpr size_t kMaxQueuedFrames = 1024;
constexpr size_t kBulkHighWaterBytes = 2 * 1024 * 1024;  // 2 MB bounded window for streaming backpressure
constexpr size_t kMaxBulkBytes = 32 * 1024 * 1024;       // Hard cap for legacy non-blocking sendBulkFrame
constexpr size_t kMaxIoChunk = 1024 * 1024;              // Prevent size_t -> int truncation on Win32/POSIX
constexpr size_t kMaxConcurrentConnects = 12;            // Cap concurrent sockets well below Winsock FD_SETSIZE (64)

std::string toLowerAscii(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string trimAscii(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}

std::string ipv4ToString(uint32_t hostOrderIp) {
  char buf[32] = {};
  std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                (hostOrderIp >> 24) & 0xFFu, (hostOrderIp >> 16) & 0xFFu,
                (hostOrderIp >> 8) & 0xFFu, hostOrderIp & 0xFFu);
  return buf;
}

#ifndef _WIN32
uint8_t prefixLenFromMask(uint32_t maskHostOrder) {
  uint8_t bits = 0;
  for (int i = 31; i >= 0; --i) {
    if ((maskHostOrder & (1u << i)) != 0) ++bits;
    else break;
  }
  return bits;
}
#else
uint32_t maskFromPrefixLen(uint8_t prefixLen) {
  if (prefixLen == 0) return 0u;
  if (prefixLen >= 32) return 0xFFFFFFFFu;
  return ~0u << (32 - prefixLen);
}
#endif

void classifyIpv4Flags(NetworkInterface& ni) {
  uint32_t ip = ni.ipHostOrder;
  uint8_t a = uint8_t((ip >> 24) & 0xFFu);
  uint8_t b = uint8_t((ip >> 16) & 0xFFu);
  ni.isLinkLocal = (a == 169 && b == 254);
  ni.isPrivateLan = (a == 192 && b == 168) || (a == 10) || (a == 172 && b >= 16 && b <= 31);
  ni.isCgnat = (a == 100 && b >= 64 && b <= 127);
  ni.isFakeIpTun = (a == 198 && (b == 18 || b == 19));
  if (ni.isFakeIpTun && ni.kind == InterfaceKind::Other) {
    ni.kind = InterfaceKind::Vpn;
  }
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

std::string wideToUtf8Net(const wchar_t* w) {
  if (!w || !*w) return "";
  int need = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
  if (need <= 1) return "";
  std::string out(size_t(need - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w, -1, &out[0], need, nullptr, nullptr);
  return out;
}

bool containsAnyToken(const std::string& hayLower, const char* const* tokens, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    if (hayLower.find(tokens[i]) != std::string::npos) return true;
  }
  return false;
}

InterfaceKind classifyWinAdapter(ULONG ifType, const std::string& friendlyLower, const std::string& descLower) {
  static const char* const kVpnTokens[] = {
      "wireguard", "tailscale", "zerotier", "wintun", "tap-", "tap ", "tun", "openvpn",
      "anyconnect", "nordlynx", "clash", "mihomo", "sing-box", "warp", "vpn", "sstp", "l2tp",
  };
  static const char* const kVirtualTokens[] = {
      "vmware", "vbox", "virtualbox", "hyper-v", "vethernet", "wsl", "docker", "parallels",
      "virtual", "loopback", "bluetooth", "npcap", "miniport", "teredo", "isatap", "6to4", "km-test",
  };
  if (ifType == IF_TYPE_TUNNEL || ifType == IF_TYPE_PPP ||
      containsAnyToken(friendlyLower, kVpnTokens, sizeof(kVpnTokens) / sizeof(kVpnTokens[0])) ||
      containsAnyToken(descLower, kVpnTokens, sizeof(kVpnTokens) / sizeof(kVpnTokens[0]))) {
    return InterfaceKind::Vpn;
  }
  if (containsAnyToken(friendlyLower, kVirtualTokens, sizeof(kVirtualTokens) / sizeof(kVirtualTokens[0])) ||
      containsAnyToken(descLower, kVirtualTokens, sizeof(kVirtualTokens) / sizeof(kVirtualTokens[0]))) {
    return InterfaceKind::Virtual;
  }
  if (ifType == IF_TYPE_IEEE80211 ||
      friendlyLower.find("wi-fi") != std::string::npos ||
      friendlyLower.find("wifi") != std::string::npos ||
      friendlyLower.find("wlan") != std::string::npos ||
      descLower.find("wireless") != std::string::npos ||
      descLower.find("wi-fi") != std::string::npos ||
      descLower.find("802.11") != std::string::npos) {
    return InterfaceKind::Wifi;
  }
  if (descLower.find("bridge") != std::string::npos || friendlyLower.find("bridge") != std::string::npos) {
    return InterfaceKind::Bridge;
  }
  if (ifType == IF_TYPE_ETHERNET_CSMACD) {
    return InterfaceKind::Ethernet;
  }
  return InterfaceKind::Other;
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

bool isInternalHiddenIfaceName(const std::string& name) {
  std::string l = toLowerAscii(name);
  const char* hidden[] = {
      "lo", "awdl", "llw", "anpi", "ap", "gif", "stf", "feth", "pktap", "xhc",
  };
  for (const char* p : hidden) {
    if (l.rfind(p, 0) == 0) return true;
  }
  return false;
}

bool hasPrefixAny(const std::string& lower, const char* const* prefixes, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    if (lower.rfind(prefixes[i], 0) == 0) return true;
  }
  return false;
}

#ifdef __APPLE__
struct MacScIfaceMeta {
  std::string displayName;
  InterfaceKind kind = InterfaceKind::Other;
  bool hasKind = false;
};

std::string cfStringToUtf8(CFStringRef s) {
  if (!s) return "";
  CFIndex len = CFStringGetLength(s);
  CFIndex maxBytes = CFStringGetMaximumSizeForEncoding(len, kCFStringEncodingUTF8) + 1;
  if (maxBytes <= 1) return "";
  std::string out(size_t(maxBytes), '\0');
  if (!CFStringGetCString(s, &out[0], maxBytes, kCFStringEncodingUTF8)) return "";
  out.resize(std::strlen(out.c_str()));
  return out;
}

std::map<std::string, MacScIfaceMeta> queryMacInterfaceMetadata() {
  std::map<std::string, MacScIfaceMeta> out;
  CFArrayRef list = SCNetworkInterfaceCopyAll();
  if (!list) return out;
  CFIndex count = CFArrayGetCount(list);
  for (CFIndex i = 0; i < count; ++i) {
    auto ni = static_cast<SCNetworkInterfaceRef>(CFArrayGetValueAtIndex(list, i));
    if (!ni) continue;
    std::string bsd = cfStringToUtf8(SCNetworkInterfaceGetBSDName(ni));
    if (bsd.empty()) continue;
    MacScIfaceMeta meta;
    meta.displayName = cfStringToUtf8(SCNetworkInterfaceGetLocalizedDisplayName(ni));
    CFStringRef ifType = SCNetworkInterfaceGetInterfaceType(ni);
    if (ifType) {
      if (CFEqual(ifType, kSCNetworkInterfaceTypeIEEE80211)) {
        meta.kind = InterfaceKind::Wifi;
        meta.hasKind = true;
      } else if (CFEqual(ifType, kSCNetworkInterfaceTypeEthernet)) {
        meta.kind = InterfaceKind::Ethernet;
        meta.hasKind = true;
      } else if (CFEqual(ifType, CFSTR("Bridge"))) {
        meta.kind = InterfaceKind::Bridge;
        meta.hasKind = true;
      } else if (CFEqual(ifType, kSCNetworkInterfaceTypePPP) ||
                 CFEqual(ifType, kSCNetworkInterfaceTypeIPSec) ||
                 CFEqual(ifType, kSCNetworkInterfaceTypeL2TP)) {
        meta.kind = InterfaceKind::Vpn;
        meta.hasKind = true;
      }
    }
    std::string dispLow = toLowerAscii(meta.displayName);
    if (dispLow.find("wi-fi") != std::string::npos || dispLow.find("wifi") != std::string::npos ||
        dispLow.find("airport") != std::string::npos) {
      meta.kind = InterfaceKind::Wifi;
      meta.hasKind = true;
    } else if (dispLow.find("bridge") != std::string::npos) {
      meta.kind = InterfaceKind::Bridge;
      meta.hasKind = true;
    } else if (dispLow.find("vmware") != std::string::npos || dispLow.find("parallels") != std::string::npos ||
               dispLow.find("virtual") != std::string::npos || dispLow.find("bluetooth") != std::string::npos) {
      meta.kind = InterfaceKind::Virtual;
      meta.hasKind = true;
    }
    out[bsd] = std::move(meta);
  }
  CFRelease(list);
  return out;
}

std::string queryMacPrimaryInterface() {
  std::string primary;
  SCDynamicStoreRef store = SCDynamicStoreCreate(nullptr, CFSTR("OpenSynergyNet"), nullptr, nullptr);
  if (!store) return primary;
  CFPropertyListRef val = SCDynamicStoreCopyValue(store, CFSTR("State:/Network/Global/IPv4"));
  if (val) {
    if (CFGetTypeID(val) == CFDictionaryGetTypeID()) {
      auto dict = static_cast<CFDictionaryRef>(val);
      CFTypeRef ifaceVal = CFDictionaryGetValue(dict, CFSTR("PrimaryInterface"));
      if (ifaceVal && CFGetTypeID(ifaceVal) == CFStringGetTypeID()) {
        primary = cfStringToUtf8(static_cast<CFStringRef>(ifaceVal));
      }
    }
    CFRelease(val);
  }
  CFRelease(store);
  return primary;
}
#elif defined(__linux__)
struct LinuxRouteInfo {
  bool hasDefault = false;
  uint32_t metric = 0;
};

std::map<std::string, LinuxRouteInfo> queryLinuxDefaultRoutes() {
  std::map<std::string, LinuxRouteInfo> out;
  std::ifstream in("/proc/net/route");
  if (!in) return out;
  std::string line;
  std::getline(in, line);  // header
  while (std::getline(in, line)) {
    std::istringstream iss(line);
    std::string ifName, destHex, gwHex;
    unsigned int flags = 0, refCnt = 0, use = 0;
    uint32_t metric = 0;
    if (!(iss >> ifName >> destHex >> gwHex >> std::hex >> flags >> std::dec >> refCnt >> use >> metric)) {
      continue;
    }
    if (destHex == "00000000" && (flags & 0x1u) != 0) {
      auto& info = out[ifName];
      if (!info.hasDefault || metric < info.metric) {
        info.hasDefault = true;
        info.metric = metric;
      }
    }
  }
  return out;
}

bool sysPathExists(const std::string& p) {
  struct stat st{};
  return ::stat(p.c_str(), &st) == 0;
}
#endif
#endif

std::string socketLocalAddress(intptr_t s) {
  if (s == -1) return "";
  struct sockaddr_storage ss{};
  SockLen sl = SockLen(sizeof(ss));
  if (getsockname(toNative(s), reinterpret_cast<struct sockaddr*>(&ss), &sl) == 0) {
    return sockaddrToString(reinterpret_cast<const struct sockaddr*>(&ss));
  }
  return "";
}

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

bool parseIPv4HostOrder(const std::string& ipStr, uint32_t& out) {
  std::string trimmed = trimAscii(ipStr);
  if (trimmed.empty()) return false;
  struct in_addr inAddr{};
  if (inet_pton(AF_INET, trimmed.c_str(), &inAddr) != 1) return false;
  out = ntohl(inAddr.s_addr);
  return true;
}

bool isWildcardInterfaceSelector(const std::string& selector) {
  std::string l = toLowerAscii(trimAscii(selector));
  return l.empty() || l == "auto" || l == "all" || l == "0.0.0.0" || l == "::" || l == "*";
}

int scoreNetworkInterface(const NetworkInterface& ni) {
  int score = 0;
  switch (ni.kind) {
    case InterfaceKind::Ethernet: score += 500; break;
    case InterfaceKind::Wifi:     score += 400; break;
    case InterfaceKind::Bridge:   score += 300; break;
    case InterfaceKind::Other:    score += 200; break;
    case InterfaceKind::Vpn:      score += 100; break;
    case InterfaceKind::Virtual:  score += 50;  break;
  }
  if (ni.isFakeIpTun) score -= 1000;
  else if (ni.isPrivateLan) score += 200;
  else if (ni.isCgnat) score += 80;
  else if (ni.isLinkLocal) score += 60;
  else score += 120;  // Public or routable corporate IPv4

  if (ni.hasGateway) score += 150;
  if (ni.isRunning) score += 50;
  else score -= 300;
  if (ni.isPointToPoint) score -= 40;

  int metricPenalty = std::min<int>(int(ni.metric), 500) / 5;
  score -= metricPenalty;
  return score;
}

std::vector<NetworkInterface> listNetworkInterfaces(bool includeVirtualAndVpn) {
  std::vector<NetworkInterface> out;
  std::set<std::pair<std::string, std::string>> seen;  // (id, ip)

  auto pushIface = [&](NetworkInterface ni) {
    if (ni.ipHostOrder == 0) return;
    uint8_t firstOct = uint8_t((ni.ipHostOrder >> 24) & 0xFFu);
    if (firstOct == 127 || firstOct >= 224) return;
    if (ni.ip.empty()) ni.ip = ipv4ToString(ni.ipHostOrder);
    classifyIpv4Flags(ni);
    // macOS/BSD often report RFC 3927 link-local 169.254.x.x as /32 with broadcast == self IP;
    // normalize to standard /16 so peer 169.254.y.z direct-cable hosts match same-subnet & broadcast.
    if (ni.isLinkLocal && !ni.isPointToPoint && (ni.prefixLen == 32 || ni.maskHostOrder == 0xFFFFFFFFu)) {
      ni.prefixLen = 16;
      ni.maskHostOrder = 0xFFFF0000u;
      ni.broadcast = "169.254.255.255";
    }
    if (ni.broadcast == ni.ip) ni.broadcast.clear();
    if (ni.broadcast.empty() && !ni.isPointToPoint && ni.prefixLen > 0 && ni.prefixLen < 31 &&
        ni.maskHostOrder != 0 && ni.maskHostOrder != 0xFFFFFFFFu) {
      uint32_t bcast = (ni.ipHostOrder & ni.maskHostOrder) | ~ni.maskHostOrder;
      if (bcast != 0 && bcast != 0xFFFFFFFFu && bcast != ni.ipHostOrder && ((bcast >> 24) & 0xFFu) != 127u) {
        ni.broadcast = ipv4ToString(bcast);
      }
    }
    ni.priorityScore = scoreNetworkInterface(ni);

    if (!includeVirtualAndVpn) {
      if (ni.isFakeIpTun) return;
      if (ni.kind == InterfaceKind::Vpn || ni.kind == InterfaceKind::Virtual) return;
      if (ni.isPointToPoint) return;
      if (ni.isLinkLocal && ni.kind != InterfaceKind::Ethernet && ni.kind != InterfaceKind::Bridge) return;
    }

    auto key = std::make_pair(ni.id, ni.ip);
    if (!seen.insert(key).second) return;
    out.push_back(std::move(ni));
  };

#ifdef _WIN32
  netInit();
  const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER |
                      GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_INCLUDE_PREFIX;
  ULONG bufLen = 32 * 1024;
  std::vector<uint8_t> buf(bufLen);
  ULONG rc = GetAdaptersAddresses(AF_INET, flags, nullptr,
                                  reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &bufLen);
  if (rc == ERROR_BUFFER_OVERFLOW) {
    buf.resize(bufLen);
    rc = GetAdaptersAddresses(AF_INET, flags, nullptr,
                              reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &bufLen);
  }
  if (rc == NO_ERROR) {
    for (auto* a = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()); a; a = a->Next) {
      if (a->OperStatus != IfOperStatusUp) continue;
      if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
      std::string friendly = wideToUtf8Net(a->FriendlyName);
      std::string desc = wideToUtf8Net(a->Description);
      std::string adapterId = (a->AdapterName && a->AdapterName[0]) ? std::string(a->AdapterName) : friendly;
      InterfaceKind kind = classifyWinAdapter(a->IfType, toLowerAscii(friendly), toLowerAscii(desc));
      bool hasGw = false;
      for (auto* gw = a->FirstGatewayAddress; gw; gw = gw->Next) {
        if (gw->Address.lpSockaddr && gw->Address.lpSockaddr->sa_family == AF_INET) {
          auto* gsin = reinterpret_cast<const struct sockaddr_in*>(gw->Address.lpSockaddr);
          if (gsin->sin_addr.s_addr != 0) { hasGw = true; break; }
        }
      }
      for (auto* ua = a->FirstUnicastAddress; ua; ua = ua->Next) {
        if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET) continue;
        auto* sin = reinterpret_cast<const struct sockaddr_in*>(ua->Address.lpSockaddr);
        uint32_t ip = ntohl(sin->sin_addr.s_addr);
        NetworkInterface ni;
        ni.id = adapterId.empty() ? ipv4ToString(ip) : adapterId;
        ni.displayName = !friendly.empty() ? friendly : (!desc.empty() ? desc : ni.id);
        ni.description = desc;
        ni.ip = ipv4ToString(ip);
        ni.ipHostOrder = ip;
        ni.prefixLen = ua->OnLinkPrefixLength;
        ni.maskHostOrder = maskFromPrefixLen(ni.prefixLen);
        ni.ifIndex = uint32_t(a->IfIndex);
        ni.metric = uint32_t(a->Ipv4Metric);
        ni.kind = kind;
        ni.isUp = true;
        ni.isRunning = true;
        ni.hasGateway = hasGw;
        ni.isPointToPoint = (a->IfType == IF_TYPE_PPP || a->IfType == IF_TYPE_TUNNEL);
        pushIface(std::move(ni));
      }
    }
  }
#else
#ifdef __APPLE__
  auto scMeta = queryMacInterfaceMetadata();
  std::string primaryIf = queryMacPrimaryInterface();
#elif defined(__linux__)
  auto linuxRoutes = queryLinuxDefaultRoutes();
#endif

  struct ifaddrs* ifas = nullptr;
  if (getifaddrs(&ifas) == 0) {
    static const char* const kVpnPrefixes[] = {"utun", "tun", "tap", "ppp", "wg", "tailscale", "zt", "ipsec"};
    static const char* const kVirtualPrefixes[] = {"vmnet", "vnic", "vbox", "docker", "br-", "veth", "virbr"};
    for (auto* ifa = ifas; ifa; ifa = ifa->ifa_next) {
      if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
      if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK)) continue;
      if (!(ifa->ifa_flags & IFF_RUNNING)) continue;
      std::string ifName = ifa->ifa_name ? ifa->ifa_name : "";
      if (ifName.empty() || isInternalHiddenIfaceName(ifName)) continue;

      auto* sin = reinterpret_cast<const struct sockaddr_in*>(ifa->ifa_addr);
      uint32_t ip = ntohl(sin->sin_addr.s_addr);
      uint32_t mask = 0;
      if (ifa->ifa_netmask && ifa->ifa_netmask->sa_family == AF_INET) {
        mask = ntohl(reinterpret_cast<const struct sockaddr_in*>(ifa->ifa_netmask)->sin_addr.s_addr);
      }

      NetworkInterface ni;
      ni.id = ifName;
      ni.displayName = ifName;
      ni.ip = ipv4ToString(ip);
      ni.ipHostOrder = ip;
      ni.maskHostOrder = mask;
      ni.prefixLen = prefixLenFromMask(mask);
      ni.ifIndex = uint32_t(if_nametoindex(ifName.c_str()));
      ni.isUp = true;
      ni.isRunning = true;
      ni.isPointToPoint = (ifa->ifa_flags & IFF_POINTOPOINT) != 0;

      if (!ni.isPointToPoint && (ifa->ifa_flags & IFF_BROADCAST) &&
          ifa->ifa_broadaddr && ifa->ifa_broadaddr->sa_family == AF_INET) {
        uint32_t bcast = ntohl(reinterpret_cast<const struct sockaddr_in*>(ifa->ifa_broadaddr)->sin_addr.s_addr);
        if (bcast != 0 && bcast != 0xFFFFFFFFu && bcast != ip && ((bcast >> 24) & 0xFFu) != 127u) {
          ni.broadcast = ipv4ToString(bcast);
        }
      }

      std::string lowerName = toLowerAscii(ifName);
      if (hasPrefixAny(lowerName, kVpnPrefixes, sizeof(kVpnPrefixes) / sizeof(kVpnPrefixes[0])) ||
          ni.isPointToPoint) {
        ni.kind = InterfaceKind::Vpn;
      } else if (hasPrefixAny(lowerName, kVirtualPrefixes, sizeof(kVirtualPrefixes) / sizeof(kVirtualPrefixes[0]))) {
        ni.kind = InterfaceKind::Virtual;
      } else if (lowerName.rfind("bridge", 0) == 0) {
        ni.kind = InterfaceKind::Bridge;
      } else if (lowerName.rfind("wl", 0) == 0) {
        ni.kind = InterfaceKind::Wifi;
      } else if (lowerName.rfind("en", 0) == 0 || lowerName.rfind("eth", 0) == 0 ||
                 lowerName.rfind("usb", 0) == 0 || lowerName.rfind("bond", 0) == 0 ||
                 lowerName.rfind("team", 0) == 0) {
        ni.kind = InterfaceKind::Ethernet;
      }

#ifdef __APPLE__
      auto mit = scMeta.find(ifName);
      if (mit != scMeta.end()) {
        if (!mit->second.displayName.empty()) ni.displayName = mit->second.displayName;
        if (mit->second.hasKind && ni.kind != InterfaceKind::Vpn && ni.kind != InterfaceKind::Virtual) {
          ni.kind = mit->second.kind;
        }
      }
      if (!primaryIf.empty() && ifName == primaryIf) {
        ni.hasGateway = true;
      }
#elif defined(__linux__)
      if (sysPathExists("/sys/class/net/" + ifName + "/wireless")) {
        ni.kind = InterfaceKind::Wifi;
      } else if (ni.kind == InterfaceKind::Ethernet &&
                 !sysPathExists("/sys/class/net/" + ifName + "/device")) {
        // Software-only Ethernet-like interface without backing hardware device.
        ni.kind = InterfaceKind::Virtual;
      }
      auto rit = linuxRoutes.find(ifName);
      if (rit != linuxRoutes.end() && rit->second.hasDefault) {
        ni.hasGateway = true;
        ni.metric = rit->second.metric;
      }
#endif
      pushIface(std::move(ni));
    }
    freeifaddrs(ifas);
  }
#endif

  std::sort(out.begin(), out.end(), [](const NetworkInterface& a, const NetworkInterface& b) {
    if (a.priorityScore != b.priorityScore) return a.priorityScore > b.priorityScore;
    if (a.id != b.id) return a.id < b.id;
    return a.ip < b.ip;
  });
  return out;
}

bool resolveNetworkInterface(const std::string& selector, NetworkInterface& out,
                             bool includeVirtualAndVpn,
                             const std::vector<NetworkInterface>* cached) {
  std::string trimmed = trimAscii(selector);
  if (isWildcardInterfaceSelector(trimmed)) return false;

  std::vector<NetworkInterface> owned;
  const std::vector<NetworkInterface>& list = cached ? *cached : (owned = listNetworkInterfaces(includeVirtualAndVpn));

  // 1. Exact stable ID match (e.g., "en5", "eth0", Windows GUID "{...}")
  for (const auto& ni : list) {
    if (ni.id == trimmed) { out = ni; return true; }
  }
  // 2. Exact IPv4 address match (e.g., "192.168.1.50")
  for (const auto& ni : list) {
    if (ni.ip == trimmed) { out = ni; return true; }
  }
  // 3. Case-insensitive displayName or ID match (e.g., "Ethernet", "以太网", "Wi-Fi")
  std::string lower = toLowerAscii(trimmed);
  for (const auto& ni : list) {
    if (toLowerAscii(ni.displayName) == lower || toLowerAscii(ni.id) == lower) {
      out = ni;
      return true;
    }
  }
  return false;
}

bool isSameSubnet(const std::string& ipStr, const NetworkInterface& iface) {
  uint32_t ip = 0;
  if (!parseIPv4HostOrder(ipStr, ip)) return false;
  if (iface.maskHostOrder == 0 || iface.ipHostOrder == 0) return false;
  return (ip & iface.maskHostOrder) == (iface.ipHostOrder & iface.maskHostOrder);
}

int rankAddressAgainstLocalInterfaces(const std::string& targetIp,
                                      const std::vector<NetworkInterface>& localIfaces) {
  uint32_t target = 0;
  if (!parseIPv4HostOrder(targetIp, target)) return 0;
  uint8_t a = uint8_t((target >> 24) & 0xFFu);
  uint8_t b = uint8_t((target >> 16) & 0xFFu);
  bool targetLinkLocal = (a == 169 && b == 254);

  int best = -10000;
  bool anySameSubnet = false;
  for (const auto& ni : localIfaces) {
    if (isSameSubnet(targetIp, ni)) {
      anySameSubnet = true;
      int s = 1000 + ni.priorityScore;
      if (s > best) best = s;
    }
  }
  if (anySameSubnet) return best;
  if (targetLinkLocal) return -500;  // Link-local without a matching local 169.254 NIC is unroutable
  if (a == 198 && (b == 18 || b == 19)) return -900;
  if ((a == 192 && b == 168) || a == 10 || (a == 172 && b >= 16 && b <= 31)) return 200;
  if (a == 100 && b >= 64 && b <= 127) return 100;
  return 50;
}

std::vector<std::string> splitHostList(const std::string& raw) {
  std::vector<std::string> out;
  size_t pos = 0;
  while (pos <= raw.size()) {
    size_t sep = raw.find_first_of(",;\n\r", pos);
    std::string item = trimAscii(raw.substr(pos, sep == std::string::npos ? std::string::npos : sep - pos));
    if (!item.empty() && std::find(out.begin(), out.end(), item) == out.end()) {
      out.push_back(std::move(item));
    }
    if (sep == std::string::npos) break;
    pos = sep + 1;
  }
  return out;
}

bool bindSocketToInterface(intptr_t sock, const NetworkInterface& iface, int port, bool isUdp) {
  (void)isUdp;
  if (sock == -1 || iface.ipHostOrder == 0) return false;

  // Pin egress interface at the IP/socket layer where supported (non-fatal if restricted).
#ifdef __APPLE__
  if (iface.ifIndex > 0) {
    int ifIdx = int(iface.ifIndex);
    setsockopt(toNative(sock), IPPROTO_IP, IP_BOUND_IF, &ifIdx, sizeof(ifIdx));
  }
#elif defined(_WIN32)
  if (iface.ifIndex > 0) {
    DWORD netIfIdx = htonl(iface.ifIndex);
    setsockopt(toNative(sock), IPPROTO_IP, IP_UNICAST_IF,
               reinterpret_cast<const char*>(&netIfIdx), sizeof(netIfIdx));
  }
#elif defined(__linux__)
  if (!iface.id.empty() && iface.id.size() < IFNAMSIZ) {
    setsockopt(toNative(sock), SOL_SOCKET, SO_BINDTODEVICE,
               iface.id.c_str(), SockLen(iface.id.size() + 1));
  }
#endif

  struct sockaddr_in sin{};
  sin.sin_family = AF_INET;
  sin.sin_addr.s_addr = htonl(iface.ipHostOrder);
  sin.sin_port = htons(uint16_t(std::clamp(port, 0, 65535)));
  return ::bind(toNative(sock), reinterpret_cast<const struct sockaddr*>(&sin), sizeof(sin)) == 0;
}

std::vector<std::string> localIPv4Addresses() {
  std::vector<std::string> primary, linkLocalFallback;
  auto pushUnique = [](std::vector<std::string>& dst, const std::string& ip) {
    if (!ip.empty() && std::find(dst.begin(), dst.end(), ip) == dst.end()) dst.push_back(ip);
  };

  auto physical = listNetworkInterfaces(false);
  for (const auto& ni : physical) {
    if (ni.isLinkLocal) pushUnique(linkLocalFallback, ni.ip);
    else pushUnique(primary, ni.ip);
  }
  if (!primary.empty()) return primary;
  if (!linkLocalFallback.empty()) return linkLocalFallback;

  // Fallback to non-fake-IP VPN/virtual interfaces only when no physical LAN interface exists.
  auto all = listNetworkInterfaces(true);
  for (const auto& ni : all) {
    if (!ni.isFakeIpTun) pushUnique(primary, ni.ip);
  }
  return primary;
}

std::vector<std::string> localBroadcastAddresses() {
  std::vector<std::string> out;
  auto pushUnique = [&](const std::string& s) {
    if (!s.empty() && std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
  };
  for (const auto& ni : listNetworkInterfaces(false)) {
    pushUnique(ni.broadcast);
  }
  return out;
}

TcpConnection::TcpConnection(intptr_t sock, int boundPort, bool startWriter,
                             std::string peerAddr, std::string localAddr)
    : sock_(sock), boundPort_(boundPort), peerAddr_(std::move(peerAddr)), localAddr_(std::move(localAddr)) {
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
                                                        int timeoutMs, const std::atomic<bool>* cancel,
                                                        const std::string& bindIp, uint32_t bindIfIndex) {
  auto hosts = splitHostList(host);
  if (hosts.empty()) {
    err = "empty server host";
    return nullptr;
  }
  return connectToAny(hosts, port, err, timeoutMs, cancel, bindIp, bindIfIndex, nullptr);
}

std::shared_ptr<TcpConnection> TcpConnection::connectToAny(const std::vector<std::string>& hosts, int port,
                                                           std::string& err, int timeoutMs,
                                                           const std::atomic<bool>* cancel,
                                                           const std::string& bindIp, uint32_t bindIfIndex,
                                                           std::string* connectedHostOut) {
  if (!netInit()) {
    err = "network init failed";
    return nullptr;
  }
  if (port <= 0 || port > 65535) {
    err = "invalid port: " + std::to_string(port);
    return nullptr;
  }
  if (cancel && !cancel->load(std::memory_order_acquire)) {
    err = "connect cancelled";
    return nullptr;
  }

  // Expand any comma/semicolon-delimited entries and deduplicate preserving order.
  std::vector<std::string> uniqueHosts;
  for (const auto& h : hosts) {
    for (auto& part : splitHostList(h)) {
      if (std::find(uniqueHosts.begin(), uniqueHosts.end(), part) == uniqueHosts.end()) {
        uniqueHosts.push_back(std::move(part));
      }
    }
  }
  if (uniqueHosts.empty()) {
    err = "empty target host list";
    return nullptr;
  }

  // Optional outbound IPv4 interface binding.
  bool hasBindIpv4 = false;
  NetworkInterface bindIface{};
  if (!bindIp.empty() && !isWildcardInterfaceSelector(bindIp)) {
    uint32_t bip = 0;
    if (!parseIPv4HostOrder(bindIp, bip)) {
      err = "invalid bind IPv4 address: " + bindIp;
      return nullptr;
    }
    bindIface.ip = bindIp;
    bindIface.ipHostOrder = bip;
    bindIface.ifIndex = bindIfIndex;
    hasBindIpv4 = true;
    if (bindIfIndex == 0) {
      NetworkInterface resolved;
      if (resolveNetworkInterface(bindIp, resolved, true)) {
        bindIface = resolved;
      }
    }
  }

  struct ResolvedCandidate {
    int family = AF_UNSPEC;
    int socktype = SOCK_STREAM;
    int protocol = 0;
    struct sockaddr_storage addr{};
    SockLen addrLen = 0;
    std::string hostLabel;
    std::string addrStr;
    int subnetRank = 0;
  };

  std::vector<ResolvedCandidate> candidates;
  std::set<std::string> seenEndpoints;
  std::string ps = std::to_string(port);
  auto localIfaces = listNetworkInterfaces(true);

  for (const auto& h : uniqueHosts) {
    if (cancel && !cancel->load(std::memory_order_acquire)) {
      err = "connect cancelled";
      return nullptr;
    }
    struct addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = hasBindIpv4 ? AF_INET : AF_UNSPEC;
    struct addrinfo* res = nullptr;
    if (getaddrinfo(h.c_str(), ps.c_str(), &hints, &res) != 0) continue;

    std::vector<ResolvedCandidate> hostAddrs;
    for (auto* ai = res; ai; ai = ai->ai_next) {
      if (ai->ai_family != AF_INET && ai->ai_family != AF_INET6) continue;
      if (ai->ai_addrlen > sizeof(struct sockaddr_storage)) continue;
      std::string aStr = sockaddrToString(ai->ai_addr);
      if (aStr.empty()) continue;
      std::string dedupKey = std::to_string(ai->ai_family) + "|" + aStr;
      if (!seenEndpoints.insert(dedupKey).second) continue;

      ResolvedCandidate c;
      c.family = ai->ai_family;
      c.socktype = ai->ai_socktype;
      c.protocol = ai->ai_protocol;
      std::memcpy(&c.addr, ai->ai_addr, size_t(ai->ai_addrlen));
      c.addrLen = SockLen(ai->ai_addrlen);
      c.hostLabel = h;
      c.addrStr = aStr;
      c.subnetRank = (ai->ai_family == AF_INET)
                         ? rankAddressAgainstLocalInterfaces(aStr, localIfaces)
                         : -200;
      hostAddrs.push_back(std::move(c));
    }
    freeaddrinfo(res);

    // Within a single multi-A-record hostname, prefer same-subnet IPv4 over unreachable records.
    std::stable_sort(hostAddrs.begin(), hostAddrs.end(), [](const ResolvedCandidate& a, const ResolvedCandidate& b) {
      if ((a.family == AF_INET) != (b.family == AF_INET)) return a.family == AF_INET;
      return a.subnetRank > b.subnetRank;
    });
    for (auto& c : hostAddrs) candidates.push_back(std::move(c));
  }

  if (candidates.empty()) {
    err = "getaddrinfo failed for " + uniqueHosts.front();
    return nullptr;
  }

  struct PendingConnect {
    intptr_t sock = -1;
    std::string addrStr;
    std::string hostLabel;
  };
  std::vector<PendingConnect> pending;
  size_t nextCand = 0;

  auto overallDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(timeoutMs, 100));
  intptr_t winnerSock = -1;
  std::string winnerPeer;
  std::string winnerHost;

  auto launchNext = [&]() -> bool {
    while (nextCand < candidates.size() && pending.size() < kMaxConcurrentConnects) {
      const auto& c = candidates[nextCand++];
      intptr_t s = fromNative(::socket(c.family, c.socktype, c.protocol));
      if (s == -1) continue;
      if (hasBindIpv4 && c.family == AF_INET) {
        if (!bindSocketToInterface(s, bindIface, 0, false)) {
          closeNative(s);
          continue;
        }
      }
      setNonBlocking(s, true);
      int rc = ::connect(toNative(s), reinterpret_cast<const struct sockaddr*>(&c.addr), c.addrLen);
      if (rc == 0) {
        winnerSock = s;
        winnerPeer = c.addrStr;
        winnerHost = c.hostLabel;
        return true;
      }
#ifdef _WIN32
      int werr = WSAGetLastError();
      bool inProgress = (werr == WSAEWOULDBLOCK || werr == WSAEINPROGRESS);
#else
      bool inProgress = (errno == EINPROGRESS);
#endif
      if (inProgress) {
        pending.push_back(PendingConnect{s, c.addrStr, c.hostLabel});
      } else {
        closeNative(s);
      }
    }
    return false;
  };

  // Race initial batch of candidate addresses concurrently so a blackholed NIC never starves a reachable NIC.
  launchNext();

  while (winnerSock == -1 && !pending.empty()) {
    if (cancel && !cancel->load(std::memory_order_acquire)) break;
    auto now = std::chrono::steady_clock::now();
    if (now >= overallDeadline) break;
    int remMs = int(std::chrono::duration_cast<std::chrono::milliseconds>(overallDeadline - now).count());
    int sliceMs = std::min(std::max(remMs, 1), 100);

#ifdef _WIN32
    fd_set wfds, efds;
    FD_ZERO(&wfds);
    FD_ZERO(&efds);
    for (const auto& p : pending) {
      FD_SET(toNative(p.sock), &wfds);
      FD_SET(toNative(p.sock), &efds);
    }
    struct timeval tv;
    tv.tv_sec = sliceMs / 1000;
    tv.tv_usec = (sliceMs % 1000) * 1000;
    int rc = ::select(0, nullptr, &wfds, &efds, &tv);
    if (rc < 0) break;
    if (rc == 0) continue;

    for (size_t i = 0; i < pending.size();) {
      SOCKET ns = toNative(pending[i].sock);
      bool ready = FD_ISSET(ns, &wfds) != 0;
      bool errSet = FD_ISSET(ns, &efds) != 0;
      if (!ready && !errSet) { ++i; continue; }
      int soErr = -1;
      SockLen len = sizeof(soErr);
      if (ready && !errSet &&
          getsockopt(ns, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &len) == 0 && soErr == 0) {
        winnerSock = pending[i].sock;
        winnerPeer = pending[i].addrStr;
        winnerHost = pending[i].hostLabel;
        pending.erase(pending.begin() + ptrdiff_t(i));
        break;
      }
      closeNative(pending[i].sock);
      pending.erase(pending.begin() + ptrdiff_t(i));
    }
#else
    std::vector<struct pollfd> pfds(pending.size());
    for (size_t i = 0; i < pending.size(); ++i) {
      pfds[i].fd = toNative(pending[i].sock);
      pfds[i].events = POLLOUT;
      pfds[i].revents = 0;
    }
    int rc = ::poll(pfds.data(), nfds_t(pfds.size()), sliceMs);
    if (rc < 0) {
      if (errno == EINTR) continue;
      break;
    }
    if (rc == 0) continue;

    for (size_t i = 0; i < pending.size();) {
      short rev = pfds[i].revents;
      if (rev == 0) { ++i; continue; }
      int soErr = -1;
      SockLen len = sizeof(soErr);
      if ((rev & (POLLERR | POLLHUP | POLLNVAL)) == 0 &&
          getsockopt(toNative(pending[i].sock), SOL_SOCKET, SO_ERROR,
                     reinterpret_cast<char*>(&soErr), &len) == 0 &&
          soErr == 0) {
        winnerSock = pending[i].sock;
        winnerPeer = pending[i].addrStr;
        winnerHost = pending[i].hostLabel;
        pending.erase(pending.begin() + ptrdiff_t(i));
        pfds.erase(pfds.begin() + ptrdiff_t(i));
        break;
      }
      closeNative(pending[i].sock);
      pending.erase(pending.begin() + ptrdiff_t(i));
      pfds.erase(pfds.begin() + ptrdiff_t(i));
    }
#endif
    if (winnerSock == -1 && nextCand < candidates.size()) {
      launchNext();
    }
  }

  for (auto& p : pending) closeNative(p.sock);
  pending.clear();

  if (winnerSock == -1) {
    err = "connect to " + uniqueHosts.front() + ":" + ps +
          (uniqueHosts.size() > 1 ? (" (+" + std::to_string(uniqueHosts.size() - 1) + " alt)") : "") +
          (hasBindIpv4 ? (" via " + bindIp) : "") + " failed";
    return nullptr;
  }

  setNonBlocking(winnerSock, false);
  configureDataSocket(winnerSock);
  std::string localAddr = socketLocalAddress(winnerSock);
  if (connectedHostOut) *connectedHostOut = !winnerPeer.empty() ? winnerPeer : winnerHost;
  return std::shared_ptr<TcpConnection>(
      new TcpConnection(winnerSock, port, true, winnerPeer, localAddr));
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
  std::string localAddr = host;
  if (getsockname(toNative(sock), reinterpret_cast<struct sockaddr*>(&ss), &sl) == 0) {
    if (ss.ss_family == AF_INET) actual = ntohs(reinterpret_cast<struct sockaddr_in*>(&ss)->sin_port);
    else if (ss.ss_family == AF_INET6) actual = ntohs(reinterpret_cast<struct sockaddr_in6*>(&ss)->sin6_port);
    std::string sa = sockaddrToString(reinterpret_cast<const struct sockaddr*>(&ss));
    if (!sa.empty()) localAddr = sa;
  }
  return std::shared_ptr<TcpConnection>(new TcpConnection(sock, actual, false, "", localAddr));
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
  std::string local = socketLocalAddress(csock);
  return std::shared_ptr<TcpConnection>(new TcpConnection(csock, boundPort_, true, peer, local));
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
