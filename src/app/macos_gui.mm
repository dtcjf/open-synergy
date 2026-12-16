// OpenSynergy macOS GUI (AppKit, no external frameworks).
// Layout canvas: drag screen rectangles; adjacency is derived from geometry.
#import <Cocoa/Cocoa.h>
#import <ApplicationServices/ApplicationServices.h>
#include "Config.h"
#include "Engine.h"
#include "Logger.h"
#include "Platform.h"
#include <cstdio>
#include <cstring>

@class MacController;

@interface LayoutView : NSView {
 @public
  std::vector<osyn::ScreenRect>* screensPtr;
  int draggingIndex;
  NSPoint lastPoint;
  id controller;
}
- (void)computeTransform:(double*)scale originX:(int*)ox originY:(int*)oy;
- (NSPoint)toLayout:(NSPoint)p;
@end

@implementation LayoutView
- (instancetype)initWithFrame:(NSRect)f {
  self = [super initWithFrame:f];
  draggingIndex = -1;
  return self;
}
- (BOOL)isFlipped { return YES; }  // top-left origin matches layout coords
- (void)computeTransform:(double*)scale originX:(int*)ox originY:(int*)oy {
  double minX = 0, minY = 0, maxX = 1920, maxY = 1080;
  if (screensPtr && !screensPtr->empty()) {
    bool first = true;
    for (auto& s : *screensPtr) {
      if (first) { minX = s.x; minY = s.y; maxX = s.x + s.w; maxY = s.y + s.h; first = false; }
      minX = std::min(minX, double(s.x)); minY = std::min(minY, double(s.y));
      maxX = std::max(maxX, double(s.x + s.w)); maxY = std::max(maxY, double(s.y + s.h));
    }
  }
  NSRect b = [self bounds];
  double pad = 12;
  double sx = (maxX - minX) > 0 ? (b.size.width - pad * 2) / (maxX - minX) : 1;
  double sy = (maxY - minY) > 0 ? (b.size.height - pad * 2) / (maxY - minY) : 1;
  *scale = std::min(sx, sy);
  *ox = int(minX); *oy = int(minY);
}
- (NSPoint)toLayout:(NSPoint)p {
  double scale; int ox, oy;
  [self computeTransform:&scale originX:&ox originY:&oy];
  if (scale <= 0) scale = 1;
  return NSMakePoint(ox + (p.x - 12) / scale, oy + (p.y - 12) / scale);
}
- (void)drawRect:(NSRect)rect {
  [[NSColor colorWithWhite:0.16 alpha:1] setFill];
  NSRectFill([self bounds]);
  if (!screensPtr) return;
  double scale; int ox, oy;
  [self computeTransform:&scale originX:&ox originY:&oy];
  for (size_t i = 0; i < screensPtr->size(); ++i) {
    auto& s = (*screensPtr)[i];
    NSRect r = NSMakeRect(12 + (s.x - ox) * scale, 12 + (s.y - oy) * scale, std::max(10.0, s.w * scale), std::max(10.0, s.h * scale));
    NSColor* fill = s.isHost ? [NSColor colorWithCalibratedRed:0.20 green:0.45 blue:0.75 alpha:1]
                             : [NSColor colorWithCalibratedRed:0.35 green:0.60 blue:0.40 alpha:1];
    [fill setFill];
    [NSBezierPath fillRect:r];
    [[NSColor whiteColor] setStroke];
    NSBezierPath* path = [NSBezierPath bezierPathWithRect:r];
    path.lineWidth = (int(i) == draggingIndex) ? 3 : 1.5;
    [path stroke];
    NSString* label = [NSString stringWithFormat:@"%@%s", s.isHost ? @"★ " : @"", s.name.c_str()];
    [label drawAtPoint:NSMakePoint(r.origin.x + 6, r.origin.y + 5) withAttributes:@{NSFontAttributeName: [NSFont systemFontOfSize:12], NSForegroundColorAttributeName: [NSColor whiteColor]}];
  }
}
- (void)mouseDown:(NSEvent*)event {
  NSPoint p = [self toLayout:[self convertPoint:event.locationInWindow fromView:nil]];
  draggingIndex = -1;
  if (screensPtr) {
    for (int i = int(screensPtr->size()) - 1; i >= 0; --i) {
      auto& s = (*screensPtr)[size_t(i)];
      if (p.x >= s.x && p.x < s.x + s.w && p.y >= s.y && p.y < s.y + s.h) { draggingIndex = i; break; }
    }
  }
  lastPoint = [self convertPoint:event.locationInWindow fromView:nil];
  [self setNeedsDisplay:YES];
}
- (void)mouseDragged:(NSEvent*)event {
  if (draggingIndex < 0 || !screensPtr) return;
  NSPoint cur = [self convertPoint:event.locationInWindow fromView:nil];
  double scale; int ox, oy;
  [self computeTransform:&scale originX:&ox originY:&oy];
  if (scale > 0) {
    auto& s = (*screensPtr)[size_t(draggingIndex)];
    s.x += int((cur.x - lastPoint.x) / scale);
    s.y += int((cur.y - lastPoint.y) / scale);
  }
  lastPoint = cur;
  [self setNeedsDisplay:YES];
}
- (void)mouseUp:(NSEvent*)event {
  draggingIndex = -1;
  [self setNeedsDisplay:YES];
  if ([controller respondsToSelector:@selector(layoutDidChange)]) [controller performSelector:@selector(layoutDidChange)];
}
@end

static MacController* g_controller = nil;
static NSString* g_configPath = nil;

@interface MacController : NSObject <NSApplicationDelegate, NSTableViewDataSource, NSTableViewDelegate, NSWindowDelegate> {
 @public
  osyn::AppConfig cfg;
  osyn::Engine* engine;
  NSPopUpButton* rolePopup;
  NSTextField* nameField;
  NSTextField* portField;
  NSTextField* serverHostField;
  NSPopUpButton* backendPopup;
  NSTextField* statusLabel;
  NSButton* startButton;
  LayoutView* layoutView;
  NSTableView* tableView;
  NSTextField* newNameField;
  NSTextField* newIpField;
  NSTextView* logView;
  NSWindow* mainWindow;
  NSTextField* roleLabel;
  NSTextField* nameCaptionLabel;
  NSTextField* portLabel;
  NSTextField* serverLabel;
  NSTextField* backendLabel;
  NSTextField* hintLabel;
  NSButton* saveButton;
  NSButton* addButton;
  NSButton* removeButton;
  NSScrollView* tableScroll;
  NSScrollView* logScroll;
}
- (void)appendLog:(NSString*)line;
- (void)layoutDidChange;
- (void)refreshUIFromConfig;
- (void)applyUIToConfig;
- (void)relayout;
@end

@implementation MacController
- (NSString*)defaultConfigPath {
  if (g_configPath) return g_configPath;
  return [NSHomeDirectory() stringByAppendingPathComponent:@".open-synergy.conf"];
}
- (void)appendLog:(NSString*)line {
  if (!logView) return;
  dispatch_async(dispatch_get_main_queue(), ^{
    [self->logView.textStorage appendAttributedString:[[NSAttributedString alloc] initWithString:[line stringByAppendingString:@"\n"]]];
    [self->logView scrollRangeToVisible:NSMakeRange(self->logView.textStorage.length, 0)];
    if (self->engine) {
      self->statusLabel.stringValue = [NSString stringWithFormat:@"Running: %s active=%s connected=%d",
        self->cfg.role == osyn::Role::Server ? "server" : "client",
        self->engine->activeScreen().c_str(), self->engine->connected() ? 1 : 0];
    }
  });
}
- (void)layoutDidChange { [tableView reloadData]; }

- (void)refreshUIFromConfig {
  [rolePopup selectItemWithTitle:(cfg.role == osyn::Role::Server ? @"Server (host)" : @"Client")];
  nameField.stringValue = [NSString stringWithUTF8String:cfg.name.c_str()];
  portField.stringValue = [NSString stringWithFormat:@"%d", cfg.port];
  serverHostField.stringValue = [NSString stringWithUTF8String:cfg.serverHost.c_str()];
  [backendPopup selectItemWithTitle:(cfg.backend == osyn::Backend::Null ? @"Null (test)" : @"Real")];
  [tableView reloadData];
  [layoutView setNeedsDisplay:YES];
}
- (void)applyUIToConfig {
  cfg.role = [[rolePopup titleOfSelectedItem] hasPrefix:@"Client"] ? osyn::Role::Client : osyn::Role::Server;
  cfg.name = [[nameField stringValue] UTF8String]; if (cfg.name.empty()) cfg.name = "MyComputer";
  cfg.port = [[portField stringValue] intValue]; if (cfg.port <= 0) cfg.port = 24800;
  cfg.serverPort = cfg.port;
  cfg.serverHost = [[serverHostField stringValue] UTF8String]; if (cfg.serverHost.empty()) cfg.serverHost = "127.0.0.1";
  cfg.backend = [[backendPopup titleOfSelectedItem] hasPrefix:@"Null"] ? osyn::Backend::Null : osyn::Backend::Real;
  if (osyn::ScreenRect* h = cfg.hostScreen()) h->name = cfg.name;
}

- (void)startStop:(id)sender {
  if (engine) {
    engine->stop();
    delete engine; engine = nullptr;
    startButton.title = @"Start";
    statusLabel.stringValue = @"Stopped";
    return;
  }
  [self applyUIToConfig];
  if (cfg.role == osyn::Role::Server && cfg.backend == osyn::Backend::Real) {
    NSDictionary* opts = @{(__bridge id)kAXTrustedCheckOptionPrompt: @YES};
    AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
  }
  engine = new osyn::Engine(cfg);
  if (!engine->start()) {
    statusLabel.stringValue = @"Failed to start (see log)";
    delete engine; engine = nullptr;
    return;
  }
  startButton.title = @"Stop";
  statusLabel.stringValue = @"Running";
}
- (void)addClient:(id)sender {
  NSString* n = [newNameField stringValue];
  NSString* ip = [newIpField stringValue];
  if (n.length == 0) { [self appendLog:@"Add client: enter a name first."]; return; }
  osyn::ScreenRect* h = cfg.hostScreen();
  osyn::ScreenRect s;
  s.name = [n UTF8String]; s.ip = ip.length ? [ip UTF8String] : "127.0.0.1";
  s.x = h ? h->x + h->w : 1920; s.y = h ? h->y : 0; s.w = 1920; s.h = 1080; s.port = cfg.port; s.isHost = false;
  for (auto& e : cfg.screens) if (!e.isHost && e.name == s.name) { e = s; [self layoutDidChange]; return; }
  cfg.screens.push_back(s);
  [self layoutDidChange];
}
- (void)removeClient:(id)sender {
  NSInteger row = [tableView selectedRow];
  if (row < 0 || row >= (NSInteger)cfg.screens.size()) return;
  if (cfg.screens[size_t(row)].isHost) { [self appendLog:@"Cannot remove the host screen."]; return; }
  cfg.screens.erase(cfg.screens.begin() + row);
  [self layoutDidChange];
}
- (void)saveConfig:(id)sender {
  [self applyUIToConfig];
  std::string err;
  if (osyn::saveConfig([[self defaultConfigPath] UTF8String], cfg, err)) [self appendLog:@"Config saved."];
  else [self appendLog:[NSString stringWithFormat:@"Save failed: %s", err.c_str()]];
}
- (void)saveConfigAction:(id)sender { [self saveConfig:sender]; }

- (NSInteger)numberOfRowsInTableView:(NSTableView*)tv { return (NSInteger)cfg.screens.size(); }
- (id)tableView:(NSTableView*)tv objectValueForTableColumn:(NSTableColumn*)col row:(NSInteger)row {
  auto& s = cfg.screens[size_t(row)];
  NSString* idf = col.identifier;
  if ([idf isEqualToString:@"name"]) return [NSString stringWithFormat:@"%s%s", s.isHost ? "* " : "", s.name.c_str()];
  if ([idf isEqualToString:@"ip"]) return [NSString stringWithUTF8String:s.ip.c_str()];
  if ([idf isEqualToString:@"x"]) return @(s.x);
  if ([idf isEqualToString:@"y"]) return @(s.y);
  if ([idf isEqualToString:@"size"]) return [NSString stringWithFormat:@"%d×%d", s.w, s.h];
  return @"";
}

- (NSView*)mkLabel:(NSString*)text x:(double)x y:(double)y w:(double)w {
  NSTextField* f = [NSTextField labelWithString:text];
  f.frame = NSMakeRect(x, y, w, 20);
  return f;
}


- (void)relayout {
  if (!mainWindow) return;
  NSRect cb = mainWindow.contentView.bounds;
  double W = cb.size.width, H = cb.size.height;
  double L = 16, R = W - 16, CW = R - L;
  auto topY = [&](double off, double h) { return H - off - h; };  // bottom-origin y for top-offset off
  // Row 1 (offset 16, h 26)
  roleLabel.frame = NSMakeRect(L, topY(19, 20), 34, 20);
  rolePopup.frame = NSMakeRect(52, topY(16, 26), 140, 26);
  nameCaptionLabel.frame = NSMakeRect(200, topY(19, 20), 92, 20);
  nameField.frame = NSMakeRect(294, topY(18, 24), 140, 24);
  portLabel.frame = NSMakeRect(442, topY(19, 20), 34, 20);
  portField.frame = NSMakeRect(478, topY(18, 24), 64, 24);
  serverLabel.frame = NSMakeRect(550, topY(19, 20), 66, 20);
  serverHostField.frame = NSMakeRect(618, topY(18, 24), std::max(80.0, R - 618), 24);
  // Row 2 (offset 50, h 28)
  backendLabel.frame = NSMakeRect(L, topY(54, 20), 54, 20);
  backendPopup.frame = NSMakeRect(72, topY(50, 26), 130, 26);
  startButton.frame = NSMakeRect(210, topY(50, 28), 100, 28);
  saveButton.frame = NSMakeRect(318, topY(50, 28), 120, 28);
  statusLabel.frame = NSMakeRect(446, topY(54, 20), std::max(80.0, R - 446), 20);
  // Flexible vertical sections: canvas / table / log share leftover height
  double avail = H - 88 - (10 + 26 + 10 + 10 + 12);
  double canvasH = std::max(120.0, avail * 0.35);
  double tableH = std::max(84.0, avail * 0.28);
  double logH = std::max(80.0, avail - canvasH - tableH);
  double need = canvasH + tableH + logH;
  if (need > avail && avail > 0) { double s = avail / need; canvasH *= s; tableH *= s; logH *= s; }
  double off = 88;
  layoutView.frame = NSMakeRect(L, topY(off, canvasH), CW, canvasH); off += canvasH + 10;
  // Add-client row (h 26)
  hintLabel.frame = NSMakeRect(L, topY(off + 3, 20), 238, 20);
  newNameField.frame = NSMakeRect(256, topY(off + 1, 24), 130, 24);
  double rmX = R - 90, addX = rmX - 8 - 80;
  removeButton.frame = NSMakeRect(rmX, topY(off, 26), 90, 26);
  addButton.frame = NSMakeRect(addX, topY(off, 26), 80, 26);
  newIpField.frame = NSMakeRect(394, topY(off + 1, 24), std::max(90.0, addX - 8 - 394), 24);
  off += 26 + 10;
  tableScroll.frame = NSMakeRect(L, topY(off, tableH), CW, tableH); off += tableH + 10;
  logScroll.frame = NSMakeRect(L, topY(off, logH), CW, logH);
  [layoutView setNeedsDisplay:YES];
}
- (void)windowDidResize:(NSNotification*)n { [self relayout]; }

- (void)applicationDidFinishLaunching:(NSNotification*)n {
  engine = nullptr;
  cfg = osyn::defaultConfig();
  {
    osyn::AppConfig loaded; std::string err;
    if (osyn::loadConfig([[self defaultConfigPath] UTF8String], loaded, err)) cfg = loaded;
  }
  NSWindow* win = [[NSWindow alloc] initWithContentRect:NSMakeRect(120, 120, 780, 620)
      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
      backing:NSBackingStoreBuffered defer:NO];
  win.title = @"OpenSynergy";
  win.minSize = NSMakeSize(720, 600);
  mainWindow = win; win.delegate = self;
  win.contentView.wantsLayer = YES;
  NSView* c = win.contentView;
  double W = 780;
  auto field = [&](double x, double y, double w, NSString* val) {
    NSTextField* f = [[NSTextField alloc] initWithFrame:NSMakeRect(x, y, w, 24)];
    f.stringValue = val; f.bordered = YES; f.bezeled = YES;
    return f;
  };
  roleLabel = [self mkLabel:@"Role" x:16 y:580 w:40]; [c addSubview:roleLabel];
  rolePopup = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(58, 576, 150, 26) pullsDown:NO];
  [rolePopup addItemsWithTitles:@[@"Server (host)", @"Client"]];
  [c addSubview:rolePopup];
  nameCaptionLabel = [self mkLabel:@"This PC name" x:220 y:580 w:92]; [c addSubview:nameCaptionLabel];
  nameField = field(314, 576, 132, @""); [c addSubview:nameField];
  portLabel = [self mkLabel:@"Port" x:454 y:580 w:34]; [c addSubview:portLabel];
  portField = field(490, 576, 36+28, @"24800"); [c addSubview:portField];
  serverLabel = [self mkLabel:@"Server IP" x:532 y:580 w:66]; [c addSubview:serverLabel];
  serverHostField = field(600, 576, 164, @"127.0.0.1"); [c addSubview:serverHostField];

  backendLabel = [self mkLabel:@"Backend" x:16 y:544 w:60]; [c addSubview:backendLabel];
  backendPopup = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(80, 540, 130, 26) pullsDown:NO];
  [backendPopup addItemsWithTitles:@[@"Real", @"Null (test)"]];
  [c addSubview:backendPopup];
  startButton = [NSButton buttonWithTitle:@"Start" target:self action:@selector(startStop:)];
  startButton.frame = NSMakeRect(222, 540, 110, 28); startButton.bezelStyle = NSBezelStyleRounded;
  [c addSubview:startButton];
  saveButton = [NSButton buttonWithTitle:@"Save config" target:self action:@selector(saveConfigAction:)];
  saveButton.frame = NSMakeRect(344, 540, 130, 28); saveButton.bezelStyle = NSBezelStyleRounded;
  [c addSubview:saveButton];
  statusLabel = [NSTextField labelWithString:@"Stopped"];
  statusLabel.frame = NSMakeRect(486, 544, 280, 20);
  [c addSubview:statusLabel];

  layoutView = [[LayoutView alloc] initWithFrame:NSMakeRect(16, 330, W - 32, 200)];
  layoutView->screensPtr = &cfg.screens;
  layoutView->controller = self;
  [layoutView setAccessibilityElement:YES]; [layoutView setAccessibilityLabel:@"Screen layout canvas"]; [layoutView setAccessibilityRole:NSAccessibilityGroupRole];
  layoutView.autoresizingMask = NSViewWidthSizable;
  [c addSubview:layoutView];
  hintLabel = [self mkLabel:@"Drag screens to arrange. New client:" x:16 y:304 w:238]; [c addSubview:hintLabel];
  newNameField = field(256, 302, 130, @"WinPC"); newNameField.placeholderString = @"Client name"; [c addSubview:newNameField];
  newIpField = field(394, 302, 160, @"192.168.1.20"); newIpField.placeholderString = @"Client IP"; [c addSubview:newIpField];
  addButton = [NSButton buttonWithTitle:@"Add" target:self action:@selector(addClient:)];
  addButton.frame = NSMakeRect(562, 300, 80, 26); addButton.bezelStyle = NSBezelStyleRounded; [c addSubview:addButton];
  removeButton = [NSButton buttonWithTitle:@"Remove" target:self action:@selector(removeClient:)];
  removeButton.frame = NSMakeRect(650, 300, 90, 26); removeButton.bezelStyle = NSBezelStyleRounded; [c addSubview:removeButton];

  tableView = [[NSTableView alloc] initWithFrame:NSMakeRect(0, 0, W - 32, 118)];
  tableView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
  auto col = [&](NSString* title, NSString* idf, double w) {
    NSTableColumn* tc = [[NSTableColumn alloc] initWithIdentifier:idf];
    [[tc headerCell] setStringValue:title]; tc.width = w; [tableView addTableColumn:tc];
  };
  col(@"Screen", @"name", 200); col(@"IP", @"ip", 180); col(@"X", @"x", 90); col(@"Y", @"y", 90); col(@"Size", @"size", 140);
  tableView.dataSource = self; tableView.delegate = self;
  tableScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(16, 176, W - 32, 118)];
  tableScroll.hasVerticalScroller = YES; tableScroll.autohidesScrollers = YES; tableScroll.documentView = tableView;
  [c addSubview:tableScroll];

  logScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(16, 16, W - 32, 150)];
  logScroll.hasVerticalScroller = YES; logScroll.autohidesScrollers = YES; logScroll.borderType = NSBezelBorder;
  logView = [[NSTextView alloc] initWithFrame:logScroll.contentView.bounds];
  logView.editable = NO; logView.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
  [[logView textContainer] setWidthTracksTextView:YES];
  logScroll.documentView = logView;
  [c addSubview:logScroll];

  osyn::Logger::instance().setSink([](const std::string& line) {
    if (g_controller) [g_controller appendLog:[NSString stringWithUTF8String:line.c_str()]];
  });
  [self refreshUIFromConfig];
  [self appendLog:@"OpenSynergy ready. Server: add clients, arrange layout, Start. Client: set Server IP, Start."];
  [self relayout];
  [win makeKeyAndOrderFront:nil];
  [NSApp activateIgnoringOtherApps:YES];
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender { return YES; }
@end

int main(int argc, const char* argv[]) {
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
      std::printf("OpenSynergy (macOS/arm64 GUI). Headless runs: use open-synergy-cli --help\n");
      return 0;
    }
    if (std::strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
      g_configPath = [NSString stringWithUTF8String:argv[++i]];
    }
  }
  @autoreleasepool {
    NSApplication* app = [NSApplication sharedApplication];
    MacController* controller = [[MacController alloc] init];
    g_controller = controller;
    app.delegate = controller;
    [app run];
  }
  return 0;
}
