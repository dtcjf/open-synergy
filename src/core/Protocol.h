#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace osyn {

enum class MsgType : uint8_t {
  Hello = 1,        // role u8, name (len u8 + bytes), width u16, height u16
  Enter = 2,        // name, x i32, y i32 (coords in that screen)
  Leave = 3,        // reason u8
  MouseMove = 4,    // x i32, y i32 (active client screen coords)
  MouseButton = 5,  // button u8 (1=left 2=right 3=middle), down u8
  MouseWheel = 6,   // dx i32, dy i32 (hundredths of a notch handled by sender rounding)
  Key = 7,          // hid u16, mods u16, down u8
  ReleaseAll = 8,   // no payload
  Heartbeat = 9,    // no payload
  Bye = 10,         // no payload
  Clipboard = 11,   // chunk: transferId u32, total u32, offset u32, bytes (serialized ClipboardContent)
};

struct Frame {
  MsgType type = MsgType::Heartbeat;
  std::vector<uint8_t> payload;
};

constexpr uint8_t kProtocolVersion = 1;
constexpr size_t kMaxPayload = 64 * 1024;

// Append a complete frame (12-byte header: "OSYN", ver u8, type u8, reserved u16, len u32 BE).
void encodeFrame(MsgType type, const std::vector<uint8_t>& payload, std::vector<uint8_t>& out);

// Incremental stream parser. Feed arbitrary chunks; next() yields frames.
class FrameParser {
 public:
  // Returns false on protocol error (bad magic / oversize).
  bool feed(const uint8_t* data, size_t len);
  bool next(Frame& out);
  bool bad() const { return bad_; }  // true after a protocol error (bad magic/version/length)
 private:
  std::vector<uint8_t> buf_;
  bool bad_ = false;
};

// Payload writers/readers (big-endian).
struct Writer {
  std::vector<uint8_t> b;
  void u8(uint8_t v); void u16(uint16_t v); void i32(int32_t v); void u32(uint32_t v);
  void str(const std::string& s);
};
struct Reader {
  const uint8_t* p; size_t len; size_t off = 0;
  explicit Reader(const std::vector<uint8_t>& v) : p(v.data()), len(v.size()) {}
  bool u8(uint8_t& v); bool u16(uint16_t& v); bool i32(int32_t& v); bool u32(uint32_t& v); bool str(std::string& s);
  size_t remaining() const { return off < len ? len - off : 0; }
  const uint8_t* cur() const { return p + off; }
  bool ok() const { return off <= len; }
};

std::vector<uint8_t> payloadHello(uint8_t role, const std::string& name, int w, int h);
std::vector<uint8_t> payloadEnter(const std::string& name, int x, int y);
std::vector<uint8_t> payloadLeave(uint8_t reason);
std::vector<uint8_t> payloadMove(int x, int y);
std::vector<uint8_t> payloadButton(int button, bool down);
std::vector<uint8_t> payloadWheel(int dx, int dy);
std::vector<uint8_t> payloadKey(uint16_t hid, uint16_t mods, bool down);
std::vector<uint8_t> payloadBye(const std::string& reason = "");
std::vector<uint8_t> payloadClipChunk(uint32_t transferId, uint32_t total, uint32_t offset,
                                      const uint8_t* data, size_t n);

}  // namespace osyn
