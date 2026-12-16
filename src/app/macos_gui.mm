// OpenSynergy macOS GUI (AppKit, no external frameworks, MRC).
// Features: clear Server/Client workspaces, live LAN IP & Accessibility checks,
// interactive snapping layout canvas with quick placement, inline explanations, and Help window.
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
    // Leave visual room on the right for the empty-state guide ghost box when only host exists.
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

  // Rounded dark canvas background.
  NSBezierPath* outerClip = [NSBezierPath bezierPathWithRoundedRect:b xRadius:6 yRadius:6];
  [NSGraphicsContext saveGraphicsState];
  [outerClip addClip];

  [[NSColor colorWithCalibratedRed:0.12 green:0.14 blue:0.17 alpha:1.0] setFill];
  NSRectFill(b);

  // Subtle background reference grid so dragging feels anchored.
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

    // Ghost onboarding guide box when no client screen has been added yet.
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
      NSString* tip = @"在下方添加被控机\n可拖至主机左/右/上/下侧";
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

    // Highlight touching shared edges in bright green + crossing indicator badge.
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

        // Midpoint crossing icon badge.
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

  // Bottom built-in legend bar.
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

  // Outer crisp border.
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
  std::string primaryLanIp;
  std::string allLanIps;
  int localScreenW;
  int localScreenH;
  BOOL lastPermOk;

  NSWindow* mainWindow;
  NSWindow* helpWindow;
  FlippedView* rootView;

  // Header card
  NSBox* headerBox;
  NSTextField* statusDotLabel;
  NSTextField* statusLabel;
  NSTextField* ipInfoLabel;
  NSButton* copyIpButton;
  NSButton* refreshIpButton;
  NSTextField* permSummaryLabel;
  NSButton* startButton;
  NSButton* saveButton;
  NSButton* helpButton;

  // Accessibility warning banner (macOS)
  NSBox* permBannerBox;
  NSTextField* permBannerLabel;
  NSButton* permRequestBtn;
  NSButton* permSettingsBtn;

  // Section 1: Role & connection config
  NSBox* configBox;
  NSTextField* configTitleLabel;
  NSSegmentedControl* roleSegment;
  NSTextField* roleDescLabel;
  NSTextField* nameCaptionLabel;
  NSTextField* nameField;
  NSTextField* portLabel;
  NSTextField* portField;
  NSTextField* serverLabel;
  NSTextField* serverHostField;
  NSTextField* backendLabel;
  NSPopUpButton* backendPopup;

  // Section 2A: Server workspace
  NSBox* serverBox;
  NSTextField* serverTitleLabel;
  NSTextField* serverSummaryLabel;
  NSTextField* layoutHintLabel;
  LayoutView* layoutView;
  NSTextField* addClientLabel;
  NSTextField* newNameField;
  NSTextField* newIpField;
  NSButton* addButton;
  NSTextField* quickPlaceLabel;
  NSButton* placeLeftBtn;
  NSButton* placeRightBtn;
  NSButton* placeTopBtn;
  NSButton* placeBottomBtn;
  NSButton* removeButton;
  NSScrollView* tableScroll;
  NSTableView* tableView;

  // Section 2B: Client workspace
  NSBox* clientBox;
  NSTextField* clientTitleLabel;
  NSBox* clientInfoCard;
  NSTextField* clientTargetLabel;
  NSTextField* clientIdentityLabel;
  NSTextField* clientScreenLabel;
  NSTextField* clientConnLabel;
  NSScrollView* clientGuideScroll;
  NSTextView* clientGuideView;

  // Section 3: Runtime log
  NSBox* logBox;
  NSTextField* logTitleLabel;
  NSTextField* logHintLabel;
  NSButton* copyLogButton;
  NSButton* clearLogButton;
  NSScrollView* logScroll;
  NSTextView* logView;
}
- (void)appendLog:(NSString*)line;
- (void)layoutDidChange;
- (void)layoutSelectionChanged:(NSNumber*)indexNum;
- (void)refreshUIFromConfig;
- (void)applyUIToConfig;
- (void)updateRoleAndStateControls;
- (void)updateStatusTick:(NSTimer*)timer;
- (void)refreshLanIps:(BOOL)logResult;
- (void)updateClientSummaryCard;
- (void)updateServerActionButtons;
- (void)relayout;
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

- (void)refreshLanIps:(BOOL)logResult {
  auto ips = osyn::localIPv4Addresses();
  primaryLanIp = ips.empty() ? "" : ips[0];
  allLanIps.clear();
  for (size_t i = 0; i < ips.size(); ++i) {
    if (i) allLanIps += " / ";
    allLanIps += ips[i];
  }
  if (allLanIps.empty()) {
    ipInfoLabel.stringValue = @"本机局域网 IP：未检测到（请确认已连接局域网）";
    ipInfoLabel.toolTip = @"未检测到非回环 IPv4 局域网地址，请检查 Wi-Fi 或网线连接后点「刷新」。";
    copyIpButton.enabled = NO;
  } else {
    ipInfoLabel.stringValue = [NSString stringWithFormat:@"本机局域网 IP：%@", nsStr(allLanIps)];
    ipInfoLabel.toolTip = [NSString stringWithFormat:@"本机局域网 IP：%@\n主机模式下请将此 IP 填入被控机的「主机 IP」栏。", nsStr(allLanIps)];
    copyIpButton.enabled = YES;
  }
  if (logResult) {
    [self appendLog:[NSString stringWithFormat:@"已刷新本机局域网 IP：%@",
                     allLanIps.empty() ? @"未检测到" : nsStr(allLanIps)]];
  }
}

- (void)updatePermissionUI {
  BOOL realBackend = ([backendPopup indexOfSelectedItem] == 0);
  BOOL granted = [self checkAccessibilityGranted];
  BOOL showBanner = realBackend && !granted;
  if (granted) {
    permSummaryLabel.stringValue = @"辅助功能权限：已授权 ✓";
    permSummaryLabel.textColor = [NSColor systemGreenColor];
  } else if (!realBackend) {
    permSummaryLabel.stringValue = @"虚拟测试模式（免系统权限）";
    permSummaryLabel.textColor = [NSColor secondaryLabelColor];
  } else {
    permSummaryLabel.stringValue = @"辅助功能权限：未授权 ⚠";
    permSummaryLabel.textColor = [NSColor systemOrangeColor];
  }
  BOOL bannerChanged = (permBannerBox.hidden == showBanner);
  permBannerBox.hidden = !showBanner;
  lastPermOk = granted;
  if (bannerChanged) [self relayout];
}

- (void)updateServerSummary {
  size_t total = cfg.screens.size();
  size_t online = layoutView ? layoutView->connectedNames.size() : 0;
  NSString* focus = @"未启动";
  if (engine && cfg.role == osyn::Role::Server) {
    std::string act = engine->activeScreen();
    focus = act.empty() ? [NSString stringWithFormat:@"本机 (%@)", nsStr(cfg.name)] : nsStr(act);
  }
  serverSummaryLabel.stringValue = [NSString stringWithFormat:@"共 %zu 台屏幕 · 在线被控机 %zu 台 · 当前焦点：%@",
                                    total, online, focus];
}

- (void)updateServerActionButtons {
  BOOL isServer = (roleSegment.selectedSegment == 0);
  int sel = layoutView ? layoutView->selectedIndex : -1;
  BOOL validClientSelected = isServer && sel >= 0 && sel < int(cfg.screens.size()) &&
                             !cfg.screens[size_t(sel)].isHost;
  placeLeftBtn.enabled = validClientSelected;
  placeRightBtn.enabled = validClientSelected;
  placeTopBtn.enabled = validClientSelected;
  placeBottomBtn.enabled = validClientSelected;
  removeButton.enabled = validClientSelected;
}

- (void)updateClientSummaryCard {
  std::string host = trimNS(serverHostField.stringValue);
  if (host.empty()) host = "未填写";
  int port = [portField.stringValue intValue];
  if (port <= 0 || port > 65535) port = 24800;
  std::string myName = trimNS(nameField.stringValue);
  if (myName.empty()) myName = "MacPC";

  clientTargetLabel.stringValue = [NSString stringWithFormat:@"目标主机地址：%@ : %d", nsStr(host), port];
  clientIdentityLabel.stringValue = [NSString stringWithFormat:@"本机识别名称：%@（须与主机屏幕列表中填写的名称完全一致）",
                                     nsStr(myName)];
  clientScreenLabel.stringValue = [NSString stringWithFormat:@"本机屏幕分辨率：%d × %d（连接后自动上报给主机同步画布尺寸）",
                                   localScreenW, localScreenH];
  if (!engine || cfg.role != osyn::Role::Client) {
    clientConnLabel.stringValue = @"连接状态：未启动（请点击右上角「启动共享」连接主机）";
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

- (void)updateRoleAndStateControls {
  BOOL isClient = (roleSegment.selectedSegment == 1);
  BOOL running = (engine != nullptr);

  roleSegment.enabled = !running;
  nameField.enabled = !running;
  portField.enabled = !running;
  backendPopup.enabled = !running;
  serverHostField.enabled = (!running && isClient);
  serverHostField.placeholderString = isClient ? @"例如 192.168.1.20" : @"主机模式无需填写";
  serverLabel.textColor = isClient ? [NSColor labelColor] : [NSColor tertiaryLabelColor];

  if (running) {
    roleDescLabel.stringValue = nsUtf8(osyn::ui::kRoleRunningLockHint);
  } else {
    roleDescLabel.stringValue = isClient ? nsUtf8(osyn::ui::kRoleClientDesc)
                                         : nsUtf8(osyn::ui::kRoleServerDesc);
  }

  serverBox.hidden = isClient;
  clientBox.hidden = !isClient;

  if (isClient) {
    [self updateClientSummaryCard];
  } else {
    [self updateServerSummary];
    [self updateServerActionButtons];
  }
  [self updatePermissionUI];
}

- (void)layoutDidChange {
  if (engine && cfg.role == osyn::Role::Server) {
    engine->updateScreens(cfg.screens);
  }
  [tableView reloadData];
  if (layoutView->selectedIndex >= 0 && layoutView->selectedIndex < int(cfg.screens.size())) {
    [tableView selectRowIndexes:[NSIndexSet indexSetWithIndex:NSUInteger(layoutView->selectedIndex)]
           byExtendingSelection:NO];
  }
  [layoutView setNeedsDisplay:YES];
  [self updateServerSummary];
  [self updateServerActionButtons];
}

- (void)layoutSelectionChanged:(NSNumber*)indexNum {
  int idx = [indexNum intValue];
  if (idx >= 0 && idx < int(cfg.screens.size())) {
    [tableView selectRowIndexes:[NSIndexSet indexSetWithIndex:NSUInteger(idx)] byExtendingSelection:NO];
  } else {
    [tableView deselectAll:nil];
  }
  [self updateServerActionButtons];
}

- (void)refreshUIFromConfig {
  roleSegment.selectedSegment = (cfg.role == osyn::Role::Client ? 1 : 0);
  nameField.stringValue = nsStr(cfg.name);
  int displayPort = (cfg.role == osyn::Role::Client) ? cfg.serverPort : cfg.port;
  portField.stringValue = [NSString stringWithFormat:@"%d", displayPort];
  serverHostField.stringValue = nsStr(cfg.serverHost);
  [backendPopup selectItemAtIndex:(cfg.backend == osyn::Backend::Null ? 1 : 0)];
  [self updateRoleAndStateControls];
  [tableView reloadData];
  [layoutView setNeedsDisplay:YES];
}

- (void)applyUIToConfig {
  cfg.role = (roleSegment.selectedSegment == 1) ? osyn::Role::Client : osyn::Role::Server;
  cfg.name = trimNS(nameField.stringValue);
  if (cfg.name.empty()) {
    cfg.name = "MacPC";
    nameField.stringValue = @"MacPC";
  }
  cfg.port = [portField.stringValue intValue];
  if (cfg.port <= 0 || cfg.port > 65535) {
    cfg.port = 24800;
    portField.stringValue = @"24800";
  }
  cfg.serverPort = cfg.port;
  cfg.serverHost = trimNS(serverHostField.stringValue);
  if (cfg.serverHost.empty()) cfg.serverHost = "127.0.0.1";
  cfg.backend = ([backendPopup indexOfSelectedItem] == 1) ? osyn::Backend::Null : osyn::Backend::Real;
  if (osyn::ScreenRect* h = cfg.hostScreen()) h->name = cfg.name;
}

- (void)controlTextDidChange:(NSNotification*)note {
  id obj = note.object;
  if (obj == nameField && !engine) {
    std::string nm = trimNS(nameField.stringValue);
    if (!nm.empty()) {
      cfg.name = nm;
      if (osyn::ScreenRect* h = cfg.hostScreen()) h->name = nm;
      [tableView reloadData];
      [layoutView setNeedsDisplay:YES];
      [self updateServerSummary];
    }
    [self updateClientSummaryCard];
  } else if (obj == serverHostField || obj == portField) {
    [self updateClientSummaryCard];
  }
}

- (void)roleChanged:(id)sender {
  (void)sender;
  [self updateRoleAndStateControls];
  [self relayout];
}

- (void)backendChanged:(id)sender {
  (void)sender;
  [self updatePermissionUI];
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
    bool changed = (connSet != layoutView->connectedNames) || (act != layoutView->activeScreenName);
    layoutView->connectedNames = std::move(connSet);
    layoutView->activeScreenName = act;
    layoutView->engineRunning = YES;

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
    if (cfg.backend == osyn::Backend::Real && !engine->captureActive()) {
      [self setStatusDotColor:[NSColor systemRedColor]
                         text:@"主机运行异常：未获得辅助功能权限（请授权后重启软件）"];
    } else {
      NSString* activeDesc = act.empty() ? @"本机" : nsStr(act);
      [self setStatusDotColor:[NSColor systemGreenColor]
                         text:[NSString stringWithFormat:@"主机运行中 · 端口 %d · 已连接 %zu 台 · 当前控制：%@",
                               engine->boundPort(), clients.size(), activeDesc]];
    }
    [self updateServerSummary];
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
    [self updateClientSummaryCard];
  }
}

- (void)startStop:(id)sender {
  (void)sender;
  if (engine) {
    engine->stop();
    delete engine;
    engine = nullptr;
    layoutView->connectedNames.clear();
    layoutView->activeScreenName.clear();
    layoutView->engineRunning = NO;
    [tableView reloadData];
    [layoutView setNeedsDisplay:YES];
    startButton.title = @"启动共享";
    if (@available(macOS 11.0, *)) startButton.bezelColor = [NSColor controlAccentColor];
    [self setStatusDotColor:[NSColor tertiaryLabelColor] text:@"未启动（点击右侧「启动共享」开始运行）"];
    [self updateRoleAndStateControls];
    [self appendLog:@"已停止键鼠共享服务。"];
    return;
  }

  [self applyUIToConfig];
  if (cfg.role == osyn::Role::Client && (cfg.serverHost.empty() || cfg.serverHost == "0.0.0.0")) {
    [self appendLog:@"启动失败：请先填写有效的主机局域网 IP。"];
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
    [self updateRoleAndStateControls];
    return;
  }

  cfg.screens = engine->screensSnapshot();
  layoutView->engineRunning = YES;
  [tableView reloadData];
  [layoutView setNeedsDisplay:YES];
  startButton.title = @"停止共享";
  if (@available(macOS 11.0, *)) startButton.bezelColor = [NSColor systemRedColor];
  [self updateRoleAndStateControls];
  [self updateStatusTick:nil];
}

- (void)addClient:(id)sender {
  (void)sender;
  std::string n = trimNS(newNameField.stringValue);
  std::string ip = trimNS(newIpField.stringValue);
  if (n.empty()) {
    [self appendLog:@"添加被控机失败：请先输入被控机的名称（须与被控机端的「本机名称」一致）。"];
    return;
  }
  [self applyUIToConfig];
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
      layoutView->selectedIndex = int(i);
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
  layoutView->selectedIndex = int(newIdx);
  newNameField.stringValue = @"";
  newIpField.stringValue = @"";
  [self layoutDidChange];
  [self appendLog:[NSString stringWithFormat:@"已添加被控机「%@」，可在画布中拖动或使用快捷按钮调整其位置。", nsStr(n)]];
}

- (void)placeSelectedClient:(osyn::Direction)dir {
  int sel = layoutView ? layoutView->selectedIndex : -1;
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

- (void)removeClient:(id)sender {
  (void)sender;
  NSInteger row = [tableView selectedRow];
  if (row < 0 && layoutView) row = layoutView->selectedIndex;
  if (row < 0 || row >= (NSInteger)cfg.screens.size()) return;
  if (cfg.screens[size_t(row)].isHost) {
    [self appendLog:@"无法删除本机（主机）屏幕。"];
    return;
  }
  std::string removedName = cfg.screens[size_t(row)].name;
  cfg.screens.erase(cfg.screens.begin() + row);
  layoutView->selectedIndex = -1;
  [self layoutDidChange];
  [self appendLog:[NSString stringWithFormat:@"已移除被控机「%@」。", nsStr(removedName)]];
}

- (void)saveConfigAction:(id)sender {
  (void)sender;
  [self applyUIToConfig];
  std::string err;
  NSString* path = [self defaultConfigPath];
  if (osyn::saveConfig([path UTF8String], cfg, err)) {
    [self appendLog:[NSString stringWithFormat:@"配置已保存到：%@", path]];
    saveButton.title = @"已保存 ✓";
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(1.4 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
      self->saveButton.title = @"保存配置";
    });
  } else {
    [self appendLog:[NSString stringWithFormat:@"保存配置失败：%@", nsStr(err)]];
  }
}

- (void)copyIpAction:(id)sender {
  (void)sender;
  if (primaryLanIp.empty()) return;
  NSPasteboard* pb = [NSPasteboard generalPasteboard];
  [pb clearContents];
  [pb setString:nsStr(primaryLanIp) forType:NSPasteboardTypeString];
  [self appendLog:[NSString stringWithFormat:@"已复制本机局域网 IP：%@", nsStr(primaryLanIp)]];
  copyIpButton.title = @"已复制 ✓";
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(1.4 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
    self->copyIpButton.title = @"复制 IP";
  });
}

- (void)refreshIpAction:(id)sender {
  (void)sender;
  [self refreshLanIps:YES];
}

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
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(1.4 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
    self->copyLogButton.title = @"复制日志";
  });
}

- (void)clearLogAction:(id)sender {
  (void)sender;
  if (logView) [logView setString:@""];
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
    NSString* fullText = [NSString stringWithFormat:@"%@\n\n当前配置文件路径：%@",
                          nsUtf8(osyn::ui::kFullHelpBody), [self defaultConfigPath]];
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

// ---- TableView DataSource / Delegate ----
- (NSInteger)numberOfRowsInTableView:(NSTableView*)tv {
  (void)tv;
  return (NSInteger)cfg.screens.size();
}

- (id)tableView:(NSTableView*)tv objectValueForTableColumn:(NSTableColumn*)col row:(NSInteger)row {
  (void)tv;
  if (row < 0 || row >= (NSInteger)cfg.screens.size()) return @"";
  auto& s = cfg.screens[size_t(row)];
  bool online = !s.isHost && layoutView && layoutView->connectedNames.count(s.name) != 0;
  bool isActive = engine && cfg.role == osyn::Role::Server &&
                  ((s.isHost && layoutView->activeScreenName.empty()) ||
                   (!s.isHost && layoutView->activeScreenName == s.name));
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
  if (layoutView) {
    layoutView->selectedIndex = (row >= 0 && row < (NSInteger)cfg.screens.size()) ? int(row) : -1;
    [layoutView setNeedsDisplay:YES];
  }
  [self updateServerActionButtons];
}

// ---- Helpers ----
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

- (void)setupMenus {
  NSMenu* mainMenu = [[[NSMenu alloc] initWithTitle:@""] autorelease];
  NSMenuItem* appItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:appItem];
  NSMenu* appMenu = [[[NSMenu alloc] initWithTitle:@"OpenSynergy"] autorelease];
  [appMenu addItemWithTitle:@"使用说明与功能介绍" action:@selector(showHelpAction:) keyEquivalent:@"?"];
  [appMenu addItem:[NSMenuItem separatorItem]];
  [appMenu addItemWithTitle:@"退出 OpenSynergy" action:@selector(terminate:) keyEquivalent:@"q"];
  appItem.submenu = appMenu;

  NSMenuItem* editItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:editItem];
  NSMenu* editMenu = [[[NSMenu alloc] initWithTitle:@"编辑"] autorelease];
  [editMenu addItemWithTitle:@"剪切" action:@selector(cut:) keyEquivalent:@"x"];
  [editMenu addItemWithTitle:@"复制" action:@selector(copy:) keyEquivalent:@"c"];
  [editMenu addItemWithTitle:@"粘贴" action:@selector(paste:) keyEquivalent:@"v"];
  [editMenu addItemWithTitle:@"全选" action:@selector(selectAll:) keyEquivalent:@"a"];
  editItem.submenu = editMenu;
  [NSApp setMainMenu:mainMenu];
}

- (void)relayout {
  if (!mainWindow || !rootView) return;
  NSRect cb = mainWindow.contentView.bounds;
  rootView.frame = cb;
  double W = cb.size.width;
  double H = cb.size.height;
  double pad = 14.0;
  double cw = W - pad * 2;
  double y = pad;

  // 1. Header box
  double headerH = 66.0;
  headerBox.frame = NSMakeRect(pad, y, cw, headerH);
  {
    double bw = cw;
    double btnH = 28.0;
    double helpW = 86.0, saveW = 86.0, startW = 104.0;
    double bx = bw - 12.0 - helpW;
    helpButton.frame = NSMakeRect(bx, (headerH - btnH) * 0.5, helpW, btnH);
    bx -= 8.0 + saveW;
    saveButton.frame = NSMakeRect(bx, (headerH - btnH) * 0.5, saveW, btnH);
    bx -= 8.0 + startW;
    startButton.frame = NSMakeRect(bx, (headerH - btnH) * 0.5, startW, btnH);

    double leftMaxW = std::max(180.0, bx - 14.0);
    statusDotLabel.frame = NSMakeRect(12, 11, 16, 20);
    statusLabel.frame = NSMakeRect(28, 11, leftMaxW - 16, 20);

    double copyW = 72.0, refW = 54.0, permW = 160.0;
    double ipW = std::max(150.0, leftMaxW - 14.0 - copyW - refW - permW - 20.0);
    ipInfoLabel.frame = NSMakeRect(14, 38, ipW, 18);
    copyIpButton.frame = NSMakeRect(14 + ipW + 4, 34, copyW, 23);
    refreshIpButton.frame = NSMakeRect(14 + ipW + 4 + copyW + 4, 34, refW, 23);
    permSummaryLabel.frame = NSMakeRect(14 + ipW + 4 + copyW + 4 + refW + 8, 38, permW, 18);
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

  // 3. Config box
  double cfgH = 110.0;
  configBox.frame = NSMakeRect(pad, y, cw, cfgH);
  {
    double bw = cw;
    configTitleLabel.frame = NSMakeRect(12, 11, 145, 20);
    roleSegment.frame = NSMakeRect(156, 8, std::min(430.0, bw - 168), 25);
    roleDescLabel.frame = NSMakeRect(12, 40, bw - 24, 22);

    double rowY = 72.0;
    double x = 12.0;
    nameCaptionLabel.frame = NSMakeRect(x, rowY + 3, 58, 18); x += 60;
    nameField.frame = NSMakeRect(x, rowY, 140, 24); x += 150;
    portLabel.frame = NSMakeRect(x, rowY + 3, 34, 18); x += 36;
    portField.frame = NSMakeRect(x, rowY, 66, 24); x += 76;
    serverLabel.frame = NSMakeRect(x, rowY + 3, 50, 18); x += 52;
    double backendLabelW = 58.0, backendPopW = 152.0;
    double serverW = std::max(115.0, bw - x - backendLabelW - backendPopW - 24.0);
    serverHostField.frame = NSMakeRect(x, rowY, serverW, 24); x += serverW + 10;
    backendLabel.frame = NSMakeRect(x, rowY + 3, backendLabelW, 18); x += backendLabelW + 2;
    backendPopup.frame = NSMakeRect(x, rowY - 1, backendPopW, 26);
  }
  y += cfgH + 10.0;

  // 4 & 5. Split remaining height between Workspace (Section 2) and Log (Section 3)
  double remH = std::max(260.0, H - y - pad - 10.0);
  double logH = std::max(124.0, std::min(190.0, remH * 0.28));
  double workH = std::max(200.0, remH - logH);

  // Server workspace layout
  serverBox.frame = NSMakeRect(pad, y, cw, workH);
  {
    double bw = cw;
    double sy = 10.0;
    serverTitleLabel.frame = NSMakeRect(12, sy, 210, 20);
    serverSummaryLabel.frame = NSMakeRect(224, sy + 1, std::max(140.0, bw - 236), 18);
    sy += 23.0;
    layoutHintLabel.frame = NSMakeRect(12, sy, bw - 24, 18);
    sy += 22.0;

    double controlsH = 66.0;  // 2 compact toolbars below canvas
    double innerRem = std::max(140.0, workH - sy - controlsH - 22.0);
    double canvasH = std::max(125.0, innerRem * 0.62);

    layoutView.frame = NSMakeRect(12, sy, bw - 24, canvasH);
    sy += canvasH + 8.0;

    // Toolbar row 1: add client
    addClientLabel.frame = NSMakeRect(12, sy + 3, 80, 18);
    double addW = 96.0;
    double fieldsAvail = std::max(180.0, bw - 12 - 80 - 12 - addW - 16);
    double nameW = fieldsAvail * 0.54;
    double ipW = fieldsAvail - nameW - 8;
    newNameField.frame = NSMakeRect(94, sy, nameW, 24);
    newIpField.frame = NSMakeRect(94 + nameW + 8, sy, ipW, 24);
    addButton.frame = NSMakeRect(bw - 12 - addW, sy - 1, addW, 26);
    sy += 30.0;

    // Toolbar row 2: quick placement + remove
    quickPlaceLabel.frame = NSMakeRect(12, sy + 4, 118, 18);
    double qx = 132.0;
    double qBtnW = 90.0;
    placeLeftBtn.frame = NSMakeRect(qx, sy, qBtnW, 24); qx += qBtnW + 6;
    placeRightBtn.frame = NSMakeRect(qx, sy, qBtnW, 24); qx += qBtnW + 6;
    placeTopBtn.frame = NSMakeRect(qx, sy, qBtnW, 24); qx += qBtnW + 6;
    placeBottomBtn.frame = NSMakeRect(qx, sy, qBtnW, 24);
    double rmW = 116.0;
    removeButton.frame = NSMakeRect(bw - 12 - rmW, sy, rmW, 24);
    sy += 32.0;

    tableScroll.frame = NSMakeRect(12, sy, bw - 24, std::max(60.0, workH - sy - 10.0));
  }

  // Client workspace layout
  clientBox.frame = NSMakeRect(pad, y, cw, workH);
  {
    double bw = cw;
    double cy = 10.0;
    clientTitleLabel.frame = NSMakeRect(12, cy, bw - 24, 20);
    cy += 26.0;
    double cardH = 106.0;
    clientInfoCard.frame = NSMakeRect(12, cy, bw - 24, cardH);
    double cbw = bw - 24;
    clientTargetLabel.frame = NSMakeRect(12, 10, cbw - 24, 18);
    clientIdentityLabel.frame = NSMakeRect(12, 33, cbw - 24, 18);
    clientScreenLabel.frame = NSMakeRect(12, 56, cbw - 24, 18);
    clientConnLabel.frame = NSMakeRect(12, 79, cbw - 24, 18);
    cy += cardH + 10.0;
    clientGuideScroll.frame = NSMakeRect(12, cy, bw - 24, std::max(80.0, workH - cy - 12.0));
    NSSize gsz = clientGuideScroll.contentSize;
    [clientGuideView setFrameSize:NSMakeSize(gsz.width, std::max(gsz.height, clientGuideView.frame.size.height))];
  }

  y += workH + 10.0;

  // 5. Log box
  logBox.frame = NSMakeRect(pad, y, cw, logH);
  {
    double bw = cw;
    logTitleLabel.frame = NSMakeRect(12, 8, 92, 19);
    logHintLabel.frame = NSMakeRect(102, 9, std::max(100.0, bw - 280), 17);
    double clrW = 76.0, cpW = 76.0;
    clearLogButton.frame = NSMakeRect(bw - 12 - clrW, 5, clrW, 23);
    copyLogButton.frame = NSMakeRect(bw - 12 - clrW - 6 - cpW, 5, cpW, 23);
    logScroll.frame = NSMakeRect(12, 32, bw - 24, std::max(50.0, logH - 42.0));
    NSSize lsz = logScroll.contentSize;
    [logView setFrameSize:NSMakeSize(lsz.width, std::max(lsz.height, logView.frame.size.height))];
  }

  [layoutView setNeedsDisplay:YES];
}

- (void)windowDidResize:(NSNotification*)n { (void)n; [self relayout]; }

- (void)applicationDidFinishLaunching:(NSNotification*)n {
  (void)n;
  engine = nullptr;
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

  NSWindow* win = [[NSWindow alloc] initWithContentRect:NSMakeRect(110, 80, 940, 740)
      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
      backing:NSBackingStoreBuffered defer:NO];
  win.title = @"OpenSynergy — 跨系统键鼠共享";
  win.minSize = NSMakeSize(820, 650);
  mainWindow = win;
  win.delegate = self;

  rootView = [[[FlippedView alloc] initWithFrame:win.contentView.bounds] autorelease];
  win.contentView = rootView;

  NSFont* bold13 = [NSFont boldSystemFontOfSize:13];
  NSFont* bold12 = [NSFont boldSystemFontOfSize:12.5];
  NSFont* reg12 = [NSFont systemFontOfSize:12];
  NSFont* small11 = [NSFont systemFontOfSize:11.5];

  // ---- Header Box ----
  headerBox = [self mkCardBox];
  [rootView addSubview:headerBox];
  NSView* hc = headerBox.contentView;
  statusDotLabel = [self mkLabel:@"●" font:[NSFont boldSystemFontOfSize:14] color:[NSColor tertiaryLabelColor]];
  [hc addSubview:statusDotLabel];
  statusLabel = [self mkLabel:@"未启动（点击右侧「启动共享」开始运行）" font:bold13 color:[NSColor labelColor]];
  [hc addSubview:statusLabel];
  ipInfoLabel = [self mkLabel:@"本机局域网 IP：检测中..." font:small11 color:[NSColor secondaryLabelColor]];
  [hc addSubview:ipInfoLabel];
  copyIpButton = [self mkButton:@"复制 IP" action:@selector(copyIpAction:) tooltip:osyn::ui::kTooltipCopyIp];
  copyIpButton.controlSize = NSControlSizeSmall;
  [hc addSubview:copyIpButton];
  refreshIpButton = [self mkButton:@"刷新" action:@selector(refreshIpAction:) tooltip:"重新检测本机局域网 IP 地址"];
  refreshIpButton.controlSize = NSControlSizeSmall;
  [hc addSubview:refreshIpButton];
  permSummaryLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  permSummaryLabel.alignment = NSTextAlignmentRight;
  [hc addSubview:permSummaryLabel];

  startButton = [self mkButton:@"启动共享" action:@selector(startStop:) tooltip:"启动或停止 OpenSynergy 键鼠共享服务"];
  if (@available(macOS 11.0, *)) startButton.bezelColor = [NSColor controlAccentColor];
  [hc addSubview:startButton];
  saveButton = [self mkButton:@"保存配置" action:@selector(saveConfigAction:) tooltip:osyn::ui::kTooltipSaveConfig];
  [hc addSubview:saveButton];
  helpButton = [self mkButton:@"使用说明" action:@selector(showHelpAction:) tooltip:"查看完整的配置步骤、功能详解与常见问题排查"];
  [hc addSubview:helpButton];

  // ---- macOS Permission Warning Banner ----
  permBannerBox = [self mkCardBox];
  permBannerBox.fillColor = [NSColor colorWithCalibratedRed:0.96 green:0.58 blue:0.10 alpha:0.14];
  permBannerBox.borderColor = [NSColor systemOrangeColor];
  [rootView addSubview:permBannerBox];
  NSView* pc = permBannerBox.contentView;
  permBannerLabel = [self mkLabel:@"⚠ 未获得「辅助功能」权限（主机捕获与被控机注入均必需）；勾选后请退出并重启应用。"
                             font:[NSFont systemFontOfSize:12 weight:NSFontWeightMedium]
                            color:[NSColor labelColor]];
  [pc addSubview:permBannerLabel];
  permRequestBtn = [self mkButton:@"请求授权" action:@selector(requestPermAction:) tooltip:"触发 macOS 辅助功能权限请求弹窗"];
  [pc addSubview:permRequestBtn];
  permSettingsBtn = [self mkButton:@"打开系统设置" action:@selector(openPermSettingsAction:) tooltip:"直接打开「系统设置 → 隐私与安全性 → 辅助功能」"];
  [pc addSubview:permSettingsBtn];

  // ---- Section 1: Role & Connection Config ----
  configBox = [self mkCardBox];
  [rootView addSubview:configBox];
  NSView* cc = configBox.contentView;
  configTitleLabel = [self mkLabel:@"① 角色与连接配置" font:bold13 color:[NSColor labelColor]];
  [cc addSubview:configTitleLabel];
  roleSegment = [NSSegmentedControl segmentedControlWithLabels:@[@"主机 (Server) · 接物理键鼠", @"被控机 (Client) · 接收控制"]
                                                  trackingMode:NSSegmentSwitchTrackingSelectOne
                                                        target:self
                                                        action:@selector(roleChanged:)];
  roleSegment.toolTip = nsUtf8(osyn::ui::kTooltipRole);
  [cc addSubview:roleSegment];
  roleDescLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  [cc addSubview:roleDescLabel];

  nameCaptionLabel = [self mkLabel:@"本机名称" font:reg12 color:[NSColor labelColor]];
  [cc addSubview:nameCaptionLabel];
  nameField = [self mkInput:@"" placeholder:@"例如 MacPC" tooltip:osyn::ui::kTooltipName];
  [cc addSubview:nameField];

  portLabel = [self mkLabel:@"端口" font:reg12 color:[NSColor labelColor]];
  [cc addSubview:portLabel];
  portField = [self mkInput:@"24800" placeholder:@"24800" tooltip:osyn::ui::kTooltipPort];
  [cc addSubview:portField];

  serverLabel = [self mkLabel:@"主机 IP" font:reg12 color:[NSColor labelColor]];
  [cc addSubview:serverLabel];
  serverHostField = [self mkInput:@"127.0.0.1" placeholder:@"例如 192.168.1.20" tooltip:osyn::ui::kTooltipServerHost];
  [cc addSubview:serverHostField];

  backendLabel = [self mkLabel:@"输入后端" font:reg12 color:[NSColor labelColor]];
  [cc addSubview:backendLabel];
  backendPopup = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
  [backendPopup addItemsWithTitles:@[@"真实键鼠 (默认)", @"虚拟测试 (Null)"]];
  backendPopup.target = self;
  backendPopup.action = @selector(backendChanged:);
  backendPopup.toolTip = nsUtf8(osyn::ui::kTooltipBackend);
  [cc addSubview:backendPopup];

  // ---- Section 2A: Server Workspace ----
  serverBox = [self mkCardBox];
  [rootView addSubview:serverBox];
  NSView* sc = serverBox.contentView;
  serverTitleLabel = [self mkLabel:@"② 屏幕布局与被控机管理" font:bold13 color:[NSColor labelColor]];
  [sc addSubview:serverTitleLabel];
  serverSummaryLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  serverSummaryLabel.alignment = NSTextAlignmentRight;
  [sc addSubview:serverSummaryLabel];
  layoutHintLabel = [self mkLabel:nsUtf8(osyn::ui::kServerLayoutHint) font:small11 color:[NSColor secondaryLabelColor]];
  [sc addSubview:layoutHintLabel];

  layoutView = [[[LayoutView alloc] initWithFrame:NSZeroRect] autorelease];
  layoutView->screensPtr = &cfg.screens;
  layoutView->controller = self;
  layoutView.toolTip = nsUtf8(osyn::ui::kTooltipLayoutCanvas);
  [layoutView setAccessibilityElement:YES];
  [layoutView setAccessibilityLabel:@"屏幕布局画布"];
  [layoutView setAccessibilityRole:NSAccessibilityGroupRole];
  [sc addSubview:layoutView];

  addClientLabel = [self mkLabel:@"添加被控机：" font:reg12 color:[NSColor labelColor]];
  [sc addSubview:addClientLabel];
  newNameField = [self mkInput:@"" placeholder:@"被控机名称（须与被控机端「本机名称」完全一致，如 WinPC）"
                       tooltip:"输入被控机窗口中的「本机名称」（区分大小写），按回车或点击右侧按钮添加"];
  newNameField.target = self;
  newNameField.action = @selector(addClient:);
  [sc addSubview:newNameField];
  newIpField = [self mkInput:@"" placeholder:@"备注 / IP（可选，仅用于记录）"
                     tooltip:"可选备注信息（例如被控机 IP 或设备位置）；实际连接以「屏幕名称」匹配"];
  newIpField.target = self;
  newIpField.action = @selector(addClient:);
  [sc addSubview:newIpField];
  addButton = [self mkButton:@"添加 / 更新" action:@selector(addClient:) tooltip:"添加新的被控机屏幕，或更新同名被控机的备注"];
  [sc addSubview:addButton];

  quickPlaceLabel = [self mkLabel:@"选中屏幕快捷定位：" font:small11 color:[NSColor secondaryLabelColor]];
  [sc addSubview:quickPlaceLabel];
  placeLeftBtn = [self mkButton:@"← 放主机左" action:@selector(placeLeft:) tooltip:osyn::ui::kTooltipQuickPlace];
  placeLeftBtn.controlSize = NSControlSizeSmall;
  [sc addSubview:placeLeftBtn];
  placeRightBtn = [self mkButton:@"→ 放主机右" action:@selector(placeRight:) tooltip:osyn::ui::kTooltipQuickPlace];
  placeRightBtn.controlSize = NSControlSizeSmall;
  [sc addSubview:placeRightBtn];
  placeTopBtn = [self mkButton:@"↑ 放主机上" action:@selector(placeTop:) tooltip:osyn::ui::kTooltipQuickPlace];
  placeTopBtn.controlSize = NSControlSizeSmall;
  [sc addSubview:placeTopBtn];
  placeBottomBtn = [self mkButton:@"↓ 放主机下" action:@selector(placeBottom:) tooltip:osyn::ui::kTooltipQuickPlace];
  placeBottomBtn.controlSize = NSControlSizeSmall;
  [sc addSubview:placeBottomBtn];
  removeButton = [self mkButton:@"删除选中被控机" action:@selector(removeClient:) tooltip:"从屏幕列表中删除当前选中的被控机（主机屏幕不可删除）"];
  removeButton.controlSize = NSControlSizeSmall;
  [sc addSubview:removeButton];

  tableView = [[[NSTableView alloc] initWithFrame:NSMakeRect(0, 0, 760, 120)] autorelease];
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
  [sc addSubview:tableScroll];

  // ---- Section 2B: Client Workspace ----
  clientBox = [self mkCardBox];
  [rootView addSubview:clientBox];
  NSView* clc = clientBox.contentView;
  clientTitleLabel = [self mkLabel:@"② 被控机状态与操作指南" font:bold13 color:[NSColor labelColor]];
  [clc addSubview:clientTitleLabel];

  clientInfoCard = [self mkCardBox];
  clientInfoCard.fillColor = [NSColor windowBackgroundColor];
  [clc addSubview:clientInfoCard];
  NSView* cic = clientInfoCard.contentView;
  clientTargetLabel = [self mkLabel:@"" font:bold12 color:[NSColor labelColor]];
  [cic addSubview:clientTargetLabel];
  clientIdentityLabel = [self mkLabel:@"" font:reg12 color:[NSColor labelColor]];
  [cic addSubview:clientIdentityLabel];
  clientScreenLabel = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [cic addSubview:clientScreenLabel];
  clientConnLabel = [self mkLabel:@"" font:bold12 color:[NSColor secondaryLabelColor]];
  [cic addSubview:clientConnLabel];

  clientGuideScroll = [[[NSScrollView alloc] initWithFrame:NSZeroRect] autorelease];
  clientGuideScroll.hasVerticalScroller = YES;
  clientGuideScroll.autohidesScrollers = YES;
  clientGuideScroll.borderType = NSBezelBorder;
  clientGuideView = [[[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 760, 180)] autorelease];
  clientGuideView.editable = NO;
  clientGuideView.selectable = YES;
  clientGuideView.minSize = NSMakeSize(0, 0);
  clientGuideView.maxSize = NSMakeSize(1e7, 1e7);
  clientGuideView.verticallyResizable = YES;
  clientGuideView.horizontallyResizable = NO;
  clientGuideView.autoresizingMask = NSViewWidthSizable;
  clientGuideView.drawsBackground = YES;
  clientGuideView.backgroundColor = [NSColor textBackgroundColor];
  clientGuideView.textContainerInset = NSMakeSize(10, 10);
  clientGuideView.textContainer.containerSize = NSMakeSize(740, 1e7);
  [[clientGuideView textContainer] setWidthTracksTextView:YES];
  {
    NSMutableParagraphStyle* ps = [[[NSMutableParagraphStyle alloc] init] autorelease];
    ps.lineSpacing = 3.5;
    NSDictionary* gAttrs = @{
      NSFontAttributeName: [NSFont systemFontOfSize:12.5],
      NSForegroundColorAttributeName: [NSColor labelColor],
      NSParagraphStyleAttributeName: ps
    };
    NSString* guide = [NSString stringWithFormat:@"%@\n• macOS 特别提示：作为被控机注入键鼠事件同样需要授予「辅助功能」权限；锁屏或登录界面下系统会阻止远程输入。",
                       nsUtf8(osyn::ui::kClientGuideSteps)];
    [clientGuideView.textStorage setAttributedString:[[[NSAttributedString alloc] initWithString:guide attributes:gAttrs] autorelease]];
  }
  clientGuideScroll.documentView = clientGuideView;
  [clc addSubview:clientGuideScroll];

  // ---- Section 3: Runtime Log ----
  logBox = [self mkCardBox];
  [rootView addSubview:logBox];
  NSView* lc = logBox.contentView;
  logTitleLabel = [self mkLabel:@"③ 运行日志" font:bold12 color:[NSColor labelColor]];
  [lc addSubview:logTitleLabel];
  logHintLabel = [self mkLabel:@"记录连接握手、跨屏切换与异常排查信息" font:small11 color:[NSColor secondaryLabelColor]];
  [lc addSubview:logHintLabel];
  copyLogButton = [self mkButton:@"复制日志" action:@selector(copyLogAction:) tooltip:"复制全部运行日志到剪贴板，方便排查问题"];
  copyLogButton.controlSize = NSControlSizeSmall;
  [lc addSubview:copyLogButton];
  clearLogButton = [self mkButton:@"清空日志" action:@selector(clearLogAction:) tooltip:"清空当前显示的日志内容"];
  clearLogButton.controlSize = NSControlSizeSmall;
  [lc addSubview:clearLogButton];

  logScroll = [[[NSScrollView alloc] initWithFrame:NSZeroRect] autorelease];
  logScroll.hasVerticalScroller = YES;
  logScroll.autohidesScrollers = YES;
  logScroll.borderType = NSBezelBorder;
  logView = [[[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 760, 120)] autorelease];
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
  [self refreshUIFromConfig];

  [self appendLog:[NSString stringWithFormat:@"OpenSynergy 已就绪。配置文件：%@", [self defaultConfigPath]]];
  [self appendLog:[NSString stringWithFormat:@"本机局域网 IP：%@（悬停各控件或点击右上角「使用说明」可查看详细功能说明）",
                   allLanIps.empty() ? @"未检测到" : nsStr(allLanIps)]];

  statusTimer = [NSTimer scheduledTimerWithTimeInterval:0.5
                                                 target:self
                                               selector:@selector(updateStatusTick:)
                                               userInfo:nil
                                                repeats:YES];
  [self relayout];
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
