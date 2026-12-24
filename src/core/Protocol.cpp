#include "Protocol.h"
#include <algorithm>
#include <cstddef>
#include <cstring>

namespace osyn {
namespace {
void put16(std::vector<uint8_t>& o, uint16_t v) {
  o.push_back(uint8_t(v >> 8));
  o.push_back(uint8_t(v));
}
void put32(std::vector<uint8_t>& o, uint32_t v) {
  o.push_back(uint8_t(v >> 24));
  o.push_back(uint8_t(v >> 16));
  o.push_back(uint8_t(v >> 8));
  o.push_back(uint8_t(v));
}
void put64(std::vector<uint8_t>& o, uint64_t v) {
  put32(o, uint32_t(v >> 32));
  put32(o, uint32_t(v & 0xFFFFFFFFu));
}
uint16_t get16(const uint8_t* p) { return uint16_t((unsigned(p[0]) << 8) | p[1]); }
uint32_t get32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
uint64_t get64(const uint8_t* p) { return (uint64_t(get32(p)) << 32) | uint64_t(get32(p + 4)); }
}  // namespace

bool encodeFrame(MsgType type, const std::vector<uint8_t>& payload, std::vector<uint8_t>& out) {
  if (payload.size() > kMaxPayload) return false;
  out.push_back('O');
  out.push_back('S');
  out.push_back('Y');
  out.push_back('N');
  out.push_back(kProtocolVersion);
  out.push_back(uint8_t(type));
  put16(out, 0);
  put32(out, uint32_t(payload.size()));
  out.insert(out.end(), payload.begin(), payload.end());
  return true;
}

bool FrameParser::feed(const uint8_t* data, size_t len) {
  if (bad_) return false;
  if (len == 0) return true;
  if (!data) {
    bad_ = true;
    return false;
  }
  if (readOff_ > 0 && readOff_ == buf_.size()) {
    buf_.clear();
    readOff_ = 0;
  } else if (readOff_ >= 65536 || (readOff_ > 4096 && readOff_ * 2 >= buf_.size())) {
    size_t rem = buf_.size() - readOff_;
    std::memmove(buf_.data(), buf_.data() + readOff_, rem);
    buf_.resize(rem);
    readOff_ = 0;
  }
  size_t curAvail = buf_.size() - readOff_;
  if (len > kMaxParserBuffer || curAvail > kMaxParserBuffer - len) {
    bad_ = true;
    buf_.clear();
    readOff_ = 0;
    return false;
  }
  buf_.insert(buf_.end(), data, data + len);
  return true;
}

bool FrameParser::next(Frame& out) {
  if (bad_) return false;
  size_t avail = buf_.size() - readOff_;
  if (avail < 12) return false;
  const uint8_t* p = buf_.data() + readOff_;
  if (!(p[0] == 'O' && p[1] == 'S' && p[2] == 'Y' && p[3] == 'N')) {
    bad_ = true;
    return false;
  }
  if (p[4] != kProtocolVersion) {
    bad_ = true;
    return false;
  }
  uint32_t plen = get32(p + 8);
  if (plen > kMaxPayload) {
    bad_ = true;
    return false;
  }
  if (avail < 12 + size_t(plen)) return false;
  out.type = MsgType(p[5]);
  out.payload.assign(p + 12, p + 12 + plen);
  readOff_ += 12 + size_t(plen);
  if (readOff_ == buf_.size()) {
    buf_.clear();
    readOff_ = 0;
  }
  return true;
}

void Writer::u8(uint8_t v) { b.push_back(v); }
void Writer::u16(uint16_t v) { put16(b, v); }
void Writer::u32(uint32_t v) { put32(b, v); }
void Writer::i32(int32_t v) { put32(b, uint32_t(v)); }
void Writer::u64(uint64_t v) { put64(b, v); }
void Writer::str(const std::string& s) {
  size_t n = std::min<size_t>(s.size(), 255);
  // Avoid splitting a multi-byte UTF-8 codepoint at byte boundary 255.
  if (n < s.size()) {
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0u) == 0x80u) {
      --n;
    }
  }
  u8(uint8_t(n));
  b.insert(b.end(), s.begin(), s.begin() + std::ptrdiff_t(n));
}
void Writer::bytes(const uint8_t* p, size_t n) {
  if (n && p) b.insert(b.end(), p, p + n);
}

bool Reader::u8(uint8_t& v) { if (!p || len - off < 1) return false; v = p[off++]; return true; }
bool Reader::u16(uint16_t& v) { if (!p || len - off < 2) return false; v = get16(p + off); off += 2; return true; }
bool Reader::i32(int32_t& v) { if (!p || len - off < 4) return false; v = int32_t(get32(p + off)); off += 4; return true; }
bool Reader::u32(uint32_t& v) { if (!p || len - off < 4) return false; v = get32(p + off); off += 4; return true; }
bool Reader::u64(uint64_t& v) { if (!p || len - off < 8) return false; v = get64(p + off); off += 8; return true; }
bool Reader::str(std::string& s) {
  if (!p || len - off < 1) return false;
  uint8_t n = p[off];
  if (len - off - 1 < size_t(n)) return false;
  ++off;
  s.assign(reinterpret_cast<const char*>(p + off), n);
  off += n;
  return true;
}

std::vector<uint8_t> payloadHello(uint8_t role, const std::string& name, int w, int h) {
  Writer wr;
  wr.u8(role);
  wr.str(name);
  wr.u16(uint16_t(std::clamp(w, 0, 65535)));
  wr.u16(uint16_t(std::clamp(h, 0, 65535)));
  return wr.b;
}
std::vector<uint8_t> payloadEnter(const std::string& name, int x, int y) {
  Writer wr; wr.str(name); wr.i32(x); wr.i32(y); return wr.b;
}
std::vector<uint8_t> payloadLeave(uint8_t reason) { Writer wr; wr.u8(reason); return wr.b; }
std::vector<uint8_t> payloadMove(int x, int y) { Writer wr; wr.i32(x); wr.i32(y); return wr.b; }
std::vector<uint8_t> payloadButton(int button, bool down) {
  Writer wr; wr.u8(uint8_t(button)); wr.u8(down ? 1 : 0); return wr.b;
}
std::vector<uint8_t> payloadWheel(int dx, int dy) { Writer wr; wr.i32(dx); wr.i32(dy); return wr.b; }
std::vector<uint8_t> payloadWheelSmooth(int dx120, int dy120, uint8_t flags) {
  Writer wr; wr.i32(dx120); wr.i32(dy120); wr.u8(flags); return wr.b;
}
std::vector<uint8_t> payloadKey(uint16_t hid, uint16_t mods, bool down) {
  Writer wr; wr.u16(hid); wr.u16(mods); wr.u8(down ? 1 : 0); return wr.b;
}
std::vector<uint8_t> payloadKeyUnicode(uint32_t codepoint, bool down) {
  Writer wr; wr.u32(codepoint); wr.u8(down ? 1 : 0); return wr.b;
}
std::vector<uint8_t> payloadBye(const std::string& reason) {
  if (reason.empty()) return {};
  Writer wr; wr.str(reason); return wr.b;
}
std::vector<uint8_t> payloadClipChunk(uint32_t transferId, uint32_t total, uint32_t offset,
                                      const uint8_t* data, size_t n) {
  Writer wr;
  wr.b.reserve(12 + n);
  wr.u32(transferId); wr.u32(total); wr.u32(offset);
  wr.bytes(data, n);
  return wr.b;
}
std::vector<uint8_t> payloadClipStreamStart(uint32_t transferId, uint64_t totalBytes, uint8_t flags) {
  Writer wr;
  wr.u32(transferId); wr.u64(totalBytes); wr.u8(flags);
  return wr.b;
}
std::vector<uint8_t> payloadClipStreamChunk(uint32_t transferId, uint32_t seq, const uint8_t* data, size_t n) {
  Writer wr;
  wr.b.reserve(8 + n);
  wr.u32(transferId); wr.u32(seq);
  wr.bytes(data, n);
  return wr.b;
}
std::vector<uint8_t> payloadClipStreamEnd(uint32_t transferId, uint64_t hash, uint8_t status) {
  Writer wr;
  wr.u32(transferId); wr.u64(hash); wr.u8(status);
  return wr.b;
}
std::vector<uint8_t> payloadClipMeta(uint32_t metaId, uint64_t totalBytes, uint8_t flags, const std::string& summary) {
  Writer wr;
  wr.u32(metaId); wr.u64(totalBytes); wr.u8(flags); wr.str(summary);
  return wr.b;
}
std::vector<uint8_t> payloadClipRequest(uint32_t metaId) {
  Writer wr; wr.u32(metaId); return wr.b;
}
std::vector<uint8_t> payloadDragStart(uint32_t transferId, uint64_t totalBytes, uint32_t fileCount) {
  Writer wr; wr.u32(transferId); wr.u64(totalBytes); wr.u32(fileCount); return wr.b;
}
std::vector<uint8_t> payloadDragChunk(uint32_t transferId, uint32_t seq, const uint8_t* data, size_t n) {
  Writer wr;
  wr.b.reserve(8 + n);
  wr.u32(transferId); wr.u32(seq);
  wr.bytes(data, n);
  return wr.b;
}
std::vector<uint8_t> payloadDragEnd(uint32_t transferId, int x, int y, uint8_t status) {
  Writer wr; wr.u32(transferId); wr.i32(x); wr.i32(y); wr.u8(status); return wr.b;
}

}  // namespace osyn
