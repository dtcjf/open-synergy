#include "Config.h"
#include "Engine.h"
#include "KeyMap.h"
#include "Layout.h"
#include "Logger.h"
#include "Platform.h"
#include "Protocol.h"
#include <chrono>
#include <cstdio>
#include <thread>

static int g_failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); ++g_failures; } else { std::printf("ok: %s\n", msg); } } while (0)

template <typename F> bool waitFor(F pred, int timeoutMs = 5000) {
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  while (std::chrono::steady_clock::now() < deadline) { if (pred()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
  return pred();
}

void testProtocol() {
  std::vector<uint8_t> buf;
  osyn::encodeFrame(osyn::MsgType::Key, osyn::payloadKey(osyn::hid::kA, 0x03, true), buf);
  osyn::encodeFrame(osyn::MsgType::MouseMove, osyn::payloadMove(12, -34), buf);
  osyn::FrameParser p;
  // Feed in awkward chunks.
  CHECK(p.feed(buf.data(), 5), "feed partial");
  osyn::Frame f;
  CHECK(!p.next(f), "no complete frame yet");
  CHECK(p.feed(buf.data() + 5, buf.size() - 5), "feed rest");
  CHECK(p.next(f) && f.type == osyn::MsgType::Key, "first frame is Key");
  { osyn::Reader r(f.payload); uint16_t h, m; uint8_t d; CHECK(r.u16(h) && r.u16(m) && r.u8(d) && h == osyn::hid::kA && d == 1, "key payload roundtrip"); }
  CHECK(p.next(f) && f.type == osyn::MsgType::MouseMove, "second frame is MouseMove");
  { osyn::Reader r(f.payload); int32_t x, y; CHECK(r.i32(x) && r.i32(y) && x == 12 && y == -34, "move payload roundtrip"); }
  CHECK(!p.bad(), "parser not bad on valid stream");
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
}

void testKeyMap() {
  CHECK(osyn::hidFromMacVk(0) == osyn::hid::kA, "mac A -> HID A");
  CHECK(osyn::macVkFromHid(osyn::hid::kEnter) == 36, "HID Enter -> mac Return");
  CHECK(osyn::hidFromWinVk(0x41) == osyn::hid::kA, "win VK_A -> HID A");
  bool ext = false;
  CHECK(osyn::winScanFromHid(osyn::hid::kUp, ext) == 0x48 && ext, "HID Up -> scan 0x48 extended");
  CHECK(osyn::modifierBit(osyn::hid::kLShift) == osyn::hid::modLShift, "modifier bit LShift");
  CHECK(osyn::modifierBit(osyn::hid::kA) == 0, "non-modifier has no bit");
}

void testConfig() {
  osyn::AppConfig cfg;
  cfg.role = osyn::Role::Client; cfg.name = "TestPC"; cfg.serverHost = "192.168.1.5"; cfg.serverPort = 24900;
  cfg.screens = {{"TestPC", 0, 0, 1366, 768, "", 24800, true},
                 {"Mac", 1366, 0, 1920, 1080, "192.168.1.9", 24800, false}};
  const char* path = "test-config-roundtrip.conf";
  std::string err;
  CHECK(osyn::saveConfig(path, cfg, err), "save config");
  osyn::AppConfig loaded;
  CHECK(osyn::loadConfig(path, loaded, err), "load config");
  CHECK(loaded.role == osyn::Role::Client && loaded.name == "TestPC" && loaded.serverHost == "192.168.1.5" && loaded.serverPort == 24900, "config app fields roundtrip");
  CHECK(loaded.screens.size() == 2 && loaded.screens[1].name == "Mac" && loaded.screens[1].x == 1366 && loaded.screens[1].ip == "192.168.1.9", "config screens roundtrip");
  std::remove(path);
}

void testEngineIntegration() {
  osyn::AppConfig serverCfg;
  serverCfg.role = osyn::Role::Server;
  serverCfg.name = "HostPC";
  serverCfg.listenHost = "127.0.0.1";
  serverCfg.port = 0;  // ephemeral
  serverCfg.backend = osyn::Backend::Null;
  serverCfg.screens = {
    {"HostPC", 0, 0, 1000, 800, "", 24800, true},
    {"ClientA", 1000, 0, 1000, 800, "127.0.0.1", 24800, false},
  };
  osyn::Engine server(serverCfg);
  CHECK(server.start(), "server starts");
  int port = server.boundPort();
  CHECK(port > 0, "server bound ephemeral port");

  osyn::AppConfig clientCfg;
  clientCfg.role = osyn::Role::Client;
  clientCfg.name = "ClientA";
  clientCfg.serverHost = "127.0.0.1";
  clientCfg.serverPort = port;
  clientCfg.backend = osyn::Backend::Null;
  clientCfg.screens = {{"ClientA", 0, 0, 1000, 800, "", 24800, true}};
  osyn::Engine client(clientCfg);
  CHECK(client.start(), "client starts");
  CHECK(waitFor([&] { return server.connected() && client.connected(); }), "server and client connect");
  osyn::NullInjector* inj = client.nullInjector();
  CHECK(inj != nullptr, "client null injector present");

  CHECK(!server.localMouseMove(900, 400), "move inside host not consumed");
  CHECK(server.localMouseMove(999, 400), "move at host right edge consumed (switch)");
  CHECK(waitFor([&] { return server.activeScreen() == "ClientA"; }), "active screen is client");
  CHECK(waitFor([&] { return !inj->moves().empty() && inj->moves().back() == std::make_pair(0, 400); }), "client cursor entered at (0,400)");

  CHECK(server.localKey(osyn::hid::kA, true), "key consumed while in client");
  CHECK(waitFor([&] { return inj->keyDown(osyn::hid::kA); }), "client received key A down");
  CHECK(server.localMouseButton(1, true), "button consumed while in client");
  CHECK(waitFor([&] { return inj->buttonDown(1); }), "client received left button down");

  // Park point for a 1000x800 host is (500,400); +10px delta -> client (10,400).
  CHECK(server.localMouseMove(510, 400), "move in client consumed");
  CHECK(waitFor([&] { return !inj->moves().empty() && inj->moves().back() == std::make_pair(10, 400); }), "client cursor moved to (10,400)");

  // -20px delta from virtual (1010,400) crosses back into the host.
  inj->clearRecords();
  CHECK(server.localMouseMove(480, 400), "cross-back move consumed");
  CHECK(waitFor([&] { return server.activeScreen().empty(); }), "returned to host screen");
  CHECK(waitFor([&] { return inj->releaseAllCount() >= 1 && !inj->keyDown(osyn::hid::kA) && !inj->buttonDown(1); }), "all keys/buttons released on switch back");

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
  if (g_failures == 0) { std::printf("\nALL TESTS PASSED\n"); return 0; }
  std::printf("\n%d FAILURES\n", g_failures);
  return 1;
}
