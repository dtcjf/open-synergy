// OpenSynergy macOS GUI (AppKit, no external frameworks, MRC).
// Redesigned menu-driven UI:
// - Main window displays ONLY connection status (with optional macOS permission banner) and runtime logs.
// - Server/Client config, Screen Layout, Controlled Machines List, and Help
//   are organized into categorized menus and dedicated resizable windows.
#import <Cocoa/Cocoa.h>
#import <ApplicationServices/ApplicationServices.h>
#include "Config.h"
#include "Engine.h"
#include "GuiHelpText.h"
#include "Layout.h"
#include "Logger.h"
#include "Net.h"
#include "Platform.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

static NSString* nsUtf8(const char* s) {
  if (!s) return @"";
  NSString* r = [NSString stringWithUTF8String:s];
  return r ? r : @"";
}

static NSString* nsStr(const std::string& s) {
  NSString* r = [NSString stringWithUTF8String:s.c_str()];
  if (!r) {
    r = [[[NSString alloc] initWithBytes:s.data() length:s.size() encoding:NSISOLatin1StringEncoding] autorelease];
  }
  return r ? r : @"";
}

static std::string trimNS(NSString* s) {
  if (!s) return "";
  NSString* t = [s stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
  const char* u = [t UTF8String];
  return u ? std::string(u) : std::string();
}

@interface FlippedView : NSView
@end
@implementation FlippedView
- (BOOL)isFlipped { return YES; }
@end

@class MacController;

@interface LayoutView : NSView {
 @public
  std::vector<osyn::ScreenRect>* screensPtr;
  std::set<std::string> connectedNames;
  std::string activeScreenName;  // "" = host when engineRunning == YES
  BOOL engineRunning;
  int selectedIndex;
  int draggingIndex;
  NSPoint lastPoint;
  double dragScale;
  int dragOx, dragOy;
  id controller;
}
- (void)computeTransform:(double*)scale originX:(int*)ox originY:(int*)oy;
@end

@implementation LayoutView
- (instancetype)initWithFrame:(NSRect)f {
  self = [super initWithFrame:f];
  selectedIndex = -1;
  draggingIndex = -1;
  engineRunning = NO;
  dragScale = 1.0;
  dragOx = 0;
  dragOy = 0;
  return self;
}
- (BOOL)isFlipped { return YES; }

- (double)legendHeight { return 24.0; }

- (void)computeTransform:(double*)scale originX:(int*)ox originY:(int*)oy {
  double minX = 0, minY = 0, maxX = 1920, maxY = 1080;
  if (screensPtr && !screensPtr->empty()) {
    bool first = true;
    for (auto& s : *screensPtr) {
      if (first) { minX = s.x; minY = s.y; maxX = s.x + s.w; maxY = s.y + s.h; first = false; }
      minX = std::min(minX, double(s.x));
      minY = std::min(minY, double(s.y));
      maxX = std::max(maxX, double(s.x + s.w));
      maxY = std::max(maxY, double(s.y + s.h));
    }
    if (screensPtr->size() == 1) {
      const auto& h = (*screensPtr)[0];
      maxX = std::max(maxX, double(h.x + h.w + std::max(1000, h.w)));
    }
  }
  double spanW = std::max(100.0, maxX - minX);
  double spanH = std::max(100.0, maxY - minY);
  double marginX = spanW * 0.08;
  double marginY = spanH * 0.10;
  minX -= marginX; maxX += marginX;
  minY -= marginY; maxY += marginY;

  NSRect b = [self bounds];
  double pad = 14.0;
  double availW = std::max(20.0, b.size.width - pad * 2);
  double availH = std::max(20.0, b.size.height - [self legendHeight] - pad * 2);
  double sx = availW / (maxX - minX);
  double sy = availH / (maxY - minY);
  *scale = std::max(1e-4, std::min(sx, sy));
  double usedW = (maxX - minX) * (*scale);
  double usedH = (maxY - minY) * (*scale);
  double extraX = (availW - usedW) * 0.5 / (*scale);
  double extraY = (availH - usedH) * 0.5 / (*scale);
  *ox = int(std::lround(minX - extraX));
  *oy = int(std::lround(minY - extraY));
}

- (void)drawRect:(NSRect)rect {
  (void)rect;
  NSRect b = [self bounds];
  double legH = [self legendHeight];
  NSRect canvasRect = NSMakeRect(0, 0, b.size.width, std::max(0.0, b.size.height - legH));

  NSBezierPath* outerClip = [NSBezierPath bezierPathWithRoundedRect:b xRadius:6 yRadius:6];
  [NSGraphicsContext saveGraphicsState];
  [outerClip addClip];

  [[NSColor colorWithCalibratedRed:0.12 green:0.14 blue:0.17 alpha:1.0] setFill];
  NSRectFill(b);

  [[NSColor colorWithCalibratedWhite:1.0 alpha:0.045] setStroke];
  NSBezierPath* grid = [NSBezierPath bezierPath];
  grid.lineWidth = 1.0;
  for (double gx = 24.0; gx < canvasRect.size.width; gx += 24.0) {
    [grid moveToPoint:NSMakePoint(gx, 0)];
    [grid lineToPoint:NSMakePoint(gx, canvasRect.size.height)];
  }
  for (double gy = 24.0; gy < canvasRect.size.height; gy += 24.0) {
    [grid moveToPoint:NSMakePoint(0, gy)];
    [grid lineToPoint:NSMakePoint(canvasRect.size.width, gy)];
  }
  [grid stroke];

  if (screensPtr) {
    double scale; int ox, oy;
    if (draggingIndex >= 0 && dragScale > 0) {
      scale = dragScale; ox = dragOx; oy = dragOy;
    } else {
      [self computeTransform:&scale originX:&ox originY:&oy];
    }
    const double pad = 14.0;

    if (screensPtr->size() == 1) {
      const auto& h = (*screensPtr)[0];
      NSRect ghost = NSMakeRect(pad + (h.x + h.w + 40 - ox) * scale,
                                pad + (h.y - oy) * scale,
                                std::max(60.0, h.w * scale),
                                std::max(44.0, h.h * scale));
      NSBezierPath* gp = [NSBezierPath bezierPathWithRoundedRect:ghost xRadius:5 yRadius:5];
      CGFloat dash[2] = {5.0, 4.0};
      [gp setLineDash:dash count:2 phase:0.0];
      gp.lineWidth = 1.5;
      [[NSColor colorWithCalibratedWhite:1.0 alpha:0.04] setFill];
      [gp fill];
      [[NSColor colorWithCalibratedWhite:0.75 alpha:0.45] setStroke];
      [gp stroke];

      NSMutableParagraphStyle* ps = [[[NSMutableParagraphStyle alloc] init] autorelease];
      ps.alignment = NSTextAlignmentCenter;
      NSDictionary* gAttrs = @{
        NSFontAttributeName: [NSFont systemFontOfSize:11],
        NSForegroundColorAttributeName: [NSColor colorWithCalibratedWhite:0.80 alpha:0.85],
        NSParagraphStyleAttributeName: ps
      };
      NSString* tip = @"在「控制机器列表」中添加被控机\n可拖至主机左/右/上/下侧";
      NSSize tsz = [tip sizeWithAttributes:gAttrs];
      NSRect tr = NSMakeRect(ghost.origin.x + 6,
                             ghost.origin.y + std::max(4.0, (ghost.size.height - tsz.height) * 0.5),
                             std::max(10.0, ghost.size.width - 12), tsz.height + 4);
      [tip drawInRect:tr withAttributes:gAttrs];
    }

    NSDictionary* titleAttrs = @{
      NSFontAttributeName: [NSFont boldSystemFontOfSize:12],
      NSForegroundColorAttributeName: [NSColor whiteColor]
    };
    NSDictionary* subAttrs = @{
      NSFontAttributeName: [NSFont systemFontOfSize:10.5],
      NSForegroundColorAttributeName: [NSColor colorWithCalibratedWhite:0.93 alpha:0.9]
    };
    NSDictionary* badgeAttrs = @{
      NSFontAttributeName: [NSFont boldSystemFontOfSize:9.5],
      NSForegroundColorAttributeName: [NSColor colorWithCalibratedRed:0.12 green:0.10 blue:0.02 alpha:1.0]
    };

    for (size_t i = 0; i < screensPtr->size(); ++i) {
      auto& s = (*screensPtr)[i];
      bool online = !s.isHost && connectedNames.count(s.name) != 0;
      bool isActive = engineRunning && ((s.isHost && activeScreenName.empty()) ||
                                        (!s.isHost && activeScreenName == s.name));
      bool isSelected = (int(i) == selectedIndex);
      bool isDragging = (int(i) == draggingIndex);

      NSRect r = NSMakeRect(pad + (s.x - ox) * scale,
                            pad + (s.y - oy) * scale,
                            std::max(24.0, s.w * scale),
                            std::max(24.0, s.h * scale));
      NSColor* fill = s.isHost
          ? [NSColor colorWithCalibratedRed:0.17 green:0.43 blue:0.74 alpha:1.0]
          : (online ? [NSColor colorWithCalibratedRed:0.18 green:0.56 blue:0.35 alpha:1.0]
                    : [NSColor colorWithCalibratedRed:0.33 green:0.39 blue:0.44 alpha:1.0]);
      NSBezierPath* card = [NSBezierPath bezierPathWithRoundedRect:r xRadius:4 yRadius:4];
      [fill setFill];
      [card fill];

      if (isActive) {
        [[NSColor colorWithCalibratedRed:0.98 green:0.75 blue:0.24 alpha:1.0] setStroke];
        card.lineWidth = 3.0;
      } else if (isDragging || isSelected) {
        [[NSColor colorWithCalibratedRed:0.58 green:0.84 blue:1.0 alpha:1.0] setStroke];
        card.lineWidth = isDragging ? 3.0 : 2.2;
      } else {
        [[NSColor colorWithCalibratedWhite:1.0 alpha:0.78] setStroke];
        card.lineWidth = 1.2;
      }
      [card stroke];

      [NSGraphicsContext saveGraphicsState];
      [card addClip];

      NSString* statusTag = s.isHost ? @"主机" : (online ? @"● 在线" : @"○ 离线");
      NSString* label = [NSString stringWithFormat:@"%@%@", s.isHost ? @"★ " : @"", nsStr(s.name)];
      [label drawAtPoint:NSMakePoint(r.origin.x + 7, r.origin.y + 6) withAttributes:titleAttrs];

      if (r.size.height >= 40) {
        NSString* sub = [NSString stringWithFormat:@"%@  ·  %d×%d", statusTag, s.w, s.h];
        [sub drawAtPoint:NSMakePoint(r.origin.x + 7, r.origin.y + 24) withAttributes:subAttrs];
      }
      if (r.size.height >= 58 && !s.ip.empty()) {
        NSString* note = [NSString stringWithFormat:@"备注：%@", nsStr(s.ip)];
        [note drawAtPoint:NSMakePoint(r.origin.x + 7, r.origin.y + 40) withAttributes:subAttrs];
      }
      if (isActive && r.size.width >= 70 && r.size.height >= 36) {
        NSString* pill = @"▶ 控制中";
        NSSize psz = [pill sizeWithAttributes:badgeAttrs];
        NSRect pr = NSMakeRect(r.origin.x + r.size.width - psz.width - 14,
                               r.origin.y + r.size.height - psz.height - 9,
                               psz.width + 10, psz.height + 4);
        [[NSColor colorWithCalibratedRed:0.98 green:0.78 blue:0.28 alpha:0.95] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:pr xRadius:3 yRadius:3] fill];
        [pill drawAtPoint:NSMakePoint(pr.origin.x + 5, pr.origin.y + 2) withAttributes:badgeAttrs];
      }
      [NSGraphicsContext restoreGraphicsState];
    }

    auto edges = osyn::sharedEdges(*screensPtr);
    if (!edges.empty()) {
      for (auto& e : edges) {
        NSPoint p1 = NSMakePoint(pad + (e.x1 - ox) * scale, pad + (e.y1 - oy) * scale);
        NSPoint p2 = NSMakePoint(pad + (e.x2 - ox) * scale, pad + (e.y2 - oy) * scale);
        [[NSColor colorWithCalibratedRed:0.25 green:0.96 blue:0.46 alpha:0.35] setStroke];
        NSBezierPath* glow = [NSBezierPath bezierPath];
        glow.lineWidth = 7.0;
        [glow moveToPoint:p1]; [glow lineToPoint:p2]; [glow stroke];

        [[NSColor colorWithCalibratedRed:0.28 green:0.96 blue:0.48 alpha:1.0] setStroke];
        NSBezierPath* line = [NSBezierPath bezierPath];
        line.lineWidth = 3.5;
        [line moveToPoint:p1]; [line lineToPoint:p2]; [line stroke];

        NSPoint mid = NSMakePoint((p1.x + p2.x) * 0.5, (p1.y + p2.y) * 0.5);
        BOOL vertical = (std::abs(p1.x - p2.x) < 1.0);
        NSString* sym = vertical ? @"⇄" : @"⇅";
        NSDictionary* sAttrs = @{
          NSFontAttributeName: [NSFont boldSystemFontOfSize:10],
          NSForegroundColorAttributeName: [NSColor colorWithCalibratedRed:0.05 green:0.18 blue:0.09 alpha:1.0]
        };
        NSSize ssz = [sym sizeWithAttributes:sAttrs];
        NSRect br = NSMakeRect(mid.x - (ssz.width + 6) * 0.5, mid.y - (ssz.height + 2) * 0.5,
                               ssz.width + 6, ssz.height + 2);
        [[NSColor colorWithCalibratedRed:0.32 green:0.98 blue:0.50 alpha:1.0] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:br xRadius:4 yRadius:4] fill];
        [sym drawAtPoint:NSMakePoint(br.origin.x + 3, br.origin.y + 1) withAttributes:sAttrs];
      }
    }
  }

  NSRect legRect = NSMakeRect(0, b.size.height - legH, b.size.width, legH);
  [[NSColor colorWithCalibratedRed:0.09 green:0.10 blue:0.13 alpha:0.94] setFill];
  NSRectFill(legRect);
  [[NSColor colorWithCalibratedWhite:1.0 alpha:0.10] setStroke];
  NSBezierPath* sep = [NSBezierPath bezierPath];
  [sep moveToPoint:NSMakePoint(0, legRect.origin.y)];
  [sep lineToPoint:NSMakePoint(b.size.width, legRect.origin.y)];
  [sep stroke];

  NSDictionary* legAttrs = @{
    NSFontAttributeName: [NSFont systemFontOfSize:10.5],
    NSForegroundColorAttributeName: [NSColor colorWithCalibratedWhite:0.84 alpha:1.0]
  };
  double lx = 10.0;
  double ly = legRect.origin.y + 5.0;
  auto drawSwatch = [&](NSColor* col, NSString* text, BOOL isLine) {
    if (isLine) {
      [col setFill];
      NSRectFill(NSMakeRect(lx, ly + 5, 14, 3));
      lx += 18;
    } else {
      [col setFill];
      [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(lx, ly + 2, 10, 10) xRadius:2 yRadius:2] fill];
      lx += 14;
    }
    [text drawAtPoint:NSMakePoint(lx, ly) withAttributes:legAttrs];
    lx += [text sizeWithAttributes:legAttrs].width + 14;
  };
  drawSwatch([NSColor colorWithCalibratedRed:0.17 green:0.43 blue:0.74 alpha:1.0], @"★ 主机", NO);
  drawSwatch([NSColor colorWithCalibratedRed:0.18 green:0.56 blue:0.35 alpha:1.0], @"● 在线被控机", NO);
  drawSwatch([NSColor colorWithCalibratedRed:0.33 green:0.39 blue:0.44 alpha:1.0], @"○ 离线被控机", NO);
  drawSwatch([NSColor colorWithCalibratedRed:0.28 green:0.96 blue:0.48 alpha:1.0], @"可穿越边缘", YES);
  drawSwatch([NSColor colorWithCalibratedRed:0.98 green:0.75 blue:0.24 alpha:1.0], @"▶ 当前控制中", NO);

  [NSGraphicsContext restoreGraphicsState];

  [[NSColor colorWithCalibratedWhite:0.35 alpha:0.6] setStroke];
  outerClip.lineWidth = 1.0;
  [outerClip stroke];
}

- (void)mouseDown:(NSEvent*)event {
  NSPoint viewPt = [self convertPoint:event.locationInWindow fromView:nil];
  if (viewPt.y > [self bounds].size.height - [self legendHeight]) return;
  [self computeTransform:&dragScale originX:&dragOx originY:&dragOy];
  NSPoint p = NSMakePoint(dragOx + (viewPt.x - 14.0) / dragScale,
                          dragOy + (viewPt.y - 14.0) / dragScale);
  draggingIndex = -1;
  if (screensPtr) {
    for (int i = int(screensPtr->size()) - 1; i >= 0; --i) {
      auto& s = (*screensPtr)[size_t(i)];
      if (p.x >= s.x && p.x < s.x + s.w && p.y >= s.y && p.y < s.y + s.h) {
        draggingIndex = i;
        selectedIndex = i;
        break;
      }
    }
  }
  lastPoint = viewPt;
  [self setNeedsDisplay:YES];
  if ([controller respondsToSelector:@selector(layoutSelectionChanged:)]) {
    [controller performSelector:@selector(layoutSelectionChanged:) withObject:@(selectedIndex)];
  }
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

@interface MacController : NSObject <NSApplicationDelegate, NSTableViewDataSource, NSTableViewDelegate, NSWindowDelegate, NSTextFieldDelegate> {
 @public
  osyn::AppConfig cfg;
  osyn::Engine* engine;
  NSTimer* statusTimer;
  std::set<std::string> connectedNames;
  std::string activeScreenName;
  int selectedScreenIndex;
  std::string primaryLanIp;
  std::string allLanIps;
  int localScreenW;
  int localScreenH;
  BOOL lastPermOk;

  // Menus
  NSMenuItem* menuStartItem;
  NSMenuItem* menuClipSyncItem;
  NSMenuItem* menuCopyIpItem;

  // Main Window (Connection Status + Logs ONLY)
  NSWindow* mainWindow;
  FlippedView* mainRoot;
  NSBox* headerBox;
  NSTextField* statusDotLabel;
  NSTextField* statusLabel;
  NSTextField* infoSummaryLabel;
  NSTextField* subInfoLabel;
  NSButton* startButton;
  NSButton* copyIpButton;

  NSBox* permBannerBox;
  NSTextField* permBannerLabel;
  NSButton* permRequestBtn;
  NSButton* permSettingsBtn;

  NSBox* logBox;
  NSTextField* logTitleLabel;
  NSTextField* logHintLabel;
  NSButton* copyLogButton;
  NSButton* clearLogButton;
  NSScrollView* logScroll;
  NSTextView* logView;

  // Config Sub-window (Server / Client)
  NSWindow* configWindow;
  FlippedView* configRoot;
  NSBox* cfgRoleBox;
  NSTextField* cfgRoleTitle;
  NSSegmentedControl* roleSegment;
  NSTextField* roleDescLabel;
  NSTextField* nameCaptionLabel;
  NSTextField* nameField;
  NSTextField* portLabel;
  NSTextField* portField;
  NSTextField* backendLabel;
  NSPopUpButton* backendPopup;
  NSButton* clipSyncCheck;

  NSBox* cfgServerBox;
  NSTextField* cfgServerTitle;
  NSTextField* cfgIpInfoLabel;
  NSButton* cfgCopyIpBtn;
  NSButton* cfgRefreshIpBtn;
  NSButton* cfgOpenLayoutBtn;
  NSButton* cfgOpenMachinesBtn;

  NSBox* cfgClientBox;
  NSTextField* cfgClientTitle;
  NSTextField* serverLabel;
  NSTextField* serverHostField;
  NSTextField* clientTargetLabel;
  NSTextField* clientIdentityLabel;
  NSTextField* clientScreenLabel;
  NSTextField* clientConnLabel;

  NSButton* cfgSaveBtn;
  NSButton* cfgCloseBtn;

  // Screen Layout Sub-window
  NSWindow* layoutWindow;
  FlippedView* layoutRoot;
  NSTextField* layoutSummaryLabel;
  NSTextField* layoutHintLabel;
  LayoutView* layoutView;
  NSTextField* quickPlaceLabel;
  NSButton* placeLeftBtn;
  NSButton* placeRightBtn;
  NSButton* placeTopBtn;
  NSButton* placeBottomBtn;
  NSButton* layoutMachinesBtn;
  NSButton* layoutSaveBtn;

  // Controlled Machines List Sub-window
  NSWindow* machinesWindow;
  FlippedView* machinesRoot;
  NSBox* machAddBox;
  NSTextField* addClientLabel;
  NSTextField* newNameField;
  NSTextField* newIpField;
  NSButton* addButton;
  NSScrollView* tableScroll;
  NSTableView* tableView;
  NSButton* removeButton;
  NSButton* machLayoutBtn;
  NSButton* machSaveBtn;
  NSButton* machCloseBtn;

  // Help Sub-window
  NSWindow* helpWindow;
}
- (void)appendLog:(NSString*)line;
- (void)layoutDidChange;
- (void)layoutSelectionChanged:(NSNumber*)indexNum;
- (void)refreshAllViews;
- (void)relayoutMain;
- (void)relayoutConfig;
- (void)relayoutLayoutWin;
- (void)relayoutMachinesWin;
@end

@implementation MacController

- (NSString*)defaultConfigPath {
  if (g_configPath) return g_configPath;
  return [NSHomeDirectory() stringByAppendingPathComponent:@".open-synergy.conf"];
}

- (BOOL)checkAccessibilityGranted {
  return AXIsProcessTrusted() && CGPreflightPostEventAccess();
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

- (void)setStatusDotColor:(NSColor*)color text:(NSString*)text {
  statusDotLabel.textColor = color;
  statusLabel.stringValue = text;
}

- (void)sanitizeConfig {
  if (cfg.name.empty()) cfg.name = "MacPC";
  if (cfg.port <= 0 || cfg.port > 65535) cfg.port = 24800;
  cfg.serverPort = cfg.port;
  if (cfg.serverHost.empty()) cfg.serverHost = "127.0.0.1";
  if (osyn::ScreenRect* h = cfg.hostScreen()) h->name = cfg.name;
}

- (void)applyConfigWindowToModel {
  if (!configWindow || engine != nullptr) return;
  cfg.role = (roleSegment.selectedSegment == 1) ? osyn::Role::Client : osyn::Role::Server;
  std::string nm = trimNS(nameField.stringValue);
  if (!nm.empty()) cfg.name = nm;
  int p = [portField.stringValue intValue];
  if (p > 0 && p <= 65535) {
    cfg.port = p;
    cfg.serverPort = p;
  }
  std::string host = trimNS(serverHostField.stringValue);
  if (!host.empty()) cfg.serverHost = host;
  cfg.backend = ([backendPopup indexOfSelectedItem] == 1) ? osyn::Backend::Null : osyn::Backend::Real;
  cfg.clipboardSync = (clipSyncCheck.state == NSControlStateValueOn);
  if (osyn::ScreenRect* h = cfg.hostScreen()) h->name = cfg.name;
}

- (void)syncMenus {
  if (menuStartItem) {
    menuStartItem.title = engine ? @"停止共享" : @"启动共享";
  }
  if (menuClipSyncItem) {
    menuClipSyncItem.state = cfg.clipboardSync ? NSControlStateValueOn : NSControlStateValueOff;
    menuClipSyncItem.enabled = (engine == nullptr);
  }
  if (menuCopyIpItem) {
    menuCopyIpItem.enabled = !primaryLanIp.empty();
  }
}

- (void)updateMainSummary {
  NSString* ipDisp = allLanIps.empty() ? @"未检测到" : nsStr(allLanIps);
  if (cfg.role == osyn::Role::Server) {
    infoSummaryLabel.stringValue = [NSString stringWithFormat:@"当前模式：主机 (Server)  |  本机名称：%@  |  端口：%d  |  本机 IP：%@",
                                    nsStr(cfg.name), cfg.port, ipDisp];
  } else {
    NSString* hostDisp = cfg.serverHost.empty() ? @"未填写" : nsStr(cfg.serverHost);
    infoSummaryLabel.stringValue = [NSString stringWithFormat:@"当前模式：被控机 (Client)  |  本机名称：%@  |  目标主机：%@:%d  |  本机 IP：%@",
                                    nsStr(cfg.name), hostDisp, cfg.serverPort, ipDisp];
  }
  copyIpButton.enabled = !primaryLanIp.empty();

  BOOL granted = [self checkAccessibilityGranted];
  NSString* permStr = (cfg.backend == osyn::Backend::Null)
      ? @"虚拟测试模式"
      : (granted ? @"辅助功能：已授权 ✓" : @"辅助功能：未授权 ⚠");
  NSString* clipStr = cfg.clipboardSync ? @"剪贴板同步：开" : @"剪贴板同步：关";
  subInfoLabel.stringValue = [NSString stringWithFormat:@"%@  |  %@  |  通过顶部菜单「连接配置」「主机管理」「帮助」管理全部功能",
                              permStr, clipStr];
}

- (void)updatePermissionUI {
  BOOL realBackend = (cfg.backend == osyn::Backend::Real);
  BOOL granted = [self checkAccessibilityGranted];
  BOOL showBanner = realBackend && !granted;
  BOOL bannerChanged = (permBannerBox.hidden == showBanner);
  permBannerBox.hidden = !showBanner;
  lastPermOk = granted;
  [self updateMainSummary];
  if (bannerChanged) [self relayoutMain];
}

- (void)refreshLanIps:(BOOL)logResult {
  auto ips = osyn::localIPv4Addresses();
  primaryLanIp = ips.empty() ? "" : ips[0];
  allLanIps.clear();
  for (size_t i = 0; i < ips.size(); ++i) {
    if (i) allLanIps += " / ";
    allLanIps += ips[i];
  }
  if (cfgIpInfoLabel) {
    cfgIpInfoLabel.stringValue = allLanIps.empty()
        ? @"本机局域网 IP：未检测到（请确认已连接局域网）"
        : [NSString stringWithFormat:@"本机局域网 IP：%@", nsStr(allLanIps)];
  }
  if (cfgCopyIpBtn) cfgCopyIpBtn.enabled = !primaryLanIp.empty();
  [self updateMainSummary];
  [self syncMenus];
  if (logResult) {
    [self appendLog:[NSString stringWithFormat:@"已刷新本机局域网 IP：%@",
                     allLanIps.empty() ? @"未检测到" : nsStr(allLanIps)]];
  }
}

- (void)updateClientSummaryInConfig {
  if (!configWindow) return;
  NSString* host = cfg.serverHost.empty() ? @"未填写" : nsStr(cfg.serverHost);
  clientTargetLabel.stringValue = [NSString stringWithFormat:@"目标主机地址：%@ : %d", host, cfg.serverPort];
  clientIdentityLabel.stringValue = [NSString stringWithFormat:@"本机识别名称：%@（须与主机控制机器列表中的名称完全一致）", nsStr(cfg.name)];
  clientScreenLabel.stringValue = [NSString stringWithFormat:@"本机屏幕分辨率：%d × %d（连接后自动上报给主机同步画布尺寸）", localScreenW, localScreenH];
  if (!engine || cfg.role != osyn::Role::Client) {
    clientConnLabel.stringValue = @"连接状态：未启动（保存配置后在主窗口点击「启动共享」）";
    clientConnLabel.textColor = [NSColor secondaryLabelColor];
  } else if (cfg.backend == osyn::Backend::Real && !engine->permissionOk()) {
    clientConnLabel.stringValue = @"连接状态：已启动但缺少「辅助功能」权限，无法注入键鼠操作！";
    clientConnLabel.textColor = [NSColor systemRedColor];
  } else if (engine->connected()) {
    clientConnLabel.stringValue = [NSString stringWithFormat:@"连接状态：● 已连接到主机 %@:%d，等待主机移入鼠标",
                                   nsStr(cfg.serverHost), cfg.serverPort];
    clientConnLabel.textColor = [NSColor systemGreenColor];
  } else {
    clientConnLabel.stringValue = [NSString stringWithFormat:@"连接状态：● 正在连接主机 %@:%d（断线将自动重连）...",
                                   nsStr(cfg.serverHost), cfg.serverPort];
    clientConnLabel.textColor = [NSColor systemOrangeColor];
  }
}

- (void)updateConfigWindowFromModel {
  if (!configWindow) return;
  BOOL isClient = (cfg.role == osyn::Role::Client);
  BOOL running = (engine != nullptr);

  roleSegment.selectedSegment = isClient ? 1 : 0;
  nameField.stringValue = nsStr(cfg.name);
  portField.stringValue = [NSString stringWithFormat:@"%d", isClient ? cfg.serverPort : cfg.port];
  serverHostField.stringValue = nsStr(cfg.serverHost);
  [backendPopup selectItemAtIndex:(cfg.backend == osyn::Backend::Null ? 1 : 0)];
  clipSyncCheck.state = cfg.clipboardSync ? NSControlStateValueOn : NSControlStateValueOff;

  roleSegment.enabled = !running;
  nameField.enabled = !running;
  portField.enabled = !running;
  backendPopup.enabled = !running;
  clipSyncCheck.enabled = !running;
  serverHostField.enabled = (!running && isClient);

  roleDescLabel.stringValue = running
      ? nsUtf8(osyn::ui::kRoleRunningLockHint)
      : (isClient ? nsUtf8(osyn::ui::kRoleClientDesc) : nsUtf8(osyn::ui::kRoleServerDesc));

  cfgServerBox.hidden = isClient;
  cfgClientBox.hidden = !isClient;
  cfgIpInfoLabel.stringValue = allLanIps.empty()
      ? @"本机局域网 IP：未检测到（请确认已连接局域网）"
      : [NSString stringWithFormat:@"本机局域网 IP：%@", nsStr(allLanIps)];
  cfgCopyIpBtn.enabled = !primaryLanIp.empty();
  [self updateClientSummaryInConfig];
}

- (void)updateLayoutWindowState {
  if (!layoutWindow) return;
  size_t total = cfg.screens.size();
  size_t online = connectedNames.size();
  NSString* focus = @"未启动";
  if (engine && cfg.role == osyn::Role::Server) {
    focus = activeScreenName.empty() ? [NSString stringWithFormat:@"本机 (%@)", nsStr(cfg.name)] : nsStr(activeScreenName);
  }
  NSString* suffix = (cfg.role == osyn::Role::Client) ? @"（提示：当前为被控机模式，布局仅在主机模式生效）" : @"";
  layoutSummaryLabel.stringValue = [NSString stringWithFormat:@"共 %zu 台屏幕 · 在线被控机 %zu 台 · 当前焦点：%@%@",
                                    total, online, focus, suffix];

  layoutView->connectedNames = connectedNames;
  layoutView->activeScreenName = activeScreenName;
  layoutView->engineRunning = (engine != nullptr && cfg.role == osyn::Role::Server);
  layoutView->selectedIndex = selectedScreenIndex;
  [layoutView setNeedsDisplay:YES];

  BOOL validClient = selectedScreenIndex >= 0 && selectedScreenIndex < int(cfg.screens.size()) &&
                     !cfg.screens[size_t(selectedScreenIndex)].isHost;
  placeLeftBtn.enabled = validClient;
  placeRightBtn.enabled = validClient;
  placeTopBtn.enabled = validClient;
  placeBottomBtn.enabled = validClient;
}

- (void)updateMachinesWindowState {
  if (!machinesWindow) return;
  [tableView reloadData];
  if (selectedScreenIndex >= 0 && selectedScreenIndex < int(cfg.screens.size())) {
    [tableView selectRowIndexes:[NSIndexSet indexSetWithIndex:NSUInteger(selectedScreenIndex)] byExtendingSelection:NO];
  } else {
    [tableView deselectAll:nil];
  }
  BOOL validClient = selectedScreenIndex >= 0 && selectedScreenIndex < int(cfg.screens.size()) &&
                     !cfg.screens[size_t(selectedScreenIndex)].isHost;
  removeButton.enabled = validClient;
}

- (void)refreshAllViews {
  [self updateMainSummary];
  [self updatePermissionUI];
  [self syncMenus];
  [self updateConfigWindowFromModel];
  [self updateLayoutWindowState];
  [self updateMachinesWindowState];
}

// ---- Actions ----
- (void)startStop:(id)sender {
  (void)sender;
  if (engine) {
    engine->stop();
    delete engine;
    engine = nullptr;
    connectedNames.clear();
    activeScreenName.clear();
    startButton.title = @"启动共享";
    if (@available(macOS 11.0, *)) startButton.bezelColor = [NSColor controlAccentColor];
    [self setStatusDotColor:[NSColor tertiaryLabelColor] text:@"未启动（点击右侧「启动共享」或通过菜单「服务」开始运行）"];
    [self appendLog:@"已停止键鼠共享服务。"];
    [self refreshAllViews];
    return;
  }

  [self applyConfigWindowToModel];
  [self sanitizeConfig];
  if (cfg.role == osyn::Role::Client && (cfg.serverHost.empty() || cfg.serverHost == "0.0.0.0")) {
    [self appendLog:@"启动失败：请先在菜单「连接配置 → 客户端配置」中填写有效的主机局域网 IP。"];
    [self openClientConfigAction:nil];
    return;
  }

  if (cfg.backend == osyn::Backend::Real) {
    NSDictionary* opts = @{(__bridge id)kAXTrustedCheckOptionPrompt: @YES};
    AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
    if (!CGPreflightPostEventAccess()) {
      CGRequestPostEventAccess();
    }
  }

  engine = new osyn::Engine(cfg);
  if (!engine->start()) {
    [self setStatusDotColor:[NSColor systemRedColor] text:@"启动失败（请查看下方运行日志）"];
    delete engine;
    engine = nullptr;
    [self refreshAllViews];
    return;
  }

  cfg.screens = engine->screensSnapshot();
  startButton.title = @"停止共享";
  if (@available(macOS 11.0, *)) startButton.bezelColor = [NSColor systemRedColor];
  [self refreshAllViews];
  [self updateStatusTick:nil];
}

- (void)saveConfigAction:(id)sender {
  (void)sender;
  [self applyConfigWindowToModel];
  [self sanitizeConfig];
  std::string err;
  NSString* path = [self defaultConfigPath];
  if (osyn::saveConfig([path UTF8String], cfg, err)) {
    [self appendLog:[NSString stringWithFormat:@"配置已保存到：%@", path]];
  } else {
    [self appendLog:[NSString stringWithFormat:@"保存配置失败：%@", nsStr(err)]];
  }
  [self refreshAllViews];
}

- (void)toggleClipSyncMenuAction:(id)sender {
  (void)sender;
  if (engine) return;
  cfg.clipboardSync = !cfg.clipboardSync;
  [self refreshAllViews];
}

- (void)copyIpAction:(id)sender {
  (void)sender;
  if (primaryLanIp.empty()) return;
  NSPasteboard* pb = [NSPasteboard generalPasteboard];
  [pb clearContents];
  [pb setString:nsStr(primaryLanIp) forType:NSPasteboardTypeString];
  [self appendLog:[NSString stringWithFormat:@"已复制本机局域网 IP：%@", nsStr(primaryLanIp)]];
  if (copyIpButton) {
    copyIpButton.title = @"已复制 ✓";
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(1.3 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
      self->copyIpButton.title = @"复制 IP";
    });
  }
}

- (void)refreshIpAction:(id)sender { (void)sender; [self refreshLanIps:YES]; }

- (void)requestPermAction:(id)sender {
  (void)sender;
  NSDictionary* opts = @{(__bridge id)kAXTrustedCheckOptionPrompt: @YES};
  AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
  CGRequestPostEventAccess();
  [self updatePermissionUI];
}

- (void)openPermSettingsAction:(id)sender {
  (void)sender;
  NSURL* url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility"];
  if (url) [[NSWorkspace sharedWorkspace] openURL:url];
}

- (void)copyLogAction:(id)sender {
  (void)sender;
  if (!logView) return;
  NSPasteboard* pb = [NSPasteboard generalPasteboard];
  [pb clearContents];
  [pb setString:(logView.string ? logView.string : @"") forType:NSPasteboardTypeString];
  copyLogButton.title = @"已复制 ✓";
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(1.3 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
    self->copyLogButton.title = @"复制日志";
  });
}

- (void)clearLogAction:(id)sender {
  (void)sender;
  if (logView) [logView setString:@""];
}

- (void)roleChanged:(id)sender {
  (void)sender;
  [self applyConfigWindowToModel];
  [self refreshAllViews];
}

- (void)backendChanged:(id)sender {
  (void)sender;
  [self applyConfigWindowToModel];
  [self refreshAllViews];
}

- (void)clipSyncChanged:(id)sender {
  (void)sender;
  [self applyConfigWindowToModel];
  [self refreshAllViews];
}

- (void)controlTextDidChange:(NSNotification*)note {
  id obj = note.object;
  if (obj == nameField || obj == portField || obj == serverHostField) {
    [self applyConfigWindowToModel];
    [self updateMainSummary];
    [self updateClientSummaryInConfig];
    [self updateMachinesWindowState];
    [self updateLayoutWindowState];
  }
}

- (void)layoutDidChange {
  if (engine && cfg.role == osyn::Role::Server) {
    engine->updateScreens(cfg.screens);
  }
  if (layoutView) selectedScreenIndex = layoutView->selectedIndex;
  [self updateMachinesWindowState];
  [self updateLayoutWindowState];
}

- (void)layoutSelectionChanged:(NSNumber*)indexNum {
  selectedScreenIndex = [indexNum intValue];
  [self updateMachinesWindowState];
  [self updateLayoutWindowState];
}

- (void)placeSelectedClient:(osyn::Direction)dir {
  int sel = selectedScreenIndex;
  if (sel < 0 || sel >= int(cfg.screens.size()) || cfg.screens[size_t(sel)].isHost) return;
  const osyn::ScreenRect* h = cfg.hostScreen();
  if (!h) return;
  osyn::ScreenRect hostCopy = *h;
  osyn::ScreenRect& s = cfg.screens[size_t(sel)];
  switch (dir) {
    case osyn::Direction::Left:
      s.x = hostCopy.x - s.w;
      s.y = hostCopy.y + (hostCopy.h - s.h) / 2;
      break;
    case osyn::Direction::Right:
      s.x = hostCopy.x + hostCopy.w;
      s.y = hostCopy.y + (hostCopy.h - s.h) / 2;
      break;
    case osyn::Direction::Up:
      s.x = hostCopy.x + (hostCopy.w - s.w) / 2;
      s.y = hostCopy.y - s.h;
      break;
    case osyn::Direction::Down:
      s.x = hostCopy.x + (hostCopy.w - s.w) / 2;
      s.y = hostCopy.y + hostCopy.h;
      break;
    default: return;
  }
  osyn::snapScreenToNeighbors(cfg.screens, size_t(sel), 60, true);
  [self layoutDidChange];
}

- (void)placeLeft:(id)sender { (void)sender; [self placeSelectedClient:osyn::Direction::Left]; }
- (void)placeRight:(id)sender { (void)sender; [self placeSelectedClient:osyn::Direction::Right]; }
- (void)placeTop:(id)sender { (void)sender; [self placeSelectedClient:osyn::Direction::Up]; }
- (void)placeBottom:(id)sender { (void)sender; [self placeSelectedClient:osyn::Direction::Down]; }

- (void)addClient:(id)sender {
  (void)sender;
  std::string n = trimNS(newNameField.stringValue);
  std::string ip = trimNS(newIpField.stringValue);
  if (n.empty()) {
    [self appendLog:@"添加被控机失败：请先输入被控机的名称（须与被控机端的「本机名称」一致）。"];
    return;
  }
  [self sanitizeConfig];
  if (const osyn::ScreenRect* h = cfg.hostScreen(); h && n == h->name) {
    [self appendLog:@"添加被控机失败：被控机名称不能与本机（主机）名称相同。"];
    return;
  }
  osyn::ScreenRect* h = cfg.hostScreen();
  for (size_t i = 0; i < cfg.screens.size(); ++i) {
    auto& e = cfg.screens[i];
    if (!e.isHost && e.name == n) {
      e.ip = ip;
      e.port = cfg.port;
      selectedScreenIndex = int(i);
      [self layoutDidChange];
      [self appendLog:[NSString stringWithFormat:@"已更新被控机「%@」的备注信息。", nsStr(n)]];
      return;
    }
  }
  osyn::ScreenRect s;
  s.name = n;
  s.ip = ip;
  s.x = h ? h->x + h->w : 1920;
  s.y = h ? h->y : 0;
  s.w = 1920;
  s.h = 1080;
  s.port = cfg.port;
  s.isHost = false;
  cfg.screens.push_back(s);
  size_t newIdx = cfg.screens.size() - 1;
  osyn::snapScreenToNeighbors(cfg.screens, newIdx, 120, true);
  selectedScreenIndex = int(newIdx);
  newNameField.stringValue = @"";
  newIpField.stringValue = @"";
  [self layoutDidChange];
  [self appendLog:[NSString stringWithFormat:@"已添加被控机「%@」，可在「屏幕布局」中调整其位置。", nsStr(n)]];
}

- (void)removeClient:(id)sender {
  (void)sender;
  NSInteger row = [tableView selectedRow];
  if (row < 0) row = selectedScreenIndex;
  if (row < 0 || row >= (NSInteger)cfg.screens.size()) return;
  if (cfg.screens[size_t(row)].isHost) {
    [self appendLog:@"无法删除本机（主机）屏幕。"];
    return;
  }
  std::string removedName = cfg.screens[size_t(row)].name;
  cfg.screens.erase(cfg.screens.begin() + row);
  selectedScreenIndex = -1;
  [self layoutDidChange];
  [self appendLog:[NSString stringWithFormat:@"已移除被控机「%@」。", nsStr(removedName)]];
}

- (void)updateStatusTick:(NSTimer*)timer {
  (void)timer;
  BOOL permNow = [self checkAccessibilityGranted];
  if (permNow != lastPermOk) {
    [self updatePermissionUI];
  }
  if (!engine) return;

  if (cfg.role == osyn::Role::Server) {
    auto clients = engine->connectedClients();
    std::set<std::string> connSet(clients.begin(), clients.end());
    std::string act = engine->activeScreen();
    bool changed = (connSet != connectedNames) || (act != activeScreenName);
    connectedNames = std::move(connSet);
    activeScreenName = act;

    if (!layoutView || layoutView->draggingIndex < 0) {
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
      [self updateMachinesWindowState];
    }
    [self updateLayoutWindowState];

    if (cfg.backend == osyn::Backend::Real && !engine->captureActive()) {
      [self setStatusDotColor:[NSColor systemRedColor]
                         text:@"主机运行异常：未获得辅助功能权限（请授权后重启软件）"];
    } else {
      NSString* activeDesc = act.empty() ? @"本机" : nsStr(act);
      [self setStatusDotColor:[NSColor systemGreenColor]
                         text:[NSString stringWithFormat:@"主机运行中 · 端口 %d · 已连接 %zu 台 · 当前控制：%@",
                               engine->boundPort(), clients.size(), activeDesc]];
    }
  } else {
    if (cfg.backend == osyn::Backend::Real && !engine->permissionOk()) {
      [self setStatusDotColor:[NSColor systemRedColor]
                         text:@"被控机运行异常：未获得辅助功能权限（请授权后重启软件）"];
    } else if (engine->connected()) {
      [self setStatusDotColor:[NSColor systemGreenColor]
                         text:[NSString stringWithFormat:@"已连接到主机 %@:%d",
                               nsStr(cfg.serverHost), cfg.serverPort]];
    } else {
      [self setStatusDotColor:[NSColor systemOrangeColor]
                         text:[NSString stringWithFormat:@"正在连接主机 %@:%d（断线自动重连）...",
                               nsStr(cfg.serverHost), cfg.serverPort]];
    }
    [self updateClientSummaryInConfig];
  }
}

// ---- UI Helpers ----
- (NSBox*)mkCardBox {
  NSBox* box = [[[NSBox alloc] initWithFrame:NSZeroRect] autorelease];
  box.boxType = NSBoxCustom;
  box.cornerRadius = 8.0;
  box.borderWidth = 1.0;
  box.borderColor = [NSColor separatorColor];
  box.fillColor = [NSColor controlBackgroundColor];
  box.titlePosition = NSNoTitle;
  box.contentViewMargins = NSMakeSize(0, 0);
  FlippedView* fv = [[[FlippedView alloc] initWithFrame:NSZeroRect] autorelease];
  box.contentView = fv;
  return box;
}

- (NSTextField*)mkLabel:(NSString*)text font:(NSFont*)font color:(NSColor*)color {
  NSTextField* f = [NSTextField labelWithString:text];
  if (font) f.font = font;
  if (color) f.textColor = color;
  f.lineBreakMode = NSLineBreakByTruncatingTail;
  return f;
}

- (NSTextField*)mkInput:(NSString*)val placeholder:(NSString*)ph tooltip:(const char*)tip {
  NSTextField* f = [[[NSTextField alloc] initWithFrame:NSZeroRect] autorelease];
  f.stringValue = val ? val : @"";
  if (ph) f.placeholderString = ph;
  f.bordered = YES;
  f.bezeled = YES;
  f.font = [NSFont systemFontOfSize:12.5];
  if (tip) f.toolTip = nsUtf8(tip);
  f.delegate = self;
  return f;
}

- (NSButton*)mkButton:(NSString*)title action:(SEL)sel tooltip:(const char*)tip {
  NSButton* b = [NSButton buttonWithTitle:title target:self action:sel];
  b.bezelStyle = NSBezelStyleRounded;
  if (tip) b.toolTip = nsUtf8(tip);
  return b;
}

// ---- Sub-windows ----
- (void)openConfigWindowWithRole:(BOOL)switchRole targetRole:(osyn::Role)targetRole {
  if (switchRole && !engine) {
    cfg.role = targetRole;
  }
  if (!configWindow) {
    configWindow = [[NSWindow alloc] initWithContentRect:NSMakeRect(160, 140, 660, 410)
        styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
        backing:NSBackingStoreBuffered defer:NO];
    configWindow.title = @"连接配置 — 服务端 / 客户端";
    configWindow.minSize = NSMakeSize(580, 380);
    configWindow.delegate = self;
    [configWindow setReleasedWhenClosed:NO];

    configRoot = [[[FlippedView alloc] initWithFrame:configWindow.contentView.bounds] autorelease];
    configWindow.contentView = configRoot;

    NSFont* bold13 = [NSFont boldSystemFontOfSize:13];
    NSFont* bold12 = [NSFont boldSystemFontOfSize:12.5];
    NSFont* reg12 = [NSFont systemFontOfSize:12];
    NSFont* small11 = [NSFont systemFontOfSize:11.5];

    cfgRoleBox = [self mkCardBox];
    [configRoot addSubview:cfgRoleBox];
    NSView* rc = cfgRoleBox.contentView;
    cfgRoleTitle = [self mkLabel:@"角色与基础连接参数" font:bold13 color:[NSColor labelColor]];
    [rc addSubview:cfgRoleTitle];
    roleSegment = [NSSegmentedControl segmentedControlWithLabels:@[@"主机 (Server) · 接物理键鼠", @"被控机 (Client) · 接收控制"]
                                                    trackingMode:NSSegmentSwitchTrackingSelectOne
                                                          target:self
                                                          action:@selector(roleChanged:)];
    roleSegment.toolTip = nsUtf8(osyn::ui::kTooltipRole);
    [rc addSubview:roleSegment];
    roleDescLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
    [rc addSubview:roleDescLabel];

    nameCaptionLabel = [self mkLabel:@"本机名称" font:reg12 color:[NSColor labelColor]];
    [rc addSubview:nameCaptionLabel];
    nameField = [self mkInput:@"" placeholder:@"例如 MacPC" tooltip:osyn::ui::kTooltipName];
    [rc addSubview:nameField];

    portLabel = [self mkLabel:@"端口" font:reg12 color:[NSColor labelColor]];
    [rc addSubview:portLabel];
    portField = [self mkInput:@"24800" placeholder:@"24800" tooltip:osyn::ui::kTooltipPort];
    [rc addSubview:portField];

    backendLabel = [self mkLabel:@"输入后端" font:reg12 color:[NSColor labelColor]];
    [rc addSubview:backendLabel];
    backendPopup = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
    [backendPopup addItemsWithTitles:@[@"真实键鼠 (默认)", @"虚拟测试 (Null)"]];
    backendPopup.target = self;
    backendPopup.action = @selector(backendChanged:);
    backendPopup.toolTip = nsUtf8(osyn::ui::kTooltipBackend);
    [rc addSubview:backendPopup];

    clipSyncCheck = [NSButton checkboxWithTitle:nsUtf8(osyn::ui::kClipboardSyncLabel) target:self action:@selector(clipSyncChanged:)];
    clipSyncCheck.font = reg12;
    clipSyncCheck.toolTip = nsUtf8(osyn::ui::kTooltipClipboardSync);
    [rc addSubview:clipSyncCheck];

    // Server section
    cfgServerBox = [self mkCardBox];
    [configRoot addSubview:cfgServerBox];
    NSView* sc = cfgServerBox.contentView;
    cfgServerTitle = [self mkLabel:@"服务端（主机）网络与管理" font:bold13 color:[NSColor labelColor]];
    [sc addSubview:cfgServerTitle];
    cfgIpInfoLabel = [self mkLabel:@"本机局域网 IP：检测中..." font:reg12 color:[NSColor labelColor]];
    [sc addSubview:cfgIpInfoLabel];
    cfgCopyIpBtn = [self mkButton:@"复制 IP" action:@selector(copyIpAction:) tooltip:osyn::ui::kTooltipCopyIp];
    [sc addSubview:cfgCopyIpBtn];
    cfgRefreshIpBtn = [self mkButton:@"刷新" action:@selector(refreshIpAction:) tooltip:"重新检测本机局域网 IP"];
    [sc addSubview:cfgRefreshIpBtn];
    cfgOpenLayoutBtn = [self mkButton:@"打开屏幕布局..." action:@selector(openLayoutAction:) tooltip:"可视化拖动屏幕位置并设置穿越边缘"];
    [sc addSubview:cfgOpenLayoutBtn];
    cfgOpenMachinesBtn = [self mkButton:@"打开控制机器列表..." action:@selector(openMachinesAction:) tooltip:"添加、查看或删除被控机"];
    [sc addSubview:cfgOpenMachinesBtn];

    // Client section
    cfgClientBox = [self mkCardBox];
    [configRoot addSubview:cfgClientBox];
    NSView* cc = cfgClientBox.contentView;
    cfgClientTitle = [self mkLabel:@"客户端（被控机）目标主机设置" font:bold13 color:[NSColor labelColor]];
    [cc addSubview:cfgClientTitle];
    serverLabel = [self mkLabel:@"主机 IP" font:reg12 color:[NSColor labelColor]];
    [cc addSubview:serverLabel];
    serverHostField = [self mkInput:@"127.0.0.1" placeholder:@"例如 192.168.1.20" tooltip:osyn::ui::kTooltipServerHost];
    [cc addSubview:serverHostField];
    clientTargetLabel = [self mkLabel:@"" font:bold12 color:[NSColor labelColor]];
    [cc addSubview:clientTargetLabel];
    clientIdentityLabel = [self mkLabel:@"" font:reg12 color:[NSColor labelColor]];
    [cc addSubview:clientIdentityLabel];
    clientScreenLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
    [cc addSubview:clientScreenLabel];
    clientConnLabel = [self mkLabel:@"" font:bold12 color:[NSColor secondaryLabelColor]];
    [cc addSubview:clientConnLabel];

    cfgSaveBtn = [self mkButton:@"保存配置" action:@selector(saveConfigAction:) tooltip:osyn::ui::kTooltipSaveConfig];
    [configRoot addSubview:cfgSaveBtn];
    cfgCloseBtn = [self mkButton:@"关闭" action:@selector(closeConfigAction:) tooltip:nullptr];
    [configRoot addSubview:cfgCloseBtn];

    [configWindow center];
  }
  [self refreshAllViews];
  [self relayoutConfig];
  [configWindow makeKeyAndOrderFront:nil];
}

- (void)openServerConfigAction:(id)sender { (void)sender; [self openConfigWindowWithRole:YES targetRole:osyn::Role::Server]; }
- (void)openClientConfigAction:(id)sender { (void)sender; [self openConfigWindowWithRole:YES targetRole:osyn::Role::Client]; }
- (void)closeConfigAction:(id)sender { (void)sender; if (configWindow) [configWindow close]; }

- (void)relayoutConfig {
  if (!configWindow || !configRoot) return;
  NSRect cb = configWindow.contentView.bounds;
  configRoot.frame = cb;
  double W = cb.size.width, H = cb.size.height;
  double pad = 14.0, cw = W - pad * 2, y = pad;

  double roleH = 148.0;
  cfgRoleBox.frame = NSMakeRect(pad, y, cw, roleH);
  {
    double bw = cw;
    cfgRoleTitle.frame = NSMakeRect(12, 10, 180, 20);
    double segW = std::min(430.0, bw - 196.0);
    roleSegment.frame = NSMakeRect(bw - 12 - segW, 8, segW, 25);
    roleDescLabel.frame = NSMakeRect(12, 40, bw - 24, 20);

    double ry = 72.0, x = 12.0;
    double nLblW = 58, pLblW = 34, pW = 68, bLblW = 58, bPopW = 150;
    double nW = std::max(100.0, bw - 24 - nLblW - pLblW - pW - bLblW - bPopW - 26);
    nameCaptionLabel.frame = NSMakeRect(x, ry + 3, nLblW, 18); x += nLblW + 2;
    nameField.frame = NSMakeRect(x, ry, nW, 24); x += nW + 10;
    portLabel.frame = NSMakeRect(x, ry + 3, pLblW, 18); x += pLblW + 2;
    portField.frame = NSMakeRect(x, ry, pW, 24); x += pW + 10;
    backendLabel.frame = NSMakeRect(x, ry + 3, bLblW, 18); x += bLblW + 2;
    backendPopup.frame = NSMakeRect(x, ry - 1, bPopW, 26);

    clipSyncCheck.frame = NSMakeRect(12, 110, bw - 24, 22);
  }
  y += roleH + 12.0;

  double midH = std::max(150.0, H - y - pad - 38.0);
  cfgServerBox.frame = NSMakeRect(pad, y, cw, midH);
  {
    double bw = cw;
    cfgServerTitle.frame = NSMakeRect(12, 10, bw - 24, 20);
    double refW = 60, cpW = 76;
    cfgRefreshIpBtn.frame = NSMakeRect(bw - 12 - refW, 42, refW, 26);
    cfgCopyIpBtn.frame = NSMakeRect(bw - 12 - refW - 8 - cpW, 42, cpW, 26);
    cfgIpInfoLabel.frame = NSMakeRect(12, 46, std::max(150.0, bw - 24 - refW - cpW - 18), 18);
    cfgOpenLayoutBtn.frame = NSMakeRect(12, 88, 160, 28);
    cfgOpenMachinesBtn.frame = NSMakeRect(184, 88, 160, 28);
  }

  cfgClientBox.frame = NSMakeRect(pad, y, cw, midH);
  {
    double bw = cw;
    cfgClientTitle.frame = NSMakeRect(12, 10, bw - 24, 20);
    serverLabel.frame = NSMakeRect(12, 43, 56, 18);
    serverHostField.frame = NSMakeRect(70, 40, std::min(240.0, bw - 84), 24);
    clientTargetLabel.frame = NSMakeRect(12, 74, bw - 24, 18);
    clientIdentityLabel.frame = NSMakeRect(12, 96, bw - 24, 18);
    clientScreenLabel.frame = NSMakeRect(12, 118, bw - 24, 18);
    clientConnLabel.frame = NSMakeRect(12, 140, bw - 24, 18);
  }

  double by = H - pad - 28.0;
  cfgCloseBtn.frame = NSMakeRect(pad + cw - 82, by, 82, 28);
  cfgSaveBtn.frame = NSMakeRect(pad + cw - 82 - 8 - 100, by, 100, 28);
}

- (void)openLayoutAction:(id)sender {
  (void)sender;
  if (!layoutWindow) {
    layoutWindow = [[NSWindow alloc] initWithContentRect:NSMakeRect(140, 110, 840, 540)
        styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
        backing:NSBackingStoreBuffered defer:NO];
    layoutWindow.title = @"屏幕布局 — 主机管理";
    layoutWindow.minSize = NSMakeSize(720, 420);
    layoutWindow.delegate = self;
    [layoutWindow setReleasedWhenClosed:NO];

    layoutRoot = [[[FlippedView alloc] initWithFrame:layoutWindow.contentView.bounds] autorelease];
    layoutWindow.contentView = layoutRoot;

    layoutSummaryLabel = [self mkLabel:@"" font:[NSFont boldSystemFontOfSize:13] color:[NSColor labelColor]];
    [layoutRoot addSubview:layoutSummaryLabel];
    layoutHintLabel = [self mkLabel:nsUtf8(osyn::ui::kServerLayoutHint) font:[NSFont systemFontOfSize:11.5] color:[NSColor secondaryLabelColor]];
    [layoutRoot addSubview:layoutHintLabel];

    layoutView = [[[LayoutView alloc] initWithFrame:NSZeroRect] autorelease];
    layoutView->screensPtr = &cfg.screens;
    layoutView->controller = self;
    layoutView.toolTip = nsUtf8(osyn::ui::kTooltipLayoutCanvas);
    [layoutView setAccessibilityElement:YES];
    [layoutView setAccessibilityLabel:@"屏幕布局画布"];
    [layoutView setAccessibilityRole:NSAccessibilityGroupRole];
    [layoutRoot addSubview:layoutView];

    quickPlaceLabel = [self mkLabel:@"选中屏幕快捷定位：" font:[NSFont systemFontOfSize:11.5] color:[NSColor secondaryLabelColor]];
    [layoutRoot addSubview:quickPlaceLabel];
    placeLeftBtn = [self mkButton:@"← 放主机左" action:@selector(placeLeft:) tooltip:osyn::ui::kTooltipQuickPlace];
    placeLeftBtn.controlSize = NSControlSizeSmall;
    [layoutRoot addSubview:placeLeftBtn];
    placeRightBtn = [self mkButton:@"→ 放主机右" action:@selector(placeRight:) tooltip:osyn::ui::kTooltipQuickPlace];
    placeRightBtn.controlSize = NSControlSizeSmall;
    [layoutRoot addSubview:placeRightBtn];
    placeTopBtn = [self mkButton:@"↑ 放主机上" action:@selector(placeTop:) tooltip:osyn::ui::kTooltipQuickPlace];
    placeTopBtn.controlSize = NSControlSizeSmall;
    [layoutRoot addSubview:placeTopBtn];
    placeBottomBtn = [self mkButton:@"↓ 放主机下" action:@selector(placeBottom:) tooltip:osyn::ui::kTooltipQuickPlace];
    placeBottomBtn.controlSize = NSControlSizeSmall;
    [layoutRoot addSubview:placeBottomBtn];

    layoutMachinesBtn = [self mkButton:@"控制机器列表..." action:@selector(openMachinesAction:) tooltip:"打开控制机器列表添加或删除被控机"];
    [layoutRoot addSubview:layoutMachinesBtn];
    layoutSaveBtn = [self mkButton:@"保存配置" action:@selector(saveConfigAction:) tooltip:osyn::ui::kTooltipSaveConfig];
    [layoutRoot addSubview:layoutSaveBtn];

    [layoutWindow center];
  }
  [self updateLayoutWindowState];
  [self relayoutLayoutWin];
  [layoutWindow makeKeyAndOrderFront:nil];
}

- (void)relayoutLayoutWin {
  if (!layoutWindow || !layoutRoot) return;
  NSRect cb = layoutWindow.contentView.bounds;
  layoutRoot.frame = cb;
  double W = cb.size.width, H = cb.size.height;
  double pad = 14.0, cw = W - pad * 2, y = pad;

  layoutSummaryLabel.frame = NSMakeRect(pad, y, cw, 20); y += 22;
  layoutHintLabel.frame = NSMakeRect(pad, y, cw, 18); y += 24;

  double bottomH = 30.0;
  double canvasH = std::max(160.0, H - y - pad - bottomH - 10.0);
  layoutView.frame = NSMakeRect(pad, y, cw, canvasH);
  y += canvasH + 10.0;

  double x = pad;
  quickPlaceLabel.frame = NSMakeRect(x, y + 4, 118, 18); x += 120;
  double qW = 88.0;
  placeLeftBtn.frame = NSMakeRect(x, y + 1, qW, 24); x += qW + 6;
  placeRightBtn.frame = NSMakeRect(x, y + 1, qW, 24); x += qW + 6;
  placeTopBtn.frame = NSMakeRect(x, y + 1, qW, 24); x += qW + 6;
  placeBottomBtn.frame = NSMakeRect(x, y + 1, qW, 24);

  double saveW = 86.0, machW = 122.0;
  layoutSaveBtn.frame = NSMakeRect(pad + cw - saveW, y, saveW, 26);
  layoutMachinesBtn.frame = NSMakeRect(pad + cw - saveW - 8 - machW, y, machW, 26);
  [layoutView setNeedsDisplay:YES];
}

- (void)openMachinesAction:(id)sender {
  (void)sender;
  if (!machinesWindow) {
    machinesWindow = [[NSWindow alloc] initWithContentRect:NSMakeRect(170, 130, 760, 470)
        styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
        backing:NSBackingStoreBuffered defer:NO];
    machinesWindow.title = @"控制机器列表 — 主机管理";
    machinesWindow.minSize = NSMakeSize(620, 360);
    machinesWindow.delegate = self;
    [machinesWindow setReleasedWhenClosed:NO];

    machinesRoot = [[[FlippedView alloc] initWithFrame:machinesWindow.contentView.bounds] autorelease];
    machinesWindow.contentView = machinesRoot;

    machAddBox = [self mkCardBox];
    [machinesRoot addSubview:machAddBox];
    NSView* ac = machAddBox.contentView;
    addClientLabel = [self mkLabel:@"添加被控机：" font:[NSFont systemFontOfSize:12] color:[NSColor labelColor]];
    [ac addSubview:addClientLabel];
    newNameField = [self mkInput:@"" placeholder:@"被控机名称（须与被控机端「本机名称」一致，如 WinPC）"
                         tooltip:"输入被控机窗口中的「本机名称」（区分大小写）"];
    newNameField.target = self;
    newNameField.action = @selector(addClient:);
    [ac addSubview:newNameField];
    newIpField = [self mkInput:@"" placeholder:@"备注 / IP（可选，仅记录用）"
                       tooltip:"可选备注信息；实际连接按屏幕名称匹配"];
    newIpField.target = self;
    newIpField.action = @selector(addClient:);
    [ac addSubview:newIpField];
    addButton = [self mkButton:@"添加 / 更新" action:@selector(addClient:) tooltip:"添加新的被控机，或更新同名被控机的备注"];
    [ac addSubview:addButton];

    tableView = [[[NSTableView alloc] initWithFrame:NSMakeRect(0, 0, 720, 260)] autorelease];
    tableView.usesAlternatingRowBackgroundColors = YES;
    tableView.columnAutoresizingStyle = NSTableViewUniformColumnAutoresizingStyle;
    auto addCol = [&](NSString* title, NSString* idf, double w) {
      NSTableColumn* tc = [[[NSTableColumn alloc] initWithIdentifier:idf] autorelease];
      [[tc headerCell] setStringValue:title];
      tc.width = w;
      tc.editable = NO;
      [tableView addTableColumn:tc];
    };
    addCol(@"屏幕名称", @"name", 160);
    addCol(@"状态", @"status", 150);
    addCol(@"备注 / IP", @"ip", 170);
    addCol(@"布局坐标", @"pos", 120);
    addCol(@"分辨率", @"size", 110);
    tableView.dataSource = self;
    tableView.delegate = self;

    tableScroll = [[[NSScrollView alloc] initWithFrame:NSZeroRect] autorelease];
    tableScroll.hasVerticalScroller = YES;
    tableScroll.autohidesScrollers = YES;
    tableScroll.borderType = NSBezelBorder;
    tableScroll.documentView = tableView;
    [machinesRoot addSubview:tableScroll];

    removeButton = [self mkButton:@"删除选中被控机" action:@selector(removeClient:) tooltip:"从屏幕列表中删除当前选中的被控机（主机不可删除）"];
    [machinesRoot addSubview:removeButton];
    machLayoutBtn = [self mkButton:@"打开屏幕布局..." action:@selector(openLayoutAction:) tooltip:"在可视化画布中拖动调整屏幕位置"];
    [machinesRoot addSubview:machLayoutBtn];
    machSaveBtn = [self mkButton:@"保存配置" action:@selector(saveConfigAction:) tooltip:osyn::ui::kTooltipSaveConfig];
    [machinesRoot addSubview:machSaveBtn];
    machCloseBtn = [self mkButton:@"关闭" action:@selector(closeMachinesAction:) tooltip:nullptr];
    [machinesRoot addSubview:machCloseBtn];

    [machinesWindow center];
  }
  [self updateMachinesWindowState];
  [self relayoutMachinesWin];
  [machinesWindow makeKeyAndOrderFront:nil];
}

- (void)closeMachinesAction:(id)sender { (void)sender; if (machinesWindow) [machinesWindow close]; }

- (void)relayoutMachinesWin {
  if (!machinesWindow || !machinesRoot) return;
  NSRect cb = machinesWindow.contentView.bounds;
  machinesRoot.frame = cb;
  double W = cb.size.width, H = cb.size.height;
  double pad = 14.0, cw = W - pad * 2, y = pad;

  double addH = 48.0;
  machAddBox.frame = NSMakeRect(pad, y, cw, addH);
  {
    double bw = cw;
    double addW = 96.0;
    addClientLabel.frame = NSMakeRect(12, 15, 80, 18);
    double avail = std::max(180.0, bw - 12 - 80 - 12 - addW - 16);
    double nW = avail * 0.54;
    double iW = avail - nW - 8;
    newNameField.frame = NSMakeRect(94, 12, nW, 24);
    newIpField.frame = NSMakeRect(94 + nW + 8, 12, iW, 24);
    addButton.frame = NSMakeRect(bw - 12 - addW, 11, addW, 26);
  }
  y += addH + 10.0;

  double bottomH = 28.0;
  double tableH = std::max(140.0, H - y - pad - bottomH - 10.0);
  tableScroll.frame = NSMakeRect(pad, y, cw, tableH);
  y += tableH + 10.0;

  removeButton.frame = NSMakeRect(pad, y, 124, 28);
  machLayoutBtn.frame = NSMakeRect(pad + 132, y, 128, 28);
  machCloseBtn.frame = NSMakeRect(pad + cw - 80, y, 80, 28);
  machSaveBtn.frame = NSMakeRect(pad + cw - 80 - 8 - 92, y, 92, 28);
}

- (void)showHelpAction:(id)sender {
  (void)sender;
  if (!helpWindow) {
    helpWindow = [[NSWindow alloc] initWithContentRect:NSMakeRect(180, 140, 680, 560)
        styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
        backing:NSBackingStoreBuffered defer:NO];
    helpWindow.title = nsUtf8(osyn::ui::kFullHelpTitle);
    helpWindow.minSize = NSMakeSize(520, 420);
    [helpWindow setReleasedWhenClosed:NO];

    NSView* hc = helpWindow.contentView;
    NSScrollView* sv = [[[NSScrollView alloc] initWithFrame:NSMakeRect(16, 52, 648, 492)] autorelease];
    sv.hasVerticalScroller = YES;
    sv.autohidesScrollers = YES;
    sv.borderType = NSBezelBorder;
    sv.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

    NSTextView* tv = [[[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 648, 492)] autorelease];
    tv.editable = NO;
    tv.selectable = YES;
    tv.minSize = NSMakeSize(0, 0);
    tv.maxSize = NSMakeSize(1e7, 1e7);
    tv.verticallyResizable = YES;
    tv.horizontallyResizable = NO;
    tv.autoresizingMask = NSViewWidthSizable;
    tv.textContainerInset = NSMakeSize(12, 12);
    tv.textContainer.containerSize = NSMakeSize(624, 1e7);
    [[tv textContainer] setWidthTracksTextView:YES];

    NSMutableParagraphStyle* ps = [[[NSMutableParagraphStyle alloc] init] autorelease];
    ps.lineSpacing = 4.0;
    NSDictionary* attrs = @{
      NSFontAttributeName: [NSFont systemFontOfSize:13],
      NSForegroundColorAttributeName: [NSColor labelColor],
      NSParagraphStyleAttributeName: ps
    };
    NSString* fullText = [NSString stringWithFormat:@"%@\n\n%@\n\n当前配置文件路径：%@",
                          nsUtf8(osyn::ui::kFullHelpBody),
                          nsUtf8(osyn::ui::kClientGuideSteps),
                          [self defaultConfigPath]];
    NSAttributedString* as = [[[NSAttributedString alloc] initWithString:fullText attributes:attrs] autorelease];
    [tv.textStorage setAttributedString:as];
    sv.documentView = tv;
    [hc addSubview:sv];

    NSButton* closeBtn = [NSButton buttonWithTitle:@"我知道了" target:helpWindow action:@selector(close)];
    closeBtn.bezelStyle = NSBezelStyleRounded;
    closeBtn.frame = NSMakeRect(574, 14, 90, 28);
    closeBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    [hc addSubview:closeBtn];
  }
  [helpWindow center];
  [helpWindow makeKeyAndOrderFront:nil];
}

- (void)showAboutAction:(id)sender {
  (void)sender;
  NSAlert* alert = [[[NSAlert alloc] init] autorelease];
  alert.messageText = @"OpenSynergy 0.0.1";
  alert.informativeText = [NSString stringWithFormat:@"%@\n\n配置文件：%@",
                           nsUtf8(osyn::ui::kAppSubtitle), [self defaultConfigPath]];
  [alert runModal];
}

// ---- TableView DataSource / Delegate ----
- (NSInteger)numberOfRowsInTableView:(NSTableView*)tv {
  (void)tv;
  return (NSInteger)cfg.screens.size();
}

- (id)tableView:(NSTableView*)tv objectValueForTableColumn:(NSTableColumn*)col row:(NSInteger)row {
  (void)tv;
  if (row < 0 || row >= (NSInteger)cfg.screens.size()) return @"";
  auto& s = cfg.screens[size_t(row)];
  bool online = !s.isHost && connectedNames.count(s.name) != 0;
  bool isActive = engine && cfg.role == osyn::Role::Server &&
                  ((s.isHost && activeScreenName.empty()) ||
                   (!s.isHost && activeScreenName == s.name));
  NSString* idf = col.identifier;
  if ([idf isEqualToString:@"name"]) {
    return [NSString stringWithFormat:@"%@%@", s.isHost ? @"★ " : @"", nsStr(s.name)];
  }
  if ([idf isEqualToString:@"status"]) {
    if (s.isHost) return isActive ? @"主机 · ▶ 控制中" : @"主机（本机）";
    if (online) return isActive ? @"● 已连接 · ▶ 控制中" : @"● 已连接";
    return @"○ 等待连接";
  }
  if ([idf isEqualToString:@"ip"]) {
    return s.ip.empty() ? (s.isHost ? nsStr(primaryLanIp) : @"-") : nsStr(s.ip);
  }
  if ([idf isEqualToString:@"pos"]) {
    return [NSString stringWithFormat:@"(%d, %d)", s.x, s.y];
  }
  if ([idf isEqualToString:@"size"]) {
    return [NSString stringWithFormat:@"%d × %d", s.w, s.h];
  }
  return @"";
}

- (void)tableViewSelectionDidChange:(NSNotification*)notification {
  (void)notification;
  NSInteger row = [tableView selectedRow];
  selectedScreenIndex = (row >= 0 && row < (NSInteger)cfg.screens.size()) ? int(row) : -1;
  [self updateLayoutWindowState];
  BOOL validClient = selectedScreenIndex >= 0 && selectedScreenIndex < int(cfg.screens.size()) &&
                     !cfg.screens[size_t(selectedScreenIndex)].isHost;
  removeButton.enabled = validClient;
}

// ---- Menu Bar ----
- (void)setupMenus {
  NSMenu* mainMenu = [[[NSMenu alloc] initWithTitle:@""] autorelease];

  // App menu
  NSMenuItem* appItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:appItem];
  NSMenu* appMenu = [[[NSMenu alloc] initWithTitle:@"OpenSynergy"] autorelease];
  [appMenu addItemWithTitle:@"关于 OpenSynergy" action:@selector(showAboutAction:) keyEquivalent:@""];
  [appMenu addItem:[NSMenuItem separatorItem]];
  [appMenu addItemWithTitle:@"退出 OpenSynergy" action:@selector(terminate:) keyEquivalent:@"q"];
  appItem.submenu = appMenu;

  // Service menu
  NSMenuItem* svcItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:svcItem];
  NSMenu* svcMenu = [[[NSMenu alloc] initWithTitle:@"服务"] autorelease];
  menuStartItem = [svcMenu addItemWithTitle:@"启动共享" action:@selector(startStop:) keyEquivalent:@"r"];
  [svcMenu addItemWithTitle:@"保存配置" action:@selector(saveConfigAction:) keyEquivalent:@"s"];
  [svcMenu addItem:[NSMenuItem separatorItem]];
  [svcMenu addItemWithTitle:@"请求辅助功能权限..." action:@selector(requestPermAction:) keyEquivalent:@""];
  [svcMenu addItemWithTitle:@"打开系统辅助功能设置..." action:@selector(openPermSettingsAction:) keyEquivalent:@""];
  svcItem.submenu = svcMenu;

  // Connection Config menu
  NSMenuItem* cfgItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:cfgItem];
  NSMenu* cfgMenu = [[[NSMenu alloc] initWithTitle:@"连接配置"] autorelease];
  [cfgMenu addItemWithTitle:@"服务端配置 (主机模式)..." action:@selector(openServerConfigAction:) keyEquivalent:@"1"];
  [cfgMenu addItemWithTitle:@"客户端配置 (被控机模式)..." action:@selector(openClientConfigAction:) keyEquivalent:@"2"];
  [cfgMenu addItem:[NSMenuItem separatorItem]];
  menuClipSyncItem = [cfgMenu addItemWithTitle:nsUtf8(osyn::ui::kClipboardSyncLabel) action:@selector(toggleClipSyncMenuAction:) keyEquivalent:@""];
  [cfgMenu addItem:[NSMenuItem separatorItem]];
  menuCopyIpItem = [cfgMenu addItemWithTitle:@"复制本机局域网 IP" action:@selector(copyIpAction:) keyEquivalent:@""];
  [cfgMenu addItemWithTitle:@"刷新本机局域网 IP" action:@selector(refreshIpAction:) keyEquivalent:@""];
  cfgItem.submenu = cfgMenu;

  // Host Management menu
  NSMenuItem* hostItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:hostItem];
  NSMenu* hostMenu = [[[NSMenu alloc] initWithTitle:@"主机管理"] autorelease];
  [hostMenu addItemWithTitle:@"屏幕布局..." action:@selector(openLayoutAction:) keyEquivalent:@"3"];
  [hostMenu addItemWithTitle:@"控制机器列表..." action:@selector(openMachinesAction:) keyEquivalent:@"4"];
  hostItem.submenu = hostMenu;

  // Edit menu
  NSMenuItem* editItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:editItem];
  NSMenu* editMenu = [[[NSMenu alloc] initWithTitle:@"编辑"] autorelease];
  [editMenu addItemWithTitle:@"剪切" action:@selector(cut:) keyEquivalent:@"x"];
  [editMenu addItemWithTitle:@"复制" action:@selector(copy:) keyEquivalent:@"c"];
  [editMenu addItemWithTitle:@"粘贴" action:@selector(paste:) keyEquivalent:@"v"];
  [editMenu addItemWithTitle:@"全选" action:@selector(selectAll:) keyEquivalent:@"a"];
  editItem.submenu = editMenu;

  // Help menu
  NSMenuItem* helpItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:helpItem];
  NSMenu* helpMenu = [[[NSMenu alloc] initWithTitle:@"帮助"] autorelease];
  [helpMenu addItemWithTitle:@"使用说明与快速上手..." action:@selector(showHelpAction:) keyEquivalent:@"?"];
  helpItem.submenu = helpMenu;

  [NSApp setMainMenu:mainMenu];
}

// ---- Main Window Layout (ONLY Connection Status + Logs) ----
- (void)relayoutMain {
  if (!mainWindow || !mainRoot) return;
  NSRect cb = mainWindow.contentView.bounds;
  mainRoot.frame = cb;
  double W = cb.size.width;
  double H = cb.size.height;
  double pad = 14.0;
  double cw = W - pad * 2;
  double y = pad;

  // 1. Connection Status Card
  double headerH = 88.0;
  headerBox.frame = NSMakeRect(pad, y, cw, headerH);
  {
    double bw = cw;
    double startW = 104.0, copyW = 74.0;
    startButton.frame = NSMakeRect(bw - 12 - startW, 12, startW, 28);
    copyIpButton.frame = NSMakeRect(bw - 12 - copyW, 46, copyW, 23);

    double row1W = std::max(180.0, bw - 12 - startW - 38);
    double row2W = std::max(180.0, bw - 12 - copyW - 26);
    statusDotLabel.frame = NSMakeRect(12, 14, 16, 20);
    statusLabel.frame = NSMakeRect(28, 14, row1W, 20);
    infoSummaryLabel.frame = NSMakeRect(14, 42, row2W, 18);
    subInfoLabel.frame = NSMakeRect(14, 64, bw - 28, 17);
  }
  y += headerH + 10.0;

  // 2. Permission warning banner (visible only when needed)
  if (!permBannerBox.hidden) {
    double banH = 40.0;
    permBannerBox.frame = NSMakeRect(pad, y, cw, banH);
    double bw = cw;
    double openW = 108.0, reqW = 86.0;
    permSettingsBtn.frame = NSMakeRect(bw - 10 - openW, 7, openW, 26);
    permRequestBtn.frame = NSMakeRect(bw - 10 - openW - 8 - reqW, 7, reqW, 26);
    permBannerLabel.frame = NSMakeRect(12, 11, std::max(120.0, bw - openW - reqW - 38), 18);
    y += banH + 10.0;
  }

  // 3. Runtime Log Card (fills ALL remaining height)
  double logH = std::max(160.0, H - y - pad);
  logBox.frame = NSMakeRect(pad, y, cw, logH);
  {
    double bw = cw;
    logTitleLabel.frame = NSMakeRect(12, 9, 80, 19);
    double clrW = 76.0, cpW = 76.0;
    clearLogButton.frame = NSMakeRect(bw - 12 - clrW, 6, clrW, 23);
    copyLogButton.frame = NSMakeRect(bw - 12 - clrW - 6 - cpW, 6, cpW, 23);
    logHintLabel.frame = NSMakeRect(92, 10, std::max(100.0, bw - 92 - clrW - cpW - 30), 17);
    logScroll.frame = NSMakeRect(12, 34, bw - 24, std::max(80.0, logH - 46.0));
    NSSize lsz = logScroll.contentSize;
    [logView setFrameSize:NSMakeSize(lsz.width, std::max(lsz.height, logView.frame.size.height))];
  }
}

- (void)windowDidResize:(NSNotification*)n {
  id obj = n.object;
  if (obj == mainWindow) [self relayoutMain];
  else if (obj == configWindow) [self relayoutConfig];
  else if (obj == layoutWindow) [self relayoutLayoutWin];
  else if (obj == machinesWindow) [self relayoutMachinesWin];
}

- (void)windowWillClose:(NSNotification*)n {
  if (n.object == mainWindow) {
    [NSApp terminate:nil];
  }
}

- (void)applicationDidFinishLaunching:(NSNotification*)n {
  (void)n;
  engine = nullptr;
  selectedScreenIndex = -1;
  localScreenW = 1920;
  localScreenH = 1080;
  lastPermOk = NO;
  [self setupMenus];

  cfg = osyn::defaultConfig();
  {
    osyn::AppConfig loaded;
    std::string err;
    if (osyn::loadConfig([[self defaultConfigPath] UTF8String], loaded, err)) cfg = loaded;
  }
  if (auto sc = osyn::createScreenInfo(osyn::Backend::Real, 1920, 1080)) {
    localScreenW = sc->width();
    localScreenH = sc->height();
    if (const osyn::ScreenRect* h = cfg.hostScreen()) {
      osyn::updateScreenSizePreserveAdjacency(cfg.screens, h->name, localScreenW, localScreenH);
    }
  }

  NSWindow* win = [[NSWindow alloc] initWithContentRect:NSMakeRect(140, 120, 800, 540)
      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
      backing:NSBackingStoreBuffered defer:NO];
  win.title = @"OpenSynergy — 跨系统键鼠共享";
  win.minSize = NSMakeSize(640, 420);
  mainWindow = win;
  win.delegate = self;

  mainRoot = [[[FlippedView alloc] initWithFrame:win.contentView.bounds] autorelease];
  win.contentView = mainRoot;

  NSFont* bold13 = [NSFont boldSystemFontOfSize:13];
  NSFont* bold12 = [NSFont boldSystemFontOfSize:12.5];
  NSFont* reg12 = [NSFont systemFontOfSize:12];
  NSFont* small11 = [NSFont systemFontOfSize:11.5];

  // ---- Connection Status Card ----
  headerBox = [self mkCardBox];
  [mainRoot addSubview:headerBox];
  NSView* hc = headerBox.contentView;
  statusDotLabel = [self mkLabel:@"●" font:[NSFont boldSystemFontOfSize:14] color:[NSColor tertiaryLabelColor]];
  [hc addSubview:statusDotLabel];
  statusLabel = [self mkLabel:@"未启动（点击右侧「启动共享」或通过菜单「服务」开始运行）" font:bold13 color:[NSColor labelColor]];
  [hc addSubview:statusLabel];
  infoSummaryLabel = [self mkLabel:@"本机局域网 IP：检测中..." font:reg12 color:[NSColor labelColor]];
  [hc addSubview:infoSummaryLabel];
  subInfoLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  [hc addSubview:subInfoLabel];

  startButton = [self mkButton:@"启动共享" action:@selector(startStop:) tooltip:"启动或停止 OpenSynergy 键鼠共享服务"];
  if (@available(macOS 11.0, *)) startButton.bezelColor = [NSColor controlAccentColor];
  [hc addSubview:startButton];
  copyIpButton = [self mkButton:@"复制 IP" action:@selector(copyIpAction:) tooltip:osyn::ui::kTooltipCopyIp];
  copyIpButton.controlSize = NSControlSizeSmall;
  [hc addSubview:copyIpButton];

  // ---- macOS Permission Warning Banner ----
  permBannerBox = [self mkCardBox];
  permBannerBox.fillColor = [NSColor colorWithCalibratedRed:0.96 green:0.58 blue:0.10 alpha:0.14];
  permBannerBox.borderColor = [NSColor systemOrangeColor];
  [mainRoot addSubview:permBannerBox];
  NSView* pc = permBannerBox.contentView;
  permBannerLabel = [self mkLabel:@"⚠ 未获得「辅助功能」权限（主机捕获与被控机注入均必需）；勾选后请退出并重启应用。"
                             font:[NSFont systemFontOfSize:12 weight:NSFontWeightMedium]
                            color:[NSColor labelColor]];
  [pc addSubview:permBannerLabel];
  permRequestBtn = [self mkButton:@"请求授权" action:@selector(requestPermAction:) tooltip:"触发 macOS 辅助功能权限请求弹窗"];
  [pc addSubview:permRequestBtn];
  permSettingsBtn = [self mkButton:@"打开系统设置" action:@selector(openPermSettingsAction:) tooltip:"直接打开「系统设置 → 隐私与安全性 → 辅助功能」"];
  [pc addSubview:permSettingsBtn];

  // ---- Runtime Log Card ----
  logBox = [self mkCardBox];
  [mainRoot addSubview:logBox];
  NSView* lc = logBox.contentView;
  logTitleLabel = [self mkLabel:@"运行日志" font:bold12 color:[NSColor labelColor]];
  [lc addSubview:logTitleLabel];
  logHintLabel = [self mkLabel:@"记录连接握手、跨屏切换与异常排查信息" font:small11 color:[NSColor secondaryLabelColor]];
  [lc addSubview:logHintLabel];
  copyLogButton = [self mkButton:@"复制日志" action:@selector(copyLogAction:) tooltip:"复制全部运行日志到剪贴板"];
  copyLogButton.controlSize = NSControlSizeSmall;
  [lc addSubview:copyLogButton];
  clearLogButton = [self mkButton:@"清空日志" action:@selector(clearLogAction:) tooltip:"清空当前显示的日志内容"];
  clearLogButton.controlSize = NSControlSizeSmall;
  [lc addSubview:clearLogButton];

  logScroll = [[[NSScrollView alloc] initWithFrame:NSZeroRect] autorelease];
  logScroll.hasVerticalScroller = YES;
  logScroll.autohidesScrollers = YES;
  logScroll.borderType = NSBezelBorder;
  logView = [[[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 760, 260)] autorelease];
  logView.editable = NO;
  logView.minSize = NSMakeSize(0, 0);
  logView.maxSize = NSMakeSize(1e7, 1e7);
  logView.verticallyResizable = YES;
  logView.horizontallyResizable = NO;
  logView.autoresizingMask = NSViewWidthSizable;
  logView.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
  logView.textColor = [NSColor textColor];
  logView.textContainer.containerSize = NSMakeSize(740, 1e7);
  [[logView textContainer] setWidthTracksTextView:YES];
  logScroll.documentView = logView;
  [lc addSubview:logScroll];

  osyn::Logger::instance().setSink([](const std::string& line) {
    if (!g_controller) return;
    NSString* ns = nsStr(line);
    if (ns) [g_controller appendLog:ns];
  });

  [self refreshLanIps:NO];
  [self refreshAllViews];

  [self appendLog:[NSString stringWithFormat:@"OpenSynergy 已就绪。配置文件：%@", [self defaultConfigPath]]];
  [self appendLog:[NSString stringWithFormat:@"本机局域网 IP：%@（请通过顶部菜单「连接配置」「主机管理」「帮助」进行设置与查看说明）",
                   allLanIps.empty() ? @"未检测到" : nsStr(allLanIps)]];

  statusTimer = [NSTimer scheduledTimerWithTimeInterval:0.5
                                                 target:self
                                               selector:@selector(updateStatusTick:)
                                               userInfo:nil
                                                repeats:YES];
  [self relayoutMain];
  [win center];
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

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
  (void)sender;
  return YES;
}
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
