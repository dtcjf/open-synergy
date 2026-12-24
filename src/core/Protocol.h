#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace osyn {

enum class MsgType : uint8_t {
  Hello = 1,                // role u8, name str, width u16, height u16[, extra flags/geom]
  Enter = 2,                // name str, x i32, y i32 (coords in that screen)
  Leave = 3,                // reason u8
  MouseMove = 4,            // x i32, y i32 (active client screen coords)
  MouseButton = 5,          // button u8 (1=left 2=right 3=middle 4=x1 5=x2), down u8
  MouseWheel = 6,           // dx i32 (+right), dy i32 (+up) in notches
  Key = 7,                  // hid u16, mods u16, down u8
  ReleaseAll = 8,           // no payload
  Heartbeat = 9,            // no payload
  Bye = 10,                 // optional reason str
  Clipboard = 11,           // legacy small blob chunk: transferId u32, total u32, offset u32, bytes
  ClipboardStreamStart = 12,// streaming start: transferId u32, totalBytes u64, flags u8
  ClipboardStreamChunk = 13,// streaming chunk: transferId u32, seq u32, raw OSCB stream bytes
  ClipboardStreamEnd = 14,  // streaming end: transferId u32, hash u64, status u8 (0=ok,1=cancel,2=err)
  ClipboardMeta = 15,       // lazy clipboard announce: metaId u32, totalBytes u64, flags u8, summary str
  ClipboardRequest = 16,    // lazy clipboard pull request: metaId u32
  ScreenGeometry = 17,      // hot display update: vx i32, vy i32, vw u32, vh u32, count u8, [x,y,w,h,primary]...
  WakeUp = 18,              // wake remote display/screensaver
  MouseWheelSmooth = 19,    // high-res scroll: dx i32, dy i32 (1/120 notch units; +right, +up), flags u8
  KeyUnicode = 20,          // Unicode codepoint fallback: codepoint u32, down u8
  DragDropStart = 21,       // cross-machine drag start: transferId u32, totalBytes u64, count u32
  DragDropChunk = 22,       // cross-machine drag chunk: transferId u32, seq u32, raw stream bytes
  DragDropEnd = 23,         // cross-machine drag end: transferId u32, x i32, y i32, status u8
};

struct Frame {
  MsgType type = MsgType::Heartbeat;
  std::vector<uint8_t> payload;
};

constexpr uint8_t kProtocolVersion = 1;
constexpr size_t kMaxPayload = 64 * 1024;
constexpr size_t kMaxParserBuffer = 2 * (kMaxPayload + 12);

// Append a complete frame (12-byte header: "OSYN", ver u8, type u8, reserved u16, len u32 BE).
// Returns false if payload exceeds kMaxPayload.
bool encodeFrame(MsgType type, const std::vector<uint8_t>& payload, std::vector<uint8_t>& out);

// Incremental stream parser with read cursor (avoids O(N) front-erase per frame).
class FrameParser {
 public:
  bool feed(const uint8_t* data, size_t len);
  bool next(Frame& out);
  bool bad() const { return bad_; }
  void reset() { buf_.clear(); readOff_ = 0; bad_ = false; }

 private:
  std::vector<uint8_t> buf_;
  size_t readOff_ = 0;
  bool bad_ = false;
};

// Payload writers/readers (big-endian).
struct Writer {
  std::vector<uint8_t> b;
  void u8(uint8_t v);
  void u16(uint16_t v);
  void i32(int32_t v);
  void u32(uint32_t v);
  void u64(uint64_t v);
  void str(const std::string& s);
  void bytes(const uint8_t* p, size_t n);
};
struct Reader {
  const uint8_t* p;
  size_t len;
  size_t off = 0;
  explicit Reader(const std::vector<uint8_t>& v) : p(v.data()), len(v.size()) {}
  Reader(const uint8_t* ptr, size_t n) : p(ptr), len(ptr ? n : 0) {}
  bool u8(uint8_t& v);
  bool u16(uint16_t& v);
  bool i32(int32_t& v);
  bool u32(uint32_t& v);
  bool u64(uint64_t& v);
  bool str(std::string& s);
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
std::vector<uint8_t> payloadWheelSmooth(int dx120, int dy120, uint8_t flags = 0);
std::vector<uint8_t> payloadKey(uint16_t hid, uint16_t mods, bool down);
std::vector<uint8_t> payloadKeyUnicode(uint32_t codepoint, bool down);
std::vector<uint8_t> payloadBye(const std::string& reason = "");
std::vector<uint8_t> payloadClipChunk(uint32_t transferId, uint32_t total, uint32_t offset,
                                      const uint8_t* data, size_t n);
std::vector<uint8_t> payloadClipStreamStart(uint32_t transferId, uint64_t totalBytes, uint8_t flags);
std::vector<uint8_t> payloadClipStreamChunk(uint32_t transferId, uint32_t seq, const uint8_t* data, size_t n);
std::vector<uint8_t> payloadClipStreamEnd(uint32_t transferId, uint64_t hash, uint8_t status);
std::vector<uint8_t> payloadClipMeta(uint32_t metaId, uint64_t totalBytes, uint8_t flags, const std::string& summary);
std::vector<uint8_t> payloadClipRequest(uint32_t metaId);
std::vector<uint8_t> payloadDragStart(uint32_t transferId, uint64_t totalBytes, uint32_t fileCount);
std::vector<uint8_t> payloadDragChunk(uint32_t transferId, uint32_t seq, const uint8_t* data, size_t n);
std::vector<uint8_t> payloadDragEnd(uint32_t transferId, int x, int y, uint8_t status);

}  // namespace osyn
