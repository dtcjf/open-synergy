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

// OS cryptographic RNG (arc4random_buf / CryptGenRandom / /dev/urandom).
bool randomBytes(uint8_t* out, size_t n);

// FIPS 180-4 SHA-256, RFC 2104 HMAC-SHA256, RFC 5869 HKDF-SHA256.
Bytes32 sha256(const uint8_t* data, size_t len);
Bytes32 hmacSha256(const uint8_t* key, size_t keyLen, const uint8_t* data, size_t len);
void hkdfSha256(const uint8_t* salt, size_t saltLen,
                const uint8_t* ikm, size_t ikmLen,
                const uint8_t* info, size_t infoLen,
                uint8_t* okm, size_t okmLen);

// RFC 7748 X25519 Diffie-Hellman.
Bytes32 x25519(const Bytes32& scalar, const Bytes32& point);
Bytes32 x25519PublicKey(const Bytes32& secretKey);
void generateKeyPair(Bytes32& secretOut, Bytes32& publicOut);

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

// Hex / fingerprint helpers.
std::string toHex(const uint8_t* data, size_t len);
bool fromHex(const std::string& hex, std::vector<uint8_t>& out);
std::string publicKeyFingerprint(const Bytes32& pubKey);  // e.g. "A1B2:C3D4:E5F6:7890"
std::string generatePairingPin();                         // 6 decimal digits

struct KeyPair {
  Bytes32 secret{};
  Bytes32 pub{};
  bool valid = false;
  std::string fingerprint() const { return valid ? publicKeyFingerprint(pub) : ""; }
};

// Load or generate persistent X25519 static identity keypair.
bool loadOrCreateIdentity(const std::string& pathUtf8, KeyPair& out, std::string& err);

}  // namespace crypto

// Bidirectional AEAD transport cipher installed on TcpConnection after handshake.
class TransportCipher {
 public:
  TransportCipher(const crypto::Bytes32& sendKey, const crypto::Bytes32& recvKey);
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
  crypto::Bytes32 peerPublicKey{};
  std::string peerFingerprint;
  bool pinMatched = false;
  std::string error;
};

// Authenticated Noise_XX-style X25519 + ChaCha20-Poly1305 handshake over TcpConnection.
// If requireEncryption is false on server, gracefully accepts plaintext "OSYN" peers too
// (by peeking/handing back initial bytes via `initialPlaintextOut`).
HandshakeResult performClientHandshake(TcpConnection& conn,
                                       const crypto::KeyPair& localIdentity,
                                       const std::string& pairingPin,
                                       const std::atomic<bool>* keepGoing = nullptr);

HandshakeResult performServerHandshake(TcpConnection& conn,
                                       const crypto::KeyPair& localIdentity,
                                       const std::string& expectedPin,
                                       bool allowPlaintextFallback,
                                       std::vector<uint8_t>& initialPlaintextOut,
                                       const std::atomic<bool>* keepGoing = nullptr);

}  // namespace osyn
