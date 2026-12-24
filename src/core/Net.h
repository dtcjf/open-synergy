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

bool netInit();  // Winsock init on Windows; ignores SIGPIPE on POSIX
std::vector<std::string> localIPv4Addresses();
std::vector<std::string> localBroadcastAddresses();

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
  intptr_t nativeHandle() const { return sock_; }

 private:
  struct OutItem {
    MsgType type;
    std::vector<uint8_t> bytes;
  };

  TcpConnection(intptr_t sock, int boundPort, bool startWriter, std::string peerAddr = "");
  void sendLoop();
  bool sendAllRaw(const uint8_t* data, size_t len);
  bool sendPacket(const uint8_t* data, size_t len);

  intptr_t sock_ = -1;
  int boundPort_ = 0;
  std::string peerAddr_;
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
