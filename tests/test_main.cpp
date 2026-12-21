#include "Config.h"
#include "Clipboard.h"
#include "Engine.h"
#include "KeyMap.h"
#include "Layout.h"
#include "Logger.h"
#include "Net.h"
#include "Platform.h"
#include "Protocol.h"
#include <atomic>
#include <chrono>
#include <cstdio>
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

  // Long string (>255 bytes) must truncate payload bytes to match length byte.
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

  // Corner crossing: top-left corner (-1, -1) when neighbour is ONLY Up must cross Up!
  std::vector<osyn::ScreenRect> topScreens = {
    {"Host", 0, 0, 1000, 800, "", 24800, true},
    {"Top", 0, -800, 1000, 800, "", 24800, false},
  };
  auto corner = osyn::checkCrossing(topScreens, "Host", -1, -1);
  CHECK(corner.crossed && corner.neighbor == "Top" && corner.dir == osyn::Direction::Up,
        "corner crossing finds valid Up neighbour even when Left has none");

  // Magnetic snapping: dropping an overlapping or distant client snaps cleanly to flush edge.
  std::vector<osyn::ScreenRect> snapTest = {
    {"Host", 0, 0, 1512, 982, "", 24800, true},
    {"WinPC", -1600, 30, 1920, 1080, "", 24800, false},  // overlapping Host on the left
  };
  osyn::snapScreenToNeighbors(snapTest, 1, 120, true);
  CHECK(snapTest[1].x + snapTest[1].w == snapTest[0].x && snapTest[1].y == 0,
        "snap resolves overlap and aligns flush to Host left edge");
  CHECK(osyn::sharedEdges(snapTest).size() == 1, "shared edge detected after snap");

  // Resolution update preserves adjacency on Host resize AND Left/Top client resize!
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
}

void testConfig() {
  osyn::AppConfig cfg;
  cfg.role = osyn::Role::Client; cfg.name = "TestPC"; cfg.serverHost = "192.168.1.5"; cfg.serverPort = 24900;
  cfg.clipboardSync = false; cfg.clipboardMaxMB = 42;
  cfg.screens = {{"TestPC", 0, 0, 1366, 768, "", 24800, true},
                 {"Mac", 1366, 0, 1920, 1080, "192.168.1.9", 24800, false}};
  const char* path = "test-config-roundtrip.conf";
  std::string err;
  CHECK(osyn::saveConfig(path, cfg, err), "save config");
  osyn::AppConfig loaded;
  CHECK(osyn::loadConfig(path, loaded, err), "load config");
  CHECK(loaded.role == osyn::Role::Client && loaded.name == "TestPC" && loaded.serverHost == "192.168.1.5" && loaded.serverPort == 24900, "config app fields roundtrip");
  CHECK(loaded.screens.size() == 2 && loaded.screens[1].name == "Mac" && loaded.screens[1].x == 1366 && loaded.screens[1].ip == "192.168.1.9", "config screens roundtrip");
  CHECK(!loaded.clipboardSync && loaded.clipboardMaxMB == 42, "config clipboard fields roundtrip");
  std::remove(path);
}

void testEngineIntegration() {
  // Test wildcard IPv4 0.0.0.0 listen (critical Windows 7 IPv4 bug regression test!).
  osyn::AppConfig serverCfg;
  serverCfg.role = osyn::Role::Server;
  serverCfg.name = "HostPC";
  serverCfg.listenHost = "0.0.0.0";
  serverCfg.port = 0;  // ephemeral
  serverCfg.backend = osyn::Backend::Null;
  serverCfg.screens = {
    {"HostPC", 0, 0, 1000, 800, "", 24800, true},
    {"ClientA", 1000, 0, 1000, 800, "127.0.0.1", 24800, false},
    {"OfflineLeft", -1000, 0, 1000, 800, "127.0.0.1", 24800, false},
  };
  osyn::Engine server(serverCfg);
  CHECK(server.start(), "server starts on 0.0.0.0");
  int port = server.boundPort();
  CHECK(port > 0, "server bound ephemeral port");

  // Unconnected neighbour at left edge must NOT swallow local host mouse moves!
  CHECK(!server.localMouseMove(0, 400), "unconnected neighbour edge does not swallow local mouse");

  // Unknown client must be rejected cleanly without hanging.
  {
    osyn::AppConfig badCfg;
    badCfg.role = osyn::Role::Client;
    badCfg.name = "StrangerPC";
    badCfg.serverHost = "127.0.0.1";
    badCfg.serverPort = port;
    badCfg.backend = osyn::Backend::Null;
    osyn::Engine badClient(badCfg);
    CHECK(badClient.start(), "unknown client starts");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    CHECK(!server.connected(), "server rejected unknown client");
    badClient.stop();
  }

  // Real matching client connects with DIFFERENT screen resolution (1366x768).
  osyn::AppConfig clientCfg;
  clientCfg.role = osyn::Role::Client;
  clientCfg.name = "ClientA";
  clientCfg.serverHost = "127.0.0.1";
  clientCfg.serverPort = port;
  clientCfg.backend = osyn::Backend::Null;
  clientCfg.screens = {{"ClientA", 0, 0, 1366, 768, "", 24800, true}};
  osyn::Engine client(clientCfg);
  CHECK(client.start(), "client starts");
  CHECK(waitFor([&] { return server.connected() && client.connected(); }), "server and client connect via IPv4");
  osyn::NullInjector* inj = client.nullInjector();
  CHECK(inj != nullptr, "client null injector present");

  CHECK(!server.localMouseMove(900, 400), "move inside host not consumed");
  CHECK(server.localMouseMove(999, 400), "move at host right edge consumed (switch)");
  CHECK(waitFor([&] { return server.activeScreen() == "ClientA"; }), "active screen is client");
  CHECK(server.isRemoteActive(), "remoteActive flag set");
  CHECK(waitFor([&] { return !inj->moves().empty() && inj->moves().back().first == 0; }), "client cursor entered at left edge");

  // Regression: a warp-polluted huge negative delta right after entering must NOT bounce back to host.
  CHECK(server.localMouseDelta(-900, 0), "warp-polluted delta consumed");
  CHECK(waitFor([&] { return !inj->moves().empty() && inj->moves().back().first == 0; }),
        "polluted jump clamped at client entry edge");
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  CHECK(server.activeScreen() == "ClientA", "enter guard prevents instant bounce back to host");

  // Unpaired key-up while on client must NOT be swallowed (prevents stuck keys on host).
  CHECK(!server.localKey(osyn::hid::kLShift, false), "unpaired key-up passes through to host");

  CHECK(server.localKey(osyn::hid::kA, true), "key consumed while in client");
  CHECK(waitFor([&] { return inj->keyDown(osyn::hid::kA); }), "client received key A down");
  CHECK(server.localMouseButton(1, true), "button consumed while in client");
  CHECK(waitFor([&] { return inj->buttonDown(1); }), "client received left button down");
  CHECK(server.localMouseWheel(0, 2), "wheel consumed while in client");
  CHECK(waitFor([&] { return !inj->wheels().empty() && inj->wheels().back() == std::make_pair(0, 2); }), "client received wheel event");

  // Relative delta movement (used by macOS disassociated mode & Windows WH_MOUSE_LL).
  CHECK(server.localMouseDelta(15, 0), "delta move in client consumed");
  CHECK(waitFor([&] { return !inj->moves().empty() && inj->moves().back().first == 15; }), "client cursor moved via delta to x=15");

  // Absolute park-relative move also works (+10px from park 500 -> x=25).
  CHECK(server.localMouseMove(510, 400), "absolute park move in client consumed");
  CHECK(waitFor([&] { return !inj->moves().empty() && inj->moves().back().first == 25; }), "client cursor moved to x=25");

  // -40px delta crosses back into host, and return warp is INSET from edge (not 999!).
  inj->clearRecords();
  osyn::NullInjector* hostInj = server.nullInjector();
  CHECK(server.localMouseDelta(-40, 0), "cross-back delta consumed");
  CHECK(waitFor([&] { return server.activeScreen().empty(); }), "returned to host screen");
  CHECK(!server.isRemoteActive(), "remoteActive cleared on return");
  CHECK(hostInj && !hostInj->warps().empty() && hostInj->warps().back().first < 999,
        "return cursor inset inside host edge (no instant bounce-back)");
  CHECK(waitFor([&] { return inj->releaseAllCount() >= 1 && !inj->keyDown(osyn::hid::kA) && !inj->buttonDown(1); }),
        "all keys/buttons released on switch back");

  // Reconnect race test: a second client with the same name connects BEFORE the first closes.
  osyn::Engine client2(clientCfg);
  CHECK(client2.start(), "replacement client starts");
  CHECK(waitFor([&] { return client2.connected(); }), "replacement client connected");
  client.stop();
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  CHECK(server.connected(), "old client disconnect does not erase replacement client");

  // Stop responsiveness test (must finish well under 1s — regression test for Darwin/Win7 accept hang).
  auto t0 = osyn::nowMs();
  client2.stop();
  server.stop();
  auto elapsed = osyn::nowMs() - t0;
  CHECK(elapsed < 1500, "clean stop completes quickly without hanging");
}

void testConnectCancelSpeed() {
  // Verify stop/cancel aborts a stalled connection quickly.
  std::atomic<bool> keepGoing{false};
  std::string err;
  auto t0 = osyn::nowMs();
  auto c = osyn::TcpConnection::connectTo("10.255.255.1", 24800, err, 2000, &keepGoing);
  auto elapsed = osyn::nowMs() - t0;
  CHECK(c == nullptr && elapsed < 500, "cancelled connectTo aborts immediately");
}

void testClipboardCore() {
  osyn::ClipboardContent c;
  c.text = "hello\nworld \xE4\xBD\xA0\xE5\xA5\xBD";
  c.image = {0x89, 'P', 'N', 'G', 1, 2, 3, 4, 5};
  c.files.push_back({"dir", true, {}});
  c.files.push_back({"dir/a.txt", false, {'a', 'b', 'c'}});
  auto blob = osyn::serializeClipboard(c);
  osyn::ClipboardContent d;
  CHECK(osyn::deserializeClipboard(blob, d), "clipboard blob deserializes");
  CHECK(d.text == c.text && d.image == c.image && d.files.size() == 2 && d.files[0].isDir &&
            d.files[1].relPath == "dir/a.txt" && d.files[1].data.size() == 3,
        "clipboard text/image/files roundtrip");
  std::vector<uint8_t> truncated(blob.begin(), blob.end() - 2);
  CHECK(!osyn::deserializeClipboard(truncated, d), "truncated clipboard blob rejected");

  CHECK(osyn::normalizeNewlinesLF("a\r\nb\rc\n") == "a\nb\nc\n", "newline normalize to LF");
  CHECK(osyn::toCRLF("a\nb\r\n") == "a\r\nb\r\n", "newline convert to CRLF");

  CHECK(osyn::sanitizeClipRelPath("../etc/passwd").empty(), "sanitize rejects ..");
  CHECK(osyn::sanitizeClipRelPath("/abs/x.txt") == "abs/x.txt", "sanitize strips absolute root");
  CHECK(osyn::sanitizeClipRelPath("C:\\x\\y?.txt") == "C_/x/y_.txt", "sanitize drive + illegal chars");
  CHECK(osyn::sanitizeClipRelPath("dir/CON.txt") == "dir/_CON.txt", "sanitize reserved Windows name");

  // Chunk reassembly (multi-chunk, size limit, superseded transfer).
  std::vector<uint8_t> big(osyn::kClipChunkBytes * 2 + 123);
  for (size_t i = 0; i < big.size(); ++i) big[i] = uint8_t(i * 7);
  osyn::ClipAssembler as;
  std::vector<uint8_t> out;
  std::string err;
  bool done = false;
  for (size_t off = 0; off < big.size(); off += osyn::kClipChunkBytes) {
    size_t n = std::min(osyn::kClipChunkBytes, big.size() - off);
    done = as.feed(osyn::payloadClipChunk(7, uint32_t(big.size()), uint32_t(off), big.data() + off, n),
                   1 << 20, out, err);
  }
  CHECK(done && out == big, "multi-chunk clipboard reassembled");
  out.clear();
  CHECK(!as.feed(osyn::payloadClipChunk(8, 5000, 0, big.data(), 100), 1000, out, err) && !err.empty(),
        "oversized incoming clipboard rejected");
  as.feed(osyn::payloadClipChunk(9, 200, 0, big.data(), 100), 1000, out, err);
  CHECK(as.feed(osyn::payloadClipChunk(10, 3, 0, big.data(), 3), 1000, out, err) && out.size() == 3,
        "new transfer supersedes a partial one");
}

void testClipboardFiles() {
  namespace fs = std::filesystem;
  fs::path base = fs::temp_directory_path() / "osyn-clip-test";
  fs::remove_all(base);
  fs::create_directories(base / "src" / "folder" / "sub");
  { std::ofstream(base / "src" / "single.txt", std::ios::binary) << "one"; }
  { std::ofstream(base / "src" / "folder" / "sub" / "deep.bin", std::ios::binary) << "deep-data"; }
  std::vector<osyn::ClipFileEntry> entries;
  std::string err;
  CHECK(osyn::collectClipboardFiles({(base / "src" / "single.txt").u8string(), (base / "src" / "folder").u8string()},
                                    1 << 20, entries, err),
        "collect files + folder");
  bool hasDeep = false;
  for (auto& e : entries) if (e.relPath == "folder/sub/deep.bin" && e.data.size() == 9) hasDeep = true;
  CHECK(hasDeep, "nested file collected with relative path");
  std::vector<osyn::ClipFileEntry> tooBig;
  CHECK(!osyn::collectClipboardFiles({(base / "src").u8string()}, 4, tooBig, err) && !err.empty(),
        "collect enforces size limit");

  entries.push_back({"../escape.txt", false, {'x'}});
  std::vector<std::string> top;
  err.clear();
  CHECK(osyn::materializeClipboardFiles(entries, (base / "recv").u8string(), top, err), "materialize files");
  CHECK(top.size() == 2, "two top-level items materialized");
  bool deepOk = false;
  for (auto& t : top) {
    fs::path p = fs::u8path(t) / "sub" / "deep.bin";
    if (fs::exists(p) && fs::file_size(p) == 9) deepOk = true;
  }
  CHECK(deepOk, "nested file written to receive folder");
  CHECK(!fs::exists(base / "recv" / "escape.txt") && !fs::exists(base / "escape.txt"), "path traversal blocked");
  fs::remove_all(base);
}

void testClipboardSync() {
  osyn::AppConfig serverCfg;
  serverCfg.role = osyn::Role::Server;
  serverCfg.name = "HostPC";
  serverCfg.port = 0;
  serverCfg.backend = osyn::Backend::Null;
  serverCfg.screens = {
    {"HostPC", 0, 0, 1000, 800, "", 24800, true},
    {"ClientA", 1000, 0, 1000, 800, "127.0.0.1", 24800, false},
  };
  osyn::Engine server(serverCfg);
  CHECK(server.start(), "clipboard: server starts");
  osyn::AppConfig clientCfg;
  clientCfg.role = osyn::Role::Client;
  clientCfg.name = "ClientA";
  clientCfg.serverHost = "127.0.0.1";
  clientCfg.serverPort = server.boundPort();
  clientCfg.backend = osyn::Backend::Null;
  osyn::Engine client(clientCfg);
  CHECK(client.start(), "clipboard: client starts");
  CHECK(waitFor([&] { return server.connected() && client.connected(); }), "clipboard: connected");
  osyn::NullClipboard* hostClip = server.nullClipboard();
  osyn::NullClipboard* cliClip = client.nullClipboard();
  CHECK(hostClip && cliClip, "clipboard: null clipboards present");
  if (!hostClip || !cliClip) return;

  // Host copy is delivered when focus enters the client (multi-chunk image).
  osyn::ClipboardContent hc;
  hc.text = "copied on host";
  hostClip->setLocal(hc);
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  CHECK(server.localMouseMove(999, 400), "clipboard: switch to client");
  CHECK(waitFor([&] { return cliClip->content().text == "copied on host"; }), "host clipboard delivered on enter");

  // Copy while the client is focused, then return: client clipboard goes to host.
  osyn::ClipboardContent cc;
  cc.files.push_back({"report.bin", false, std::vector<uint8_t>(200 * 1024, 0x5A)});
  cliClip->setLocal(cc);
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  CHECK(server.localMouseDelta(-40, 0), "clipboard: switch back to host");
  CHECK(waitFor([&] { return server.activeScreen().empty(); }), "clipboard: on host");
  CHECK(waitFor([&] {
          auto c = hostClip->content();
          return c.files.size() == 1 && c.files[0].relPath == "report.bin" && c.files[0].data.size() == 200 * 1024;
        }),
        "client clipboard (200KB file) delivered to host on leave");

  // No echo: re-entering the client must not resend what it already has.
  int writesBefore = cliClip->remoteWrites();
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  CHECK(server.localMouseMove(999, 400), "clipboard: re-enter client");
  std::this_thread::sleep_for(std::chrono::milliseconds(400));
  CHECK(cliClip->remoteWrites() == writesBefore, "no clipboard echo back to origin");

  client.stop();
  server.stop();
}

int main() {
  osyn::Logger::instance().setSink([](const std::string& line) { std::printf("  [%s]\n", line.c_str()); });
  testProtocol();
  testLayout();
  testKeyMap();
  testConfig();
  testEngineIntegration();
  testConnectCancelSpeed();
  testClipboardCore();
  testClipboardFiles();
  testClipboardSync();
  if (g_failures == 0) { std::printf("\nALL TESTS PASSED\n"); return 0; }
  std::printf("\n%d FAILURES\n", g_failures);
  return 1;
}
