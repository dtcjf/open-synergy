#include "Crypto.h"
#include "Net.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#elif defined(__APPLE__)
#include <stdlib.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace osyn {
namespace crypto {
namespace {

// ---- SHA-256 (FIPS 180-4) ----
constexpr uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

inline uint32_t rotr32(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }
inline uint32_t rotl32(uint32_t x, unsigned n) { return (x << n) | (x >> (32 - n)); }

inline uint32_t loadBE32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
inline void storeBE32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v);
}
inline uint32_t loadLE32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
inline void storeLE32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); p[2] = uint8_t(v >> 16); p[3] = uint8_t(v >> 24);
}
inline void storeLE64(uint8_t* p, uint64_t v) {
  storeLE32(p, uint32_t(v & 0xFFFFFFFFu));
  storeLE32(p + 4, uint32_t(v >> 32));
}

struct Sha256Ctx {
  uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                   0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  uint8_t buf[64]{};
  size_t bufLen = 0;
  uint64_t totalBits = 0;

  void compress(const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) w[i] = loadBE32(block + i * 4);
    for (int i = 16; i < 64; ++i) {
      uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
      uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
      uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
      uint32_t ch = (e & f) ^ ((~e) & g);
      uint32_t t1 = hh + S1 + ch + kSha256K[i] + w[i];
      uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
      uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t t2 = S0 + maj;
      hh = g; g = f; f = e; e = d + t1;
      d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }

  void update(const uint8_t* data, size_t len) {
    if (!data || len == 0) return;
    totalBits += uint64_t(len) * 8;
    size_t i = 0;
    if (bufLen > 0) {
      size_t take = std::min(64 - bufLen, len);
      std::memcpy(buf + bufLen, data, take);
      bufLen += take;
      i += take;
      if (bufLen == 64) { compress(buf); bufLen = 0; }
    }
    while (i + 64 <= len) {
      compress(data + i);
      i += 64;
    }
    if (i < len) {
      bufLen = len - i;
      std::memcpy(buf, data + i, bufLen);
    }
  }

  Bytes32 finish() {
    uint8_t pad = 0x80;
    uint64_t bits = totalBits;
    update(&pad, 1);
    uint8_t zero = 0;
    while (bufLen != 56) update(&zero, 1);
    uint8_t lenBytes[8];
    storeBE32(lenBytes, uint32_t(bits >> 32));
    storeBE32(lenBytes + 4, uint32_t(bits & 0xFFFFFFFFu));
    update(lenBytes, 8);
    Bytes32 out{};
    for (int i = 0; i < 8; ++i) storeBE32(out.data() + i * 4, h[i]);
    return out;
  }
};

// ---- X25519 (RFC 7748, TweetNaCl 16x16-bit limbs, 32-bit/64-bit portable) ----
using gf = int64_t[16];

void set25519(gf r, const gf a) {
  for (int i = 0; i < 16; ++i) r[i] = a[i];
}

void car25519(gf o) {
  for (int i = 0; i < 16; ++i) {
    o[i] += (1LL << 16);
    int64_t c = o[i] >> 16;
    o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
    o[i] -= c << 16;
  }
}

void sel25519(gf p, gf q, int b) {
  int64_t c = ~(int64_t(b) - 1);
  for (int i = 0; i < 16; ++i) {
    int64_t t = c & (p[i] ^ q[i]);
    p[i] ^= t;
    q[i] ^= t;
  }
}

void pack25519(uint8_t o[32], const gf n) {
  gf t, m;
  for (int i = 0; i < 16; ++i) t[i] = n[i];
  car25519(t); car25519(t); car25519(t);
  for (int j = 0; j < 2; ++j) {
    m[0] = t[0] - 0xffed;
    for (int i = 1; i < 15; ++i) {
      m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
      m[i - 1] &= 0xffff;
    }
    m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
    int b = int((m[15] >> 16) & 1);
    m[14] &= 0xffff;
    sel25519(t, m, 1 - b);
  }
  for (int i = 0; i < 16; ++i) {
    o[2 * i] = uint8_t(t[i] & 0xff);
    o[2 * i + 1] = uint8_t(t[i] >> 8);
  }
}

void unpack25519(gf o, const uint8_t n[32]) {
  for (int i = 0; i < 16; ++i) o[i] = int64_t(n[2 * i]) + (int64_t(n[2 * i + 1]) << 8);
  o[15] &= 0x7fff;
}

void A(gf o, const gf a, const gf b) { for (int i = 0; i < 16; ++i) o[i] = a[i] + b[i]; }
void Z(gf o, const gf a, const gf b) { for (int i = 0; i < 16; ++i) o[i] = a[i] - b[i]; }

void M(gf o, const gf a, const gf b) {
  int64_t t[31]{};
  for (int i = 0; i < 16; ++i)
    for (int j = 0; j < 16; ++j)
      t[i + j] += a[i] * b[j];
  for (int i = 0; i < 15; ++i) t[i] += 38 * t[i + 16];
  for (int i = 0; i < 16; ++i) o[i] = t[i];
  car25519(o);
  car25519(o);
}

void S(gf o, const gf a) { M(o, a, a); }

void inv25519(gf o, const gf i) {
  gf c;
  set25519(c, i);
  for (int a = 253; a >= 0; --a) {
    S(c, c);
    if (a != 2 && a != 4) M(c, c, i);
  }
  set25519(o, c);
}

// ---- ChaCha20 (RFC 8439) ----
inline void quarterRound(uint32_t& a, uint32_t& b, uint32_t& c, uint32_t& d) {
  a += b; d ^= a; d = rotl32(d, 16);
  c += d; b ^= c; b = rotl32(b, 12);
  a += b; d ^= a; d = rotl32(d, 8);
  c += d; b ^= c; b = rotl32(b, 7);
}

void chacha20Block(const Bytes32& key, uint32_t counter, const Bytes12& nonce, uint8_t out[64]) {
  uint32_t st[16] = {
      0x61707865u, 0x3320646eu, 0x79622d32u, 0x6b206574u,
      loadLE32(key.data() + 0),  loadLE32(key.data() + 4),
      loadLE32(key.data() + 8),  loadLE32(key.data() + 12),
      loadLE32(key.data() + 16), loadLE32(key.data() + 20),
      loadLE32(key.data() + 24), loadLE32(key.data() + 28),
      counter,
      loadLE32(nonce.data() + 0), loadLE32(nonce.data() + 4), loadLE32(nonce.data() + 8)};
  uint32_t x[16];
  std::memcpy(x, st, sizeof(x));
  for (int i = 0; i < 10; ++i) {
    quarterRound(x[0], x[4], x[8],  x[12]);
    quarterRound(x[1], x[5], x[9],  x[13]);
    quarterRound(x[2], x[6], x[10], x[14]);
    quarterRound(x[3], x[7], x[11], x[15]);
    quarterRound(x[0], x[5], x[10], x[15]);
    quarterRound(x[1], x[6], x[11], x[12]);
    quarterRound(x[2], x[7], x[8],  x[13]);
    quarterRound(x[3], x[4], x[9],  x[14]);
  }
  for (int i = 0; i < 16; ++i) storeLE32(out + i * 4, x[i] + st[i]);
}

void chacha20Xor(const Bytes32& key, uint32_t counter, const Bytes12& nonce,
                 const uint8_t* in, uint8_t* out, size_t len) {
  uint8_t ks[64];
  size_t off = 0;
  while (off < len) {
    chacha20Block(key, counter++, nonce, ks);
    size_t n = std::min<size_t>(64, len - off);
    for (size_t i = 0; i < n; ++i) out[off + i] = in[off + i] ^ ks[i];
    off += n;
  }
}

// ---- Poly1305 (RFC 8439, 26-bit limbs, portable to 32-bit x86) ----
struct Poly1305 {
  uint32_t r[5]{};
  uint32_t h[5]{};
  uint32_t pad[4]{};
  uint8_t buf[16]{};
  size_t leftover = 0;

  explicit Poly1305(const uint8_t key[32]) {
    r[0] = (loadLE32(key + 0)) & 0x3ffffffu;
    r[1] = (loadLE32(key + 3) >> 2) & 0x3ffff03u;
    r[2] = (loadLE32(key + 6) >> 4) & 0x3ffc0ffu;
    r[3] = (loadLE32(key + 9) >> 6) & 0x3f03fffu;
    r[4] = (loadLE32(key + 12) >> 8) & 0x00fffffu;
    pad[0] = loadLE32(key + 16);
    pad[1] = loadLE32(key + 20);
    pad[2] = loadLE32(key + 24);
    pad[3] = loadLE32(key + 28);
  }

  void block(const uint8_t m[16], bool isFinal) {
    uint32_t hibit = isFinal ? 0u : (1u << 24);
    uint32_t r0 = r[0], r1 = r[1], r2 = r[2], r3 = r[3], r4 = r[4];
    uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
    uint32_t h0 = h[0] + (loadLE32(m + 0) & 0x3ffffffu);
    uint32_t h1 = h[1] + ((loadLE32(m + 3) >> 2) & 0x3ffffffu);
    uint32_t h2 = h[2] + ((loadLE32(m + 6) >> 4) & 0x3ffffffu);
    uint32_t h3 = h[3] + ((loadLE32(m + 9) >> 6) & 0x3ffffffu);
    uint32_t h4 = h[4] + ((loadLE32(m + 12) >> 8) | hibit);

    uint64_t d0 = uint64_t(h0) * r0 + uint64_t(h1) * s4 + uint64_t(h2) * s3 + uint64_t(h3) * s2 + uint64_t(h4) * s1;
    uint64_t d1 = uint64_t(h0) * r1 + uint64_t(h1) * r0 + uint64_t(h2) * s4 + uint64_t(h3) * s3 + uint64_t(h4) * s2;
    uint64_t d2 = uint64_t(h0) * r2 + uint64_t(h1) * r1 + uint64_t(h2) * r0 + uint64_t(h3) * s4 + uint64_t(h4) * s3;
    uint64_t d3 = uint64_t(h0) * r3 + uint64_t(h1) * r2 + uint64_t(h2) * r1 + uint64_t(h3) * r0 + uint64_t(h4) * s4;
    uint64_t d4 = uint64_t(h0) * r4 + uint64_t(h1) * r3 + uint64_t(h2) * r2 + uint64_t(h3) * r1 + uint64_t(h4) * r0;

    uint32_t c;
    c = uint32_t(d0 >> 26); h0 = uint32_t(d0) & 0x3ffffffu; d1 += c;
    c = uint32_t(d1 >> 26); h1 = uint32_t(d1) & 0x3ffffffu; d2 += c;
    c = uint32_t(d2 >> 26); h2 = uint32_t(d2) & 0x3ffffffu; d3 += c;
    c = uint32_t(d3 >> 26); h3 = uint32_t(d3) & 0x3ffffffu; d4 += c;
    c = uint32_t(d4 >> 26); h4 = uint32_t(d4) & 0x3ffffffu; h0 += c * 5;
    c = h0 >> 26; h0 &= 0x3ffffffu; h1 += c;

    h[0] = h0; h[1] = h1; h[2] = h2; h[3] = h3; h[4] = h4;
  }

  void update(const uint8_t* m, size_t bytes) {
    if (!m || bytes == 0) return;
    if (leftover) {
      size_t want = std::min(16 - leftover, bytes);
      std::memcpy(buf + leftover, m, want);
      bytes -= want; m += want; leftover += want;
      if (leftover < 16) return;
      block(buf, false);
      leftover = 0;
    }
    while (bytes >= 16) {
      block(m, false);
      m += 16; bytes -= 16;
    }
    if (bytes) {
      std::memcpy(buf, m, bytes);
      leftover = bytes;
    }
  }

  void pad16(size_t n) {
    size_t rem = n & 15;
    if (rem) {
      uint8_t zeros[16]{};
      update(zeros, 16 - rem);
    }
  }

  Bytes16 finish() {
    if (leftover) {
      buf[leftover++] = 1;
      while (leftover < 16) buf[leftover++] = 0;
      block(buf, true);
      leftover = 0;
    }
    uint32_t h0 = h[0], h1 = h[1], h2 = h[2], h3 = h[3], h4 = h[4];
    uint32_t c;
    c = h1 >> 26; h1 &= 0x3ffffffu; h2 += c;
    c = h2 >> 26; h2 &= 0x3ffffffu; h3 += c;
    c = h3 >> 26; h3 &= 0x3ffffffu; h4 += c;
    c = h4 >> 26; h4 &= 0x3ffffffu; h0 += c * 5;
    c = h0 >> 26; h0 &= 0x3ffffffu; h1 += c;

    uint32_t g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3ffffffu;
    uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3ffffffu;
    uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3ffffffu;
    uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3ffffffu;
    uint32_t g4 = h4 + c - (1u << 26);

    uint32_t mask = (g4 >> 31) - 1u;
    g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0; h1 = (h1 & mask) | g1; h2 = (h2 & mask) | g2;
    h3 = (h3 & mask) | g3; h4 = (h4 & mask) | g4;

    h0 = (h0)       | (h1 << 26);
    h1 = (h1 >> 6)  | (h2 << 20);
    h2 = (h2 >> 12) | (h3 << 14);
    h3 = (h3 >> 18) | (h4 << 8);

    uint64_t f;
    f = uint64_t(h0) + pad[0];              h0 = uint32_t(f);
    f = uint64_t(h1) + pad[1] + (f >> 32);  h1 = uint32_t(f);
    f = uint64_t(h2) + pad[2] + (f >> 32);  h2 = uint32_t(f);
    f = uint64_t(h3) + pad[3] + (f >> 32);  h3 = uint32_t(f);

    Bytes16 mac{};
    storeLE32(mac.data() + 0, h0);
    storeLE32(mac.data() + 4, h1);
    storeLE32(mac.data() + 8, h2);
    storeLE32(mac.data() + 12, h3);
    return mac;
  }
};

Bytes16 computeAeadTag(const Bytes32& key, const Bytes12& nonce,
                       const uint8_t* aad, size_t aadLen,
                       const uint8_t* ct, size_t ctLen) {
  uint8_t otk[64];
  chacha20Block(key, 0, nonce, otk);
  Poly1305 poly(otk);
  if (aadLen) {
    poly.update(aad, aadLen);
    poly.pad16(aadLen);
  }
  if (ctLen) {
    poly.update(ct, ctLen);
    poly.pad16(ctLen);
  }
  uint8_t lens[16];
  storeLE64(lens, uint64_t(aadLen));
  storeLE64(lens + 8, uint64_t(ctLen));
  poly.update(lens, 16);
  return poly.finish();
}

bool ctEqual(const uint8_t* a, const uint8_t* b, size_t n) {
  uint8_t diff = 0;
  for (size_t i = 0; i < n; ++i) diff |= (a[i] ^ b[i]);
  return diff == 0;
}

}  // namespace

bool randomBytes(uint8_t* out, size_t n) {
  if (!out || n == 0) return true;
#ifdef _WIN32
  HCRYPTPROV prov = 0;
  if (!CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
    return false;
  }
  BOOL ok = CryptGenRandom(prov, DWORD(n), out);
  CryptReleaseContext(prov, 0);
  return ok != FALSE;
#elif defined(__APPLE__)
  arc4random_buf(out, n);
  return true;
#else
  int fd = ::open("/dev/urandom", O_RDONLY);
  if (fd < 0) return false;
  size_t got = 0;
  while (got < n) {
    ssize_t r = ::read(fd, out + got, n - got);
    if (r <= 0) { ::close(fd); return false; }
    got += size_t(r);
  }
  ::close(fd);
  return true;
#endif
}

Bytes32 sha256(const uint8_t* data, size_t len) {
  Sha256Ctx ctx;
  ctx.update(data, len);
  return ctx.finish();
}

Bytes32 hmacSha256(const uint8_t* key, size_t keyLen, const uint8_t* data, size_t len) {
  uint8_t kBlock[64]{};
  if (keyLen > 64) {
    Bytes32 hk = sha256(key, keyLen);
    std::memcpy(kBlock, hk.data(), 32);
  } else if (keyLen > 0) {
    std::memcpy(kBlock, key, keyLen);
  }
  uint8_t ipad[64], opad[64];
  for (int i = 0; i < 64; ++i) {
    ipad[i] = kBlock[i] ^ 0x36u;
    opad[i] = kBlock[i] ^ 0x5cu;
  }
  Sha256Ctx inner;
  inner.update(ipad, 64);
  inner.update(data, len);
  Bytes32 ih = inner.finish();

  Sha256Ctx outer;
  outer.update(opad, 64);
  outer.update(ih.data(), 32);
  return outer.finish();
}

void hkdfSha256(const uint8_t* salt, size_t saltLen,
                const uint8_t* ikm, size_t ikmLen,
                const uint8_t* info, size_t infoLen,
                uint8_t* okm, size_t okmLen) {
  uint8_t zeroSalt[32]{};
  Bytes32 prk = hmacSha256(saltLen ? salt : zeroSalt, saltLen ? saltLen : 32, ikm, ikmLen);
  Bytes32 prev{};
  size_t pos = 0;
  uint8_t counter = 1;
  while (pos < okmLen) {
    std::vector<uint8_t> msg;
    if (counter > 1) msg.insert(msg.end(), prev.begin(), prev.end());
    if (infoLen) msg.insert(msg.end(), info, info + infoLen);
    msg.push_back(counter++);
    prev = hmacSha256(prk.data(), 32, msg.data(), msg.size());
    size_t take = std::min<size_t>(32, okmLen - pos);
    std::memcpy(okm + pos, prev.data(), take);
    pos += take;
  }
}

Bytes32 x25519(const Bytes32& scalar, const Bytes32& point) {
  uint8_t z[32];
  std::memcpy(z, scalar.data(), 32);
  z[0] &= 248;
  z[31] &= 127;
  z[31] |= 64;

  gf x, a{}, b{}, c{}, d{}, e{}, f{};
  unpack25519(x, point.data());
  a[0] = 1;
  set25519(b, x);
  d[0] = 1;

  static const gf k121665 = {0xdb41, 1};
  for (int i = 254; i >= 0; --i) {
    int r = (z[i >> 3] >> (i & 7)) & 1;
    sel25519(a, b, r);
    sel25519(c, d, r);
    A(e, a, c);
    Z(a, a, c);
    A(c, b, d);
    Z(b, b, d);
    S(d, e);
    S(f, a);
    M(a, c, a);
    M(c, b, e);
    A(e, a, c);
    Z(a, a, c);
    S(b, a);
    Z(c, d, f);
    M(a, c, k121665);
    A(a, a, d);
    M(c, c, a);
    M(a, d, f);
    M(d, b, x);
    S(b, e);
    sel25519(a, b, r);
    sel25519(c, d, r);
  }
  inv25519(c, c);
  M(a, a, c);
  Bytes32 out{};
  pack25519(out.data(), a);
  return out;
}

Bytes32 x25519PublicKey(const Bytes32& secretKey) {
  Bytes32 base{};
  base[0] = 9;
  return x25519(secretKey, base);
}

void generateKeyPair(Bytes32& secretOut, Bytes32& publicOut) {
  randomBytes(secretOut.data(), 32);
  secretOut[0] &= 248;
  secretOut[31] &= 127;
  secretOut[31] |= 64;
  publicOut = x25519PublicKey(secretOut);
}

void chacha20Poly1305Encrypt(const Bytes32& key, const Bytes12& nonce,
                             const uint8_t* aad, size_t aadLen,
                             const uint8_t* pt, size_t ptLen,
                             uint8_t* ctOut, Bytes16& tagOut) {
  if (ptLen) chacha20Xor(key, 1, nonce, pt, ctOut, ptLen);
  tagOut = computeAeadTag(key, nonce, aad, aadLen, ctOut, ptLen);
}

bool chacha20Poly1305Decrypt(const Bytes32& key, const Bytes12& nonce,
                             const uint8_t* aad, size_t aadLen,
                             const uint8_t* ct, size_t ctLen,
                             const Bytes16& tag,
                             uint8_t* ptOut) {
  Bytes16 expected = computeAeadTag(key, nonce, aad, aadLen, ct, ctLen);
  if (!ctEqual(expected.data(), tag.data(), 16)) return false;
  if (ctLen) chacha20Xor(key, 1, nonce, ct, ptOut, ctLen);
  return true;
}

std::string toHex(const uint8_t* data, size_t len) {
  static const char* kHex = "0123456789abcdef";
  std::string s;
  s.reserve(len * 2);
  for (size_t i = 0; i < len; ++i) {
    s.push_back(kHex[data[i] >> 4]);
    s.push_back(kHex[data[i] & 0x0F]);
  }
  return s;
}

bool fromHex(const std::string& hex, std::vector<uint8_t>& out) {
  out.clear();
  if (hex.size() % 2 != 0) return false;
  auto val = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  out.reserve(hex.size() / 2);
  for (size_t i = 0; i < hex.size(); i += 2) {
    int hi = val(hex[i]), lo = val(hex[i + 1]);
    if (hi < 0 || lo < 0) return false;
    out.push_back(uint8_t((hi << 4) | lo));
  }
  return true;
}

std::string publicKeyFingerprint(const Bytes32& pubKey) {
  Bytes32 h = sha256(pubKey.data(), 32);
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%02X%02X:%02X%02X:%02X%02X:%02X%02X",
                h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7]);
  return buf;
}

std::string generatePairingPin() {
  uint8_t r[4]{};
  randomBytes(r, 4);
  uint32_t v = (uint32_t(r[0]) << 24) | (uint32_t(r[1]) << 16) | (uint32_t(r[2]) << 8) | r[3];
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%06u", unsigned(v % 1000000u));
  return buf;
}

bool loadOrCreateIdentity(const std::string& pathUtf8, KeyPair& out, std::string& err) {
  namespace fs = std::filesystem;
  if (!pathUtf8.empty()) {
    std::ifstream in(fs::u8path(pathUtf8));
    if (in) {
      std::string hex;
      std::getline(in, hex);
      while (!hex.empty() && (hex.back() == '\r' || hex.back() == '\n' || hex.back() == ' ')) hex.pop_back();
      std::vector<uint8_t> raw;
      if (fromHex(hex, raw) && raw.size() == 32) {
        std::memcpy(out.secret.data(), raw.data(), 32);
        out.pub = x25519PublicKey(out.secret);
        out.valid = true;
        return true;
      }
    }
  }
  generateKeyPair(out.secret, out.pub);
  out.valid = true;
  if (!pathUtf8.empty()) {
    std::error_code ec;
    fs::path p = fs::u8path(pathUtf8);
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    std::ofstream o(p, std::ios::trunc);
    if (o) {
      o << toHex(out.secret.data(), 32) << "\n";
    } else {
      err = "cannot persist identity key: " + pathUtf8;
    }
  }
  return true;
}

}  // namespace crypto

// ---- TransportCipher ----
TransportCipher::TransportCipher(const crypto::Bytes32& sendKey, const crypto::Bytes32& recvKey)
    : sendKey_(sendKey), recvKey_(recvKey) {}

bool TransportCipher::encryptPacket(const uint8_t* pt, size_t ptLen, std::vector<uint8_t>& outPacket) {
  if (sendNonce_ == UINT64_MAX) return false;
  uint64_t seq = sendNonce_++;
  uint32_t recLen = uint32_t(ptLen + 16);
  outPacket.resize(4 + recLen);
  outPacket[0] = uint8_t(recLen >> 24);
  outPacket[1] = uint8_t(recLen >> 16);
  outPacket[2] = uint8_t(recLen >> 8);
  outPacket[3] = uint8_t(recLen);

  crypto::Bytes12 nonce{};
  nonce[4] = uint8_t(seq);
  nonce[5] = uint8_t(seq >> 8);
  nonce[6] = uint8_t(seq >> 16);
  nonce[7] = uint8_t(seq >> 24);
  nonce[8] = uint8_t(seq >> 32);
  nonce[9] = uint8_t(seq >> 40);
  nonce[10] = uint8_t(seq >> 48);
  nonce[11] = uint8_t(seq >> 56);

  crypto::Bytes16 tag{};
  crypto::chacha20Poly1305Encrypt(sendKey_, nonce, outPacket.data(), 4, pt, ptLen, outPacket.data() + 4, tag);
  std::memcpy(outPacket.data() + 4 + ptLen, tag.data(), 16);
  return true;
}

bool TransportCipher::decryptPacket(const uint8_t* ctWithTag, size_t len, std::vector<uint8_t>& outPlaintext) {
  if (len < 16 || recvNonce_ == UINT64_MAX) return false;
  uint64_t seq = recvNonce_++;
  size_t ptLen = len - 16;
  uint8_t aad[4] = {
      uint8_t(len >> 24), uint8_t(len >> 16), uint8_t(len >> 8), uint8_t(len)};

  crypto::Bytes12 nonce{};
  nonce[4] = uint8_t(seq);
  nonce[5] = uint8_t(seq >> 8);
  nonce[6] = uint8_t(seq >> 16);
  nonce[7] = uint8_t(seq >> 24);
  nonce[8] = uint8_t(seq >> 32);
  nonce[9] = uint8_t(seq >> 40);
  nonce[10] = uint8_t(seq >> 48);
  nonce[11] = uint8_t(seq >> 56);

  crypto::Bytes16 tag{};
  std::memcpy(tag.data(), ctWithTag + ptLen, 16);
  outPlaintext.resize(ptLen);
  return crypto::chacha20Poly1305Decrypt(recvKey_, nonce, aad, 4, ctWithTag, ptLen, tag, outPlaintext.data());
}

// ---- Handshake ("OSE1" = OpenSynergy Encrypted v1, Noise_XX-inspired X25519+ChaCha20Poly1305) ----
namespace {

constexpr uint8_t kEncMagic[4] = {'O', 'S', 'E', '1'};
constexpr uint8_t kPlainMagic[4] = {'O', 'S', 'Y', 'N'};

bool isAllZero32(const crypto::Bytes32& b) {
  uint8_t acc = 0;
  for (uint8_t x : b) acc |= x;
  return acc == 0;
}

void mixKey(crypto::Bytes32& ck, const crypto::Bytes32& dh, crypto::Bytes32& outKey) {
  uint8_t okm[64];
  const char info[] = "osyn-noise-mix";
  crypto::hkdfSha256(ck.data(), 32, dh.data(), 32, reinterpret_cast<const uint8_t*>(info), sizeof(info) - 1, okm, 64);
  std::memcpy(ck.data(), okm, 32);
  std::memcpy(outKey.data(), okm + 32, 32);
}

void mixHash(crypto::Bytes32& h, const uint8_t* data, size_t len) {
  std::vector<uint8_t> buf(32 + len);
  std::memcpy(buf.data(), h.data(), 32);
  if (len) std::memcpy(buf.data() + 32, data, len);
  h = crypto::sha256(buf.data(), buf.size());
}

void deriveTrafficKeys(const crypto::Bytes32& ck, const crypto::Bytes32& h,
                       crypto::Bytes32& c2s, crypto::Bytes32& s2c) {
  uint8_t okm[64];
  crypto::hkdfSha256(h.data(), 32, ck.data(), 32,
                     reinterpret_cast<const uint8_t*>("osyn-traffic-v1"), 15, okm, 64);
  std::memcpy(c2s.data(), okm, 32);
  std::memcpy(s2c.data(), okm + 32, 32);
}

}  // namespace

HandshakeResult performClientHandshake(TcpConnection& conn,
                                       const crypto::KeyPair& localIdentity,
                                       const std::string& pairingPin,
                                       const std::atomic<bool>* keepGoing) {
  HandshakeResult res;
  crypto::Bytes32 ck = crypto::sha256(reinterpret_cast<const uint8_t*>("OpenSynergy_Noise_XX_25519_ChaChaPoly_SHA256"), 44);
  crypto::Bytes32 h = ck;

  crypto::Bytes32 ePriv{}, ePub{};
  crypto::generateKeyPair(ePriv, ePub);

  // Msg 1: "OSE1" + ePub (36 bytes)
  uint8_t m1[36];
  std::memcpy(m1, kEncMagic, 4);
  std::memcpy(m1 + 4, ePub.data(), 32);
  mixHash(h, m1, sizeof(m1));
  if (!conn.sendRawBytes(m1, sizeof(m1))) {
    res.error = "crypto handshake: send msg1 failed";
    return res;
  }

  // Msg 2: sEphemeral(32) + enc(serverStaticPub(32)) + tag(16) = 80 bytes
  uint8_t m2[80];
  if (!conn.recvRawExact(m2, sizeof(m2), 4000, keepGoing)) {
    res.error = "crypto handshake: recv msg2 failed (server may be plaintext-only)";
    return res;
  }
  crypto::Bytes32 rePub{};
  std::memcpy(rePub.data(), m2, 32);
  mixHash(h, rePub.data(), 32);

  crypto::Bytes32 ee = crypto::x25519(ePriv, rePub);
  if (isAllZero32(ee)) { res.error = "invalid server ephemeral key"; return res; }
  crypto::Bytes32 k{};
  mixKey(ck, ee, k);

  crypto::Bytes12 zeroNonce{};
  crypto::Bytes16 tag2{};
  std::memcpy(tag2.data(), m2 + 64, 16);
  crypto::Bytes32 rsPub{};
  if (!crypto::chacha20Poly1305Decrypt(k, zeroNonce, h.data(), 32, m2 + 32, 32, tag2, rsPub.data())) {
    res.error = "crypto handshake: msg2 authentication failed";
    return res;
  }
  mixHash(h, m2 + 32, 48);

  // es = DH(e_c, s_s)
  crypto::Bytes32 es = crypto::x25519(ePriv, rsPub);
  if (isAllZero32(es)) { res.error = "invalid server static key"; return res; }
  mixKey(ck, es, k);

  // Msg 3: enc(clientStaticPub(32) + pinTag(32)) + tag(16) = 80 bytes
  uint8_t pt3[64];
  std::memcpy(pt3, localIdentity.pub.data(), 32);
  crypto::Bytes32 pinTag = crypto::hmacSha256(
      reinterpret_cast<const uint8_t*>(pairingPin.data()), pairingPin.size(), h.data(), 32);
  std::memcpy(pt3 + 32, pinTag.data(), 32);

  uint8_t m3[80];
  crypto::Bytes16 tag3{};
  crypto::chacha20Poly1305Encrypt(k, zeroNonce, h.data(), 32, pt3, 64, m3, tag3);
  std::memcpy(m3 + 64, tag3.data(), 16);
  mixHash(h, m3, sizeof(m3));

  // se = DH(s_c, e_s), ss = DH(s_c, s_s)
  crypto::Bytes32 se = crypto::x25519(localIdentity.secret, rePub);
  crypto::Bytes32 ss = crypto::x25519(localIdentity.secret, rsPub);
  if (isAllZero32(se) || isAllZero32(ss)) { res.error = "DH key agreement failed"; return res; }
  crypto::Bytes32 tmp{};
  mixKey(ck, se, tmp);
  mixKey(ck, ss, tmp);

  if (!conn.sendRawBytes(m3, sizeof(m3))) {
    res.error = "crypto handshake: send msg3 failed";
    return res;
  }

  crypto::Bytes32 c2s{}, s2c{};
  deriveTrafficKeys(ck, h, c2s, s2c);
  conn.installCipher(std::make_unique<TransportCipher>(c2s, s2c));

  res.ok = true;
  res.encrypted = true;
  res.peerPublicKey = rsPub;
  res.peerFingerprint = crypto::publicKeyFingerprint(rsPub);
  return res;
}

HandshakeResult performServerHandshake(TcpConnection& conn,
                                       const crypto::KeyPair& localIdentity,
                                       const std::string& expectedPin,
                                       bool allowPlaintextFallback,
                                       std::vector<uint8_t>& initialPlaintextOut,
                                       const std::atomic<bool>* keepGoing) {
  HandshakeResult res;
  initialPlaintextOut.clear();

  uint8_t magic[4];
  if (!conn.recvRawExact(magic, 4, 4000, keepGoing)) {
    res.error = "handshake timeout";
    return res;
  }
  if (std::memcmp(magic, kPlainMagic, 4) == 0) {
    if (!allowPlaintextFallback) {
      res.error = "plaintext connection rejected (encryption required)";
      return res;
    }
    initialPlaintextOut.assign(magic, magic + 4);
    res.ok = true;
    res.encrypted = false;
    return res;
  }
  if (std::memcmp(magic, kEncMagic, 4) != 0) {
    res.error = "unknown protocol magic";
    return res;
  }

  uint8_t m1[36];
  std::memcpy(m1, magic, 4);
  if (!conn.recvRawExact(m1 + 4, 32, 4000, keepGoing)) {
    res.error = "crypto handshake: truncated msg1";
    return res;
  }

  crypto::Bytes32 ck = crypto::sha256(reinterpret_cast<const uint8_t*>("OpenSynergy_Noise_XX_25519_ChaChaPoly_SHA256"), 44);
  crypto::Bytes32 h = ck;
  mixHash(h, m1, sizeof(m1));

  crypto::Bytes32 rePub{};
  std::memcpy(rePub.data(), m1 + 4, 32);

  crypto::Bytes32 ePriv{}, ePub{};
  crypto::generateKeyPair(ePriv, ePub);
  mixHash(h, ePub.data(), 32);

  crypto::Bytes32 ee = crypto::x25519(ePriv, rePub);
  if (isAllZero32(ee)) { res.error = "invalid client ephemeral key"; return res; }
  crypto::Bytes32 k{};
  mixKey(ck, ee, k);

  // Msg 2: ePub(32) + enc(localStaticPub(32)) + tag(16)
  uint8_t m2[80];
  std::memcpy(m2, ePub.data(), 32);
  crypto::Bytes12 zeroNonce{};
  crypto::Bytes16 tag2{};
  crypto::chacha20Poly1305Encrypt(k, zeroNonce, h.data(), 32, localIdentity.pub.data(), 32, m2 + 32, tag2);
  std::memcpy(m2 + 64, tag2.data(), 16);
  mixHash(h, m2 + 32, 48);

  if (!conn.sendRawBytes(m2, sizeof(m2))) {
    res.error = "crypto handshake: send msg2 failed";
    return res;
  }

  // es = DH(s_s, e_c)
  crypto::Bytes32 es = crypto::x25519(localIdentity.secret, rePub);
  if (isAllZero32(es)) { res.error = "DH es failed"; return res; }
  mixKey(ck, es, k);

  // Msg 3: enc(clientStaticPub(32) + pinTag(32)) + tag(16)
  uint8_t m3[80];
  if (!conn.recvRawExact(m3, sizeof(m3), 4000, keepGoing)) {
    res.error = "crypto handshake: recv msg3 failed";
    return res;
  }
  crypto::Bytes16 tag3{};
  std::memcpy(tag3.data(), m3 + 64, 16);
  uint8_t pt3[64];
  if (!crypto::chacha20Poly1305Decrypt(k, zeroNonce, h.data(), 32, m3, 64, tag3, pt3)) {
    res.error = "crypto handshake: msg3 authentication failed";
    return res;
  }
  crypto::Bytes32 expectedPinTag = crypto::hmacSha256(
      reinterpret_cast<const uint8_t*>(expectedPin.data()), expectedPin.size(), h.data(), 32);
  uint8_t diff = 0;
  for (int i = 0; i < 32; ++i) diff |= (pt3[32 + i] ^ expectedPinTag[i]);
  res.pinMatched = (!expectedPin.empty() && diff == 0);

  mixHash(h, m3, sizeof(m3));

  crypto::Bytes32 rsPub{};
  std::memcpy(rsPub.data(), pt3, 32);

  crypto::Bytes32 se = crypto::x25519(ePriv, rsPub);
  crypto::Bytes32 ss = crypto::x25519(localIdentity.secret, rsPub);
  if (isAllZero32(se) || isAllZero32(ss)) { res.error = "invalid client static key"; return res; }
  crypto::Bytes32 tmp{};
  mixKey(ck, se, tmp);
  mixKey(ck, ss, tmp);

  crypto::Bytes32 c2s{}, s2c{};
  deriveTrafficKeys(ck, h, c2s, s2c);
  conn.installCipher(std::make_unique<TransportCipher>(s2c, c2s));

  res.ok = true;
  res.encrypted = true;
  res.peerPublicKey = rsPub;
  res.peerFingerprint = crypto::publicKeyFingerprint(rsPub);
  return res;
}

}  // namespace osyn
