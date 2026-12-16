#pragma once
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "Protocol.h"

namespace osyn {

bool netInit();  // Winsock init on Windows; no-op elsewhere

class TcpConnection {
 public:
  ~TcpConnection();
  TcpConnection(const TcpConnection&) = delete;
  TcpConnection& operator=(const TcpConnection&) = delete;

  static std::shared_ptr<TcpConnection> connectTo(const std::string& host, int port, std::string& err);
  // Listen synchronously (so boundPort() is valid right after start). Port 0 = ephemeral.
  static std::shared_ptr<TcpConnection> listenOn(const std::string& host, int port, std::string& err);
  std::shared_ptr<TcpConnection> acceptNext(int timeoutMs, bool& failed);  // nullptr on timeout/closed
  bool sendFrame(MsgType type, const std::vector<uint8_t>& payload);
  // Returns >0 bytes read, 0 on clean EOF, -1 on error/timeout (distinguish via timedOut param)
  int recvSome(uint8_t* buf, size_t cap, bool& timedOut);
  void close();
  bool isOpen() const { return fd_ >= 0; }
  int boundPort() const { return boundPort_; }
  int nativeHandle() const { return fd_; }
 private:
  TcpConnection(int fd, int boundPort) : fd_(fd), boundPort_(boundPort) {}
  int fd_ = -1;
  int boundPort_ = 0;
  std::mutex sendMu_;
};

}  // namespace osyn
