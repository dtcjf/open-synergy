#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace osyn {

class TcpConnection;

namespace crypto {

using Bytes32 = std::array<uint8_t, 32>;
using Bytes16 = std::array<uint8_t, 16>;
using Bytes12 = std::array<uint8_t, 12>;

// Securely zero memory so secrets are not retained after use.
void secureZero(void* p, size_t n);

// Constant-time byte comparison (volatile-guarded against compiler short-circuiting).
bool constantTimeEqual(const uint8_t* a, const uint8_t* b, size_t n);

// OS cryptographic RNG (arc4random_buf / BCryptGenRandom / getrandom+/dev/urandom).
bool randomBytes(uint8_t* out, size_t n);

// FIPS 180-4 SHA-256, RFC 2104 HMAC-SHA256, RFC 5869 HKDF-SHA256 (max 255*32 bytes).
Bytes32 sha256(const uint8_t* data, size_t len);
Bytes32 hmacSha256(const uint8_t* key, size_t keyLen, const uint8_t* data, size_t len);
bool hkdfSha256(const uint8_t* salt, size_t saltLen,
                const uint8_t* ikm, size_t ikmLen,
                const uint8_t* info, size_t infoLen,
                uint8_t* okm, size_t okmLen);

// RFC 7748 X25519 Diffie-Hellman & Curve25519 Elligator2 map (for CPace PAKE).
Bytes32 x25519(const Bytes32& scalar, const Bytes32& point);
Bytes32 x25519PublicKey(const Bytes32& secretKey);
Bytes32 elligator2MapToCurve(const Bytes32& rBytes);
bool generateKeyPair(Bytes32& secretOut, Bytes32& publicOut);

// RFC 8439 ChaCha20-Poly1305 AEAD.
void chacha20Poly1305Encrypt(const Bytes32& key, const Bytes12& nonce,
                             const uint8_t* aad, size_t aadLen,
                             const uint8_t* pt, size_t ptLen,
                             uint8_t* ctOut, Bytes16& tagOut);
bool chacha20Poly1305Decrypt(const Bytes32& key, const Bytes12& nonce,
                             const uint8_t* aad, size_t aadLen,
                             const uint8_t* ct, size_t ctLen,
                             const Bytes16& tag,
                             uint8_t* ptOut);

// Hex / fingerprint / pinning helpers.
std::string toHex(const uint8_t* data, size_t len);
bool fromHex(const std::string& hex, std::vector<uint8_t>& out);
std::string publicKeyHashHex(const Bytes32& pubKey);      // full 256-bit SHA-256 hex (64 chars)
std::string publicKeyFingerprint(const Bytes32& pubKey);  // human-readable "A1B2:C3D4:E5F6:7890"
bool matchesPinnedPeer(const std::string& stored, const std::string& peerKeyHash,
                       const std::string& peerShortFp);
std::string generatePairingPin();                         // 6 decimal digits, "" on RNG failure

struct KeyPair {
  Bytes32 secret{};
  Bytes32 pub{};
  bool valid = false;
  ~KeyPair() { secureZero(secret.data(), secret.size()); }
  std::string keyHash() const { return valid ? publicKeyHashHex(pub) : ""; }
  std::string fingerprint() const { return valid ? publicKeyFingerprint(pub) : ""; }
};

// Load or generate persistent X25519 static identity keypair (0600 on POSIX).
// Returns false on RNG failure, unreadable/corrupt existing key file, or persistence failure.
bool loadOrCreateIdentity(const std::string& pathUtf8, KeyPair& out, std::string& err);

}  // namespace crypto

// Bidirectional AEAD transport cipher installed on TcpConnection after handshake.
class TransportCipher {
 public:
  TransportCipher(const crypto::Bytes32& sendKey, const crypto::Bytes32& recvKey);
  ~TransportCipher();
  bool encryptPacket(const uint8_t* pt, size_t ptLen, std::vector<uint8_t>& outPacket);
  bool decryptPacket(const uint8_t* ctWithTag, size_t len, std::vector<uint8_t>& outPlaintext);

 private:
  crypto::Bytes32 sendKey_{};
  crypto::Bytes32 recvKey_{};
  uint64_t sendNonce_ = 0;
  uint64_t recvNonce_ = 0;
};

struct HandshakeResult {
  bool ok = false;
  bool encrypted = false;
  bool serverKeyMismatch = false;
  crypto::Bytes32 peerPublicKey{};
  std::string peerKeyHash;      // full 64-hex SHA-256 of peer static public key
  std::string peerFingerprint;  // short display fingerprint "AAAA:BBBB:CCCC:DDDD"
  bool pinMatched = false;
  std::string error;
};

// Authenticated Noise_XX + CPace-X25519 ("OSE2") handshake over TcpConnection.
// - When pairingPin is non-empty, runs CPace-X25519 PAKE bound into Msg 2 so a MITM
//   cannot offline-brute-force the 6-digit PIN.
// - When expectedServerKey is non-empty, verifies server static public key BEFORE Msg 3.
// - Msg 3 proves possession of client static private key via post-(se,ss) AEAD tag before ok=true.
HandshakeResult performClientHandshake(TcpConnection& conn,
                                       const crypto::KeyPair& localIdentity,
                                       const std::string& pairingPin,
                                       const std::string& expectedServerKey = "",
                                       const std::atomic<bool>* keepGoing = nullptr);

HandshakeResult performServerHandshake(TcpConnection& conn,
                                       const crypto::KeyPair& localIdentity,
                                       const std::string& expectedPin,
                                       bool allowPlaintextFallback,
                                       std::vector<uint8_t>& initialPlaintextOut,
                                       const std::atomic<bool>* keepGoing = nullptr);

}  // namespace osyn
