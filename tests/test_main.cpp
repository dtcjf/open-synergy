#include "Clipboard.h"
#include "Config.h"
#include "Crypto.h"
#include "Discovery.h"
#include "Engine.h"
#include "GuiHelpText.h"
#include "GuiModel.h"
#include "I18n.h"
#include "KeyMap.h"
#include "Layout.h"
#include "Logger.h"
#include "Net.h"
#include "Platform.h"
#include "Protocol.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#else
#include <process.h>
#endif

namespace fs = std::filesystem;

static int g_failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); ++g_failures; } else { std::printf("ok: %s\n", msg); } } while (0)

template <typename F> bool waitFor(F pred, int timeoutMs = 5000) {
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  while (std::chrono::steady_clock::now() < deadline) {
    if (pred()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return pred();
}

static fs::path g_testTempDir;

static osyn::ScreenRect makeScreen(const std::string& name, int x, int y, int w, int h,
                                   const std::string& ip = "", int port = 24800, bool isHost = false) {
  osyn::ScreenRect s;
  s.name = name;
  s.x = x; s.y = y; s.w = w; s.h = h;
  s.ip = ip;
  s.port = port;
  s.isHost = isHost;
  return s;
}

void testProtocol() {
  std::vector<uint8_t> buf;
  CHECK(osyn::encodeFrame(osyn::MsgType::Key, osyn::payloadKey(osyn::hid::kA, 0x03, true), buf), "encode Key");
  CHECK(osyn::encodeFrame(osyn::MsgType::MouseMove, osyn::payloadMove(12, -34), buf), "encode MouseMove");
  CHECK(osyn::encodeFrame(osyn::MsgType::Bye, osyn::payloadBye("unknown client"), buf), "encode Bye");
  osyn::FrameParser p;
  CHECK(p.feed(buf.data(), 5), "feed partial");
  osyn::Frame f;
  CHECK(!p.next(f), "no complete frame yet");
  CHECK(p.feed(buf.data() + 5, buf.size() - 5), "feed rest");
  CHECK(p.next(f) && f.type == osyn::MsgType::Key, "first frame is Key");
  { osyn::Reader r(f.payload); uint16_t h = 0, m = 0; uint8_t d = 0; CHECK(r.u16(h) && r.u16(m) && r.u8(d) && h == osyn::hid::kA && d == 1, "key payload roundtrip"); }
  CHECK(p.next(f) && f.type == osyn::MsgType::MouseMove, "second frame is MouseMove");
  { osyn::Reader r(f.payload); int32_t x = 0, y = 0; CHECK(r.i32(x) && r.i32(y) && x == 12 && y == -34, "move payload roundtrip"); }
  CHECK(p.next(f) && f.type == osyn::MsgType::Bye, "third frame is Bye");
  { osyn::Reader r(f.payload); std::string reason; CHECK(r.str(reason) && reason == "unknown client", "bye reason roundtrip"); }
  CHECK(!p.bad(), "parser not bad on valid stream");

  // Overlong ASCII string truncation
  osyn::Writer wr;
  wr.str(std::string(300, 'Z'));
  wr.u16(0x1234);
  osyn::Reader lr(wr.b);
  std::string outStr;
  uint16_t sentinel = 0;
  CHECK(lr.str(outStr) && outStr.size() == 255 && lr.u16(sentinel) && sentinel == 0x1234,
        "overlong string truncates safely without corrupting trailing fields");

  // UTF-8 safe truncation: 254 ASCII bytes + 3-byte Chinese char must truncate to 254 (not split UTF-8).
  {
    osyn::Writer uwr;
    std::string utf8 = std::string(254, 'a') + "\xE4\xB8\xAD";  // '中'
    uwr.str(utf8);
    osyn::Reader ur(uwr.b);
    std::string uout;
    CHECK(ur.str(uout) && uout.size() == 254 && uout == std::string(254, 'a'),
          "Writer::str truncates cleanly at UTF-8 codepoint boundary");
  }

  // Oversized frame rejected by encodeFrame
  {
    std::vector<uint8_t> huge(osyn::kMaxPayload + 1, 0xAA);
    std::vector<uint8_t> out;
    CHECK(!osyn::encodeFrame(osyn::MsgType::Clipboard, huge, out) && out.empty(),
          "encodeFrame rejects payload > kMaxPayload");
  }

  // Bad magic flagged and subsequent feed/next fail
  osyn::FrameParser bad;
  const uint8_t junk[] = {'X','X','X','X',1,1,0,0,0,0,0,0};
  bad.feed(junk, sizeof(junk));
  osyn::Frame bf;
  CHECK(!bad.next(bf) && bad.bad(), "bad magic flagged");
  CHECK(!bad.feed(buf.data(), buf.size()) && !bad.next(bf), "bad parser rejects further feed/next");

  // Parser buffer limit prevents unbounded growth
  {
    osyn::FrameParser flood;
    std::vector<uint8_t> chunk(65536, 'A');
    bool failed = false;
    for (int i = 0; i < 64; ++i) {
      if (!flood.feed(chunk.data(), chunk.size())) { failed = true; break; }
    }
    CHECK(failed && flood.bad(), "FrameParser enforces maximum buffer limit");
  }

  // Null pointer Reader safely fails
  {
    osyn::Reader nr(nullptr, 100);
    uint8_t b = 0;
    CHECK(!nr.u8(b) && nr.remaining() == 0, "Reader guards null pointer");
  }
}

void testCryptoVectorsAndOse2() {
  using namespace osyn::crypto;

  // 1. FIPS 180-4 SHA-256("abc")
  const char* abc = "abc";
  Bytes32 h = sha256(reinterpret_cast<const uint8_t*>(abc), 3);
  CHECK(toHex(h.data(), 32) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
        "SHA-256 FIPS 180-4 vector");

  // 2. RFC 7748 Section 6.1 X25519 test vector (also exercises car25519 under UBSan!)
  std::vector<uint8_t> alicePrivV, bobPrivV;
  fromHex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", alicePrivV);
  fromHex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", bobPrivV);
  Bytes32 aPriv{}, bPriv{};
  std::memcpy(aPriv.data(), alicePrivV.data(), 32);
  std::memcpy(bPriv.data(), bobPrivV.data(), 32);
  Bytes32 aPub = x25519PublicKey(aPriv);
  Bytes32 bPub = x25519PublicKey(bPriv);
  CHECK(toHex(aPub.data(), 32) == "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a",
        "X25519 RFC 7748 Alice public key");
  CHECK(toHex(bPub.data(), 32) == "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f",
        "X25519 RFC 7748 Bob public key");
  Bytes32 sharedA = x25519(aPriv, bPub);
  Bytes32 sharedB = x25519(bPriv, aPub);
  CHECK(sharedA == sharedB &&
        toHex(sharedA.data(), 32) == "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742",
        "X25519 RFC 7748 shared secret matches");

  // 3. Elligator2 map-to-curve for CPace-X25519: commutativity & non-zero output across varied inputs
  {
    bool allGood = true;
    for (int i = 0; i < 16; ++i) {
      uint8_t seed[4] = {uint8_t(i), 0x42, 0x99, uint8_t(255 - i)};
      Bytes32 r = sha256(seed, sizeof(seed));
      Bytes32 gen = elligator2MapToCurve(r);
      Bytes32 pa = x25519(aPriv, gen);
      Bytes32 pb = x25519(bPriv, gen);
      Bytes32 kab = x25519(aPriv, pb);
      Bytes32 kba = x25519(bPriv, pa);
      bool allZero = std::all_of(kab.begin(), kab.end(), [](uint8_t b) { return b == 0; });
      if (kab != kba || allZero) { allGood = false; break; }
    }
    CHECK(allGood, "Elligator2 CPace-X25519 generator satisfies DH commutativity & non-zero subgroup");
  }

  // 4. HKDF max length check
  {
    std::vector<uint8_t> big(255 * 32 + 1, 0);
    CHECK(!hkdfSha256(aPriv.data(), 32, nullptr, 0, nullptr, 0, big.data(), big.size()),
          "hkdfSha256 rejects okmLen > 255*32");
  }

  // 5. RFC 8439 Section 2.8.2 ChaCha20-Poly1305 AEAD test vector
  std::vector<uint8_t> keyV, nonceV, aadV;
  fromHex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f", keyV);
  fromHex("070000004041424344454647", nonceV);
  fromHex("50515253c0c1c2c3c4c5c6c7", aadV);
  Bytes32 key{}; Bytes12 nonce{};
  std::memcpy(key.data(), keyV.data(), 32);
  std::memcpy(nonce.data(), nonceV.data(), 12);
  const char* ptStr = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
  size_t ptLen = std::strlen(ptStr);
  std::vector<uint8_t> ct(ptLen), dec(ptLen);
  Bytes16 tag{};
  chacha20Poly1305Encrypt(key, nonce, aadV.data(), aadV.size(),
                          reinterpret_cast<const uint8_t*>(ptStr), ptLen, ct.data(), tag);
  CHECK(toHex(tag.data(), 16) == "1ae10b594f09e26a7e902ecbd0600691",
        "ChaCha20-Poly1305 RFC 8439 authentication tag matches");
  CHECK(chacha20Poly1305Decrypt(key, nonce, aadV.data(), aadV.size(), ct.data(), ct.size(), tag, dec.data()) &&
        std::memcmp(dec.data(), ptStr, ptLen) == 0,
        "ChaCha20-Poly1305 decrypt roundtrip");
  ct[0] ^= 0x01;
  CHECK(!chacha20Poly1305Decrypt(key, nonce, aadV.data(), aadV.size(), ct.data(), ct.size(), tag, dec.data()),
        "ChaCha20-Poly1305 rejects tampered ciphertext");

  // 6. Identity key file 0600 permissions & no-overwrite on corruption
  {
    fs::path keyFile = g_testTempDir / "id-test.key";
    KeyPair kp1, kp2;
    std::string err;
    CHECK(loadOrCreateIdentity(keyFile.u8string(), kp1, err) && kp1.valid, "create identity key file");
#ifndef _WIN32
    struct stat st{};
    CHECK(::stat(keyFile.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600,
          "identity key file created with 0600 permissions");
#endif
    CHECK(loadOrCreateIdentity(keyFile.u8string(), kp2, err) && kp1.pub == kp2.pub,
          "identity key file reloads identically");
    // Corrupt existing file -> must FAIL instead of silently overwriting!
    { std::ofstream(keyFile, std::ios::trunc) << "not-valid-hex\n"; }
    KeyPair kp3;
    CHECK(!loadOrCreateIdentity(keyFile.u8string(), kp3, err),
          "corrupt existing identity key fails instead of overwriting");
    // Check pinned peer matching (64-hex + legacy short fingerprint)
    std::string fullHash = kp1.keyHash();
    std::string shortFp = kp1.fingerprint();
    CHECK(fullHash.size() == 64 && matchesPinnedPeer(fullHash, fullHash, shortFp), "matchesPinnedPeer 64-hex");
    CHECK(matchesPinnedPeer(shortFp, fullHash, shortFp), "matchesPinnedPeer legacy short FP");
    std::string badHash = fullHash;
    badHash[63] = (badHash[63] == '0') ? '1' : '0';
    CHECK(!matchesPinnedPeer(badHash, fullHash, shortFp), "matchesPinnedPeer rejects mismatched 64-hex");
  }

  // 7. Live OSE2 handshake security tests (CPace PIN, server key pinning / MITM, Msg 3 confirmation)
  {
    CHECK(osyn::netInit(), "netInit for OSE2 tests");
    KeyPair srvId, cliId, rogueSrvId;
    std::string err;
    CHECK(loadOrCreateIdentity("", srvId, err) && loadOrCreateIdentity("", cliId, err) &&
          loadOrCreateIdentity("", rogueSrvId, err), "generate ephemeral test identities");

    auto runPair = [&](const KeyPair& sId, const std::string& sPin,
                       const KeyPair& cId, const std::string& cPin,
                       const std::string& expectedSrvKey,
                       osyn::HandshakeResult& outSrv, osyn::HandshakeResult& outCli) {
      std::string lerr;
      auto listener = osyn::TcpConnection::listenOn("127.0.0.1", 0, lerr);
      if (!listener) return false;
      int port = listener->boundPort();
      std::thread st([&]() {
        bool failed = false;
        auto sc = listener->acceptNext(2000, failed);
        if (!sc) return;
        std::vector<uint8_t> initPlain;
        outSrv = osyn::performServerHandshake(*sc, sId, sPin, false, initPlain, nullptr);
        sc->close();
      });
      std::string cerr;
      auto cc = osyn::TcpConnection::connectTo("127.0.0.1", port, cerr, 2000, nullptr);
      if (cc) {
        outCli = osyn::performClientHandshake(*cc, cId, cPin, expectedSrvKey, nullptr);
        cc->close();
      }
      st.join();
      listener->close();
      return true;
    };

    // 7a. CPace-X25519 matching PIN succeeds and yields 64-hex peerKeyHash
    osyn::HandshakeResult sr1, cr1;
    CHECK(runPair(srvId, "739201", cliId, "739201", srvId.keyHash(), sr1, cr1), "runPair matching PIN");
    CHECK(sr1.ok && cr1.ok && sr1.encrypted && cr1.encrypted && sr1.pinMatched &&
          sr1.peerKeyHash == cliId.keyHash() && cr1.peerKeyHash == srvId.keyHash(),
          "OSE2 CPace matching PIN + server key pinning succeeds");

    // 7b. Wrong PIN fails at Msg 2 (prevents offline PIN brute-force by active MITM)
    osyn::HandshakeResult sr2, cr2;
    CHECK(runPair(srvId, "739201", cliId, "999999", "", sr2, cr2), "runPair wrong PIN");
    CHECK(!sr2.ok && !cr2.ok, "OSE2 CPace rejects mismatched PIN");

    // 7c. Server key mismatch (MITM) aborts BEFORE Msg 3
    osyn::HandshakeResult sr3, cr3;
    CHECK(runPair(rogueSrvId, "", cliId, "", srvId.keyHash(), sr3, cr3), "runPair MITM key mismatch");
    CHECK(!cr3.ok && cr3.serverKeyMismatch && !sr3.ok,
          "OSE2 client aborts with serverKeyMismatch before sending Msg 3 to rogue server");

    // 7d. Forged Msg 3 confirmation tag rejected by server
    {
      std::string lerr;
      auto listener = osyn::TcpConnection::listenOn("127.0.0.1", 0, lerr);
      CHECK(listener != nullptr, "listen for forged Msg 3 test");
      osyn::HandshakeResult srvRes;
      std::thread st([&]() {
        bool failed = false;
        auto sc = listener->acceptNext(2000, failed);
        if (!sc) return;
        std::vector<uint8_t> initPlain;
        srvRes = osyn::performServerHandshake(*sc, srvId, "", false, initPlain, nullptr);
        sc->close();
      });
      std::string cerr;
      auto cc = osyn::TcpConnection::connectTo("127.0.0.1", listener->boundPort(), cerr, 2000, nullptr);
      CHECK(cc != nullptr, "connect raw socket for forged Msg 3");
      if (cc) {
        // Send valid OSE2 Msg 1 (flags=0, random e_c)
        Bytes32 ecSec{}, ecPub{};
        generateKeyPair(ecSec, ecPub);
        uint8_t m1[37];
        std::memcpy(m1, "OSE2", 4);
        m1[4] = 0x00;
        std::memcpy(m1 + 5, ecPub.data(), 32);
        cc->sendRawBytes(m1, sizeof(m1));
        // Read Msg 2 (1 + 32 + 48 = 81 bytes)
        uint8_t m2[81];
        size_t got = 0;
        while (got < sizeof(m2)) {
          bool to = false;
          int n = cc->recvRawSome(m2 + got, sizeof(m2) - got, to, 1000);
          if (n <= 0) break;
          got += size_t(n);
        }
        // Send garbage 64-byte Msg 3 (48 enc_sc + 16 bogus confirmation tag)
        uint8_t bogusM3[64]{};
        std::memset(bogusM3, 0xAB, sizeof(bogusM3));
        cc->sendRawBytes(bogusM3, sizeof(bogusM3));
        cc->close();
      }
      st.join();
      listener->close();
      CHECK(!srvRes.ok, "OSE2 server rejects forged Msg 3 proof-of-possession");
    }
  }
}

void testDiscoveryCodec() {
  auto pkt = osyn::LanDiscovery::encodeBeacon("StudioMac", 24800, true, true, "AA11:BB22:CC33:DD44", 2560, 1440);
  osyn::DiscoveredServer ds;
  CHECK(osyn::LanDiscovery::decodeBeacon(pkt.data(), pkt.size(), "192.168.1.50", ds), "discovery beacon decodes");
  CHECK(ds.name == "StudioMac" && ds.ip == "192.168.1.50" && ds.tcpPort == 24800 &&
        ds.encrypted && ds.requirePairing && ds.fingerprint == "AA11:BB22:CC33:DD44" &&
        ds.screenW == 2560 && ds.screenH == 1440,
        "discovery beacon fields match");

  // Control characters in beacon name or bad fingerprint rejected
  auto badName = osyn::LanDiscovery::encodeBeacon("Bad\nName", 24800, true, false, "AA11:BB22:CC33:DD44", 1920, 1080);
  CHECK(!osyn::LanDiscovery::decodeBeacon(badName.data(), badName.size(), "192.168.1.50", ds),
        "decodeBeacon rejects control characters in name");
  auto badFp = osyn::LanDiscovery::encodeBeacon("GoodName", 24800, true, false, "ZZZZ:BAD!\n", 1920, 1080);
  CHECK(!osyn::LanDiscovery::decodeBeacon(badFp.data(), badFp.size(), "192.168.1.50", ds),
        "decodeBeacon rejects invalid fingerprint characters");

  // Rapid LanDiscovery start/probe/stop concurrency sanity (TSan-checked)
  {
    osyn::LanDiscovery disc;
    if (disc.startClientBrowser(0)) {
      std::thread prober([&]() {
        for (int i = 0; i < 20; ++i) disc.sendProbeNow();
      });
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
      disc.stop();
      prober.join();
      CHECK(true, "LanDiscovery concurrent sendProbeNow/stop safe");
    }
  }
}

void testLayout() {
  std::vector<osyn::ScreenRect> screens = {
    makeScreen("Host", 0, 0, 1000, 800, "", 24800, true),
    makeScreen("Right", 1000, 0, 1000, 800, "127.0.0.1", 24800, false),
    makeScreen("Below", 0, 800, 1000, 800, "127.0.0.1", 24800, false),
  };
  auto r = osyn::neighborInDirection(screens, "Host", osyn::Direction::Right);
  CHECK(r && *r == "Right", "right neighbour of Host");
  auto d = osyn::neighborInDirection(screens, "Host", osyn::Direction::Down);
  CHECK(d && *d == "Below", "below neighbour of Host");
  CHECK(!osyn::neighborInDirection(screens, "Host", osyn::Direction::Left), "no left neighbour");
  auto c = osyn::checkCrossing(screens, "Host", 1000, 400);
  CHECK(c.crossed && c.neighbor == "Right" && c.virtualX == 1000 && c.virtualY == 400, "crossing right edge entry point");
  auto inside = osyn::checkCrossing(screens, "Host", 999, 799);
  CHECK(!inside.crossed, "inside point does not cross");
  auto back = osyn::checkCrossing(screens, "Right", 999, 400);
  CHECK(back.crossed && back.neighbor == "Host" && back.virtualX == 999, "crossing back to host");
  auto none = osyn::checkCrossing(screens, "Host", -5, 400);
  CHECK(!none.crossed, "exit with no neighbour does not cross");

  // Multi-neighbor on same edge: cursor Y selects TopRight vs BotRight!
  {
    std::vector<osyn::ScreenRect> multi = {
      makeScreen("Host", 0, 0, 1000, 1000, "", 24800, true),
      makeScreen("TopRight", 1000, 0, 1000, 500),
      makeScreen("BotRight", 1000, 500, 1000, 500),
    };
    auto cTop = osyn::checkCrossing(multi, "Host", 1000, 200);
    auto cBot = osyn::checkCrossing(multi, "Host", 1000, 750);
    CHECK(cTop.crossed && cTop.neighbor == "TopRight" && cTop.virtualY == 200,
          "multi-neighbor crossing at y=200 selects TopRight");
    CHECK(cBot.crossed && cBot.neighbor == "BotRight" && cBot.virtualY == 750,
          "multi-neighbor crossing at y=750 selects BotRight");
  }

  // L-shaped subtree resize: resizing Host shifts Right, FarRight, and BelowRight together!
  {
    std::vector<osyn::ScreenRect> lshape = {
      makeScreen("Host", 0, 0, 1000, 1000, "", 24800, true),
      makeScreen("Right", 1000, 0, 1000, 1000),
      makeScreen("FarRight", 2000, 0, 1000, 1000),
      makeScreen("BelowRight", 1000, 1000, 1000, 500),
    };
    osyn::updateScreenSizePreserveAdjacency(lshape, "Host", 1500, 1000);
    CHECK(lshape[1].x == 1500 && lshape[2].x == 2500 && lshape[3].x == 1500 && lshape[3].y == 1000,
          "L-shaped multi-neighbor subtree shifts cleanly without overlap or detachment");
  }

  std::vector<osyn::ScreenRect> topScreens = {
    makeScreen("Host", 0, 0, 1000, 800, "", 24800, true),
    makeScreen("Top", 0, -800, 1000, 800),
  };
  auto corner = osyn::checkCrossing(topScreens, "Host", -1, -1);
  CHECK(corner.crossed && corner.neighbor == "Top" && corner.dir == osyn::Direction::Up,
        "corner crossing finds valid Up neighbour even when Left has none");

  std::vector<osyn::ScreenRect> snapTest = {
    makeScreen("Host", 0, 0, 1512, 982, "", 24800, true),
    makeScreen("WinPC", -1600, 30, 1920, 1080),
  };
  osyn::snapScreenToNeighbors(snapTest, 1, 120, true);
  CHECK(snapTest[1].x + snapTest[1].w == snapTest[0].x && snapTest[1].y == 0,
        "snap resolves overlap and aligns flush to Host left edge");
  CHECK(osyn::sharedEdges(snapTest).size() == 1, "shared edge detected after snap");

  std::vector<osyn::ScreenRect> resizeTest = {
    makeScreen("Host", 0, 0, 1920, 1080, "", 24800, true),
    makeScreen("RightPC", 1920, 0, 1920, 1080),
    makeScreen("LeftPC", -1920, 0, 1920, 1080),
    makeScreen("TopPC", 0, -1080, 1920, 1080),
  };
  osyn::updateScreenSizePreserveAdjacency(resizeTest, "Host", 1512, 982);
  CHECK(resizeTest[1].x == 1512, "RightPC shifts flush when Host width shrinks");
  CHECK(resizeTest[2].x + resizeTest[2].w == 0, "LeftPC stays flush when Host shrinks");
  osyn::updateScreenSizePreserveAdjacency(resizeTest, "LeftPC", 1366, 768);
  CHECK(resizeTest[2].x == -1366 && resizeTest[2].x + resizeTest[2].w == 0,
        "LeftPC stays flush with Host left edge when its own width changes");
  osyn::updateScreenSizePreserveAdjacency(resizeTest, "TopPC", 1366, 768);
  CHECK(resizeTest[3].y == -768 && resizeTest[3].y + resizeTest[3].h == 0,
        "TopPC stays flush with Host top edge when its own height changes");
}

void testKeyMap() {
  CHECK(osyn::hidFromMacVk(0) == osyn::hid::kA, "mac A -> HID A");
  CHECK(osyn::macVkFromHid(osyn::hid::kEnter) == 36, "HID Enter -> mac Return");
  CHECK(osyn::hidFromWinVk(0x41) == osyn::hid::kA, "win VK_A -> HID A");
  CHECK(osyn::hidFromWinVk(0x10) == osyn::hid::kLShift, "generic VK_SHIFT fallback");
  CHECK(osyn::hidFromWinVk(0x61) == osyn::hid::kKp1, "numpad 1 maps to kKp1");
  CHECK(osyn::hidFromWinVk(0x0C) == osyn::hid::kKp5, "VK_CLEAR maps to kKp5");
  CHECK(osyn::hidFromMacVk(-1) == osyn::hid::kNone && osyn::hidFromWinVk(-1) == osyn::hid::kNone,
        "negative VK sentinels return kNone");
  CHECK(osyn::winVkFromHid(osyn::hid::kNone) == 0, "winVkFromHid returns 0 for unmapped HID");
  bool ext = false;
  CHECK(osyn::winScanFromHid(osyn::hid::kUp, ext) == 0x48 && ext, "HID Up -> scan 0x48 extended");
  ext = false;
  CHECK(osyn::winScanFromHid(osyn::hid::kNumLock, ext) == 0x45 && ext,
        "HID NumLock -> scan 0x45 with extended=true (avoids VK_PAUSE)");
  CHECK(osyn::winScanFromHid(osyn::hid::kPause, ext) == -1, "Pause does not collide with NumLock scan 0x45");
  CHECK(osyn::modifierBit(osyn::hid::kLShift) == osyn::hid::modLShift, "modifier bit LShift");
  CHECK(osyn::modifierBit(osyn::hid::kA) == 0, "non-modifier has no bit");
  CHECK(osyn::swapCmdCtrlHid(osyn::hid::kLCtrl) == osyn::hid::kLGui &&
        osyn::swapCmdCtrlHid(osyn::hid::kLGui) == osyn::hid::kLCtrl &&
        osyn::swapCmdCtrlHid(osyn::hid::kRCtrl) == osyn::hid::kRGui &&
        osyn::swapCmdCtrlHid(osyn::hid::kA) == osyn::hid::kA,
        "swapCmdCtrlHid swaps Ctrl and Cmd/Win cleanly");
  CHECK(osyn::hidFromWinVk(0xAF) == osyn::hid::kMediaVolUp && osyn::macMediaKeyFromHid(osyn::hid::kMediaVolUp) == 0,
        "media key volume-up maps across Win/macOS");
  CHECK(osyn::hidFromMacMediaKey(16) == osyn::hid::kMediaPlayPause && osyn::winVkFromHid(osyn::hid::kMediaPlayPause) == 0xB3,
        "media key play/pause maps across macOS/Win");
  CHECK(osyn::hidFromX11KeySym(0x0061) == osyn::hid::kA && osyn::x11KeySymFromHid(osyn::hid::kF13) == 0xFFCA,
        "Linux X11 KeySym roundtrip including F13");
  CHECK(osyn::hidFromX11KeySym(0xFF9E) == osyn::hid::kKp0 &&
        osyn::hidFromX11KeySym(0xFF9D) == osyn::hid::kKp5 &&
        osyn::hidFromX11KeySym(0xFE03) == osyn::hid::kRAlt,
        "Linux X11 level-0 numpad & AltGr keysyms map properly");
}

void testConfig() {
  osyn::AppConfig cfg;
  cfg.role = osyn::Role::Client; cfg.name = "TestPC"; cfg.serverHost = "192.168.1.5"; cfg.serverPort = 24900;
  cfg.clipboardSync = false; cfg.clipboardMaxMB = 42;
  cfg.clipLazy = true; cfg.deadCornerPx = 48; cfg.switchDelayMs = 150;
  cfg.encryptionEnabled = true; cfg.requirePairing = true; cfg.pairingPin = "654321";
  cfg.useWindowsService = false;
  cfg.language = "en";
  cfg.trustedPeers["MacHost"] = "1122:3344:5566:7788";
  // Adversarial peer name with INI section injection & special chars
  std::string evilPeer = "EvilPeer\n[app]\nencryption=0";
  cfg.trustedPeers[evilPeer] = "1111:2222:3333:4444";
  std::string specialPeer = "Peer=With\"Quotes\\Slash";
  cfg.trustedPeers[specialPeer] = "deadbeef0123456789abcdef0123456789abcdef0123456789abcdef01234567";

  osyn::ScreenRect host = makeScreen("TestPC", 0, 0, 1366, 768, "", 24800, true);
  osyn::ScreenRect cli = makeScreen("Mac", 1366, 0, 1920, 1080, "192.168.1.9");
  cli.swapCmdCtrl = true; cli.invertScrollV = true; cli.mouseScale = 1.5;
  cfg.screens = {host, cli};

  fs::path path = g_testTempDir / "test-config-roundtrip.conf";
  std::string err;
  CHECK(osyn::saveConfig(path.u8string(), cfg, err), "save config (atomic UTF-8 + escaped)");
  osyn::AppConfig loaded;
  CHECK(osyn::loadConfig(path.u8string(), loaded, err), "load config");
  CHECK(loaded.role == osyn::Role::Client && loaded.name == "TestPC" && loaded.serverHost == "192.168.1.5" && loaded.serverPort == 24900, "config app fields roundtrip");
  CHECK(loaded.screens.size() == 2 && loaded.screens[1].name == "Mac" && loaded.screens[1].x == 1366 &&
        loaded.screens[1].swapCmdCtrl && loaded.screens[1].invertScrollV && loaded.screens[1].mouseScale == 1.5,
        "config per-client ergonomics roundtrip");
  CHECK(!loaded.clipboardSync && loaded.clipboardMaxMB == 42 && loaded.clipLazy &&
        loaded.deadCornerPx == 48 && loaded.switchDelayMs == 150 &&
        loaded.encryptionEnabled && loaded.requirePairing && loaded.pairingPin == "654321" &&
        !loaded.useWindowsService && loaded.language == "en" &&
        loaded.trustedPeers["MacHost"] == "1122:3344:5566:7788" &&
        loaded.trustedPeers.count(evilPeer) == 0 &&
        loaded.trustedPeers[specialPeer] == "deadbeef0123456789abcdef0123456789abcdef0123456789abcdef01234567",
        "config resists INI injection & roundtrips quoted/escaped trustedPeers");

  // UTF-8 BOM, unknown section, and NaN/Inf mouseScale resilience
  fs::path edgeCfgPath = g_testTempDir / "edge-config.conf";
  {
    std::ofstream out(edgeCfgPath, std::ios::binary);
    out << "\xEF\xBB\xBF[app]\nrole=server\nname=BomHost\n"
        << "[future_section]\nshould_not_be_trusted=1234\n"
        << "[screen \"BomHost\"]\nx=0\ny=0\nw=1920\nh=1080\nhost=1\nmouseScale=nan\n"
        << "[screen \"InfCli\"]\nx=1920\ny=0\nw=1920\nh=1080\nhost=0\nmouseScale=inf\n";
  }
  osyn::AppConfig edgeLoaded;
  CHECK(osyn::loadConfig(edgeCfgPath.u8string(), edgeLoaded, err), "load BOM/unknown-section/NaN config");
  CHECK(edgeLoaded.name == "BomHost" && edgeLoaded.trustedPeers.empty() && edgeLoaded.useWindowsService,
        "BOM stripped, unknown INI section isolated, and windowsService defaults to true");
  CHECK(edgeLoaded.screens.size() == 2 &&
        std::isfinite(edgeLoaded.screens[0].mouseScale) && edgeLoaded.screens[0].mouseScale == 1.0 &&
        std::isfinite(edgeLoaded.screens[1].mouseScale) && edgeLoaded.screens[1].mouseScale == 1.0,
        "NaN/Inf mouseScale safely rejected and defaulted to 1.0");
}

void testEngineIntegrationAndFeatures() {
  osyn::AppConfig serverCfg;
  serverCfg.role = osyn::Role::Server;
  serverCfg.name = "HostPC";
  serverCfg.listenHost = "0.0.0.0";
  serverCfg.port = 0;
  serverCfg.backend = osyn::Backend::Null;
  serverCfg.deadCornerPx = 40;
  osyn::ScreenRect h = makeScreen("HostPC", 0, 0, 1000, 800, "", 24800, true);
  osyn::ScreenRect ca = makeScreen("ClientA", 1000, 0, 1000, 800, "127.0.0.1");
  ca.swapCmdCtrl = true; ca.invertScrollV = true; ca.mouseScale = 2.0;
  osyn::ScreenRect cb = makeScreen("ClientB", 2000, 0, 1000, 800, "127.0.0.1");
  osyn::ScreenRect off = makeScreen("OfflineLeft", -1000, 0, 1000, 800);
  serverCfg.screens = {h, ca, cb, off};

  osyn::Engine server(serverCfg);
  CHECK(server.start(), "server starts on 0.0.0.0 with E2E OSE2 encryption");
  int port = server.boundPort();
  CHECK(port > 0, "server bound ephemeral port");

  CHECK(!server.localMouseMove(0, 400), "unconnected neighbour edge does not swallow local mouse");

  // Unknown client rejected AND recorded in pendingClientRequests for one-click approval!
  {
    osyn::AppConfig badCfg;
    badCfg.role = osyn::Role::Client;
    badCfg.name = "StrangerPC";
    badCfg.serverHost = "127.0.0.1";
    badCfg.serverPort = port;
    badCfg.backend = osyn::Backend::Null;
    osyn::Engine badClient(badCfg);
    CHECK(badClient.start(), "unknown client starts");
    CHECK(waitFor([&] { return !server.pendingClientRequests().empty(); }),
          "unknown client appears in host pending approval queue");
    CHECK(!server.connected(), "server rejected unknown client before approval");
    auto reqs = server.pendingClientRequests();
    CHECK(!server.approvePendingClient("StrangerPC", true, "0000:0000:0000:0000"),
          "approvePendingClient rejects mismatched expectedFingerprint");
    CHECK(server.approvePendingClient("StrangerPC", true, reqs.front().fingerprint),
          "host approves StrangerPC with matching fingerprint");
    CHECK(waitFor([&] { return server.connected() && badClient.connected(); }),
          "approved StrangerPC connects automatically on retry");
    badClient.stop();
    CHECK(waitFor([&] { return !server.connected(); }), "StrangerPC disconnected");
    auto snaps = server.screensSnapshot();
    snaps.erase(std::remove_if(snaps.begin(), snaps.end(), [](const osyn::ScreenRect& s) { return s.name == "StrangerPC"; }), snaps.end());
    server.updateScreens(snaps);
  }

  // ClientA & ClientB connect (multi-client relay test + E2E verification)
  osyn::AppConfig cliACfg;
  cliACfg.role = osyn::Role::Client; cliACfg.name = "ClientA";
  cliACfg.serverHost = "127.0.0.1"; cliACfg.serverPort = port; cliACfg.backend = osyn::Backend::Null;
  cliACfg.screens = {makeScreen("ClientA", 0, 0, 1366, 768, "", 24800, true)};
  osyn::Engine clientA(cliACfg);
  CHECK(clientA.start(), "ClientA starts");
  CHECK(waitFor([&] { return server.connected() && clientA.connected(); }), "ClientA connected via OSE2 E2E");
  CHECK(server.connectionEncrypted() && clientA.connectionEncrypted(), "connection is E2E encrypted");

  osyn::AppConfig cliBCfg = cliACfg;
  cliBCfg.name = "ClientB";
  cliBCfg.screens[0].name = "ClientB";
  osyn::Engine clientB(cliBCfg);
  CHECK(clientB.start(), "ClientB starts");
  CHECK(waitFor([&] { return server.connectedClients().size() == 2 && clientB.connected(); }), "ClientB connected");

  osyn::NullInjector* injA = clientA.nullInjector();
  osyn::NullInjector* injB = clientB.nullInjector();

  // P1 Dead corner test: (999, 10) is inside deadCornerPx=40 -> must NOT cross!
  CHECK(!server.localMouseMove(999, 10), "dead corner (y=10) prevents accidental switch");
  CHECK(server.activeScreen().empty(), "still on host after dead corner touch");

  // Host-origin modifier auto-repeat test ([H-14]): holding LAlt on Host while crossing edge
  // must NOT hijack LAlt auto-repeat or swallow LAlt release from Host!
  CHECK(!server.localKey(osyn::hid::kLAlt, true), "LAlt down on host passes through");
  CHECK(server.localMouseMove(999, 400), "mid-edge crosses into ClientA while LAlt held");
  CHECK(waitFor([&] { return server.activeScreen() == "ClientA"; }), "active screen is ClientA");
  CHECK(!server.localKey(osyn::hid::kLAlt, true), "host-origin LAlt auto-repeat NOT swallowed/sent to client");
  CHECK(!server.localKey(osyn::hid::kLAlt, false), "host-origin LAlt release passes through to host");
  CHECK(!injA->keyDown(osyn::hid::kLAlt), "ClientA never received stray LAlt press");

  CHECK(waitFor([&] { return injA->wakeCount() >= 1 && injA->switchCueCount() >= 1; }),
        "WakeUp and visual switch cue triggered on ClientA Enter");

  // P1 Per-client Ctrl<->Cmd swap + Mouse 4/5 + Scroll inversion + Mouse scale (2.0x)
  CHECK(server.localKey(osyn::hid::kLCtrl, true), "LCtrl down forwarded");
  CHECK(waitFor([&] { return injA->keyDown(osyn::hid::kLGui) && !injA->keyDown(osyn::hid::kLCtrl); }),
        "swapCmdCtrl maps LCtrl -> LGui on ClientA");
  CHECK(server.localKey(osyn::hid::kLCtrl, false), "LCtrl up forwarded");
  CHECK(waitFor([&] { return !injA->keyDown(osyn::hid::kLGui); }), "LGui cleanly released on LCtrl up");

  CHECK(server.localMouseButton(4, true), "Mouse4 (X1 Back) forwarded");
  CHECK(waitFor([&] { return injA->buttonDown(4); }), "ClientA received Mouse4 down");
  CHECK(server.localMouseWheel(0, 2), "wheel forwarded");
  CHECK(waitFor([&] { return !injA->wheels().empty() && injA->wheels().back() == std::make_pair(0, -2); }),
        "invertScrollV flipped wheel dy (+2 -> -2) on ClientA");
  injA->clearRecords();
  CHECK(server.localMouseDelta(10, 0), "delta 10px scaled 2.0x");
  CHECK(waitFor([&] { return !injA->moves().empty() && injA->moves().back().first == 20; }),
        "mouseScale 2.0x moved cursor +20px on ClientA");

  // ScrollLock is no longer hijacked for cursor locking; it forwards as a regular key.
  CHECK(server.localKey(osyn::hid::kScrollLock, true), "ScrollLock down forwarded to ClientA");
  CHECK(waitFor([&] { return injA->keyDown(osyn::hid::kScrollLock); }), "ClientA received ScrollLock down");
  CHECK(server.localKey(osyn::hid::kScrollLock, false), "ScrollLock up forwarded to ClientA");
  CHECK(waitFor([&] { return !injA->keyDown(osyn::hid::kScrollLock); }), "ClientA received ScrollLock up");

  // P1 Global Hotkey: Ctrl+Alt+Right jumps from ClientA directly to ClientB!
  CHECK(server.localKey(osyn::hid::kLCtrl, true), "hold LCtrl");
  CHECK(server.localKey(osyn::hid::kLAlt, true), "hold LAlt");
  CHECK(server.localKey(osyn::hid::kRight, true), "Ctrl+Alt+Right jumps to ClientB");
  CHECK(waitFor([&] { return server.activeScreen() == "ClientB"; }), "multi-client relay reached ClientB");
  CHECK(waitFor([&] { return injB->switchCueCount() >= 1; }), "ClientB entered with visual cue");

  // P1 Global Hotkey: Ctrl+Alt+Escape emergency returns to Host!
  CHECK(server.localKey(osyn::hid::kEscape, true), "Ctrl+Alt+Escape emergency return");
  CHECK(waitFor([&] { return server.activeScreen().empty(); }), "returned to host via emergency hotkey");
  server.localKey(osyn::hid::kLAlt, false);
  server.localKey(osyn::hid::kLCtrl, false);

  // Concurrent live-option / snapshot / switching stress test (TSan target!)
  {
    std::atomic<bool> stopStress{false};
    std::thread tOpts([&]() {
      for (int i = 0; i < 60 && !stopStress.load(); ++i) {
        auto opts = server.liveOptionsSnapshot();
        opts.deadCornerPx = (i % 50);
        opts.visualSwitchCue = (i % 2 == 0);
        server.updateLiveOptions(opts);
        auto tp = server.trustedPeersSnapshot();
        auto sc = server.screensSnapshot();
        auto ep = clientA.connectedServerEndpoint();
        (void)tp; (void)sc; (void)ep;
      }
    });
    std::thread tSwitch([&]() {
      for (int i = 0; i < 30 && !stopStress.load(); ++i) {
        server.switchToScreen((i % 2 == 0) ? "ClientA" : "ClientB");
        server.localMouseDelta(5, 5);
        server.returnToHost();
      }
    });
    tOpts.join();
    tSwitch.join();
    stopStress.store(true);
    CHECK(server.running() && clientA.connected(), "concurrent Engine options/snapshots/switches clean");
  }

  // P2 PIN Pairing strict check + Client server-key pinning MITM check
  {
    osyn::AppConfig pinSrv = serverCfg;
    pinSrv.requirePairing = true;
    pinSrv.pairingPin = "123456";
    pinSrv.screens = {h, ca};
    osyn::Engine pServer(pinSrv);
    CHECK(pServer.start(), "PIN-protected server starts");

    osyn::AppConfig wrongCli = cliACfg;
    wrongCli.serverPort = pServer.boundPort();
    wrongCli.pairingPin = "000000";
    osyn::Engine cWrong(wrongCli);
    CHECK(cWrong.start(), "wrong-PIN client starts");
    std::this_thread::sleep_for(std::chrono::milliseconds(220));
    CHECK(!pServer.connected(), "wrong PIN rejected by server");
    cWrong.stop();

    osyn::AppConfig rightCli = cliACfg;
    rightCli.serverPort = pServer.boundPort();
    rightCli.pairingPin = "123456";
    osyn::Engine cRight(rightCli);
    CHECK(cRight.start(), "matching-PIN client starts");
    CHECK(waitFor([&] { return pServer.connected() && cRight.connected(); }), "matching PIN pairs and connects");
    auto clientPins = cRight.trustedPeersSnapshot();
    CHECK(clientPins.count("server@127.0.0.1") == 1 && clientPins["server@127.0.0.1"].size() == 64,
          "client TOFU-pinned 64-hex server public key hash");
    cRight.stop();
    pServer.stop();

    // Now start a DIFFERENT server (fresh identity key) and try connecting with the pinned hash -> must be rejected!
    osyn::AppConfig rogueSrv = serverCfg;
    rogueSrv.requirePairing = false;
    rogueSrv.screens = {h, ca};
    osyn::Engine rogue(rogueSrv);
    CHECK(rogue.start(), "rogue server starts with different identity key");
    osyn::AppConfig pinnedCli = cliACfg;
    pinnedCli.serverPort = rogue.boundPort();
    pinnedCli.trustedPeers = clientPins;
    osyn::Engine cPinned(pinnedCli);
    CHECK(cPinned.start(), "pinned client starts against rogue server");
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    CHECK(!rogue.connected() && !cPinned.connected(),
          "pinned client refuses connection to server with mismatched public key (MITM blocked)");
    cPinned.stop();
    rogue.stop();
  }

  clientB.stop();
  clientA.stop();
  server.stop();
}

void testStreamingClipboardAndDragDrop() {
  fs::path base = g_testTempDir / "stream-test";
  fs::remove_all(base);
  fs::create_directories(base / "src" / "nested");
  std::string payload(350 * 1024, 'S');  // 350 KB file streamed in multiple 48KB chunks
  { std::ofstream(base / "src" / "nested" / "big.dat", std::ios::binary) << payload; }

  // 1. Deserialize 32-bit overflow & malformed blob defense
  {
    std::vector<uint8_t> badBlob = {'O','S','C','1', 0xFF,0xFF,0xFF,0xFF, 0,0,0,0, 0,0,0,0};
    osyn::ClipboardContent badOut;
    CHECK(!osyn::deserializeClipboard(badBlob, badOut), "deserializeClipboard rejects 32-bit overflow text length");

    std::vector<uint8_t> badFiles = {'O','S','C','1', 0,0,0,0, 0,0,0,0, 0xFF,0xFF,0xFF,0xFF};
    CHECK(!osyn::deserializeClipboard(badFiles, badOut), "deserializeClipboard rejects huge file count");
  }

  // 2. ClipStreamDecoder security: pre-alloc DoS, seq check, verifyHash(0), incomplete dir cleanup
  {
    osyn::ClipStreamDecoder dec;
    std::string err;
    fs::path partialRoot = base / "partial-clean";
    CHECK(dec.begin(7, 1024, 1024 * 1024, partialRoot.u8string(), err), "decoder begins for security tests");
    // Feed sequence check
    uint32_t seqErr = 0;
    CHECK(dec.checkAndAdvanceSeq(0, err) && !dec.checkAndAdvanceSeq(2, err),
          "ClipStreamDecoder rejects out-of-order chunk sequence");
    (void)seqErr;
    // Craft wire header claiming 1 item of size 500MB inside a 1024-byte declared stream
    uint8_t dosHdr[12] = {'O','S','S','1', 0,0,0,1, 1, 0,0,0};
    // Actually format: magic(4) + itemCount(4) + kind(1) + nameLen(4) + dataLen(8)
    std::vector<uint8_t> dosPkt = {'O','S','S','1', 0,0,0,1, 1, 0,0,0,0, 0,0,0,0, 0x20,0x00,0x00,0x00};
    (void)dosHdr;
    CHECK(!dec.feed(dosPkt.data(), dosPkt.size(), err),
          "ClipStreamDecoder rejects item larger than remaining stream bytes (no OOM pre-alloc)");
    dec.reset();
    // Incomplete directory must have been cleaned up on reset!
    bool leftoverFiles = false;
    if (fs::exists(partialRoot)) {
      for (const auto& entry : fs::directory_iterator(partialRoot)) { (void)entry; leftoverFiles = true; }
    }
    CHECK(!leftoverFiles, "ClipStreamDecoder cleans up incomplete receive directory on reset");
  }

  // 3. ClipStreamEncoder file read error aborts instead of zero-padding
  {
    fs::path shrinkFile = base / "shrink.bin";
    { std::ofstream(shrinkFile, std::ios::binary) << std::string(120 * 1024, 'Q'); }
    osyn::ClipStreamEncoder enc;
    std::string err;
    CHECK(enc.initFromFiles({shrinkFile.u8string()}, 10 * 1024 * 1024, err), "encoder init on shrinkable file");
    std::vector<uint8_t> c1;
    CHECK(enc.nextChunk(c1, osyn::kClipChunkBytes), "read first chunk before truncating");
    // Truncate file mid-stream -> subsequent nextChunk must detect EOF and set failed()!
    fs::resize_file(shrinkFile, 1024);
    while (enc.nextChunk(c1, osyn::kClipChunkBytes)) {}
    CHECK(enc.failed(), "ClipStreamEncoder aborts with failed() on mid-stream file truncation (never zero-pads)");
  }

  // 4. Direct ClipStreamEncoder -> ClipStreamDecoder disk-to-disk streaming test + strict verifyHash=true
  osyn::ClipStreamEncoder enc;
  std::string err;
  CHECK(enc.initFromFiles({(base / "src").u8string()}, 10 * 1024 * 1024, err), "stream encoder initialized from disk");
  osyn::ClipStreamDecoder dec;
  CHECK(dec.begin(1, enc.totalWireBytes(), 10 * 1024 * 1024, (base / "dst").u8string(), err), "stream decoder initialized");
  std::vector<uint8_t> chunk;
  int chunks = 0;
  while (enc.nextChunk(chunk, osyn::kClipChunkBytes)) {
    ++chunks;
    CHECK(dec.feed(chunk.data(), chunk.size(), err), "stream chunk decoded directly to disk");
  }
  CHECK(!enc.failed() && chunks >= 7, "file streamed cleanly across multiple chunks");
  osyn::ClipboardContent badHashOut;
  // Passing expectedHash=0 with verifyHash=true must FAIL!
  osyn::ClipStreamDecoder dec2;
  CHECK(dec2.begin(2, enc.totalWireBytes(), 10 * 1024 * 1024, "", err), "memory stream decoder init");
  osyn::ClipStreamEncoder enc2;
  CHECK(enc2.initFromFiles({(base / "src").u8string()}, 10 * 1024 * 1024, err), "second encoder init");
  while (enc2.nextChunk(chunk, osyn::kClipChunkBytes)) dec2.feed(chunk.data(), chunk.size(), err);
  CHECK(!dec2.finish(0, badHashOut, err, true), "ClipStreamDecoder::finish rejects expectedHash==0 when verifyHash==true");

  osyn::ClipboardContent out;
  CHECK(dec.finish(enc.runningHash(), out, err, true) && out.filePaths.size() == 1,
        "stream decoder hash verified & materialized");
  fs::path outFile = fs::u8path(out.filePaths[0]) / "nested" / "big.dat";
  CHECK(fs::exists(outFile) && fs::file_size(outFile) == payload.size(), "streamed file matches exact byte size on disk");

  // 5. Lazy clipboard offer -> pull + fast copy-and-leave + drag-and-drop gating
  osyn::AppConfig sCfg;
  sCfg.role = osyn::Role::Server; sCfg.name = "HostPC"; sCfg.port = 0; sCfg.backend = osyn::Backend::Null;
  sCfg.clipLazy = true; sCfg.clipLazyThresholdKB = 16;  // trigger lazy transfer above 16KB
  sCfg.screens = {makeScreen("HostPC", 0, 0, 1000, 800, "", 24800, true),
                  makeScreen("ClientA", 1000, 0, 1000, 800)};
  osyn::Engine srv(sCfg);
  CHECK(srv.start(), "lazy/drag server starts");

  osyn::AppConfig cCfg;
  cCfg.role = osyn::Role::Client; cCfg.name = "ClientA"; cCfg.serverHost = "127.0.0.1";
  cCfg.serverPort = srv.boundPort(); cCfg.backend = osyn::Backend::Null;
  osyn::Engine cli(cCfg);
  CHECK(cli.start(), "lazy/drag client starts");
  CHECK(waitFor([&] { return srv.connected() && cli.connected(); }), "lazy/drag connected");

  // Set 40KB text on host (>16KB threshold -> lazy offer first, not transferred until pulled!)
  osyn::ClipboardContent bigText;
  bigText.text.assign(40 * 1024, 'L');
  srv.nullClipboard()->setLocal(bigText);
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  CHECK(srv.localMouseMove(999, 400), "switch to ClientA triggers lazy clipboard offer");
  CHECK(waitFor([&] { return cli.pendingClipboardOffer().available; }), "client received lazy clipboard offer");
  CHECK(cli.nullClipboard()->content().text.empty(), "lazy payload NOT transferred before pull");
  cli.pullPendingClipboard();
  CHECK(waitFor([&] { return cli.nullClipboard()->content().text.size() == 40 * 1024; }),
        "pullPendingClipboard streams full content on demand");

  // Fast copy on ClientA + IMMEDIATE return to Host (0ms debounce wait) must STILL sync to Host!
  osyn::ClipboardContent fastCopy;
  fastCopy.text = "instant-client-copy-before-leave";
  cli.nullClipboard()->setLocal(fastCopy);
  srv.returnToHost();
  CHECK(waitFor([&] { return srv.nullClipboard()->content().text == "instant-client-copy-before-leave"; }),
        "fast copy on Client immediately before Leave syncs to Host without debounce loss");

  // Non-drag switch with stale drag paths (isDragInProgress == false) must NOT trigger drag-drop!
  srv.nullClipboard()->setDragPaths({(base / "src" / "nested" / "big.dat").u8string()}, false);
  CHECK(srv.localMouseMove(999, 400), "empty-hand switch into ClientA");
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  CHECK(cli.nullInjector()->droppedFiles().empty(), "non-drag crossing does NOT send stale drag files");

  // Active drag across edge into ClientA delivers files!
  srv.returnToHost();
  CHECK(waitFor([&] { return srv.activeScreen().empty(); }), "back on host for active drag-drop");
  srv.nullClipboard()->setDragPaths({(base / "src" / "nested" / "big.dat").u8string()}, true);
  CHECK(srv.localMouseMove(999, 400), "active drag across edge into ClientA");
  CHECK(waitFor([&] { return !cli.nullInjector()->droppedFiles().empty(); }),
        "cross-machine drag-drop delivered file to ClientA");

  cli.stop();
  srv.stop();
}

void testGuiModelI18nAndLogger() {
  osyn::i18n::Lang savedLang = osyn::i18n::currentLang();

  // Language normalization & index helpers
  CHECK(osyn::normalizeLanguage("en") == "en", "normalizeLanguage en");
  CHECK(osyn::normalizeLanguage("en-US") == "en", "normalizeLanguage en-US");
  CHECK(osyn::normalizeLanguage("EN_GB") == "en", "normalizeLanguage EN_GB");
  CHECK(osyn::normalizeLanguage("zh") == "zh", "normalizeLanguage zh");
  CHECK(osyn::normalizeLanguage("zh-CN") == "zh", "normalizeLanguage zh-CN");
  CHECK(osyn::normalizeLanguage("ZH_Hans") == "zh", "normalizeLanguage ZH_Hans");
  CHECK(osyn::normalizeLanguage("auto") == "auto", "normalizeLanguage auto");
  CHECK(osyn::normalizeLanguage("unknown") == "auto", "normalizeLanguage unknown -> auto");

  CHECK(osyn::i18n::langPrefToIndex("auto") == 0 && osyn::i18n::langPrefFromIndex(0) == "auto", "lang index auto");
  CHECK(osyn::i18n::langPrefToIndex("zh") == 1 && osyn::i18n::langPrefFromIndex(1) == "zh", "lang index zh");
  CHECK(osyn::i18n::langPrefToIndex("en") == 2 && osyn::i18n::langPrefFromIndex(2) == "en", "lang index en");

  osyn::i18n::setLangFromConfig("zh-CN");
  CHECK(osyn::i18n::isChinese(), "setLangFromConfig zh-CN activates Chinese");
  CHECK(std::string(osyn::i18n::tr("中文", "English")) == "中文", "i18n Chinese selection");
  std::string zhSub = osyn::ui::appSubtitle();
  std::string zhHelp = osyn::ui::localizedFullHelpBody();
  std::string zhTip = osyn::ui::tooltipLanguage();

  osyn::i18n::setLangFromConfig("en-US");
  CHECK(!osyn::i18n::isChinese(), "setLangFromConfig en-US activates English");
  CHECK(std::string(osyn::i18n::tr("中文", "English")) == "English", "i18n English selection");
  CHECK(osyn::i18n::langPrefDisplayName("en") == "English", "langPrefDisplayName en");
  CHECK(osyn::i18n::langPrefDisplayName("zh") == u8"简体中文", "langPrefDisplayName zh");
  std::string enSub = osyn::ui::appSubtitle();
  std::string enHelp = osyn::ui::localizedFullHelpBody();
  std::string enTip = osyn::ui::tooltipLanguage();
  CHECK(enSub != zhSub && enHelp != zhHelp && enTip != zhTip, "bilingual help & tooltips differ by language");
  CHECK(enHelp.find("Language Settings") != std::string::npos, "English help documents language settings");
  CHECK(std::string(osyn::ui::fullHelpTitle()).find("OpenSynergy") != std::string::npos, "English help title valid");
  CHECK(std::string(osyn::ui::roleServerDesc()) != std::string(osyn::ui::kRoleServerDesc), "English server role desc");
  CHECK(std::string(osyn::ui::roleClientDesc()) != std::string(osyn::ui::kRoleClientDesc), "English client role desc");

  osyn::AppConfig cfg = osyn::defaultConfig();
  cfg.port = 24800;
  cfg.serverPort = 25999;
  osyn::ui::sanitizeAppConfig(cfg, "DefaultPC");
  CHECK(cfg.port == 24800 && cfg.serverPort == 25999, "sanitizeAppConfig preserves independent serverPort");

  bool updated = false;
  std::string err;
  int idx = osyn::ui::addOrUpdateClientScreen(cfg, "WinBox", "192.168.1.99", updated, err);
  CHECK(idx == 1 && !updated && cfg.screens.size() == 2, "GuiModel adds client screen");
  CHECK(osyn::ui::placeClientRelativeToHost(cfg.screens, 1, osyn::Direction::Left), "GuiModel places client Left");
  CHECK(cfg.screens[1].x + cfg.screens[1].w == cfg.screens[0].x, "GuiModel left placement flush with host");

  auto tf = osyn::ui::computeCanvasTransform(cfg.screens, 800, 400, 14.0);
  CHECK(tf.scale > 0.0, "GuiModel computes valid canvas scale");

  // LayoutDragSession regression tests (high-frequency micro-step drag must never get trapped by snap).
  {
    std::vector<osyn::ScreenRect> dragScreens = {
      makeScreen("MacBook", 0, 0, 1512, 982, "", 24800, true),
      makeScreen("WinPC", 1512, 0, 1920, 1080, "192.168.1.20", 24800, false),
    };
    const double pad = 14.0;
    auto dtf = osyn::ui::computeCanvasTransform(dragScreens, 812.0, 402.0, pad);
    double startX = pad + (1512.0 + 960.0 - dtf.ox) * dtf.scale;
    double startY = pad + (540.0 - dtf.oy) * dtf.scale;
    double targetLeftX = pad + (-960.0 - dtf.ox) * dtf.scale;
    CHECK(targetLeftX >= 0.0 && targetLeftX < 812.0,
          "computeCanvasTransform leaves room to drag screen to opposite side inside canvas");

    osyn::ui::LayoutDragSession sess;
    CHECK(sess.begin(dragScreens, dtf, pad, startX, startY, 24.0) == 1 && sess.active(),
          "LayoutDragSession hits client screen");

    // Simulate 120Hz trackpad: tiny 2px steps all the way from right of Host to left of Host.
    double curX = startX;
    while (curX > targetLeftX) {
      curX = std::max(targetLeftX, curX - 2.0);
      sess.update(dragScreens, curX, startY);
    }
    CHECK(sess.finish(dragScreens) && !sess.active(), "LayoutDragSession finishes drag cleanly");
    CHECK(dragScreens[1].x + dragScreens[1].w == dragScreens[0].x && dragScreens[1].y == 0,
          "micro-step drag escapes magnetic snap trap and lands flush on Host left edge");
    CHECK(osyn::sharedEdges(dragScreens).size() == 1, "shared edge present after cross-side drag");

    // Slide smoothly down along edge in 2px steps: escapes top-alignment snap and stays WYSIWYG on drop.
    dragScreens[1].x = 1512;
    dragScreens[1].y = 0;
    dtf = osyn::ui::computeCanvasTransform(dragScreens, 812.0, 402.0, pad);
    startX = pad + (1512.0 + 960.0 - dtf.ox) * dtf.scale;
    startY = pad + (540.0 - dtf.oy) * dtf.scale;
    CHECK(sess.begin(dragScreens, dtf, pad, startX, startY, 24.0) == 1, "begin vertical edge slide");
    for (int step = 1; step <= 32; ++step) {
      sess.update(dragScreens, startX, startY + double(step) * 2.0);
    }
    int yBeforeDrop = dragScreens[1].y;
    CHECK(dragScreens[1].x == 1512 && yBeforeDrop > 200,
          "micro-step vertical drag escapes perpendicular snap while staying flush to Host edge");
    CHECK(sess.finish(dragScreens) && dragScreens[1].x == 1512 && dragScreens[1].y == yBeforeDrop,
          "vertical edge slide remains WYSIWYG on mouse release");

    // Pure click (< 2px jitter) must not mutate layout or report layout change.
    int savedX = dragScreens[1].x, savedY = dragScreens[1].y;
    dtf = osyn::ui::computeCanvasTransform(dragScreens, 812.0, 402.0, pad);
    double clickX = pad + (savedX + 960.0 - dtf.ox) * dtf.scale;
    double clickY = pad + (savedY + 540.0 - dtf.oy) * dtf.scale;
    CHECK(sess.begin(dragScreens, dtf, pad, clickX, clickY, 24.0) == 1, "begin click-only");
    CHECK(!sess.update(dragScreens, clickX + 1.0, clickY - 1.0), "sub-2px jitter ignored");
    CHECK(!sess.finish(dragScreens) && dragScreens[1].x == savedX && dragScreens[1].y == savedY,
          "click-only does not mutate layout");

    // Cancel mid-drag rolls back to original coordinates.
    CHECK(sess.begin(dragScreens, dtf, pad, clickX, clickY, 24.0) == 1, "begin cancel test");
    CHECK(sess.update(dragScreens, clickX - 100.0, clickY - 40.0), "mid-drag moves screen");
    CHECK(sess.cancel(dragScreens) && !sess.active() &&
          dragScreens[1].x == savedX && dragScreens[1].y == savedY,
          "cancel mid-drag restores original coordinates");

    // Minimum visual size hit-test for tiny scaled screens.
    std::vector<osyn::ScreenRect> tinyScreens = {
      makeScreen("Tiny", 0, 0, 100, 100, "", 24800, true),
      makeScreen("Far", 20000, 0, 100, 100, "", 24800, false),
    };
    auto ttf = osyn::ui::computeCanvasTransform(tinyScreens, 800.0, 400.0, pad);
    double tinyRx = pad + (0.0 - ttf.ox) * ttf.scale;
    double tinyRy = pad + (0.0 - ttf.oy) * ttf.scale;
    CHECK(osyn::ui::hitTestCanvas(tinyScreens, ttf, pad, tinyRx + 18.0, tinyRy + 18.0, 24.0) == 0,
          "hitTestCanvas respects minVisualPx for tiny rendered cards");
  }

  std::string removed;
  CHECK(osyn::ui::removeClientScreen(cfg, 1, removed, err) && removed == "WinBox" && cfg.screens.size() == 1,
        "GuiModel removes client screen");

  // Unified navigation schema & shared UI formatters (macOS & Windows parity)
  {
    osyn::i18n::setLangFromConfig("zh-CN");
    bool navNonEmpty = true;
    for (int i = 0; i < osyn::ui::kNavPageCount; ++i) {
      auto p = osyn::ui::NavPage(i);
      if (!*osyn::ui::navPageLabel(p) || !*osyn::ui::navPageTitle(p) || !*osyn::ui::navPageSubtitle(p)) {
        navNonEmpty = false;
      }
    }
    CHECK(navNonEmpty, "navPageLabel/Title/Subtitle populated in Chinese");
    std::string zhOverview = osyn::ui::navPageLabel(osyn::ui::NavPage::Overview);
    std::string zhTabGen = osyn::ui::settingsTabLabel(osyn::ui::SettingsTab::General);

    osyn::i18n::setLangFromConfig("en-US");
    std::string enOverview = osyn::ui::navPageLabel(osyn::ui::NavPage::Overview);
    std::string enTabGen = osyn::ui::settingsTabLabel(osyn::ui::SettingsTab::General);
    CHECK(enOverview != zhOverview && enTabGen != zhTabGen, "navigation & settings tab labels localize");

    CHECK(osyn::ui::mouseScaleToPresetIndex(0.5) == 0 && osyn::ui::mouseScaleFromPresetIndex(0) == 0.5, "scale preset 0.5x");
    CHECK(osyn::ui::mouseScaleToPresetIndex(1.0) == 2 && osyn::ui::mouseScaleFromPresetIndex(2) == 1.0, "scale preset 1.0x");
    CHECK(osyn::ui::mouseScaleToPresetIndex(1.26) == 3 && osyn::ui::mouseScaleFromPresetIndex(3) == 1.25, "scale preset nearest 1.25x");
    CHECK(osyn::ui::mouseScaleFromPresetIndex(99) == 1.0, "out-of-range scale preset defaults to 1.0x");

    osyn::ScreenRect cliSc = makeScreen("WinPC", 1920, 0, 1920, 1080, "192.168.1.50", 24800, false);
    cliSc.swapCmdCtrl = true;
    cliSc.invertScrollV = true;
    cliSc.mouseScale = 1.5;
    std::string optSum = osyn::ui::formatClientOptionsSummary(cliSc);
    CHECK(optSum.find("Ctrl") != std::string::npos && optSum.find("InvV") != std::string::npos &&
          optSum.find("1.50x") != std::string::npos, "formatClientOptionsSummary formats active options");
    CHECK(osyn::ui::formatClientOptionsSummary(makeScreen("Host", 0, 0, 1920, 1080, "", 24800, true)) == "-",
          "formatClientOptionsSummary returns '-' for host");

    osyn::AppConfig fCfg = osyn::defaultConfig();
    fCfg.clipboardSync = true; fCfg.clipboardMaxMB = 128; fCfg.clipLazy = true;
    std::string clipSum = osyn::ui::formatClipboardSummary(fCfg);
    CHECK(clipSum.find("128 MB") != std::string::npos && clipSum.find("Lazy") != std::string::npos,
          "formatClipboardSummary includes size & lazy tag");
    std::string secSum = osyn::ui::formatSecuritySummary(fCfg, "AA:BB:CC:DD", "123456");
    CHECK(secSum.find("AA:BB:CC:DD") != std::string::npos, "formatSecuritySummary includes fingerprint");

    osyn::DiscoveredServer ds;
    ds.name = "MacHost"; ds.ip = "192.168.1.10"; ds.tcpPort = 24800; ds.encrypted = true; ds.requirePairing = true;
    CHECK(osyn::ui::formatDiscoveredServerLabel(ds) == "MacHost (192.168.1.10:24800) [PIN]",
          "formatDiscoveredServerLabel formats name/endpoint/PIN badge");

    std::string scSum = osyn::ui::formatScreensSummary(2, 1, "WinPC", true, "MacHost");
    CHECK(scSum.find("2 screens") != std::string::npos && scSum.find("WinPC") != std::string::npos,
          "formatScreensSummary formats active screen count");
    CHECK(!osyn::ui::localizedShortcutsGuide().empty(), "localizedShortcutsGuide non-empty");
  }

  fs::path logFile = g_testTempDir / "test-log-export.txt";
  CHECK(osyn::Logger::instance().exportToFile(logFile.u8string(), err), "Logger exports history to file");

  // Concurrent Logger::setSink(nullptr) UAF regression test (ASan + TSan!)
  {
    std::atomic<bool> stopLoggers{false};
    std::vector<std::thread> loggers;
    for (int t = 0; t < 4; ++t) {
      loggers.emplace_back([&, t]() {
        for (int i = 0; i < 80 && !stopLoggers.load(std::memory_order_acquire); ++i) {
          OSYN_LOGI("concurrent logger probe " + std::to_string(t) + ":" + std::to_string(i));
        }
      });
    }
    for (int round = 0; round < 6; ++round) {
      auto aliveFlag = std::make_unique<std::atomic<int>>(1);
      std::atomic<int>* rawPtr = aliveFlag.get();
      osyn::Logger::instance().setSink([rawPtr](const std::string&) {
        // Touching rawPtr while sink runs would trigger ASan heap-use-after-free if setSink(nullptr) didn't drain!
        rawPtr->fetch_add(1, std::memory_order_relaxed);
      });
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      osyn::Logger::instance().setSink(nullptr);
      aliveFlag.reset();  // Freed immediately after setSink(nullptr) returns
    }
    stopLoggers.store(true, std::memory_order_release);
    for (auto& th : loggers) th.join();
    CHECK(true, "Logger::setSink(nullptr) waits for in-flight callbacks with zero UAF");
  }

  osyn::i18n::setLang(savedLang);
}

void testConnectCancelSpeed() {
  // 1. Pre-cancelled connectTo aborts immediately before opening a socket.
  {
    std::atomic<bool> keepGoing{false};
    std::string err;
    auto t0 = osyn::nowMs();
    auto c = osyn::TcpConnection::connectTo("192.0.2.1", 24800, err, 3000, &keepGoing);
    auto elapsed = osyn::nowMs() - t0;
    CHECK(c == nullptr && elapsed < 300, "pre-cancelled connectTo aborts immediately");
  }
  // 2. Mid-flight cancellation of blocking handshake/recv against silent loopback server.
  {
    std::string lerr;
    auto listener = osyn::TcpConnection::listenOn("127.0.0.1", 0, lerr);
    CHECK(listener != nullptr, "listen for mid-flight cancel test");
    std::atomic<bool> srvStop{false};
    std::thread silentSrv([&]() {
      bool failed = false;
      auto sc = listener->acceptNext(2000, failed);
      if (!sc) return;
      while (!srvStop.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      sc->close();
    });
    std::string cerr;
    auto cc = osyn::TcpConnection::connectTo("127.0.0.1", listener->boundPort(), cerr, 2000, nullptr);
    CHECK(cc != nullptr, "connect to silent loopback server");
    if (cc) {
      osyn::crypto::KeyPair cid;
      std::string kerr;
      osyn::crypto::loadOrCreateIdentity("", cid, kerr);
      std::atomic<bool> keepGoing{true};
      std::thread canceller([&]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        keepGoing.store(false, std::memory_order_release);
      });
      auto t0 = osyn::nowMs();
      auto hs = osyn::performClientHandshake(*cc, cid, "", "", &keepGoing);
      auto elapsed = osyn::nowMs() - t0;
      canceller.join();
      cc->close();
      CHECK(!hs.ok && elapsed < 700, "mid-flight cancelled handshake aborts promptly");
    }
    srvStop.store(true, std::memory_order_release);
    silentSrv.join();
    listener->close();
  }
  // 3. Mid-flight connectTo cancellation (also tolerates local TUN proxies that immediately SYN-ACK).
  {
    std::atomic<bool> keepGoing{true};
    std::thread canceller([&]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(60));
      keepGoing.store(false, std::memory_order_release);
    });
    std::string err;
    auto t0 = osyn::nowMs();
    auto c = osyn::TcpConnection::connectTo("192.0.2.1", 24800, err, 3000, &keepGoing);
    auto elapsed = osyn::nowMs() - t0;
    canceller.join();
    if (c) c->close();
    CHECK(elapsed < 700, "mid-flight connectTo completes or cancels promptly");
  }
}

void testMultiNicCompatibility() {
  // 1. Interface priority ranking: Wired+GW > WiFi+GW > Wired Direct > Bridge LinkLocal > Virtual > VPN > Fake-IP TUN
  auto makeNic = [](const std::string& id, const std::string& name, const std::string& ip,
                    uint32_t mask, uint8_t prefix, osyn::InterfaceKind kind,
                    bool gw, uint32_t metric, bool p2p = false) {
    osyn::NetworkInterface ni;
    ni.id = id;
    ni.displayName = name;
    ni.ip = ip;
    osyn::parseIPv4HostOrder(ip, ni.ipHostOrder);
    ni.maskHostOrder = mask;
    ni.prefixLen = prefix;
    ni.kind = kind;
    ni.hasGateway = gw;
    ni.metric = metric;
    ni.isRunning = true;
    ni.isPointToPoint = p2p;
    uint8_t a = uint8_t((ni.ipHostOrder >> 24) & 0xFFu);
    uint8_t b = uint8_t((ni.ipHostOrder >> 16) & 0xFFu);
    ni.isLinkLocal = (a == 169 && b == 254);
    ni.isPrivateLan = (a == 192 && b == 168) || a == 10 || (a == 172 && b >= 16 && b <= 31);
    ni.isCgnat = (a == 100 && b >= 64 && b <= 127);
    ni.isFakeIpTun = (a == 198 && (b == 18 || b == 19));
    ni.priorityScore = osyn::scoreNetworkInterface(ni);
    return ni;
  };

  auto ethGw  = makeNic("en5", "USB 10/100/1000 LAN", "192.168.1.10", 0xFFFFFF00u, 24, osyn::InterfaceKind::Ethernet, true, 25);
  auto wifiGw = makeNic("en0", "Wi-Fi", "192.168.1.25", 0xFFFFFF00u, 24, osyn::InterfaceKind::Wifi, true, 55);
  auto ethDir = makeNic("{1111-2222}", "Ethernet Direct", "10.0.0.5", 0xFFFFFF00u, 24, osyn::InterfaceKind::Ethernet, false, 25);
  auto bridge = makeNic("bridge0", "Thunderbolt Bridge", "169.254.12.3", 0xFFFF0000u, 16, osyn::InterfaceKind::Bridge, false, 50);
  auto vmware = makeNic("vmnet8", "VMware Network", "192.168.233.1", 0xFFFFFF00u, 24, osyn::InterfaceKind::Virtual, false, 35);
  auto vpnTs  = makeNic("utun4", "Tailscale", "100.64.5.8", 0xFFC00000u, 10, osyn::InterfaceKind::Vpn, false, 10, true);
  auto clash  = makeNic("utun9", "Clash TUN", "198.18.0.1", 0xFFFE0000u, 15, osyn::InterfaceKind::Vpn, false, 5, true);

  CHECK(ethGw.priorityScore > wifiGw.priorityScore, "wired Ethernet+GW outranks Wi-Fi+GW");
  CHECK(wifiGw.priorityScore > ethDir.priorityScore, "Wi-Fi+GW outranks no-gateway secondary Ethernet");
  CHECK(ethDir.priorityScore > bridge.priorityScore, "private LAN Ethernet outranks link-local bridge");
  CHECK(bridge.priorityScore > vmware.priorityScore, "physical bridge outranks virtual adapter");
  CHECK(vmware.priorityScore > vpnTs.priorityScore, "non-P2P private virtual outranks P2P CGNAT VPN");
  CHECK(vpnTs.priorityScore > clash.priorityScore && clash.priorityScore < 0, "Fake-IP TUN ranked lowest (< 0)");

  std::vector<osyn::NetworkInterface> mockNics = {ethGw, wifiGw, ethDir, bridge, vmware, vpnTs, clash};

  // 2. Wildcard checks, interface resolution, subnet matching, host list splitting
  CHECK(osyn::isWildcardInterfaceSelector("") && osyn::isWildcardInterfaceSelector("auto") &&
        osyn::isWildcardInterfaceSelector("ALL") && osyn::isWildcardInterfaceSelector("0.0.0.0") &&
        osyn::isWildcardInterfaceSelector("::") && !osyn::isWildcardInterfaceSelector("en5"),
        "isWildcardInterfaceSelector classifies wildcard vs explicit NIC");

  osyn::NetworkInterface resolved;
  CHECK(osyn::resolveNetworkInterface("en5", resolved, true, &mockNics) && resolved.ip == "192.168.1.10",
        "resolveNetworkInterface matches POSIX ID");
  CHECK(osyn::resolveNetworkInterface("{1111-2222}", resolved, true, &mockNics) && resolved.ip == "10.0.0.5",
        "resolveNetworkInterface matches Windows GUID");
  CHECK(osyn::resolveNetworkInterface("10.0.0.5", resolved, true, &mockNics) && resolved.id == "{1111-2222}",
        "resolveNetworkInterface matches exact IPv4");
  CHECK(osyn::resolveNetworkInterface("wi-fi", resolved, true, &mockNics) && resolved.id == "en0",
        "resolveNetworkInterface matches displayName case-insensitively");
  CHECK(!osyn::resolveNetworkInterface("missing-nic", resolved, true, &mockNics),
        "resolveNetworkInterface returns false for missing NIC");

  CHECK(osyn::isSameSubnet("10.0.0.99", ethDir) && !osyn::isSameSubnet("192.168.1.99", ethDir),
        "isSameSubnet verifies CIDR subnet membership");
  CHECK(osyn::rankAddressAgainstLocalInterfaces("192.168.1.88", mockNics) >
        osyn::rankAddressAgainstLocalInterfaces("10.0.0.88", mockNics),
        "rankAddressAgainstLocalInterfaces prefers higher-priority same-subnet Ethernet+GW");
  CHECK(osyn::rankAddressAgainstLocalInterfaces("10.0.0.88", mockNics) >
        osyn::rankAddressAgainstLocalInterfaces("172.16.5.5", mockNics),
        "rankAddressAgainstLocalInterfaces prefers same-subnet direct NIC over foreign subnet");
  std::vector<osyn::NetworkInterface> noLinkLocal = {ethGw, wifiGw};
  CHECK(osyn::rankAddressAgainstLocalInterfaces("172.16.5.5", noLinkLocal) >
        osyn::rankAddressAgainstLocalInterfaces("169.254.99.99", noLinkLocal),
        "rankAddressAgainstLocalInterfaces penalizes unroutable link-local IP");

  auto split = osyn::splitHostList(" 10.0.0.1 , 192.168.1.20; 10.0.0.1 , \n 10.0.0.2 ");
  CHECK(split.size() == 3 && split[0] == "10.0.0.1" && split[1] == "192.168.1.20" && split[2] == "10.0.0.2",
        "splitHostList trims, splits comma/semicolon/newline, and deduplicates");

  // 3. Config persistence for networkInterface (including Windows GUID characters)
  {
    osyn::AppConfig cfg = osyn::defaultConfig();
    cfg.networkInterface = "{8A4F1234-5678-90AB-CDEF-1234567890AB}";
    fs::path p = g_testTempDir / "nic-config.conf";
    std::string err;
    CHECK(osyn::saveConfig(p.u8string(), cfg, err), "save config with networkInterface");
    osyn::AppConfig loaded;
    CHECK(osyn::loadConfig(p.u8string(), loaded, err) &&
          loaded.networkInterface == "{8A4F1234-5678-90AB-CDEF-1234567890AB}",
          "loadConfig roundtrips networkInterface");
  }

  // 4. Multi-NIC extended UDP beacon codec (backwards-compatible + filters invalid IPs)
  {
    auto extPkt = osyn::LanDiscovery::encodeBeacon(
        "DualNicHost", 24800, true, false, "1122:3344:5566:7788", 2560, 1440,
        {"192.168.1.50", "10.0.0.1", "127.0.0.1", "198.18.0.1", "224.0.0.1", "bad-ip"});
    osyn::DiscoveredServer ds;
    CHECK(osyn::LanDiscovery::decodeBeacon(extPkt.data(), extPkt.size(), "192.168.1.50", ds),
          "extended multi-NIC beacon decodes");
    CHECK(ds.ip == "192.168.1.50" && ds.allIps.size() == 2 &&
          ds.allIps[0] == "192.168.1.50" && ds.allIps[1] == "10.0.0.1",
          "extended beacon keeps valid extra IPv4s and filters loopback/fake-IP/multicast/invalid");

    auto legacyPkt = osyn::LanDiscovery::encodeBeacon(
        "LegacyHost", 24800, true, false, "AA11:BB22:CC33:DD44", 1920, 1080);
    osyn::DiscoveredServer lds;
    CHECK(osyn::LanDiscovery::decodeBeacon(legacyPkt.data(), legacyPkt.size(), "192.168.1.60", lds) &&
          lds.allIps.size() == 1 && lds.allIps[0] == "192.168.1.60",
          "legacy v0.0.5 beacon without extraIps decodes with srcIp in allIps");
  }

  // 5. Parallel connectToAny races across blackholed TEST-NET IPs and connects immediately to reachable loopback
  {
    std::string lerr;
    auto listener = osyn::TcpConnection::listenOn("127.0.0.1", 0, lerr);
    CHECK(listener != nullptr, "listen on 127.0.0.1 for parallel connectToAny test");
    if (listener) {
      int port = listener->boundPort();
      std::atomic<bool> stopSrv{false};
      std::thread acc([&]() {
        bool failed = false;
        auto sc = listener->acceptNext(2000, failed);
        if (sc) {
          while (!stopSrv.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
          }
          sc->close();
        }
      });
      std::string cerr, wonHost;
      auto t0 = osyn::nowMs();
      auto cc = osyn::TcpConnection::connectToAny(
          {"192.0.2.1", "198.51.100.1", "127.0.0.1"}, port, cerr, 2000, nullptr,
          "127.0.0.1", 0, &wonHost);
      auto elapsed = osyn::nowMs() - t0;
      CHECK(cc != nullptr && elapsed < 700 && wonHost == "127.0.0.1" &&
            cc->localAddress() == "127.0.0.1" && cc->peerAddress() == "127.0.0.1",
            "connectToAny races past blackholed IPs and binds outbound IPv4 cleanly");
      if (cc) cc->close();
      stopSrv.store(true, std::memory_order_release);
      acc.join();
      listener->close();
    }
  }

  // 6. Engine strict NIC binding + Client multi-host fallback list integration
  {
    osyn::AppConfig badNicSrv = osyn::defaultConfig();
    badNicSrv.role = osyn::Role::Server;
    badNicSrv.name = "StrictHost";
    badNicSrv.port = 0;
    badNicSrv.backend = osyn::Backend::Null;
    badNicSrv.networkInterface = "nonexistent-nic-999";
    badNicSrv.screens = {makeScreen("StrictHost", 0, 0, 1920, 1080, "", 24800, true)};
    osyn::Engine failSrv(badNicSrv);
    CHECK(!failSrv.start(), "server refuses to silently fall back to 0.0.0.0 when bound NIC is unavailable");

    osyn::AppConfig okSrvCfg = badNicSrv;
    okSrvCfg.networkInterface = "127.0.0.1";
    okSrvCfg.screens = {
        makeScreen("StrictHost", 0, 0, 1920, 1080, "", 24800, true),
        makeScreen("MultiClient", 1920, 0, 1920, 1080),
    };
    osyn::Engine okSrv(okSrvCfg);
    CHECK(okSrv.start() && okSrv.boundLocalAddress() == "127.0.0.1",
          "server starts strictly bound to explicit IPv4 interface selector");

    osyn::AppConfig cliCfg = osyn::defaultConfig();
    cliCfg.role = osyn::Role::Client;
    cliCfg.name = "MultiClient";
    cliCfg.serverHost = "192.0.2.1, 127.0.0.1";
    cliCfg.serverPort = okSrv.boundPort();
    cliCfg.networkInterface = "127.0.0.1";
    cliCfg.backend = osyn::Backend::Null;
    osyn::Engine cli(cliCfg);
    CHECK(cli.start(), "multi-host client with outbound NIC binding starts");
    CHECK(waitFor([&] { return okSrv.connected() && cli.connected(); }, 4000),
          "multi-host client connects past blackholed primary IP to reachable fallback IP");
    auto ep = cli.connectedServerEndpoint();
    CHECK(ep.first == "127.0.0.1" && ep.second == okSrv.boundPort() &&
          cli.boundLocalAddress() == "127.0.0.1",
          "client reports actual connected endpoint and local bound IP");
    cli.stop();
    okSrv.stop();
  }

  // 7. GuiModel multi-NIC label formatting & selection helpers
  {
    osyn::i18n::Lang savedLang = osyn::i18n::currentLang();
    osyn::i18n::setLangFromConfig("en-US");
    std::string wifiLbl = osyn::ui::formatNetworkInterfaceLabel(wifiGw, true);
    CHECK(wifiLbl == "[Bound] Wi-Fi (en0) · 192.168.1.25", "formatNetworkInterfaceLabel formats macOS bound Wi-Fi");
    std::string guidLbl = osyn::ui::formatNetworkInterfaceLabel(ethDir, false);
    CHECK(guidLbl == "Ethernet Direct · 10.0.0.5", "formatNetworkInterfaceLabel hides Windows GUID");
    std::string vpnLbl = osyn::ui::formatNetworkInterfaceLabel(vpnTs, false);
    CHECK(vpnLbl.find("[VPN]") != std::string::npos, "formatNetworkInterfaceLabel tags VPN adapter");
    std::string brLbl = osyn::ui::formatNetworkInterfaceLabel(bridge, false);
    CHECK(brLbl.find("[Direct]") != std::string::npos, "formatNetworkInterfaceLabel tags link-local direct adapter");
    std::string autoLbl = osyn::ui::formatAutoInterfaceLabel(mockNics);
    CHECK(autoLbl.find("4 active") != std::string::npos, "formatAutoInterfaceLabel counts non-virtual/VPN/fake-IP NICs");

    osyn::AppConfig uiCfg = osyn::defaultConfig();
    CHECK(osyn::ui::formatHostTableIp(uiCfg, mockNics, "192.168.1.10") == "192.168.1.10 (+2)",
          "formatHostTableIp shows (+N) count for multi-NIC auto mode");
    uiCfg.networkInterface = "{1111-2222}";
    CHECK(osyn::ui::formatHostTableIp(uiCfg, mockNics, "192.168.1.10") == "10.0.0.5",
          "formatHostTableIp shows bound NIC IP when explicitly bound");
    CHECK(osyn::ui::formatBindModeSummary(uiCfg, mockNics) == "Bound: Ethernet Direct",
          "formatBindModeSummary displays bound NIC name");
    uiCfg.networkInterface = "removed-usb-eth";
    CHECK(osyn::ui::formatBindModeSummary(uiCfg, mockNics).find("Offline") != std::string::npos,
          "formatBindModeSummary warns when bound NIC is offline");
    CHECK(osyn::ui::findInterfaceIndexBySelector(mockNics, "en0") == 1,
          "findInterfaceIndexBySelector locates matching index");
    CHECK(!osyn::ui::computeInterfacesSignature(mockNics).empty(),
          "computeInterfacesSignature produces non-empty digest");
    osyn::i18n::setLang(savedLang);
  }
}

int main() {
#ifdef _WIN32
  int pid = _getpid();
#else
  int pid = int(::getpid());
#endif
  g_testTempDir = fs::temp_directory_path() / ("osyn-tests-" + std::to_string(pid));
  std::error_code ec;
  fs::remove_all(g_testTempDir, ec);
  fs::create_directories(g_testTempDir, ec);

  osyn::Logger::instance().setSink([](const std::string& line) { std::printf("  [%s]\n", line.c_str()); });
  testProtocol();
  testCryptoVectorsAndOse2();
  testDiscoveryCodec();
  testLayout();
  testKeyMap();
  testConfig();
  testEngineIntegrationAndFeatures();
  testStreamingClipboardAndDragDrop();
  testGuiModelI18nAndLogger();
  testConnectCancelSpeed();
  testMultiNicCompatibility();
  osyn::Logger::instance().setSink(nullptr);

  fs::remove_all(g_testTempDir, ec);

  if (g_failures == 0) { std::printf("\nALL TESTS PASSED\n"); return 0; }
  std::printf("\n%d FAILURES\n", g_failures);
  return 1;
}
