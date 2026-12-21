#include "Protocol.h"
#include <cstring>

namespace osyn {
namespace {
void put16(std::vector<uint8_t>& o, uint16_t v) { o.push_back(uint8_t(v >> 8)); o.push_back(uint8_t(v)); }
void put32(std::vector<uint8_t>& o, uint32_t v) { o.push_back(uint8_t(v >> 24)); o.push_back(uint8_t(v >> 16)); o.push_back(uint8_t(v >> 8)); o.push_back(uint8_t(v)); }
uint16_t get16(const uint8_t* p) { return uint16_t((unsigned(p[0]) << 8) | p[1]); }
uint32_t get32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
}  // namespace

void encodeFrame(MsgType type, const std::vector<uint8_t>& payload, std::vector<uint8_t>& out) {
  out.push_back('O'); out.push_back('S'); out.push_back('Y'); out.push_back('N');
  out.push_back(kProtocolVersion);
  out.push_back(uint8_t(type));
  put16(out, 0);
  put32(out, uint32_t(payload.size()));
  out.insert(out.end(), payload.begin(), payload.end());
}

bool FrameParser::feed(const uint8_t* data, size_t len) {
  if (len == 0) return true;
  buf_.insert(buf_.end(), data, data + len);
  return true;
}

bool FrameParser::next(Frame& out) {
  if (buf_.size() < 12) return false;
  if (!(buf_[0] == 'O' && buf_[1] == 'S' && buf_[2] == 'Y' && buf_[3] == 'N')) { bad_ = true; return false; }
  if (buf_[4] != kProtocolVersion) { bad_ = true; return false; }
  uint32_t plen = get32(&buf_[8]);  // magic(4) ver(1) type(1) reserved(2) len(4) = 12-byte header
  if (plen > kMaxPayload) { bad_ = true; return false; }
  if (buf_.size() < 12 + size_t(plen)) return false;
  out.type = MsgType(buf_[5]);
  out.payload.assign(buf_.begin() + 12, buf_.begin() + 12 + plen);
  buf_.erase(buf_.begin(), buf_.begin() + 12 + plen);
  return true;
}

void Writer::u8(uint8_t v) { b.push_back(v); }
void Writer::u16(uint16_t v) { put16(b, v); }
void Writer::u32(uint32_t v) { put32(b, v); }
void Writer::i32(int32_t v) { put32(b, uint32_t(v)); }
void Writer::str(const std::string& s) {
  size_t n = std::min<size_t>(s.size(), 255);
  u8(uint8_t(n));
  b.insert(b.end(), s.begin(), s.begin() + ptrdiff_t(n));
}

bool Reader::u8(uint8_t& v) { if (off + 1 > len) return false; v = p[off++]; return true; }
bool Reader::u16(uint16_t& v) { if (off + 2 > len) return false; v = get16(p + off); off += 2; return true; }
bool Reader::i32(int32_t& v) { if (off + 4 > len) return false; v = int32_t(get32(p + off)); off += 4; return true; }
bool Reader::u32(uint32_t& v) { if (off + 4 > len) return false; v = get32(p + off); off += 4; return true; }
bool Reader::str(std::string& s) { uint8_t n; if (!u8(n)) return false; if (off + n > len) return false; s.assign(reinterpret_cast<const char*>(p + off), n); off += n; return true; }

std::vector<uint8_t> payloadHello(uint8_t role, const std::string& name, int w, int h) {
  Writer wr; wr.u8(role); wr.str(name); wr.u16(uint16_t(w)); wr.u16(uint16_t(h)); return wr.b;
}
std::vector<uint8_t> payloadEnter(const std::string& name, int x, int y) {
  Writer wr; wr.str(name); wr.i32(x); wr.i32(y); return wr.b;
}
std::vector<uint8_t> payloadLeave(uint8_t reason) { Writer wr; wr.u8(reason); return wr.b; }
std::vector<uint8_t> payloadMove(int x, int y) { Writer wr; wr.i32(x); wr.i32(y); return wr.b; }
std::vector<uint8_t> payloadButton(int button, bool down) { Writer wr; wr.u8(uint8_t(button)); wr.u8(down ? 1 : 0); return wr.b; }
std::vector<uint8_t> payloadWheel(int dx, int dy) { Writer wr; wr.i32(dx); wr.i32(dy); return wr.b; }
std::vector<uint8_t> payloadKey(uint16_t hid, uint16_t mods, bool down) { Writer wr; wr.u16(hid); wr.u16(mods); wr.u8(down ? 1 : 0); return wr.b; }
std::vector<uint8_t> payloadBye(const std::string& reason) {
  if (reason.empty()) return {};
  Writer wr; wr.str(reason); return wr.b;
}
std::vector<uint8_t> payloadClipChunk(uint32_t transferId, uint32_t total, uint32_t offset,
                                      const uint8_t* data, size_t n) {
  Writer wr;
  wr.b.reserve(12 + n);
  wr.u32(transferId); wr.u32(total); wr.u32(offset);
  if (n) wr.b.insert(wr.b.end(), data, data + n);
  return wr.b;
}

}  // namespace osyn
