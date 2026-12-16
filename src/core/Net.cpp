#include "Net.h"
#include "Logger.h"
#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketInt = int;
// Winsock takes int* for address lengths; POSIX takes socklen_t*.
using SockLen = int;
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using SocketInt = int;
using SockLen = socklen_t;
#endif

namespace osyn {

bool netInit() {
#ifdef _WIN32
  WSADATA wsa{};
  return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
#else
  return true;
#endif
}

namespace {
void closeFd(int& fd) {
  if (fd < 0) return;
#ifdef _WIN32
  closesocket(SOCKET(fd));
#else
  ::close(fd);
#endif
  fd = -1;
}
void setRecvTimeout(int fd, int ms) {
#ifdef _WIN32
  DWORD tv = DWORD(ms);
  setsockopt(SOCKET(fd), SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
#else
  struct timeval tv; tv.tv_sec = ms / 1000; tv.tv_usec = (ms % 1000) * 1000;
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
}
}  // namespace

TcpConnection::~TcpConnection() { close(); }
void TcpConnection::close() { closeFd(fd_); }

std::shared_ptr<TcpConnection> TcpConnection::connectTo(const std::string& host, int port, std::string& err) {
  struct addrinfo hints{}; hints.ai_socktype = SOCK_STREAM; hints.ai_family = AF_UNSPEC;
  struct addrinfo* res = nullptr;
  std::string ps = std::to_string(port);
  if (getaddrinfo(host.c_str(), ps.c_str(), &hints, &res) != 0) { err = "getaddrinfo failed for " + host; return nullptr; }
  int fd = -1;
  for (auto* ai = res; ai; ai = ai->ai_next) {
    fd = int(socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol));
    if (fd < 0) continue;
    if (::connect(fd, ai->ai_addr, int(ai->ai_addrlen)) == 0) break;
    closeFd(fd);
  }
  freeaddrinfo(res);
  if (fd < 0) { err = "connect to " + host + ":" + ps + " failed"; return nullptr; }
  setRecvTimeout(fd, 1000);
  return std::shared_ptr<TcpConnection>(new TcpConnection(fd, port));
}

std::shared_ptr<TcpConnection> TcpConnection::listenOn(const std::string& host, int port, std::string& err) {
  struct addrinfo hints{}; hints.ai_socktype = SOCK_STREAM; hints.ai_family = AF_UNSPEC; hints.ai_flags = AI_PASSIVE;
  struct addrinfo* res = nullptr;
  std::string ps = std::to_string(port);
  std::string bindHost = (host == "0.0.0.0") ? "" : host;
  if (getaddrinfo(bindHost.empty() ? nullptr : bindHost.c_str(), ps.c_str(), &hints, &res) != 0) { err = "getaddrinfo(listen) failed"; return nullptr; }
  int fd = -1;
  for (auto* ai = res; ai; ai = ai->ai_next) {
    fd = int(socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol));
    if (fd < 0) continue;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));
    if (::bind(fd, ai->ai_addr, int(ai->ai_addrlen)) == 0 && ::listen(fd, 16) == 0) break;
    closeFd(fd);
  }
  freeaddrinfo(res);
  if (fd < 0) { err = "listen on " + host + ":" + ps + " failed"; return nullptr; }
  struct sockaddr_storage ss{}; SockLen sl = SockLen(sizeof(ss));
  int actual = port;
  if (getsockname(fd, reinterpret_cast<struct sockaddr*>(&ss), &sl) == 0) {
    if (ss.ss_family == AF_INET) actual = ntohs(reinterpret_cast<struct sockaddr_in*>(&ss)->sin_port);
    else if (ss.ss_family == AF_INET6) actual = ntohs(reinterpret_cast<struct sockaddr_in6*>(&ss)->sin6_port);
  }
  return std::shared_ptr<TcpConnection>(new TcpConnection(fd, actual));
}

std::shared_ptr<TcpConnection> TcpConnection::acceptNext(int timeoutMs, bool& failed) {
  failed = false;
  setRecvTimeout(fd_, timeoutMs);
  struct sockaddr_storage ss{}; SockLen sl = SockLen(sizeof(ss));
  int cfd = 0;
#ifdef _WIN32
  cfd = int(accept(SOCKET(fd_), reinterpret_cast<struct sockaddr*>(&ss), &sl));
  if (cfd < 0 && WSAGetLastError() != WSAETIMEDOUT) failed = true;
#else
  cfd = ::accept(fd_, reinterpret_cast<struct sockaddr*>(&ss), &sl);
  if (cfd < 0 && errno != EAGAIN && errno != EWOULDBLOCK) failed = true;
#endif
  if (cfd < 0) return nullptr;
  setRecvTimeout(cfd, 1000);
  return std::shared_ptr<TcpConnection>(new TcpConnection(cfd, boundPort_));
}

bool TcpConnection::sendFrame(MsgType type, const std::vector<uint8_t>& payload) {
  std::lock_guard<std::mutex> lk(sendMu_);
  if (fd_ < 0) return false;
  std::vector<uint8_t> buf;
  encodeFrame(type, payload, buf);
  size_t sent = 0;
  while (sent < buf.size()) {
    int n = 0;
#ifdef _WIN32
    n = ::send(SOCKET(fd_), reinterpret_cast<const char*>(buf.data() + sent), int(buf.size() - sent), 0);
#else
    n = int(::send(fd_, buf.data() + sent, buf.size() - sent, 0));
#endif
    if (n <= 0) return false;
    sent += size_t(n);
  }
  return true;
}

int TcpConnection::recvSome(uint8_t* buf, size_t cap, bool& timedOut) {
  timedOut = false;
  if (fd_ < 0) return -1;
  int n = 0;
#ifdef _WIN32
  n = ::recv(SOCKET(fd_), reinterpret_cast<char*>(buf), int(cap), 0);
  if (n < 0 && WSAGetLastError() == WSAETIMEDOUT) { timedOut = true; return -1; }
#else
  n = int(::recv(fd_, buf, cap, 0));
  if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) { timedOut = true; return -1; }
#endif
  if (n == 0) return 0;
  return n;
}

}  // namespace osyn
