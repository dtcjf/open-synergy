#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "Protocol.h"

namespace osyn {

bool netInit();  // Winsock init on Windows; ignores SIGPIPE on POSIX
std::vector<std::string> localIPv4Addresses();

class TcpConnection {
 public:
  ~TcpConnection();
  TcpConnection(const TcpConnection&) = delete;
  TcpConnection& operator=(const TcpConnection&) = delete;

  // Connect with bounded timeout and optional cancellation flag (*cancel == false aborts).
  static std::shared_ptr<TcpConnection> connectTo(const std::string& host, int port, std::string& err,
                                                  int timeoutMs = 2000,
                                                  const std::atomic<bool>* cancel = nullptr);
  // Listen synchronously (so boundPort() is valid right after start). Port 0 = ephemeral.
  static std::shared_ptr<TcpConnection> listenOn(const std::string& host, int port, std::string& err);
  std::shared_ptr<TcpConnection> acceptNext(int timeoutMs, bool& failed);  // nullptr on timeout/closed

  // Non-blocking enqueue onto an internal writer thread (never blocks input hooks).
  bool sendFrame(MsgType type, const std::vector<uint8_t>& payload);
  // Low-priority enqueue for bulk data (clipboard chunks): only written when no
  // regular (input/heartbeat) frame is waiting, so big transfers never add input lag.
  bool sendBulkFrame(MsgType type, const std::vector<uint8_t>& payload);
  void clearBulk();  // drop not-yet-sent bulk frames (superseded transfer)
  // Best-effort enqueue Bye, wait briefly for flush, then close.
  void sendByeAndClose(const std::string& reason = "");

  // Returns >0 bytes read, 0 on clean EOF/closed, -1 on error/timeout (distinguish via timedOut).
  int recvSome(uint8_t* buf, size_t cap, bool& timedOut, int timeoutMs = 250);
  void close();
  bool isOpen() const { return !closed_.load(std::memory_order_acquire) && sock_ != -1; }
  int boundPort() const { return boundPort_; }
  intptr_t nativeHandle() const { return sock_; }

 private:
  struct OutItem {
    MsgType type;
    std::vector<uint8_t> bytes;
  };

  TcpConnection(intptr_t sock, int boundPort, bool startWriter);
  void sendLoop();
  bool sendAllRaw(const uint8_t* data, size_t len);

  intptr_t sock_ = -1;
  int boundPort_ = 0;
  std::atomic<bool> closed_{false};
  std::mutex sockMu_;

  std::mutex sendMu_;
  std::condition_variable sendCv_;
  std::deque<OutItem> sendQueue_;
  std::deque<OutItem> bulkQueue_;
  size_t bulkBytes_ = 0;
  bool drainOnClose_ = false;
  bool sending_ = false;
  std::thread sendThread_;
};

}  // namespace osyn
