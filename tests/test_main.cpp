#include "Clipboard.h"
#include "Config.h"
#include "Crypto.h"
#include "Discovery.h"
#include "Engine.h"
#include "GuiModel.h"
#include "I18n.h"
#include "KeyMap.h"
#include "Layout.h"
#include "Logger.h"
#include "Net.h"
#include "Platform.h"
#include "Protocol.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>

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

void testProtocol() {
  std::vector<uint8_t> buf;
  osyn::encodeFrame(osyn::MsgType::Key, osyn::payloadKey(osyn::hid::kA, 0x03, true), buf);
  osyn::encodeFrame(osyn::MsgType::MouseMove, osyn::payloadMove(12, -34), buf);
  osyn::encodeFrame(osyn::MsgType::Bye, osyn::payloadBye("unknown client"), buf);
  osyn::FrameParser p;
  CHECK(p.feed(buf.data(), 5), "feed partial");
  osyn::Frame f;
  CHECK(!p.next(f), "no complete frame yet");
  CHECK(p.feed(buf.data() + 5, buf.size() - 5), "feed rest");
  CHECK(p.next(f) && f.type == osyn::MsgType::Key, "first frame is Key");
  { osyn::Reader r(f.payload); uint16_t h, m; uint8_t d; CHECK(r.u16(h) && r.u16(m) && r.u8(d) && h == osyn::hid::kA && d == 1, "key payload roundtrip"); }
  CHECK(p.next(f) && f.type == osyn::MsgType::MouseMove, "second frame is MouseMove");
  { osyn::Reader r(f.payload); int32_t x, y; CHECK(r.i32(x) && r.i32(y) && x == 12 && y == -34, "move payload roundtrip"); }
  CHECK(p.next(f) && f.type == osyn::MsgType::Bye, "third frame is Bye");
  { osyn::Reader r(f.payload); std::string reason; CHECK(r.str(reason) && reason == "unknown client", "bye reason roundtrip"); }
  CHECK(!p.bad(), "parser not bad on valid stream");

  osyn::Writer wr;
  wr.str(std::string(300, 'Z'));
  wr.u16(0x1234);
  osyn::Reader lr(wr.b);
  std::string outStr;
  uint16_t sentinel = 0;
  CHECK(lr.str(outStr) && outStr.size() == 255 && lr.u16(sentinel) && sentinel == 0x1234,
        "overlong string truncates safely without corrupting trailing fields");

  osyn::FrameParser bad;
  const uint8_t junk[] = {'X','X','X','X',1,1,0,0,0,0,0,0};
  bad.feed(junk, sizeof(junk));
  osyn::Frame bf;
  CHECK(!bad.next(bf) && bad.bad(), "bad magic flagged");
}

void testCryptoVectors() {
  using namespace osyn::crypto;

  // 1. FIPS 180-4 SHA-256("abc")
  const char* abc = "abc";
  Bytes32 h = sha256(reinterpret_cast<const uint8_t*>(abc), 3);
  CHECK(toHex(h.data(), 32) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
        "SHA-256 FIPS 180-4 vector");

  // 2. RFC 7748 Section 6.1 X25519 test vector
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

  // 3. RFC 8439 Section 2.8.2 ChaCha20-Poly1305 AEAD test vector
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
}

void testDiscoveryCodec() {
  auto pkt = osyn::LanDiscovery::encodeBeacon("StudioMac", 24800, true, true, "AA11:BB22:CC33:DD44", 2560, 1440);
  osyn::DiscoveredServer ds;
  CHECK(osyn::LanDiscovery::decodeBeacon(pkt.data(), pkt.size(), "192.168.1.50", ds), "discovery beacon decodes");
  CHECK(ds.name == "StudioMac" && ds.ip == "192.168.1.50" && ds.tcpPort == 24800 &&
        ds.encrypted && ds.requirePairing && ds.fingerprint == "AA11:BB22:CC33:DD44" &&
        ds.screenW == 2560 && ds.screenH == 1440,
        "discovery beacon fields match");
}

void testLayout() {
  std::vector<osyn::ScreenRect> screens = {
    {"Host", 0, 0, 1000, 800, "", 24800, true},
    {"Right", 1000, 0, 1000, 800, "127.0.0.1", 24800, false},
    {"Below", 0, 800, 1000, 800, "127.0.0.1", 24800, false},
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

  std::vector<osyn::ScreenRect> topScreens = {
    {"Host", 0, 0, 1000, 800, "", 24800, true},
    {"Top", 0, -800, 1000, 800, "", 24800, false},
  };
  auto corner = osyn::checkCrossing(topScreens, "Host", -1, -1);
  CHECK(corner.crossed && corner.neighbor == "Top" && corner.dir == osyn::Direction::Up,
        "corner crossing finds valid Up neighbour even when Left has none");

  std::vector<osyn::ScreenRect> snapTest = {
    {"Host", 0, 0, 1512, 982, "", 24800, true},
    {"WinPC", -1600, 30, 1920, 1080, "", 24800, false},
  };
  osyn::snapScreenToNeighbors(snapTest, 1, 120, true);
  CHECK(snapTest[1].x + snapTest[1].w == snapTest[0].x && snapTest[1].y == 0,
        "snap resolves overlap and aligns flush to Host left edge");
  CHECK(osyn::sharedEdges(snapTest).size() == 1, "shared edge detected after snap");

  std::vector<osyn::ScreenRect> resizeTest = {
    {"Host", 0, 0, 1920, 1080, "", 24800, true},
    {"RightPC", 1920, 0, 1920, 1080, "", 24800, false},
    {"LeftPC", -1920, 0, 1920, 1080, "", 24800, false},
    {"TopPC", 0, -1080, 1920, 1080, "", 24800, false},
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
  bool ext = false;
  CHECK(osyn::winScanFromHid(osyn::hid::kUp, ext) == 0x48 && ext, "HID Up -> scan 0x48 extended");
  CHECK(osyn::winScanFromHid(osyn::hid::kPause, ext) == -1, "Pause does not collide with NumLock scan 0x45");
  CHECK(osyn::modifierBit(osyn::hid::kLShift) == osyn::hid::modLShift, "modifier bit LShift");
  CHECK(osyn::modifierBit(osyn::hid::kA) == 0, "non-modifier has no bit");
  // P1 extended keys & mappings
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
}

void testConfig() {
  osyn::AppConfig cfg;
  cfg.role = osyn::Role::Client; cfg.name = "TestPC"; cfg.serverHost = "192.168.1.5"; cfg.serverPort = 24900;
  cfg.clipboardSync = false; cfg.clipboardMaxMB = 42;
  cfg.clipLazy = true; cfg.deadCornerPx = 48; cfg.switchDelayMs = 150;
  cfg.encryptionEnabled = true; cfg.requirePairing = true; cfg.pairingPin = "654321";
  cfg.language = "en";
  cfg.trustedPeers["MacHost"] = "1122:3344:5566:7788";
  osyn::ScreenRect host; host.name = "TestPC"; host.w = 1366; host.h = 768; host.isHost = true;
  osyn::ScreenRect cli; cli.name = "Mac"; cli.x = 1366; cli.w = 1920; cli.h = 1080; cli.ip = "192.168.1.9";
  cli.swapCmdCtrl = true; cli.invertScrollV = true; cli.mouseScale = 1.5;
  cfg.screens = {host, cli};

  const char* path = "test-config-roundtrip.conf";
  std::string err;
  CHECK(osyn::saveConfig(path, cfg, err), "save config (atomic UTF-8)");
  osyn::AppConfig loaded;
  CHECK(osyn::loadConfig(path, loaded, err), "load config");
  CHECK(loaded.role == osyn::Role::Client && loaded.name == "TestPC" && loaded.serverHost == "192.168.1.5" && loaded.serverPort == 24900, "config app fields roundtrip");
  CHECK(loaded.screens.size() == 2 && loaded.screens[1].name == "Mac" && loaded.screens[1].x == 1366 &&
        loaded.screens[1].swapCmdCtrl && loaded.screens[1].invertScrollV && loaded.screens[1].mouseScale == 1.5,
        "config per-client ergonomics roundtrip");
  CHECK(!loaded.clipboardSync && loaded.clipboardMaxMB == 42 && loaded.clipLazy &&
        loaded.deadCornerPx == 48 && loaded.switchDelayMs == 150 &&
        loaded.requirePairing && loaded.pairingPin == "654321" && loaded.language == "en" &&
        loaded.trustedPeers["MacHost"] == "1122:3344:5566:7788",
        "config P1/P2/P3 fields & trustedPeers roundtrip");
  std::remove(path);
}

void testEngineIntegrationAndFeatures() {
  osyn::AppConfig serverCfg;
  serverCfg.role = osyn::Role::Server;
  serverCfg.name = "HostPC";
  serverCfg.listenHost = "0.0.0.0";
  serverCfg.port = 0;
  serverCfg.backend = osyn::Backend::Null;
  serverCfg.deadCornerPx = 40;
  osyn::ScreenRect h; h.name = "HostPC"; h.w = 1000; h.h = 800; h.isHost = true;
  osyn::ScreenRect ca; ca.name = "ClientA"; ca.x = 1000; ca.w = 1000; ca.h = 800; ca.ip = "127.0.0.1";
  ca.swapCmdCtrl = true; ca.invertScrollV = true; ca.mouseScale = 2.0;
  osyn::ScreenRect cb; cb.name = "ClientB"; cb.x = 2000; cb.w = 1000; cb.h = 800; cb.ip = "127.0.0.1";
  osyn::ScreenRect off; off.name = "OfflineLeft"; off.x = -1000; off.w = 1000; off.h = 800;
  serverCfg.screens = {h, ca, cb, off};

  osyn::Engine server(serverCfg);
  CHECK(server.start(), "server starts on 0.0.0.0 with E2E encryption");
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
    CHECK(server.approvePendingClient("StrangerPC", true), "host approves StrangerPC in one click");
    CHECK(waitFor([&] { return server.connected() && badClient.connected(); }),
          "approved StrangerPC connects automatically on retry");
    badClient.stop();
    CHECK(waitFor([&] { return !server.connected(); }), "StrangerPC disconnected");
    // Remove StrangerPC so layout matches expected screens for remaining tests.
    auto snaps = server.screensSnapshot();
    snaps.erase(std::remove_if(snaps.begin(), snaps.end(), [](const osyn::ScreenRect& s) { return s.name == "StrangerPC"; }), snaps.end());
    server.updateScreens(snaps);
  }

  // ClientA & ClientB connect (multi-client relay test + E2E verification)
  osyn::AppConfig cliACfg;
  cliACfg.role = osyn::Role::Client; cliACfg.name = "ClientA";
  cliACfg.serverHost = "127.0.0.1"; cliACfg.serverPort = port; cliACfg.backend = osyn::Backend::Null;
  osyn::ScreenRect caSc; caSc.name = "ClientA"; caSc.w = 1366; caSc.h = 768; caSc.isHost = true;
  cliACfg.screens = {caSc};
  osyn::Engine clientA(cliACfg);
  CHECK(clientA.start(), "ClientA starts");
  CHECK(waitFor([&] { return server.connected() && clientA.connected(); }), "ClientA connected via Noise_XX E2E");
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

  // Mid-edge (999, 400) crosses into ClientA!
  CHECK(server.localMouseMove(999, 400), "mid-edge crosses into ClientA");
  CHECK(waitFor([&] { return server.activeScreen() == "ClientA"; }), "active screen is ClientA");
  CHECK(waitFor([&] { return injA->wakeCount() >= 1 && injA->switchCueCount() >= 1; }),
        "WakeUp and visual switch cue triggered on ClientA Enter");

  // P1 Per-client Ctrl<->Cmd swap + Mouse 4/5 + Media key + Scroll inversion + Mouse scale (2.0x)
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

  // P1 Global Hotkey: ScrollLock locks cursor to ClientA (prevents crossing back!)
  CHECK(server.localKey(osyn::hid::kScrollLock, true), "ScrollLock toggles lock");
  CHECK(server.isScreenLocked(), "screen is now locked");
  CHECK(server.localMouseDelta(-50, 0), "left delta consumed while locked");
  CHECK(server.activeScreen() == "ClientA", "locked screen prevents exiting ClientA");
  CHECK(server.localKey(osyn::hid::kScrollLock, true), "ScrollLock unlocks");
  CHECK(!server.isScreenLocked(), "screen unlocked");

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

  // P2 PIN Pairing strict check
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
    cWrong.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(180));
    CHECK(!pServer.connected(), "wrong PIN rejected by server");
    cWrong.stop();

    osyn::AppConfig rightCli = cliACfg;
    rightCli.serverPort = pServer.boundPort();
    rightCli.pairingPin = "123456";
    osyn::Engine cRight(rightCli);
    cRight.start();
    CHECK(waitFor([&] { return pServer.connected() && cRight.connected(); }), "matching PIN pairs and connects");
    cRight.stop();
    pServer.stop();
  }

  clientB.stop();
  clientA.stop();
  server.stop();
}

void testStreamingClipboardAndDragDrop() {
  namespace fs = std::filesystem;
  fs::path base = fs::temp_directory_path() / "osyn-stream-test";
  fs::remove_all(base);
  fs::create_directories(base / "src" / "nested");
  std::string payload(350 * 1024, 'S');  // 350 KB file streamed in multiple 48KB chunks
  { std::ofstream(base / "src" / "nested" / "big.dat", std::ios::binary) << payload; }

  // 1. Direct ClipStreamEncoder -> ClipStreamDecoder disk-to-disk streaming test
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
  CHECK(chunks >= 7, "file streamed across multiple chunks");
  osyn::ClipboardContent out;
  CHECK(dec.finish(enc.runningHash(), out, err) && out.filePaths.size() == 1, "stream decoder hash verified & materialized");
  fs::path outFile = fs::u8path(out.filePaths[0]) / "nested" / "big.dat";
  CHECK(fs::exists(outFile) && fs::file_size(outFile) == payload.size(), "streamed file matches exact byte size on disk");

  // 2. Lazy clipboard offer -> pull over encrypted Engine + Drag-and-Drop over shared edge
  osyn::AppConfig sCfg;
  sCfg.role = osyn::Role::Server; sCfg.name = "HostPC"; sCfg.port = 0; sCfg.backend = osyn::Backend::Null;
  sCfg.clipLazy = true; sCfg.clipLazyThresholdKB = 16;  // trigger lazy transfer above 16KB
  osyn::ScreenRect hs; hs.name = "HostPC"; hs.w = 1000; hs.h = 800; hs.isHost = true;
  osyn::ScreenRect cs; cs.name = "ClientA"; cs.x = 1000; cs.w = 1000; cs.h = 800;
  sCfg.screens = {hs, cs};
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

  // Return to host, then drag file across edge into ClientA!
  srv.returnToHost();
  CHECK(waitFor([&] { return srv.activeScreen().empty(); }), "back on host for drag-drop");
  srv.nullClipboard()->setDragPaths({(base / "src" / "nested" / "big.dat").u8string()});
  CHECK(srv.localMouseMove(999, 400), "drag across edge into ClientA");
  CHECK(waitFor([&] { return !cli.nullInjector()->droppedFiles().empty(); }),
        "cross-machine drag-drop delivered file to ClientA");

  cli.stop();
  srv.stop();
  fs::remove_all(base);
}

void testGuiModelAndI18n() {
  osyn::i18n::setLang(osyn::i18n::Lang::Zh);
  CHECK(std::string(osyn::i18n::tr("中文", "English")) == "中文", "i18n Chinese selection");
  osyn::i18n::setLang(osyn::i18n::Lang::En);
  CHECK(std::string(osyn::i18n::tr("中文", "English")) == "English", "i18n English selection");

  osyn::AppConfig cfg = osyn::defaultConfig();
  bool updated = false;
  std::string err;
  int idx = osyn::ui::addOrUpdateClientScreen(cfg, "WinBox", "192.168.1.99", updated, err);
  CHECK(idx == 1 && !updated && cfg.screens.size() == 2, "GuiModel adds client screen");
  CHECK(osyn::ui::placeClientRelativeToHost(cfg.screens, 1, osyn::Direction::Left), "GuiModel places client Left");
  CHECK(cfg.screens[1].x + cfg.screens[1].w == cfg.screens[0].x, "GuiModel left placement flush with host");

  auto tf = osyn::ui::computeCanvasTransform(cfg.screens, 800, 400, 14.0);
  CHECK(tf.scale > 0.0, "GuiModel computes valid canvas scale");

  std::string removed;
  CHECK(osyn::ui::removeClientScreen(cfg, 1, removed, err) && removed == "WinBox" && cfg.screens.size() == 1,
        "GuiModel removes client screen");

  const char* logFile = "test-log-export.txt";
  CHECK(osyn::Logger::instance().exportToFile(logFile, err), "Logger exports history to file");
  std::remove(logFile);
}

void testConnectCancelSpeed() {
  std::atomic<bool> keepGoing{false};
  std::string err;
  auto t0 = osyn::nowMs();
  auto c = osyn::TcpConnection::connectTo("10.255.255.1", 24800, err, 2000, &keepGoing);
  auto elapsed = osyn::nowMs() - t0;
  CHECK(c == nullptr && elapsed < 500, "cancelled connectTo aborts immediately");
}

int main() {
  osyn::Logger::instance().setSink([](const std::string& line) { std::printf("  [%s]\n", line.c_str()); });
  testProtocol();
  testCryptoVectors();
  testDiscoveryCodec();
  testLayout();
  testKeyMap();
  testConfig();
  testEngineIntegrationAndFeatures();
  testStreamingClipboardAndDragDrop();
  testGuiModelAndI18n();
  testConnectCancelSpeed();
  if (g_failures == 0) { std::printf("\nALL TESTS PASSED\n"); return 0; }
  std::printf("\n%d FAILURES\n", g_failures);
  return 1;
}
