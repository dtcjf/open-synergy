// OpenSynergy macOS GUI (AppKit, no external frameworks).
// Layout canvas: drag screen rectangles; edges snap magnetically and shared edges highlight green.
#import <Cocoa/Cocoa.h>
#import <ApplicationServices/ApplicationServices.h>
#include "Config.h"
#include "Engine.h"
#include "Layout.h"
#include "Logger.h"
#include "Net.h"
#include "Platform.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>

@class MacController;

@interface LayoutView : NSView {
 @public
  std::vector<osyn::ScreenRect>* screensPtr;
  std::set<std::string> connectedNames;
  int draggingIndex;
  NSPoint lastPoint;
  double dragScale;
  int dragOx, dragOy;
  id controller;
}
- (void)computeTransform:(double*)scale originX:(int*)ox originY:(int*)oy;
- (NSPoint)toLayout:(NSPoint)p;
@end

@implementation LayoutView
- (instancetype)initWithFrame:(NSRect)f {
  self = [super initWithFrame:f];
  draggingIndex = -1;
  dragScale = 1.0;
  dragOx = 0;
  dragOy = 0;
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
  // Add modest margin in layout space so dragging outward feels smooth.
  double spanW = std::max(100.0, maxX - minX);
  double spanH = std::max(100.0, maxY - minY);
  double marginX = spanW * 0.08;
  double marginY = spanH * 0.08;
  minX -= marginX; maxX += marginX;
  minY -= marginY; maxY += marginY;

  NSRect b = [self bounds];
  double pad = 12;
  double availW = std::max(20.0, b.size.width - pad * 2);
  double availH = std::max(20.0, b.size.height - pad * 2);
  double sx = availW / (maxX - minX);
  double sy = availH / (maxY - minY);
  *scale = std::max(1e-4, std::min(sx, sy));
  *ox = int(minX);
  *oy = int(minY);
}
- (NSPoint)toLayout:(NSPoint)p {
  double scale; int ox, oy;
  [self computeTransform:&scale originX:&ox originY:&oy];
  return NSMakePoint(ox + (p.x - 12) / scale, oy + (p.y - 12) / scale);
}
- (void)drawRect:(NSRect)rect {
  (void)rect;
  [[NSColor colorWithWhite:0.15 alpha:1] setFill];
  NSRectFill([self bounds]);
  if (!screensPtr) return;
  double scale; int ox, oy;
  if (draggingIndex >= 0 && dragScale > 0) {
    scale = dragScale; ox = dragOx; oy = dragOy;
  } else {
    [self computeTransform:&scale originX:&ox originY:&oy];
  }
  NSDictionary* titleAttrs = @{
    NSFontAttributeName: [NSFont boldSystemFontOfSize:12],
    NSForegroundColorAttributeName: [NSColor whiteColor]
  };
  NSDictionary* subAttrs = @{
    NSFontAttributeName: [NSFont systemFontOfSize:10],
    NSForegroundColorAttributeName: [NSColor colorWithWhite:0.92 alpha:0.9]
  };
  for (size_t i = 0; i < screensPtr->size(); ++i) {
    auto& s = (*screensPtr)[i];
    bool online = !s.isHost && connectedNames.count(s.name) != 0;
    NSRect r = NSMakeRect(12 + (s.x - ox) * scale, 12 + (s.y - oy) * scale,
                          std::max(12.0, s.w * scale), std::max(12.0, s.h * scale));
    NSColor* fill = s.isHost
        ? [NSColor colorWithCalibratedRed:0.18 green:0.44 blue:0.76 alpha:1]
        : (online ? [NSColor colorWithCalibratedRed:0.22 green:0.62 blue:0.36 alpha:1]
                  : [NSColor colorWithCalibratedRed:0.38 green:0.46 blue:0.42 alpha:1]);
    [fill setFill];
    [NSBezierPath fillRect:r];
    [[NSColor whiteColor] setStroke];
    NSBezierPath* path = [NSBezierPath bezierPathWithRect:r];
    path.lineWidth = (int(i) == draggingIndex) ? 3.0 : 1.5;
    [path stroke];

    NSString* label = [NSString stringWithFormat:@"%@%s%@",
                       s.isHost ? @"★ " : @"", s.name.c_str(),
                       online ? @" [online]" : @""];
    [label drawAtPoint:NSMakePoint(r.origin.x + 6, r.origin.y + 5) withAttributes:titleAttrs];
    if (r.size.height >= 36) {
      NSString* sub = [NSString stringWithFormat:@"%d×%d", s.w, s.h];
      [sub drawAtPoint:NSMakePoint(r.origin.x + 6, r.origin.y + 22) withAttributes:subAttrs];
    }
  }
  // Highlight touching shared edges in bright green so active crossing borders are obvious.
  auto edges = osyn::sharedEdges(*screensPtr);
  if (!edges.empty()) {
    [[NSColor colorWithCalibratedRed:0.30 green:0.95 blue:0.45 alpha:1] setStroke];
    for (auto& e : edges) {
      NSBezierPath* line = [NSBezierPath bezierPath];
      line.lineWidth = 3.5;
      [line moveToPoint:NSMakePoint(12 + (e.x1 - ox) * scale, 12 + (e.y1 - oy) * scale)];
      [line lineToPoint:NSMakePoint(12 + (e.x2 - ox) * scale, 12 + (e.y2 - oy) * scale)];
      [line stroke];
    }
  }
}
- (void)mouseDown:(NSEvent*)event {
  NSPoint viewPt = [self convertPoint:event.locationInWindow fromView:nil];
  [self computeTransform:&dragScale originX:&dragOx originY:&dragOy];
  NSPoint p = NSMakePoint(dragOx + (viewPt.x - 12) / dragScale,
                          dragOy + (viewPt.y - 12) / dragScale);
  draggingIndex = -1;
  if (screensPtr) {
    for (int i = int(screensPtr->size()) - 1; i >= 0; --i) {
      auto& s = (*screensPtr)[size_t(i)];
      if (p.x >= s.x && p.x < s.x + s.w && p.y >= s.y && p.y < s.y + s.h) {
        draggingIndex = i;
        break;
      }
    }
  }
  lastPoint = viewPt;
  [self setNeedsDisplay:YES];
}
- (void)mouseDragged:(NSEvent*)event {
  if (draggingIndex < 0 || !screensPtr || dragScale <= 0) return;
  NSPoint cur = [self convertPoint:event.locationInWindow fromView:nil];
  auto& s = (*screensPtr)[size_t(draggingIndex)];
  s.x += int(std::lround((cur.x - lastPoint.x) / dragScale));
  s.y += int(std::lround((cur.y - lastPoint.y) / dragScale));
  osyn::snapScreenToNeighbors(*screensPtr, size_t(draggingIndex), 90, false);
  lastPoint = cur;
  [self setNeedsDisplay:YES];
}
- (void)mouseUp:(NSEvent*)event {
  (void)event;
  if (draggingIndex >= 0 && screensPtr) {
    osyn::snapScreenToNeighbors(*screensPtr, size_t(draggingIndex), 150, true);
  }
  draggingIndex = -1;
  [self setNeedsDisplay:YES];
  if ([controller respondsToSelector:@selector(layoutDidChange)]) {
    [controller performSelector:@selector(layoutDidChange)];
  }
}
@end

static MacController* g_controller = nil;
static NSString* g_configPath = nil;

static std::string trimNS(NSString* s) {
  if (!s) return "";
  NSString* t = [s stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
  const char* u = [t UTF8String];
  return u ? std::string(u) : std::string();
}

@interface MacController : NSObject <NSApplicationDelegate, NSTableViewDataSource, NSTableViewDelegate, NSWindowDelegate> {
 @public
  osyn::AppConfig cfg;
  osyn::Engine* engine;
  NSTimer* statusTimer;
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
- (void)updateRoleControls;
- (void)updateStatusTick:(NSTimer*)timer;
- (void)relayout;
@end

@implementation MacController
- (NSString*)defaultConfigPath {
  if (g_configPath) return g_configPath;
  return [NSHomeDirectory() stringByAppendingPathComponent:@".open-synergy.conf"];
}
- (void)appendLog:(NSString*)line {
  if (!line || !logView) return;
  NSString* lineCopy = [line copy];
  dispatch_async(dispatch_get_main_queue(), ^{
    if (self->logView) {
      NSDictionary* attrs = @{
        NSFontAttributeName: [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular],
        NSForegroundColorAttributeName: [NSColor textColor]
      };
      NSAttributedString* as = [[[NSAttributedString alloc] initWithString:[lineCopy stringByAppendingString:@"\n"]
                                                                attributes:attrs] autorelease];
      [self->logView.textStorage appendAttributedString:as];
      if (self->logView.textStorage.length > 100000) {
        [self->logView.textStorage deleteCharactersInRange:NSMakeRange(0, 20000)];
      }
      [self->logView scrollRangeToVisible:NSMakeRange(self->logView.textStorage.length, 0)];
    }
    [lineCopy release];
  });
}
- (void)layoutDidChange {
  if (engine && cfg.role == osyn::Role::Server) {
    engine->updateScreens(cfg.screens);
  }
  [tableView reloadData];
  [layoutView setNeedsDisplay:YES];
}
- (void)updateRoleControls {
  BOOL isClient = [[rolePopup titleOfSelectedItem] hasPrefix:@"Client"];
  serverHostField.enabled = isClient;
  newNameField.enabled = !isClient;
  newIpField.enabled = !isClient;
  addButton.enabled = !isClient;
  removeButton.enabled = !isClient;
}
- (void)roleChanged:(id)sender {
  (void)sender;
  [self updateRoleControls];
}
- (void)refreshUIFromConfig {
  [rolePopup selectItemWithTitle:(cfg.role == osyn::Role::Server ? @"Server (host)" : @"Client")];
  nameField.stringValue = [NSString stringWithUTF8String:cfg.name.c_str()];
  int displayPort = (cfg.role == osyn::Role::Client) ? cfg.serverPort : cfg.port;
  portField.stringValue = [NSString stringWithFormat:@"%d", displayPort];
  serverHostField.stringValue = [NSString stringWithUTF8String:cfg.serverHost.c_str()];
  [backendPopup selectItemWithTitle:(cfg.backend == osyn::Backend::Null ? @"Null (test)" : @"Real")];
  [self updateRoleControls];
  [tableView reloadData];
  [layoutView setNeedsDisplay:YES];
}
- (void)applyUIToConfig {
  cfg.role = [[rolePopup titleOfSelectedItem] hasPrefix:@"Client"] ? osyn::Role::Client : osyn::Role::Server;
  cfg.name = trimNS([nameField stringValue]);
  if (cfg.name.empty()) cfg.name = "MacPC";
  cfg.port = [[portField stringValue] intValue];
  if (cfg.port <= 0 || cfg.port > 65535) cfg.port = 24800;
  cfg.serverPort = cfg.port;
  cfg.serverHost = trimNS([serverHostField stringValue]);
  if (cfg.serverHost.empty()) cfg.serverHost = "127.0.0.1";
  cfg.backend = [[backendPopup titleOfSelectedItem] hasPrefix:@"Null"] ? osyn::Backend::Null : osyn::Backend::Real;
  if (osyn::ScreenRect* h = cfg.hostScreen()) h->name = cfg.name;
}
- (void)updateStatusTick:(NSTimer*)timer {
  (void)timer;
  if (!engine) return;
  if (cfg.role == osyn::Role::Server) {
    auto clients = engine->connectedClients();
    std::set<std::string> connSet(clients.begin(), clients.end());
    bool changed = (connSet != layoutView->connectedNames);
    layoutView->connectedNames = std::move(connSet);
    // Sync any updated client screen sizes back from engine when not mid-drag.
    if (layoutView->draggingIndex < 0) {
      auto snap = engine->screensSnapshot();
      if (snap.size() == cfg.screens.size()) {
        for (size_t i = 0; i < snap.size(); ++i) {
          if (snap[i].w != cfg.screens[i].w || snap[i].h != cfg.screens[i].h ||
              snap[i].x != cfg.screens[i].x || snap[i].y != cfg.screens[i].y) {
            cfg.screens = snap;
            changed = true;
            break;
          }
        }
      }
    }
    if (changed) {
      [tableView reloadData];
      [layoutView setNeedsDisplay:YES];
    }
    std::string act = engine->activeScreen();
    if (cfg.backend == osyn::Backend::Real && !engine->captureActive()) {
      statusLabel.stringValue = @"Running (NO Accessibility permission!)";
    } else {
      statusLabel.stringValue = [NSString stringWithFormat:@"Server :%d | clients=%zu | active=%s",
        engine->boundPort(), clients.size(), act.empty() ? "host" : act.c_str()];
    }
  } else {
    if (cfg.backend == osyn::Backend::Real && !engine->permissionOk()) {
      statusLabel.stringValue = @"Client (NO Accessibility permission!)";
    } else {
      statusLabel.stringValue = engine->connected()
          ? [NSString stringWithFormat:@"Client connected -> %s:%d", cfg.serverHost.c_str(), cfg.serverPort]
          : [NSString stringWithFormat:@"Client connecting -> %s:%d ...", cfg.serverHost.c_str(), cfg.serverPort];
    }
  }
}

- (void)startStop:(id)sender {
  (void)sender;
  if (engine) {
    engine->stop();
    delete engine;
    engine = nullptr;
    layoutView->connectedNames.clear();
    [layoutView setNeedsDisplay:YES];
    startButton.title = @"Start";
    statusLabel.stringValue = @"Stopped";
    return;
  }
  [self applyUIToConfig];
  // Request Accessibility trust for BOTH Server (capture) and Client (CGEventPost injection)!
  if (cfg.backend == osyn::Backend::Real) {
    NSDictionary* opts = @{(__bridge id)kAXTrustedCheckOptionPrompt: @YES};
    AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
    if (!CGPreflightPostEventAccess()) {
      CGRequestPostEventAccess();
    }
  }
  engine = new osyn::Engine(cfg);
  if (!engine->start()) {
    statusLabel.stringValue = @"Failed to start (see log)";
    delete engine;
    engine = nullptr;
    return;
  }
  // Sync real host screen dimensions back into GUI layout immediately.
  cfg.screens = engine->screensSnapshot();
  [tableView reloadData];
  [layoutView setNeedsDisplay:YES];
  startButton.title = @"Stop";
  [self updateStatusTick:nil];
}
- (void)addClient:(id)sender {
  (void)sender;
  std::string n = trimNS([newNameField stringValue]);
  std::string ip = trimNS([newIpField stringValue]);
  if (n.empty()) { [self appendLog:@"Add client: enter a name first."]; return; }
  [self applyUIToConfig];
  if (const osyn::ScreenRect* h = cfg.hostScreen(); h && n == h->name) {
    [self appendLog:@"Add client: client name cannot match this PC's own name."];
    return;
  }
  osyn::ScreenRect* h = cfg.hostScreen();
  osyn::ScreenRect s;
  s.name = n;
  s.ip = ip;
  s.x = h ? h->x + h->w : 1920;
  s.y = h ? h->y : 0;
  s.w = 1920;
  s.h = 1080;
  s.port = cfg.port;
  s.isHost = false;
  for (auto& e : cfg.screens) {
    if (!e.isHost && e.name == s.name) {
      e.ip = s.ip;
      e.port = s.port;
      [self layoutDidChange];
      return;
    }
  }
  cfg.screens.push_back(s);
  osyn::snapScreenToNeighbors(cfg.screens, cfg.screens.size() - 1, 120, true);
  [self layoutDidChange];
}
- (void)removeClient:(id)sender {
  (void)sender;
  NSInteger row = [tableView selectedRow];
  if (row < 0 || row >= (NSInteger)cfg.screens.size()) return;
  if (cfg.screens[size_t(row)].isHost) { [self appendLog:@"Cannot remove the host screen."]; return; }
  cfg.screens.erase(cfg.screens.begin() + row);
  [self layoutDidChange];
}
- (void)saveConfig:(id)sender {
  (void)sender;
  [self applyUIToConfig];
  std::string err;
  if (osyn::saveConfig([[self defaultConfigPath] UTF8String], cfg, err)) [self appendLog:@"Config saved."];
  else [self appendLog:[NSString stringWithFormat:@"Save failed: %s", err.c_str()]];
}
- (void)saveConfigAction:(id)sender { [self saveConfig:sender]; }

- (NSInteger)numberOfRowsInTableView:(NSTableView*)tv { (void)tv; return (NSInteger)cfg.screens.size(); }
- (id)tableView:(NSTableView*)tv objectValueForTableColumn:(NSTableColumn*)col row:(NSInteger)row {
  (void)tv;
  if (row < 0 || row >= (NSInteger)cfg.screens.size()) return @"";
  auto& s = cfg.screens[size_t(row)];
  NSString* idf = col.identifier;
  if ([idf isEqualToString:@"name"]) return [NSString stringWithFormat:@"%s%s", s.isHost ? "* " : "", s.name.c_str()];
  if ([idf isEqualToString:@"ip"]) return [NSString stringWithUTF8String:s.ip.c_str()];
  if ([idf isEqualToString:@"x"]) return @(s.x);
  if ([idf isEqualToString:@"y"]) return @(s.y);
  if ([idf isEqualToString:@"size"]) return [NSString stringWithFormat:@"%d×%d", s.w, s.h];
  return @"";
}

- (NSTextField*)mkLabel:(NSString*)text x:(double)x y:(double)y w:(double)w {
  NSTextField* f = [NSTextField labelWithString:text];
  f.frame = NSMakeRect(x, y, w, 20);
  return f;
}

- (void)setupMenus {
  NSMenu* mainMenu = [[[NSMenu alloc] initWithTitle:@""] autorelease];
  NSMenuItem* appItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:appItem];
  NSMenu* appMenu = [[[NSMenu alloc] initWithTitle:@"OpenSynergy"] autorelease];
  [appMenu addItemWithTitle:@"Quit OpenSynergy" action:@selector(terminate:) keyEquivalent:@"q"];
  appItem.submenu = appMenu;

  // Standard Edit menu so Cmd+C / Cmd+V / Cmd+X / Cmd+A work in all text fields.
  NSMenuItem* editItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:editItem];
  NSMenu* editMenu = [[[NSMenu alloc] initWithTitle:@"Edit"] autorelease];
  [editMenu addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
  [editMenu addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
  [editMenu addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
  [editMenu addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
  editItem.submenu = editMenu;
  [NSApp setMainMenu:mainMenu];
}

- (void)relayout {
  if (!mainWindow) return;
  NSRect cb = mainWindow.contentView.bounds;
  double W = cb.size.width, H = cb.size.height;
  double L = 16, R = W - 16, CW = R - L;
  auto topY = [&](double off, double h) { return H - off - h; };
  roleLabel.frame = NSMakeRect(L, topY(19, 20), 34, 20);
  rolePopup.frame = NSMakeRect(52, topY(16, 26), 140, 26);
  nameCaptionLabel.frame = NSMakeRect(200, topY(19, 20), 92, 20);
  nameField.frame = NSMakeRect(294, topY(18, 24), 140, 24);
  portLabel.frame = NSMakeRect(442, topY(19, 20), 34, 20);
  portField.frame = NSMakeRect(478, topY(18, 24), 64, 24);
  serverLabel.frame = NSMakeRect(550, topY(19, 20), 66, 20);
  serverHostField.frame = NSMakeRect(618, topY(18, 24), std::max(80.0, R - 618), 24);
  backendLabel.frame = NSMakeRect(L, topY(54, 20), 54, 20);
  backendPopup.frame = NSMakeRect(72, topY(50, 26), 130, 26);
  startButton.frame = NSMakeRect(210, topY(50, 28), 100, 28);
  saveButton.frame = NSMakeRect(318, topY(50, 28), 120, 28);
  statusLabel.frame = NSMakeRect(446, topY(54, 20), std::max(80.0, R - 446), 20);

  double avail = H - 88 - (10 + 26 + 10 + 10 + 12);
  double canvasH = std::max(120.0, avail * 0.35);
  double tableH = std::max(84.0, avail * 0.28);
  double logH = std::max(80.0, avail - canvasH - tableH);
  double need = canvasH + tableH + logH;
  if (need > avail && avail > 0) { double s = avail / need; canvasH *= s; tableH *= s; logH *= s; }
  double off = 88;
  layoutView.frame = NSMakeRect(L, topY(off, canvasH), CW, canvasH); off += canvasH + 10;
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
- (void)windowDidResize:(NSNotification*)n { (void)n; [self relayout]; }

- (void)applicationDidFinishLaunching:(NSNotification*)n {
  (void)n;
  engine = nullptr;
  [self setupMenus];
  cfg = osyn::defaultConfig();
  {
    osyn::AppConfig loaded; std::string err;
    if (osyn::loadConfig([[self defaultConfigPath] UTF8String], loaded, err)) cfg = loaded;
  }
  // Initialize host screen size from real macOS display dimensions while keeping adjacency.
  if (auto sc = osyn::createScreenInfo(osyn::Backend::Real, 1920, 1080)) {
    if (const osyn::ScreenRect* h = cfg.hostScreen()) {
      osyn::updateScreenSizePreserveAdjacency(cfg.screens, h->name, sc->width(), sc->height());
    }
  }

  NSWindow* win = [[NSWindow alloc] initWithContentRect:NSMakeRect(120, 120, 800, 620)
      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
      backing:NSBackingStoreBuffered defer:NO];
  win.title = @"OpenSynergy";
  win.minSize = NSMakeSize(720, 600);
  mainWindow = win;
  win.delegate = self;
  win.contentView.wantsLayer = YES;
  NSView* c = win.contentView;
  double W = 800;
  auto field = [&](double x, double y, double w, NSString* val) {
    NSTextField* f = [[NSTextField alloc] initWithFrame:NSMakeRect(x, y, w, 24)];
    f.stringValue = val; f.bordered = YES; f.bezeled = YES;
    return f;
  };
  roleLabel = [self mkLabel:@"Role" x:16 y:580 w:40]; [c addSubview:roleLabel];
  rolePopup = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(58, 576, 150, 26) pullsDown:NO];
  [rolePopup addItemsWithTitles:@[@"Server (host)", @"Client"]];
  rolePopup.target = self; rolePopup.action = @selector(roleChanged:);
  [c addSubview:rolePopup];
  nameCaptionLabel = [self mkLabel:@"This PC name" x:220 y:580 w:92]; [c addSubview:nameCaptionLabel];
  nameField = field(314, 576, 132, @""); [c addSubview:nameField];
  portLabel = [self mkLabel:@"Port" x:454 y:580 w:34]; [c addSubview:portLabel];
  portField = field(490, 576, 64, @"24800"); [c addSubview:portField];
  serverLabel = [self mkLabel:@"Server IP" x:562 y:580 w:66]; [c addSubview:serverLabel];
  serverHostField = field(630, 576, 154, @"127.0.0.1"); [c addSubview:serverHostField];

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
  statusLabel.frame = NSMakeRect(486, 544, 298, 20);
  [c addSubview:statusLabel];

  layoutView = [[LayoutView alloc] initWithFrame:NSMakeRect(16, 330, W - 32, 200)];
  layoutView->screensPtr = &cfg.screens;
  layoutView->controller = self;
  [layoutView setAccessibilityElement:YES];
  [layoutView setAccessibilityLabel:@"Screen layout canvas"];
  [layoutView setAccessibilityRole:NSAccessibilityGroupRole];
  layoutView.autoresizingMask = NSViewWidthSizable;
  [c addSubview:layoutView];
  hintLabel = [self mkLabel:@"Drag screens (auto-snaps). Add client:" x:16 y:304 w:238]; [c addSubview:hintLabel];
  newNameField = field(256, 302, 130, @"WinPC"); newNameField.placeholderString = @"Client PC name"; [c addSubview:newNameField];
  newIpField = field(394, 302, 160, @""); newIpField.placeholderString = @"Note / IP (optional)"; [c addSubview:newIpField];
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
  col(@"Screen", @"name", 200); col(@"IP / Note", @"ip", 180); col(@"X", @"x", 90); col(@"Y", @"y", 90); col(@"Size", @"size", 140);
  tableView.dataSource = self; tableView.delegate = self;
  tableScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(16, 176, W - 32, 118)];
  tableScroll.hasVerticalScroller = YES; tableScroll.autohidesScrollers = YES; tableScroll.documentView = tableView;
  [c addSubview:tableScroll];

  logScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(16, 16, W - 32, 150)];
  logScroll.hasVerticalScroller = YES; logScroll.autohidesScrollers = YES; logScroll.borderType = NSBezelBorder;
  logView = [[NSTextView alloc] initWithFrame:logScroll.contentView.bounds];
  logView.editable = NO;
  logView.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
  logView.textColor = [NSColor textColor];
  [[logView textContainer] setWidthTracksTextView:YES];
  logScroll.documentView = logView;
  [c addSubview:logScroll];

  osyn::Logger::instance().setSink([](const std::string& line) {
    if (!g_controller) return;
    NSString* ns = [NSString stringWithUTF8String:line.c_str()];
    if (!ns) ns = [[[NSString alloc] initWithBytes:line.data() length:line.size() encoding:NSISOLatin1StringEncoding] autorelease];
    if (ns) [g_controller appendLog:ns];
  });

  [self refreshUIFromConfig];
  auto ips = osyn::localIPv4Addresses();
  std::string ipList;
  for (size_t i = 0; i < ips.size(); ++i) { if (i) ipList += ", "; ipList += ips[i]; }
  [self appendLog:[NSString stringWithFormat:@"OpenSynergy ready. Local LAN IP: %s",
                   ipList.empty() ? "(none detected)" : ipList.c_str()]];
  [self appendLog:@"Server: add client name matching Client's 'This PC name', drag to snap edge (green line), click Start."];
  [self appendLog:@"Client: set Role=Client, set Server IP to the Server's LAN IP, click Start."];

  statusTimer = [NSTimer scheduledTimerWithTimeInterval:0.5
                                                 target:self
                                               selector:@selector(updateStatusTick:)
                                               userInfo:nil
                                                repeats:YES];
  [self relayout];
  [win makeKeyAndOrderFront:nil];
  [NSApp activateIgnoringOtherApps:YES];
}

- (void)applicationWillTerminate:(NSNotification*)n {
  (void)n;
  osyn::Logger::instance().setSink(nullptr);
  if (statusTimer) { [statusTimer invalidate]; statusTimer = nil; }
  if (engine) {
    engine->stop();
    delete engine;
    engine = nullptr;
  }
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender { (void)sender; return YES; }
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
    [app setActivationPolicy:NSApplicationActivationPolicyRegular];
    MacController* controller = [[MacController alloc] init];
    g_controller = controller;
    app.delegate = controller;
    [app run];
  }
  return 0;
}
