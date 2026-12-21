#include "Net.h"
#include "Logger.h"
#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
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
constexpr size_t kMaxBulkBytes = size_t(1100) * 1024 * 1024;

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
  DWORD sndMs = 2000;
  setsockopt(toNative(s), SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&sndMs), sizeof(sndMs));
}
// Returns 1 if readable, 0 on timeout, -1 on error.
int waitReadable(intptr_t s, int timeoutMs) {
  fd_set rfds;
  FD_ZERO(&rfds);
  FD_SET(toNative(s), &rfds);
  struct timeval tv;
  tv.tv_sec = timeoutMs / 1000;
  tv.tv_usec = (timeoutMs % 1000) * 1000;
  int rc = ::select(0, &rfds, nullptr, nullptr, &tv);
  if (rc == SOCKET_ERROR) return -1;
  return rc > 0 ? 1 : 0;
}
// Returns 1 if connected/writable (caller must check SO_ERROR), 0 on timeout, -1 on error.
int waitConnectable(intptr_t s, int timeoutMs) {
  fd_set wfds, efds;
  FD_ZERO(&wfds);
  FD_ZERO(&efds);
  FD_SET(toNative(s), &wfds);
  FD_SET(toNative(s), &efds);
  struct timeval tv;
  tv.tv_sec = timeoutMs / 1000;
  tv.tv_usec = (timeoutMs % 1000) * 1000;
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
  tv.tv_sec = 2;
  tv.tv_usec = 0;
  setsockopt(toNative(s), SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}
int waitReadable(intptr_t s, int timeoutMs) {
  struct pollfd pfd{};
  pfd.fd = toNative(s);
  pfd.events = POLLIN;
  int rc = ::poll(&pfd, 1, timeoutMs);
  if (rc < 0) return (errno == EINTR) ? 0 : -1;
  if (rc == 0) return 0;
  if (pfd.revents & POLLNVAL) return -1;
  return 1;
}
int waitConnectable(intptr_t s, int timeoutMs) {
  struct pollfd pfd{};
  pfd.fd = toNative(s);
  pfd.events = POLLOUT;
  int rc = ::poll(&pfd, 1, timeoutMs);
  if (rc < 0) return (errno == EINTR) ? 0 : -1;
  if (rc == 0) return 0;
  if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) return -1;
  return 1;
}
#endif

}  // namespace

bool netInit() {
#ifdef _WIN32
  static bool initialized = false;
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
  std::vector<std::string> rfc1918, other;
  auto classify = [&](uint32_t ip, const std::string& s) {
    uint8_t a = uint8_t((ip >> 24) & 0xFF);
    uint8_t b = uint8_t((ip >> 16) & 0xFF);
    if (a == 127 || ip == 0) return;
    if (a == 169 && b == 254) return;  // skip link-local APIPA
    bool isLan = (a == 192 && b == 168) || (a == 10) || (a == 172 && b >= 16 && b <= 31);
    auto& dst = isLan ? rfc1918 : other;
    if (std::find(dst.begin(), dst.end(), s) == dst.end()) dst.push_back(s);
  };
#ifdef _WIN32
  netInit();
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
        char buf[64] = {};
        std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                      (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
        classify(ip, buf);
      }
      freeaddrinfo(res);
    }
  }
#else
  struct ifaddrs* ifas = nullptr;
  if (getifaddrs(&ifas) == 0) {
    for (auto* ifa = ifas; ifa; ifa = ifa->ifa_next) {
      if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
      if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK)) continue;
      auto* sin = reinterpret_cast<struct sockaddr_in*>(ifa->ifa_addr);
      uint32_t ip = ntohl(sin->sin_addr.s_addr);
      char buf[INET_ADDRSTRLEN] = {};
      if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
        classify(ip, buf);
      }
    }
    freeifaddrs(ifas);
  }
#endif
  rfc1918.insert(rfc1918.end(), other.begin(), other.end());
  return rfc1918;
}

TcpConnection::TcpConnection(intptr_t sock, int boundPort, bool startWriter)
    : sock_(sock), boundPort_(boundPort) {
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

void TcpConnection::close() {
  bool wasClosed = closed_.exchange(true, std::memory_order_acq_rel);
  if (!wasClosed) {
    std::lock_guard<std::mutex> lk(sockMu_);
    shutdownNative(sock_);
  }
  sendCv_.notify_all();
}

void TcpConnection::sendByeAndClose(const std::string& reason) {
  if (!isOpen()) return;
  {
    std::lock_guard<std::mutex> lk(sendMu_);
    if (!closed_.load(std::memory_order_acquire)) {
      std::vector<uint8_t> buf;
      encodeFrame(MsgType::Bye, payloadBye(reason), buf);
      sendQueue_.push_back(OutItem{MsgType::Bye, std::move(buf)});
      drainOnClose_ = true;
    }
  }
  sendCv_.notify_all();
  // Give the writer thread a brief window (up to 80ms) to flush the Bye frame.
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
  struct addrinfo hints{};
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_family = AF_UNSPEC;
  struct addrinfo* res = nullptr;
  std::string ps = std::to_string(port);
  if (getaddrinfo(host.c_str(), ps.c_str(), &hints, &res) != 0) {
    err = "getaddrinfo failed for " + host;
    return nullptr;
  }

  // Try IPv4 candidates before IPv6 so LAN IPv4 servers match reliably.
  std::vector<struct addrinfo*> addrs;
  for (auto* ai = res; ai; ai = ai->ai_next) if (ai->ai_family == AF_INET) addrs.push_back(ai);
  for (auto* ai = res; ai; ai = ai->ai_next) if (ai->ai_family != AF_INET) addrs.push_back(ai);

  intptr_t sock = -1;
  for (auto* ai : addrs) {
    if (cancel && !cancel->load(std::memory_order_acquire)) break;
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
        int remaining = std::max(timeoutMs, 100);
        while (remaining > 0) {
          if (cancel && !cancel->load(std::memory_order_acquire)) break;
          int slice = std::min(remaining, 100);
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
          remaining -= slice;
        }
      }
    }
    if (connected) {
      setNonBlocking(s, false);
      configureDataSocket(s);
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
  return std::shared_ptr<TcpConnection>(new TcpConnection(sock, port, true));
}

std::shared_ptr<TcpConnection> TcpConnection::listenOn(const std::string& host, int port, std::string& err) {
  struct addrinfo hints{};
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_flags = AI_PASSIVE;
  std::string ps = std::to_string(port);

  // Explicit "0.0.0.0" or empty: bind IPv4 0.0.0.0 directly!
  // On Windows, getaddrinfo(nullptr, AF_UNSPEC) returns :: FIRST with IPV6_V6ONLY=1,
  // which completely blocks all IPv4 LAN clients.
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

  // Prefer IPv4 when multiple entries exist.
  std::vector<struct addrinfo*> addrs;
  for (auto* ai = res; ai; ai = ai->ai_next) if (ai->ai_family == AF_INET) addrs.push_back(ai);
  for (auto* ai = res; ai; ai = ai->ai_next) if (ai->ai_family != AF_INET) addrs.push_back(ai);

  intptr_t sock = -1;
  for (auto* ai : addrs) {
    intptr_t s = fromNative(::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol));
    if (s == -1) continue;
    int one = 1;
    setsockopt(toNative(s), SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));
    if (ai->ai_family == AF_INET6 && host == "::") {
      int zero = 0;
      setsockopt(toNative(s), IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&zero), sizeof(zero));
    }
    if (::bind(toNative(s), ai->ai_addr, SockLen(ai->ai_addrlen)) == 0 && ::listen(toNative(s), 16) == 0) {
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
  configureDataSocket(csock);
  return std::shared_ptr<TcpConnection>(new TcpConnection(csock, boundPort_, true));
}

bool TcpConnection::sendFrame(MsgType type, const std::vector<uint8_t>& payload) {
  if (closed_.load(std::memory_order_acquire) || sock_ == -1) return false;
  std::vector<uint8_t> buf;
  buf.reserve(12 + payload.size());
  encodeFrame(type, payload, buf);

  bool stalled = false;
  {
    std::lock_guard<std::mutex> lk(sendMu_);
    if (closed_.load(std::memory_order_acquire) || drainOnClose_) return false;
    if (type == MsgType::MouseMove && !sendQueue_.empty() && sendQueue_.back().type == MsgType::MouseMove) {
      // Coalesce consecutive MouseMove frames so congested links never build cursor lag.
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
  encodeFrame(type, payload, buf);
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

void TcpConnection::clearBulk() {
  std::lock_guard<std::mutex> lk(sendMu_);
  bulkQueue_.clear();
  bulkBytes_ = 0;
}

bool TcpConnection::sendAllRaw(const uint8_t* data, size_t len) {
  size_t sent = 0;
  while (sent < len) {
    if (closed_.load(std::memory_order_acquire)) return false;
#ifdef _WIN32
    int n = ::send(toNative(sock_), reinterpret_cast<const char*>(data + sent), int(len - sent), 0);
    if (n <= 0) {
      if (n < 0 && WSAGetLastError() == WSAEINTR) continue;
      return false;
    }
#else
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags |= MSG_NOSIGNAL;
#endif
    ssize_t n = ::send(toNative(sock_), data + sent, len - sent, flags);
    if (n <= 0) {
      if (n < 0 && errno == EINTR) continue;
      return false;
    }
#endif
    sent += size_t(n);
  }
  return true;
}

void TcpConnection::sendLoop() {
  while (true) {
    OutItem item;
    {
      std::unique_lock<std::mutex> lk(sendMu_);
      sendCv_.wait(lk, [&] {
        return !sendQueue_.empty() || !bulkQueue_.empty() || closed_.load(std::memory_order_acquire);
      });
      bool closed = closed_.load(std::memory_order_acquire);
      // After close only the regular queue is drained (Bye); bulk data is dropped.
      if (closed && (!drainOnClose_ || sendQueue_.empty())) break;
      if (!sendQueue_.empty()) {
        item = std::move(sendQueue_.front());
        sendQueue_.pop_front();
      } else {
        item = std::move(bulkQueue_.front());
        bulkQueue_.pop_front();
        bulkBytes_ -= std::min(bulkBytes_, item.bytes.size());
      }
      sending_ = true;
    }
    bool ok = sendAllRaw(item.bytes.data(), item.bytes.size());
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
  if (closed_.load(std::memory_order_acquire) || sock_ == -1) return 0;

  int w = waitReadable(sock_, timeoutMs);
  if (closed_.load(std::memory_order_acquire)) return 0;
  if (w == 0) { timedOut = true; return -1; }
  if (w < 0) return -1;

  while (true) {
#ifdef _WIN32
    int n = ::recv(toNative(sock_), reinterpret_cast<char*>(buf), int(cap), 0);
    if (n < 0) {
      int e = WSAGetLastError();
      if (e == WSAEINTR) continue;
      if (e == WSAETIMEDOUT || e == WSAEWOULDBLOCK) { timedOut = true; return -1; }
      return -1;
    }
    return n;
#else
    ssize_t n = ::recv(toNative(sock_), buf, cap, 0);
    if (n < 0) {
      if (errno == EINTR) continue;
      if (errno == EAGAIN || errno == EWOULDBLOCK) { timedOut = true; return -1; }
      return -1;
    }
    return int(n);
#endif
  }
}

}  // namespace osyn
