// OpenSynergy macOS GUI (AppKit, no external frameworks, MRC).
// Features:
// - Menu bar NSStatusItem (tray) + close-to-tray + launch-at-login + auto-start
// - Bilingual zh-CN / en-US UI via shared I18n & GuiModel
// - E2E Noise_XX encryption fingerprint & PIN pairing + one-click client approval banner
// - LAN Auto-Discovery browser in Config window
// - Per-client Ctrl<->Cmd swap, scroll inversion, cursor speed scale
// - Anti-accident dead corners / edge delay / require-mod / double-tap & hotkeys
// - Streaming clipboard progress/cancel, per-type filters, lazy pull, log export
// - Multi-monitor visualization inside LayoutView
#import <Cocoa/Cocoa.h>
#import <ApplicationServices/ApplicationServices.h>
#include "Config.h"
#include "Discovery.h"
#include "Engine.h"
#include "GuiHelpText.h"
#include "GuiModel.h"
#include "I18n.h"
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

using osyn::i18n::tr;

static NSString* nsUtf8(const char* s) {
  if (!s) return @"";
  NSString* r = [NSString stringWithUTF8String:s];
  return r ? r : @"";
}

static NSString* nsTr(const char* zh, const char* en) {
  return nsUtf8(tr(zh, en));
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
  std::string activeScreenName;
  BOOL engineRunning;
  int selectedIndex;
  int draggingIndex;
  NSPoint lastPoint;
  osyn::ui::CanvasTransform dragTf;
  id controller;
}
@end

@implementation LayoutView
- (instancetype)initWithFrame:(NSRect)f {
  self = [super initWithFrame:f];
  selectedIndex = -1;
  draggingIndex = -1;
  engineRunning = NO;
  return self;
}
- (BOOL)isFlipped { return YES; }
- (double)legendHeight { return 24.0; }

- (osyn::ui::CanvasTransform)currentTransform {
  NSRect b = [self bounds];
  double availH = std::max(20.0, b.size.height - [self legendHeight]);
  std::vector<osyn::ScreenRect> empty;
  return osyn::ui::computeCanvasTransform(screensPtr ? *screensPtr : empty, b.size.width, availH, 14.0);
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
    osyn::ui::CanvasTransform tf = (draggingIndex >= 0 && dragTf.scale > 0) ? dragTf : [self currentTransform];
    const double pad = 14.0;
    const double scale = tf.scale;
    const int ox = tf.ox, oy = tf.oy;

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
      NSString* tip = nsTr("在「控制机器列表」中添加被控机\n可拖至主机左/右/上/下侧",
                           "Add clients in Controlled Machines\nor approve incoming clients");
      NSSize tsz = [tip sizeWithAttributes:gAttrs];
      NSRect trRect = NSMakeRect(ghost.origin.x + 6,
                                 ghost.origin.y + std::max(4.0, (ghost.size.height - tsz.height) * 0.5),
                                 std::max(10.0, ghost.size.width - 12), tsz.height + 4);
      [tip drawInRect:trRect withAttributes:gAttrs];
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

      // Draw multi-monitor sub-screen dividers when machine reports >1 monitor (P2).
      if (s.monitors.size() > 1) {
        int minMx = s.monitors[0].x, minMy = s.monitors[0].y;
        for (const auto& m : s.monitors) {
          minMx = std::min(minMx, m.x);
          minMy = std::min(minMy, m.y);
        }
        [[NSColor colorWithCalibratedWhite:1.0 alpha:0.25] setStroke];
        for (const auto& m : s.monitors) {
          NSRect mr = NSMakeRect(r.origin.x + (m.x - minMx) * scale,
                                 r.origin.y + (m.y - minMy) * scale,
                                 m.w * scale, m.h * scale);
          NSBezierPath* mp = [NSBezierPath bezierPathWithRect:NSInsetRect(mr, 1, 1)];
          CGFloat md[2] = {3.0, 3.0};
          [mp setLineDash:md count:2 phase:0];
          mp.lineWidth = 1.0;
          [mp stroke];
        }
      }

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

      NSString* statusTag = s.isHost ? nsTr("主机", "Host")
                                     : (online ? nsTr("● 在线", "● Online") : nsTr("○ 离线", "○ Offline"));
      NSString* label = [NSString stringWithFormat:@"%@%@", s.isHost ? @"★ " : @"", nsStr(s.name)];
      [label drawAtPoint:NSMakePoint(r.origin.x + 7, r.origin.y + 6) withAttributes:titleAttrs];

      if (r.size.height >= 40) {
        NSString* monStr = s.monitors.size() > 1
            ? [NSString stringWithFormat:@" (%zu屏)", s.monitors.size()] : @"";
        NSString* sub = [NSString stringWithFormat:@"%@  ·  %d×%d%@", statusTag, s.w, s.h, monStr];
        [sub drawAtPoint:NSMakePoint(r.origin.x + 7, r.origin.y + 24) withAttributes:subAttrs];
      }
      if (r.size.height >= 58 && !s.isHost) {
        NSMutableArray* tags = [NSMutableArray array];
        if (s.swapCmdCtrl) [tags addObject:@"Ctrl⇄Cmd"];
        if (s.invertScrollV) [tags addObject:nsTr("滚轮反转", "InvScroll")];
        if (std::abs(s.mouseScale - 1.0) > 0.05) [tags addObject:[NSString stringWithFormat:@"%.2fx", s.mouseScale]];
        if (!s.ip.empty()) [tags addObject:nsStr(s.ip)];
        if (tags.count > 0) {
          [[tags componentsJoinedByString:@" · "] drawAtPoint:NSMakePoint(r.origin.x + 7, r.origin.y + 40)
                                              withAttributes:subAttrs];
        }
      }
      if (isActive && r.size.width >= 70 && r.size.height >= 36) {
        NSString* pill = nsTr("▶ 控制中", "▶ Active");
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

  NSRect legRect = NSMakeRect(0, b.size.height - legH, b.size.width, legH);
  [[NSColor colorWithCalibratedRed:0.09 green:0.10 blue:0.13 alpha:0.94] setFill];
  NSRectFill(legRect);
  NSDictionary* legAttrs = @{
    NSFontAttributeName: [NSFont systemFontOfSize:10.5],
    NSForegroundColorAttributeName: [NSColor colorWithCalibratedWhite:0.84 alpha:1.0]
  };
  double lx = 10.0, ly = legRect.origin.y + 5.0;
  auto drawSwatch = [&](NSColor* col, NSString* text, BOOL isLine) {
    if (isLine) { [col setFill]; NSRectFill(NSMakeRect(lx, ly + 5, 14, 3)); lx += 18; }
    else { [col setFill]; [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(lx, ly + 2, 10, 10) xRadius:2 yRadius:2] fill]; lx += 14; }
    [text drawAtPoint:NSMakePoint(lx, ly) withAttributes:legAttrs];
    lx += [text sizeWithAttributes:legAttrs].width + 14;
  };
  drawSwatch([NSColor colorWithCalibratedRed:0.17 green:0.43 blue:0.74 alpha:1.0], nsTr("★ 主机", "★ Host"), NO);
  drawSwatch([NSColor colorWithCalibratedRed:0.18 green:0.56 blue:0.35 alpha:1.0], nsTr("● 在线", "● Online"), NO);
  drawSwatch([NSColor colorWithCalibratedRed:0.33 green:0.39 blue:0.44 alpha:1.0], nsTr("○ 离线", "○ Offline"), NO);
  drawSwatch([NSColor colorWithCalibratedRed:0.28 green:0.96 blue:0.48 alpha:1.0], nsTr("可穿越边", "Shared Edge"), YES);
  drawSwatch([NSColor colorWithCalibratedRed:0.98 green:0.75 blue:0.24 alpha:1.0], nsTr("▶ 控制中", "▶ Active"), NO);

  [NSGraphicsContext restoreGraphicsState];
  [[NSColor colorWithCalibratedWhite:0.35 alpha:0.6] setStroke];
  outerClip.lineWidth = 1.0;
  [outerClip stroke];
}

- (void)mouseDown:(NSEvent*)event {
  NSPoint viewPt = [self convertPoint:event.locationInWindow fromView:nil];
  if (viewPt.y > [self bounds].size.height - [self legendHeight]) return;
  dragTf = [self currentTransform];
  draggingIndex = screensPtr ? osyn::ui::hitTestCanvas(*screensPtr, dragTf, 14.0, viewPt.x, viewPt.y) : -1;
  if (draggingIndex >= 0) selectedIndex = draggingIndex;
  lastPoint = viewPt;
  [self setNeedsDisplay:YES];
  if ([controller respondsToSelector:@selector(layoutSelectionChanged:)]) {
    [controller performSelector:@selector(layoutSelectionChanged:) withObject:@(selectedIndex)];
  }
}

- (void)mouseDragged:(NSEvent*)event {
  if (draggingIndex < 0 || !screensPtr || dragTf.scale <= 0) return;
  NSPoint cur = [self convertPoint:event.locationInWindow fromView:nil];
  auto& s = (*screensPtr)[size_t(draggingIndex)];
  s.x += int(std::lround((cur.x - lastPoint.x) / dragTf.scale));
  s.y += int(std::lround((cur.y - lastPoint.y) / dragTf.scale));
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
  osyn::LanDiscovery uiDiscovery;
  std::vector<osyn::DiscoveredServer> cachedDiscovered;
  NSTimer* statusTimer;
  std::set<std::string> connectedNames;
  std::string activeScreenName;
  int selectedScreenIndex;
  std::string primaryLanIp;
  std::string allLanIps;
  int localScreenW;
  int localScreenH;
  BOOL lastPermOk;
  BOOL quittingApp;

  // Menu Bar Status Item (System Tray)
  NSStatusItem* statusItem;
  NSMenu* trayMenu;
  NSMenuItem* trayStatusItem;
  NSMenuItem* trayStartItem;
  NSMenuItem* trayLockItem;
  NSMenuItem* trayReturnHostItem;
  NSMenuItem* trayClipItem;

  // Menus
  NSMenuItem* menuStartItem;
  NSMenuItem* menuLockItem;
  NSMenuItem* menuClipSyncItem;
  NSMenuItem* menuCopyIpItem;
  NSMenuItem* menuLangAutoItem;
  NSMenuItem* menuLangZhItem;
  NSMenuItem* menuLangEnItem;

  // Main Window
  NSWindow* mainWindow;
  FlippedView* mainRoot;
  NSBox* headerBox;
  NSTextField* statusDotLabel;
  NSTextField* statusLabel;
  NSTextField* infoSummaryLabel;
  NSTextField* subInfoLabel;
  NSButton* startButton;
  NSButton* lockButton;
  NSButton* copyIpButton;

  NSBox* permBannerBox;
  NSTextField* permBannerLabel;
  NSButton* permRequestBtn;
  NSButton* permSettingsBtn;

  // One-click pending client approval banner (P2)
  NSBox* approveBannerBox;
  NSTextField* approveBannerLabel;
  NSButton* approveAllowBtn;
  NSButton* approveRejectBtn;
  std::string pendingApproveName;

  // Clipboard progress / lazy pull banner (P0/P2)
  NSBox* clipBannerBox;
  NSTextField* clipBannerLabel;
  NSButton* clipActionBtn;

  NSBox* logBox;
  NSTextField* logTitleLabel;
  NSTextField* logHintLabel;
  NSPopUpButton* logLevelPopup;
  NSButton* exportLogButton;
  NSButton* copyLogButton;
  NSButton* clearLogButton;
  NSScrollView* logScroll;
  NSTextView* logView;

  // Config Sub-window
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

  // Security & Discovery card
  NSBox* cfgSecBox;
  NSTextField* cfgSecTitle;
  NSButton* encryptCheck;
  NSButton* requirePairCheck;
  NSTextField* pinLabel;
  NSTextField* pinField;
  NSButton* discoveryCheck;
  NSTextField* fpLabel;

  // Behavior & Edge Switching & Clipboard card
  NSBox* cfgBehavBox;
  NSTextField* cfgBehavTitle;
  NSButton* clipSyncCheck;
  NSTextField* clipMaxLabel;
  NSTextField* clipMaxField;
  NSButton* clipTextCheck;
  NSButton* clipImgCheck;
  NSButton* clipFileCheck;
  NSButton* clipLazyCheck;
  NSTextField* deadCornerLabel;
  NSTextField* deadCornerField;
  NSTextField* delayLabel;
  NSTextField* delayField;
  NSButton* reqModCheck;
  NSButton* doubleTapCheck;
  NSButton* hotkeysCheck;
  NSButton* autoStartCheck;
  NSButton* launchLoginCheck;
  NSButton* closeTrayCheck;
  NSButton* wakeCheck;
  NSButton* visualCueCheck;
  NSButton* dragDropCheck;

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
  NSTextField* discLabel;
  NSPopUpButton* discPopup;
  NSButton* discScanBtn;
  NSButton* discUseBtn;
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
  // Per-client ergonomics bar (P1)
  NSBox* machOptBox;
  NSTextField* machOptTitle;
  NSButton* optSwapCmdCtrl;
  NSButton* optInvertScrollV;
  NSButton* optInvertScrollH;
  NSTextField* optScaleLabel;
  NSPopUpButton* optScalePopup;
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
  osyn::ui::sanitizeAppConfig(cfg, "MacPC");
  if (cfg.identityKeyPath.empty()) {
    cfg.identityKeyPath = osyn::ui::defaultIdentityKeyPath([[self defaultConfigPath] UTF8String]);
  }
}

- (void)applyConfigWindowToModel {
  if (!configWindow) return;
  if (!engine) {
    cfg.role = (roleSegment.selectedSegment == 1) ? osyn::Role::Client : osyn::Role::Server;
    std::string nm = trimNS(nameField.stringValue);
    if (!nm.empty()) cfg.name = nm;
    int p = [portField.stringValue intValue];
    if (p > 0 && p <= 65535) { cfg.port = p; cfg.serverPort = p; }
    std::string host = trimNS(serverHostField.stringValue);
    if (!host.empty()) cfg.serverHost = host;
    cfg.backend = ([backendPopup indexOfSelectedItem] == 1) ? osyn::Backend::Null : osyn::Backend::Real;
    cfg.encryptionEnabled = (encryptCheck.state == NSControlStateValueOn);
    cfg.requirePairing = (requirePairCheck.state == NSControlStateValueOn);
    cfg.pairingPin = trimNS(pinField.stringValue);
    cfg.discoveryEnabled = (discoveryCheck.state == NSControlStateValueOn);
  }
  // Options that can also be changed live or anytime:
  cfg.clipboardSync = (clipSyncCheck.state == NSControlStateValueOn);
  int maxMB = [clipMaxField.stringValue intValue];
  if (maxMB >= 1 && maxMB <= 1024) cfg.clipboardMaxMB = maxMB;
  cfg.clipSyncText = (clipTextCheck.state == NSControlStateValueOn);
  cfg.clipSyncImage = (clipImgCheck.state == NSControlStateValueOn);
  cfg.clipSyncFiles = (clipFileCheck.state == NSControlStateValueOn);
  cfg.clipLazy = (clipLazyCheck.state == NSControlStateValueOn);
  cfg.deadCornerPx = std::clamp([deadCornerField.stringValue intValue], 0, 300);
  cfg.switchDelayMs = std::clamp([delayField.stringValue intValue], 0, 2000);
  cfg.switchRequireMod = (reqModCheck.state == NSControlStateValueOn);
  cfg.doubleTapEdge = (doubleTapCheck.state == NSControlStateValueOn);
  cfg.hotkeysEnabled = (hotkeysCheck.state == NSControlStateValueOn);
  cfg.autoStartSharing = (autoStartCheck.state == NSControlStateValueOn);
  cfg.launchAtLogin = (launchLoginCheck.state == NSControlStateValueOn);
  cfg.closeToTray = (closeTrayCheck.state == NSControlStateValueOn);
  cfg.wakeOnEnter = (wakeCheck.state == NSControlStateValueOn);
  cfg.visualSwitchCue = (visualCueCheck.state == NSControlStateValueOn);
  cfg.dragDropEnabled = (dragDropCheck.state == NSControlStateValueOn);
  if (osyn::ScreenRect* h = cfg.hostScreen()) h->name = cfg.name;

  if (engine) {
    engine->setClipboardSyncLive(cfg.clipboardSync);
    auto& ec = engine->config();
    ec.clipSyncText = cfg.clipSyncText;
    ec.clipSyncImage = cfg.clipSyncImage;
    ec.clipSyncFiles = cfg.clipSyncFiles;
    ec.clipLazy = cfg.clipLazy;
    ec.deadCornerPx = cfg.deadCornerPx;
    ec.switchDelayMs = cfg.switchDelayMs;
    ec.switchRequireMod = cfg.switchRequireMod;
    ec.doubleTapEdge = cfg.doubleTapEdge;
    ec.hotkeysEnabled = cfg.hotkeysEnabled;
    ec.wakeOnEnter = cfg.wakeOnEnter;
    ec.visualSwitchCue = cfg.visualSwitchCue;
    ec.dragDropEnabled = cfg.dragDropEnabled;
  }
}

- (void)syncTrayAndMenus {
  BOOL running = (engine != nullptr);
  BOOL locked = (engine && engine->isScreenLocked());
  NSString* startTitle = running ? nsTr("停止共享", "Stop Sharing") : nsTr("启动共享", "Start Sharing");
  if (menuStartItem) menuStartItem.title = startTitle;
  if (trayStartItem) trayStartItem.title = startTitle;
  if (menuLockItem) {
    menuLockItem.title = locked ? nsTr("解锁光标 (恢复跨屏)", "Unlock Cursor") : nsTr("锁定光标在当前屏幕", "Lock Cursor to Screen");
    menuLockItem.enabled = running && cfg.role == osyn::Role::Server;
  }
  if (trayLockItem) {
    trayLockItem.title = menuLockItem.title;
    trayLockItem.enabled = running && cfg.role == osyn::Role::Server;
  }
  if (trayReturnHostItem) trayReturnHostItem.enabled = running && cfg.role == osyn::Role::Server;
  if (menuClipSyncItem) {
    menuClipSyncItem.state = cfg.clipboardSync ? NSControlStateValueOn : NSControlStateValueOff;
    menuClipSyncItem.enabled = YES;  // live-toggleable!
  }
  if (trayClipItem) trayClipItem.state = cfg.clipboardSync ? NSControlStateValueOn : NSControlStateValueOff;
  if (menuCopyIpItem) menuCopyIpItem.enabled = !primaryLanIp.empty();
  if (menuLangAutoItem) menuLangAutoItem.state = (cfg.language == "auto") ? NSControlStateValueOn : NSControlStateValueOff;
  if (menuLangZhItem) menuLangZhItem.state = (cfg.language == "zh") ? NSControlStateValueOn : NSControlStateValueOff;
  if (menuLangEnItem) menuLangEnItem.state = (cfg.language == "en") ? NSControlStateValueOn : NSControlStateValueOff;

  if (statusItem && statusItem.button) {
    NSImage* img = [NSImage imageNamed:@"TrayIconTemplate"];
    if (img) {
      [img setTemplate:YES];
      img.size = NSMakeSize(18, 18);
      statusItem.button.image = img;
      statusItem.button.imagePosition = NSImageLeft;
      statusItem.button.title = running ? (locked ? @" 🔒" : (activeScreenName.empty() ? @" ●" : @" ▶")) : @"";
    } else {
      NSString* badge = @"⇄";
      if (running) badge = locked ? @"🔒" : (activeScreenName.empty() ? @"●" : @"▶");
      statusItem.button.title = [NSString stringWithFormat:@"OS %@", badge];
    }
  }
  if (trayStatusItem) {
    if (!running) trayStatusItem.title = nsTr("状态：未启动", "Status: Stopped");
    else if (cfg.role == osyn::Role::Server) {
      NSString* act = activeScreenName.empty() ? nsTr("本机", "Host") : nsStr(activeScreenName);
      trayStatusItem.title = [NSString stringWithFormat:@"%@ · %zu %@ · %@",
                              nsTr("主机运行中", "Host Running"), connectedNames.size(),
                              nsTr("在线", "online"), act];
    } else {
      trayStatusItem.title = engine->connected()
          ? nsTr("被控机：已连接", "Client: Connected")
          : nsTr("被控机：连接中...", "Client: Connecting...");
    }
  }
  if (lockButton) {
    lockButton.hidden = !(running && cfg.role == osyn::Role::Server);
    lockButton.title = locked ? nsTr("🔒 已锁定", "🔒 Locked") : nsTr("🔓 锁屏", "🔓 Lock");
  }
}

- (void)updateMainSummary {
  NSString* ipDisp = allLanIps.empty() ? nsTr("未检测到", "None") : nsStr(allLanIps);
  if (cfg.role == osyn::Role::Server) {
    infoSummaryLabel.stringValue = [NSString stringWithFormat:@"%@：%@  |  %@：%@  |  %@：%d  |  IP：%@",
                                    nsTr("模式", "Role"), nsTr("主机 (Server)", "Host (Server)"),
                                    nsTr("本机", "Name"), nsStr(cfg.name),
                                    nsTr("端口", "Port"), cfg.port, ipDisp];
  } else {
    NSString* hostDisp = cfg.serverHost.empty() ? nsTr("未填写", "Unset") : nsStr(cfg.serverHost);
    infoSummaryLabel.stringValue = [NSString stringWithFormat:@"%@：%@  |  %@：%@  |  %@：%@:%d  |  IP：%@",
                                    nsTr("模式", "Role"), nsTr("被控机 (Client)", "Client"),
                                    nsTr("本机", "Name"), nsStr(cfg.name),
                                    nsTr("主机", "Host"), hostDisp, cfg.serverPort, ipDisp];
  }
  copyIpButton.enabled = !primaryLanIp.empty();

  BOOL granted = [self checkAccessibilityGranted];
  NSString* permStr = (cfg.backend == osyn::Backend::Null)
      ? nsTr("虚拟测试", "Null Backend")
      : (granted ? nsTr("辅助功能 ✓", "Accessibility ✓") : nsTr("辅助功能 ⚠", "Accessibility ⚠"));
  NSString* clipStr = cfg.clipboardSync ? nsTr("剪贴板：开", "Clipboard: On") : nsTr("剪贴板：关", "Clipboard: Off");
  NSString* secStr = cfg.encryptionEnabled ? nsTr("🔒 Noise_XX 加密", "🔒 Noise_XX E2E") : nsTr("明文", "Plaintext");
  if (engine && cfg.encryptionEnabled) {
    std::string fp = engine->localFingerprint();
    std::string pin = engine->activePairingPin();
    if (!pin.empty() && cfg.requirePairing && cfg.role == osyn::Role::Server) {
      secStr = [NSString stringWithFormat:@"🔒 FP:%@ · PIN:%@", nsStr(fp), nsStr(pin)];
    } else if (!fp.empty()) {
      secStr = [NSString stringWithFormat:@"🔒 FP:%@", nsStr(fp)];
    }
  }
  subInfoLabel.stringValue = [NSString stringWithFormat:@"%@  |  %@  |  %@", permStr, clipStr, secStr];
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
        ? nsTr("本机局域网 IP：未检测到", "Local LAN IP: Not detected")
        : [NSString stringWithFormat:@"%@：%@", nsTr("本机局域网 IP", "Local LAN IP"), nsStr(allLanIps)];
  }
  if (cfgCopyIpBtn) cfgCopyIpBtn.enabled = !primaryLanIp.empty();
  [self updateMainSummary];
  [self syncTrayAndMenus];
  if (logResult) {
    [self appendLog:[NSString stringWithFormat:@"%@：%@", nsTr("已刷新局域网 IP", "Refreshed LAN IP"),
                     allLanIps.empty() ? nsTr("未检测到", "None") : nsStr(allLanIps)]];
  }
}

- (void)refreshDiscoveredHostsPopup {
  if (!discPopup) return;
  auto list = engine ? engine->discoveredServers() : uiDiscovery.servers();
  cachedDiscovered = list;
  NSInteger prevSel = [discPopup indexOfSelectedItem];
  [discPopup removeAllItems];
  if (list.empty()) {
    [discPopup addItemWithTitle:nsTr("未发现局域网主机（点击扫描）", "No LAN host found (click Scan)")];
    discUseBtn.enabled = NO;
  } else {
    for (const auto& s : list) {
      NSString* title = [NSString stringWithFormat:@"%@ (%@:%d)%@",
                         nsStr(s.name), nsStr(s.ip), s.tcpPort,
                         s.requirePairing ? @" [PIN]" : (s.encrypted ? @" [E2E]" : @"")];
      [discPopup addItemWithTitle:title];
    }
    if (prevSel >= 0 && prevSel < (NSInteger)list.size()) [discPopup selectItemAtIndex:prevSel];
    discUseBtn.enabled = (engine == nullptr);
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

  encryptCheck.state = cfg.encryptionEnabled ? NSControlStateValueOn : NSControlStateValueOff;
  requirePairCheck.state = cfg.requirePairing ? NSControlStateValueOn : NSControlStateValueOff;
  std::string pinDisp = (engine && !engine->activePairingPin().empty()) ? engine->activePairingPin() : cfg.pairingPin;
  pinField.stringValue = nsStr(pinDisp);
  discoveryCheck.state = cfg.discoveryEnabled ? NSControlStateValueOn : NSControlStateValueOff;
  if (engine && !engine->localFingerprint().empty()) {
    fpLabel.stringValue = [NSString stringWithFormat:@"%@：%@", nsTr("本机指纹", "Local FP"), nsStr(engine->localFingerprint())];
  } else {
    fpLabel.stringValue = nsTr("本机指纹：启动共享后显示", "Local FP: shown when running");
  }

  clipSyncCheck.state = cfg.clipboardSync ? NSControlStateValueOn : NSControlStateValueOff;
  clipMaxField.stringValue = [NSString stringWithFormat:@"%d", cfg.clipboardMaxMB];
  clipTextCheck.state = cfg.clipSyncText ? NSControlStateValueOn : NSControlStateValueOff;
  clipImgCheck.state = cfg.clipSyncImage ? NSControlStateValueOn : NSControlStateValueOff;
  clipFileCheck.state = cfg.clipSyncFiles ? NSControlStateValueOn : NSControlStateValueOff;
  clipLazyCheck.state = cfg.clipLazy ? NSControlStateValueOn : NSControlStateValueOff;
  deadCornerField.stringValue = [NSString stringWithFormat:@"%d", cfg.deadCornerPx];
  delayField.stringValue = [NSString stringWithFormat:@"%d", cfg.switchDelayMs];
  reqModCheck.state = cfg.switchRequireMod ? NSControlStateValueOn : NSControlStateValueOff;
  doubleTapCheck.state = cfg.doubleTapEdge ? NSControlStateValueOn : NSControlStateValueOff;
  hotkeysCheck.state = cfg.hotkeysEnabled ? NSControlStateValueOn : NSControlStateValueOff;
  autoStartCheck.state = cfg.autoStartSharing ? NSControlStateValueOn : NSControlStateValueOff;
  launchLoginCheck.state = cfg.launchAtLogin ? NSControlStateValueOn : NSControlStateValueOff;
  closeTrayCheck.state = cfg.closeToTray ? NSControlStateValueOn : NSControlStateValueOff;
  wakeCheck.state = cfg.wakeOnEnter ? NSControlStateValueOn : NSControlStateValueOff;
  visualCueCheck.state = cfg.visualSwitchCue ? NSControlStateValueOn : NSControlStateValueOff;
  dragDropCheck.state = cfg.dragDropEnabled ? NSControlStateValueOn : NSControlStateValueOff;

  roleSegment.enabled = !running;
  nameField.enabled = !running;
  portField.enabled = !running;
  backendPopup.enabled = !running;
  encryptCheck.enabled = !running;
  requirePairCheck.enabled = !running;
  pinField.enabled = !running;
  discoveryCheck.enabled = !running;
  serverHostField.enabled = (!running && isClient);

  roleDescLabel.stringValue = running
      ? nsTr(osyn::ui::kRoleRunningLockHint, "Sharing running (stop to change role/port/security; layout & behavior update live)")
      : (isClient ? nsTr(osyn::ui::kRoleClientDesc, "Client mode: enter Host IP or select from LAN Discovery below.")
                  : nsTr(osyn::ui::kRoleServerDesc, "Host mode: manages physical mouse/keyboard & screen layout."));

  cfgServerBox.hidden = isClient;
  cfgClientBox.hidden = !isClient;
  cfgIpInfoLabel.stringValue = allLanIps.empty()
      ? nsTr("本机局域网 IP：未检测到", "Local LAN IP: Not detected")
      : [NSString stringWithFormat:@"%@：%@", nsTr("本机局域网 IP", "Local LAN IP"), nsStr(allLanIps)];
  cfgCopyIpBtn.enabled = !primaryLanIp.empty();
  [self refreshDiscoveredHostsPopup];

  if (!engine || cfg.role != osyn::Role::Client) {
    clientConnLabel.stringValue = nsTr("连接状态：未启动", "Status: Stopped");
    clientConnLabel.textColor = [NSColor secondaryLabelColor];
  } else if (engine->connected()) {
    clientConnLabel.stringValue = [NSString stringWithFormat:@"%@ %@:%d",
                                   nsTr("● 已连接主机", "● Connected to"), nsStr(cfg.serverHost), cfg.serverPort];
    clientConnLabel.textColor = [NSColor systemGreenColor];
  } else {
    clientConnLabel.stringValue = [NSString stringWithFormat:@"%@ %@:%d...",
                                   nsTr("● 正在连接", "● Connecting to"), nsStr(cfg.serverHost), cfg.serverPort];
    clientConnLabel.textColor = [NSColor systemOrangeColor];
  }
}

- (void)updateLayoutWindowState {
  if (!layoutWindow) return;
  size_t total = cfg.screens.size();
  size_t online = connectedNames.size();
  NSString* focus = nsTr("未启动", "Stopped");
  if (engine && cfg.role == osyn::Role::Server) {
    focus = activeScreenName.empty() ? [NSString stringWithFormat:@"%@ (%@)", nsTr("本机", "Host"), nsStr(cfg.name)] : nsStr(activeScreenName);
  }
  layoutSummaryLabel.stringValue = [NSString stringWithFormat:@"%zu %@ · %zu %@ · %@：%@",
                                    total, nsTr("台屏幕", "screens"), online, nsTr("在线", "online"),
                                    nsTr("当前焦点", "Active"), focus];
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
  optSwapCmdCtrl.enabled = validClient;
  optInvertScrollV.enabled = validClient;
  optInvertScrollH.enabled = validClient;
  optScalePopup.enabled = validClient;
  if (validClient) {
    const auto& s = cfg.screens[size_t(selectedScreenIndex)];
    machOptTitle.stringValue = [NSString stringWithFormat:@"%@：%@", nsTr("选中被控机独立选项", "Selected Client Options"), nsStr(s.name)];
    optSwapCmdCtrl.state = s.swapCmdCtrl ? NSControlStateValueOn : NSControlStateValueOff;
    optInvertScrollV.state = s.invertScrollV ? NSControlStateValueOn : NSControlStateValueOff;
    optInvertScrollH.state = s.invertScrollH ? NSControlStateValueOn : NSControlStateValueOff;
    static const double kScales[] = {0.5, 0.75, 1.0, 1.25, 1.5, 2.0};
    int best = 2;
    for (int i = 0; i < 6; ++i) if (std::abs(s.mouseScale - kScales[i]) < std::abs(s.mouseScale - kScales[best])) best = i;
    [optScalePopup selectItemAtIndex:best];
  } else {
    machOptTitle.stringValue = nsTr("选中被控机独立选项（请先在上方列表中选中一台被控机）",
                                    "Per-Client Options (select a client row above)");
  }
}

- (void)refreshAllViews {
  [self updateMainSummary];
  [self updatePermissionUI];
  [self syncTrayAndMenus];
  [self updateConfigWindowFromModel];
  [self updateLayoutWindowState];
  [self updateMachinesWindowState];
}

// ---- Actions ----
- (void)showMainWindowAction:(id)sender {
  (void)sender;
  [mainWindow makeKeyAndOrderFront:nil];
  [NSApp activateIgnoringOtherApps:YES];
}

- (void)quitAppAction:(id)sender {
  (void)sender;
  quittingApp = YES;
  [NSApp terminate:nil];
}

- (void)startStop:(id)sender {
  (void)sender;
  if (engine) {
    engine->stop();
    delete engine;
    engine = nullptr;
    connectedNames.clear();
    activeScreenName.clear();
    pendingApproveName.clear();
    approveBannerBox.hidden = YES;
    clipBannerBox.hidden = YES;
    startButton.title = nsTr("启动共享", "Start Sharing");
    if (@available(macOS 11.0, *)) startButton.bezelColor = [NSColor controlAccentColor];
    [self setStatusDotColor:[NSColor tertiaryLabelColor]
                       text:nsTr("未启动（点击右侧「启动共享」或菜单「服务」开始）", "Stopped (click Start Sharing to begin)")];
    [self appendLog:nsTr("已停止键鼠共享服务。", "Sharing stopped.")];
    [self refreshAllViews];
    [self relayoutMain];
    return;
  }

  [self applyConfigWindowToModel];
  [self sanitizeConfig];
  if (cfg.role == osyn::Role::Client && (cfg.serverHost.empty() || cfg.serverHost == "0.0.0.0")) {
    [self appendLog:nsTr("启动失败：请先在「连接配置 → 客户端配置」中填写或扫描选择主机 IP。",
                         "Start failed: set or discover Host IP in Client Config first.")];
    [self openClientConfigAction:nil];
    return;
  }

  if (cfg.backend == osyn::Backend::Real) {
    NSDictionary* opts = @{(__bridge id)kAXTrustedCheckOptionPrompt: @YES};
    AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
    if (!CGPreflightPostEventAccess()) CGRequestPostEventAccess();
  }

  engine = new osyn::Engine(cfg);
  if (!engine->start()) {
    [self setStatusDotColor:[NSColor systemRedColor] text:nsTr("启动失败（请查看运行日志）", "Start failed (see logs)")];
    delete engine;
    engine = nullptr;
    [self refreshAllViews];
    return;
  }

  cfg.screens = engine->screensSnapshot();
  startButton.title = nsTr("停止共享", "Stop Sharing");
  if (@available(macOS 11.0, *)) startButton.bezelColor = [NSColor systemRedColor];
  [self refreshAllViews];
  [self updateStatusTick:nil];
}

- (void)toggleLockAction:(id)sender {
  (void)sender;
  if (!engine || cfg.role != osyn::Role::Server) return;
  engine->setScreenLocked(!engine->isScreenLocked());
  [self syncTrayAndMenus];
}

- (void)returnHostAction:(id)sender {
  (void)sender;
  if (engine && cfg.role == osyn::Role::Server) engine->returnToHost();
}

- (void)approvePendingAction:(id)sender {
  (void)sender;
  if (!engine || pendingApproveName.empty()) return;
  if (engine->approvePendingClient(pendingApproveName, true)) {
    cfg.screens = engine->screensSnapshot();
    cfg.trustedPeers = engine->config().trustedPeers;
    [self appendLog:[NSString stringWithFormat:@"%@：%@", nsTr("已批准并添加被控机", "Approved & added client"), nsStr(pendingApproveName)]];
    pendingApproveName.clear();
    approveBannerBox.hidden = YES;
    [self saveConfigAction:nil];
    [self relayoutMain];
  }
}

- (void)rejectPendingAction:(id)sender {
  (void)sender;
  if (!engine || pendingApproveName.empty()) return;
  engine->rejectPendingClient(pendingApproveName);
  pendingApproveName.clear();
  approveBannerBox.hidden = YES;
  [self relayoutMain];
}

- (void)clipBannerAction:(id)sender {
  (void)sender;
  if (!engine) return;
  auto prog = engine->clipboardProgress();
  if (prog.active) {
    engine->cancelClipboardTransfer();
  } else {
    engine->pullPendingClipboard();
  }
}

- (void)saveConfigAction:(id)sender {
  (void)sender;
  [self applyConfigWindowToModel];
  [self sanitizeConfig];
  if (engine) cfg.trustedPeers = engine->config().trustedPeers;
  std::string loginErr;
  NSString* bundleExe = [[NSBundle mainBundle] executablePath];
  if (bundleExe) osyn::ui::applyLaunchAtLogin(cfg.launchAtLogin, [bundleExe UTF8String], loginErr);

  std::string err;
  NSString* path = [self defaultConfigPath];
  if (osyn::saveConfig([path UTF8String], cfg, err)) {
    [self appendLog:[NSString stringWithFormat:@"%@：%@", nsTr("配置已保存", "Config saved"), path]];
  } else {
    [self appendLog:[NSString stringWithFormat:@"%@：%@", nsTr("保存配置失败", "Save failed"), nsStr(err)]];
  }
  [self refreshAllViews];
}

- (void)toggleClipSyncMenuAction:(id)sender {
  (void)sender;
  cfg.clipboardSync = !cfg.clipboardSync;
  if (engine) engine->setClipboardSyncLive(cfg.clipboardSync);
  [self refreshAllViews];
}

- (void)setLangPref:(const std::string&)pref {
  cfg.language = pref;
  osyn::i18n::setLangFromConfig(pref);
  [self appendLog:nsTr("语言已切换（重新打开子窗口或重启应用以完整刷新所有标题）",
                       "Language updated (reopen sub-windows or restart app for all titles)")];
  [self refreshAllViews];
}
- (void)langAutoAction:(id)s { (void)s; [self setLangPref:"auto"]; }
- (void)langZhAction:(id)s { (void)s; [self setLangPref:"zh"]; }
- (void)langEnAction:(id)s { (void)s; [self setLangPref:"en"]; }

- (void)copyIpAction:(id)sender {
  (void)sender;
  if (primaryLanIp.empty()) return;
  NSPasteboard* pb = [NSPasteboard generalPasteboard];
  [pb clearContents];
  [pb setString:nsStr(primaryLanIp) forType:NSPasteboardTypeString];
  [self appendLog:[NSString stringWithFormat:@"%@：%@", nsTr("已复制局域网 IP", "Copied LAN IP"), nsStr(primaryLanIp)]];
}

- (void)refreshIpAction:(id)sender { (void)sender; [self refreshLanIps:YES]; }

- (void)scanLanAction:(id)sender {
  (void)sender;
  if (engine) engine->refreshDiscovery();
  else {
    uiDiscovery.startClientBrowser(cfg.discoveryPort);
    uiDiscovery.sendProbeNow();
  }
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(0.6 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
    [self refreshDiscoveredHostsPopup];
  });
}

- (void)useDiscoveredHostAction:(id)sender {
  (void)sender;
  if (engine) return;
  NSInteger idx = [discPopup indexOfSelectedItem];
  if (idx < 0 || idx >= (NSInteger)cachedDiscovered.size()) return;
  const auto& s = cachedDiscovered[size_t(idx)];
  cfg.serverHost = s.ip;
  cfg.serverPort = s.tcpPort;
  cfg.port = s.tcpPort;
  cfg.encryptionEnabled = s.encrypted;
  [self refreshAllViews];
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

- (void)logLevelChanged:(id)sender {
  (void)sender;
  NSInteger idx = [logLevelPopup indexOfSelectedItem];
  osyn::Logger::instance().setMinLevel(idx == 0 ? osyn::LogLevel::Debug : osyn::LogLevel::Info);
}

- (void)exportLogAction:(id)sender {
  (void)sender;
  NSSavePanel* panel = [NSSavePanel savePanel];
  panel.nameFieldStringValue = @"open-synergy-logs.txt";
  if ([panel runModal] == NSModalResponseOK && panel.URL) {
    std::string err;
    if (osyn::Logger::instance().exportToFile([[panel.URL path] UTF8String], err)) {
      [self appendLog:[NSString stringWithFormat:@"%@：%@", nsTr("日志已导出", "Logs exported"), [panel.URL path]]];
    } else {
      [self appendLog:nsStr(err)];
    }
  }
}

- (void)copyLogAction:(id)sender {
  (void)sender;
  if (!logView) return;
  NSPasteboard* pb = [NSPasteboard generalPasteboard];
  [pb clearContents];
  [pb setString:(logView.string ? logView.string : @"") forType:NSPasteboardTypeString];
}

- (void)clearLogAction:(id)sender {
  (void)sender;
  if (logView) [logView setString:@""];
}

- (void)configControlChanged:(id)sender {
  (void)sender;
  [self applyConfigWindowToModel];
  [self refreshAllViews];
}

- (void)controlTextDidChange:(NSNotification*)note {
  (void)note;
  [self applyConfigWindowToModel];
  [self updateMainSummary];
}

- (void)layoutDidChange {
  if (engine && cfg.role == osyn::Role::Server) engine->updateScreens(cfg.screens);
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
  if (osyn::ui::placeClientRelativeToHost(cfg.screens, selectedScreenIndex, dir)) {
    [self layoutDidChange];
  }
}
- (void)placeLeft:(id)s { (void)s; [self placeSelectedClient:osyn::Direction::Left]; }
- (void)placeRight:(id)s { (void)s; [self placeSelectedClient:osyn::Direction::Right]; }
- (void)placeTop:(id)s { (void)s; [self placeSelectedClient:osyn::Direction::Up]; }
- (void)placeBottom:(id)s { (void)s; [self placeSelectedClient:osyn::Direction::Down]; }

- (void)clientOptionChanged:(id)sender {
  (void)sender;
  if (selectedScreenIndex < 0 || selectedScreenIndex >= int(cfg.screens.size())) return;
  auto& s = cfg.screens[size_t(selectedScreenIndex)];
  if (s.isHost) return;
  s.swapCmdCtrl = (optSwapCmdCtrl.state == NSControlStateValueOn);
  s.invertScrollV = (optInvertScrollV.state == NSControlStateValueOn);
  s.invertScrollH = (optInvertScrollH.state == NSControlStateValueOn);
  static const double kScales[] = {0.5, 0.75, 1.0, 1.25, 1.5, 2.0};
  NSInteger idx = [optScalePopup indexOfSelectedItem];
  if (idx >= 0 && idx < 6) s.mouseScale = kScales[idx];
  [self layoutDidChange];
}

- (void)addClient:(id)sender {
  (void)sender;
  std::string n = trimNS(newNameField.stringValue);
  std::string ip = trimNS(newIpField.stringValue);
  [self sanitizeConfig];
  bool updated = false;
  std::string err;
  int idx = osyn::ui::addOrUpdateClientScreen(cfg, n, ip, updated, err);
  if (idx < 0) { [self appendLog:nsStr(err)]; return; }
  selectedScreenIndex = idx;
  if (!updated) { newNameField.stringValue = @""; newIpField.stringValue = @""; }
  [self layoutDidChange];
  [self appendLog:[NSString stringWithFormat:@"%@「%@」",
                   updated ? nsTr("已更新被控机", "Updated client") : nsTr("已添加被控机", "Added client"), nsStr(n)]];
}

- (void)removeClient:(id)sender {
  (void)sender;
  NSInteger row = [tableView selectedRow];
  if (row < 0) row = selectedScreenIndex;
  std::string removedName, err;
  if (!osyn::ui::removeClientScreen(cfg, int(row), removedName, err)) {
    [self appendLog:nsStr(err)];
    return;
  }
  selectedScreenIndex = -1;
  [self layoutDidChange];
  [self appendLog:[NSString stringWithFormat:@"%@「%@」", nsTr("已移除被控机", "Removed client"), nsStr(removedName)]];
}

- (void)updateStatusTick:(NSTimer*)timer {
  (void)timer;
  BOOL permNow = [self checkAccessibilityGranted];
  if (permNow != lastPermOk) [self updatePermissionUI];
  if (configWindow && configWindow.visible) [self refreshDiscoveredHostsPopup];
  if (!engine) return;

  BOOL needRelayout = NO;

  // Check clipboard progress / lazy offer banner.
  auto prog = engine->clipboardProgress();
  auto offer = engine->pendingClipboardOffer();
  BOOL showClip = prog.active || offer.available;
  if (clipBannerBox.hidden == showClip) { clipBannerBox.hidden = !showClip; needRelayout = YES; }
  if (prog.active) {
    int pct = prog.bytesTotal > 0 ? int((prog.bytesDone * 100) / prog.bytesTotal) : 0;
    clipBannerLabel.stringValue = [NSString stringWithFormat:@"%@ %@ (%@): %d%% (%@ / %@)",
                                   prog.sending ? nsTr("正在发送剪贴板 →", "Sending clipboard →")
                                                : nsTr("正在接收剪贴板 ←", "Receiving clipboard ←"),
                                   nsStr(prog.peer), nsStr(prog.summary), pct,
                                   nsStr(osyn::formatBytes(prog.bytesDone)), nsStr(osyn::formatBytes(prog.bytesTotal))];
    clipActionBtn.title = nsTr("取消传输", "Cancel");
  } else if (offer.available) {
    clipBannerLabel.stringValue = [NSString stringWithFormat:@"%@ %@: %@ (%@)",
                                   nsTr("收到按需剪贴板通知 ←", "Lazy clipboard available ←"),
                                   nsStr(offer.from), nsStr(offer.summary), nsStr(osyn::formatBytes(offer.totalBytes))];
    clipActionBtn.title = nsTr("立即拉取", "Pull Now");
  }

  if (cfg.role == osyn::Role::Server) {
    auto clients = engine->connectedClients();
    std::set<std::string> connSet(clients.begin(), clients.end());
    std::string act = engine->activeScreen();
    bool changed = (connSet != connectedNames) || (act != activeScreenName);
    connectedNames = std::move(connSet);
    activeScreenName = act;

    // Check pending unknown/unpaired client requests for one-click approval banner.
    auto reqs = engine->pendingClientRequests();
    BOOL showApprove = !reqs.empty();
    if (approveBannerBox.hidden == showApprove) { approveBannerBox.hidden = !showApprove; needRelayout = YES; }
    if (showApprove) {
      const auto& req = reqs.front();
      pendingApproveName = req.name;
      approveBannerLabel.stringValue = [NSString stringWithFormat:@"%@: %@ (%@, %dx%d, FP:%@)",
                                        nsTr("新设备请求加入", "Incoming client request"),
                                        nsStr(req.name), nsStr(req.ip), req.screenW, req.screenH, nsStr(req.fingerprint)];
    }

    if (!layoutView || layoutView->draggingIndex < 0) {
      auto snap = engine->screensSnapshot();
      if (snap.size() == cfg.screens.size()) {
        for (size_t i = 0; i < snap.size(); ++i) {
          if (snap[i].w != cfg.screens[i].w || snap[i].h != cfg.screens[i].h ||
              snap[i].x != cfg.screens[i].x || snap[i].y != cfg.screens[i].y ||
              snap[i].monitors.size() != cfg.screens[i].monitors.size()) {
            cfg.screens = snap;
            changed = true;
            break;
          }
        }
      }
    }
    if (changed) [self updateMachinesWindowState];
    [self updateLayoutWindowState];
    [self syncTrayAndMenus];

    if (cfg.backend == osyn::Backend::Real && !engine->captureActive()) {
      [self setStatusDotColor:[NSColor systemRedColor]
                         text:nsTr("主机运行异常：未获得辅助功能权限", "Host error: Accessibility permission required")];
    } else {
      NSString* activeDesc = act.empty() ? nsTr("本机", "Host") : nsStr(act);
      NSString* lockTag = engine->isScreenLocked() ? nsTr(" · 🔒已锁定", " · 🔒Locked") : @"";
      [self setStatusDotColor:[NSColor systemGreenColor]
                         text:[NSString stringWithFormat:@"%@ · %@ %d · %zu %@ · %@：%@%@",
                               nsTr("主机运行中", "Host Running"), nsTr("端口", "Port"),
                               engine->boundPort(), clients.size(), nsTr("在线", "online"),
                               nsTr("控制", "Active"), activeDesc, lockTag]];
    }
  } else {
    [self syncTrayAndMenus];
    if (cfg.backend == osyn::Backend::Real && !engine->permissionOk()) {
      [self setStatusDotColor:[NSColor systemRedColor]
                         text:nsTr("被控机运行异常：未获得辅助功能权限", "Client error: Accessibility permission required")];
    } else if (engine->connected()) {
      NSString* enc = engine->connectionEncrypted() ? @" 🔒" : @"";
      [self setStatusDotColor:[NSColor systemGreenColor]
                         text:[NSString stringWithFormat:@"%@ %@:%d%@",
                               nsTr("已连接主机", "Connected to Host"), nsStr(cfg.serverHost), cfg.serverPort, enc]];
    } else {
      [self setStatusDotColor:[NSColor systemOrangeColor]
                         text:[NSString stringWithFormat:@"%@ %@:%d...",
                               nsTr("正在连接主机", "Connecting to Host"), nsStr(cfg.serverHost), cfg.serverPort]];
    }
    [self updateConfigWindowFromModel];
  }
  if (needRelayout) [self relayoutMain];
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
  box.contentView = [[[FlippedView alloc] initWithFrame:NSZeroRect] autorelease];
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
  f.bordered = YES; f.bezeled = YES;
  f.font = [NSFont systemFontOfSize:12];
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
- (NSButton*)mkCheck:(NSString*)title action:(SEL)sel {
  NSButton* b = [NSButton checkboxWithTitle:title target:self action:sel];
  b.font = [NSFont systemFontOfSize:11.5];
  return b;
}

// ---- Sub-windows ----
- (void)openConfigWindowWithRole:(BOOL)switchRole targetRole:(osyn::Role)targetRole {
  if (switchRole && !engine) cfg.role = targetRole;
  if (!engine && cfg.discoveryEnabled) uiDiscovery.startClientBrowser(cfg.discoveryPort);
  if (!configWindow) {
    configWindow = [[NSWindow alloc] initWithContentRect:NSMakeRect(140, 80, 740, 620)
        styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
        backing:NSBackingStoreBuffered defer:NO];
    configWindow.title = nsTr("连接与高级配置 — OpenSynergy", "Connection & Advanced Settings");
    configWindow.minSize = NSMakeSize(680, 580);
    configWindow.delegate = self;
    [configWindow setReleasedWhenClosed:NO];

    configRoot = [[[FlippedView alloc] initWithFrame:configWindow.contentView.bounds] autorelease];
    configWindow.contentView = configRoot;

    NSFont* bold12 = [NSFont boldSystemFontOfSize:12.5];
    NSFont* reg12 = [NSFont systemFontOfSize:12];
    NSFont* small11 = [NSFont systemFontOfSize:11];

    // 1. Role & Basic
    cfgRoleBox = [self mkCardBox];
    [configRoot addSubview:cfgRoleBox];
    NSView* rc = cfgRoleBox.contentView;
    cfgRoleTitle = [self mkLabel:nsTr("角色与基础参数", "Role & Basic Network") font:bold12 color:[NSColor labelColor]];
    [rc addSubview:cfgRoleTitle];
    roleSegment = [NSSegmentedControl segmentedControlWithLabels:@[nsTr("主机 (Server)", "Host (Server)"), nsTr("被控机 (Client)", "Client")]
                                                    trackingMode:NSSegmentSwitchTrackingSelectOne
                                                          target:self action:@selector(configControlChanged:)];
    [rc addSubview:roleSegment];
    roleDescLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
    [rc addSubview:roleDescLabel];
    nameCaptionLabel = [self mkLabel:nsTr("本机名称", "Name") font:reg12 color:[NSColor labelColor]];
    [rc addSubview:nameCaptionLabel];
    nameField = [self mkInput:@"" placeholder:@"MacPC" tooltip:osyn::ui::kTooltipName];
    [rc addSubview:nameField];
    portLabel = [self mkLabel:nsTr("端口", "Port") font:reg12 color:[NSColor labelColor]];
    [rc addSubview:portLabel];
    portField = [self mkInput:@"24800" placeholder:@"24800" tooltip:osyn::ui::kTooltipPort];
    [rc addSubview:portField];
    backendLabel = [self mkLabel:nsTr("后端", "Backend") font:reg12 color:[NSColor labelColor]];
    [rc addSubview:backendLabel];
    backendPopup = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
    [backendPopup addItemsWithTitles:@[nsTr("真实键鼠", "Real"), nsTr("虚拟测试 (Null)", "Null Test")]];
    backendPopup.target = self; backendPopup.action = @selector(configControlChanged:);
    [rc addSubview:backendPopup];

    // 2. Role-specific (Server OR Client with LAN Discovery)
    cfgServerBox = [self mkCardBox];
    [configRoot addSubview:cfgServerBox];
    NSView* sc = cfgServerBox.contentView;
    cfgServerTitle = [self mkLabel:nsTr("服务端（主机）网络与管理", "Host Network & Management") font:bold12 color:[NSColor labelColor]];
    [sc addSubview:cfgServerTitle];
    cfgIpInfoLabel = [self mkLabel:@"" font:reg12 color:[NSColor labelColor]];
    [sc addSubview:cfgIpInfoLabel];
    cfgCopyIpBtn = [self mkButton:nsTr("复制 IP", "Copy IP") action:@selector(copyIpAction:) tooltip:nullptr];
    [sc addSubview:cfgCopyIpBtn];
    cfgRefreshIpBtn = [self mkButton:nsTr("刷新", "Refresh") action:@selector(refreshIpAction:) tooltip:nullptr];
    [sc addSubview:cfgRefreshIpBtn];
    cfgOpenLayoutBtn = [self mkButton:nsTr("打开屏幕布局...", "Screen Layout...") action:@selector(openLayoutAction:) tooltip:nullptr];
    [sc addSubview:cfgOpenLayoutBtn];
    cfgOpenMachinesBtn = [self mkButton:nsTr("控制机器列表...", "Controlled Machines...") action:@selector(openMachinesAction:) tooltip:nullptr];
    [sc addSubview:cfgOpenMachinesBtn];

    cfgClientBox = [self mkCardBox];
    [configRoot addSubview:cfgClientBox];
    NSView* cc = cfgClientBox.contentView;
    cfgClientTitle = [self mkLabel:nsTr("客户端（被控机）连接与局域网发现", "Client Target & LAN Discovery") font:bold12 color:[NSColor labelColor]];
    [cc addSubview:cfgClientTitle];
    serverLabel = [self mkLabel:nsTr("主机 IP", "Host IP") font:reg12 color:[NSColor labelColor]];
    [cc addSubview:serverLabel];
    serverHostField = [self mkInput:@"127.0.0.1" placeholder:@"192.168.1.20" tooltip:osyn::ui::kTooltipServerHost];
    [cc addSubview:serverHostField];
    discLabel = [self mkLabel:nsTr("局域网发现", "LAN Hosts") font:reg12 color:[NSColor labelColor]];
    [cc addSubview:discLabel];
    discPopup = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
    [cc addSubview:discPopup];
    discScanBtn = [self mkButton:nsTr("扫描", "Scan") action:@selector(scanLanAction:) tooltip:nullptr];
    [cc addSubview:discScanBtn];
    discUseBtn = [self mkButton:nsTr("使用", "Use") action:@selector(useDiscoveredHostAction:) tooltip:nullptr];
    [cc addSubview:discUseBtn];
    clientConnLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
    [cc addSubview:clientConnLabel];

    // 3. Security & Discovery
    cfgSecBox = [self mkCardBox];
    [configRoot addSubview:cfgSecBox];
    NSView* secv = cfgSecBox.contentView;
    cfgSecTitle = [self mkLabel:nsTr("安全加密与配对 (Noise_XX)", "Security & Pairing (Noise_XX E2E)") font:bold12 color:[NSColor labelColor]];
    [secv addSubview:cfgSecTitle];
    encryptCheck = [self mkCheck:nsTr("启用端到端加密", "Enable E2E Encryption") action:@selector(configControlChanged:)];
    [secv addSubview:encryptCheck];
    requirePairCheck = [self mkCheck:nsTr("启用 PIN 配对/信任验证", "Require PIN / Trust") action:@selector(configControlChanged:)];
    [secv addSubview:requirePairCheck];
    pinLabel = [self mkLabel:nsTr("配对 PIN", "PIN") font:reg12 color:[NSColor labelColor]];
    [secv addSubview:pinLabel];
    pinField = [self mkInput:@"" placeholder:nsTr("6位数字(留空自动生成)", "6 digits (auto if empty)") tooltip:nullptr];
    [secv addSubview:pinField];
    discoveryCheck = [self mkCheck:nsTr("启用局域网自动发现", "Enable LAN Discovery") action:@selector(configControlChanged:)];
    [secv addSubview:discoveryCheck];
    fpLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
    [secv addSubview:fpLabel];

    // 4. Clipboard, Anti-accident Edge, Hotkeys & Startup
    cfgBehavBox = [self mkCardBox];
    [configRoot addSubview:cfgBehavBox];
    NSView* bv = cfgBehavBox.contentView;
    cfgBehavTitle = [self mkLabel:nsTr("剪贴板、防误触切屏与行为设置", "Clipboard, Edge Switching & Behavior") font:bold12 color:[NSColor labelColor]];
    [bv addSubview:cfgBehavTitle];

    clipSyncCheck = [self mkCheck:nsTr("启用剪贴板同步", "Clipboard Sync") action:@selector(configControlChanged:)];
    [bv addSubview:clipSyncCheck];
    clipMaxLabel = [self mkLabel:nsTr("上限(MB)", "Max(MB)") font:small11 color:[NSColor labelColor]];
    [bv addSubview:clipMaxLabel];
    clipMaxField = [self mkInput:@"100" placeholder:@"100" tooltip:nullptr];
    [bv addSubview:clipMaxField];
    clipTextCheck = [self mkCheck:nsTr("文字", "Text") action:@selector(configControlChanged:)];
    [bv addSubview:clipTextCheck];
    clipImgCheck = [self mkCheck:nsTr("图片", "Image") action:@selector(configControlChanged:)];
    [bv addSubview:clipImgCheck];
    clipFileCheck = [self mkCheck:nsTr("文件", "Files") action:@selector(configControlChanged:)];
    [bv addSubview:clipFileCheck];
    clipLazyCheck = [self mkCheck:nsTr("大文件按需拉取(Lazy)", "Lazy Transfer") action:@selector(configControlChanged:)];
    [bv addSubview:clipLazyCheck];

    deadCornerLabel = [self mkLabel:nsTr("死角保护(px)", "Dead Corner(px)") font:small11 color:[NSColor labelColor]];
    [bv addSubview:deadCornerLabel];
    deadCornerField = [self mkInput:@"32" placeholder:@"32" tooltip:nullptr];
    [bv addSubview:deadCornerField];
    delayLabel = [self mkLabel:nsTr("切屏延迟(ms)", "Switch Delay(ms)") font:small11 color:[NSColor labelColor]];
    [bv addSubview:delayLabel];
    delayField = [self mkInput:@"0" placeholder:@"0" tooltip:nullptr];
    [bv addSubview:delayField];
    reqModCheck = [self mkCheck:nsTr("需按 Alt/Ctrl 切屏", "Require Alt/Ctrl") action:@selector(configControlChanged:)];
    [bv addSubview:reqModCheck];
    doubleTapCheck = [self mkCheck:nsTr("双击边缘切屏", "Double-Tap Edge") action:@selector(configControlChanged:)];
    [bv addSubview:doubleTapCheck];

    hotkeysCheck = [self mkCheck:nsTr("全局快捷键(ScrollLock锁屏/Ctrl+Alt+数字)", "Hotkeys (ScrollLock / Ctrl+Alt+1..9)") action:@selector(configControlChanged:)];
    [bv addSubview:hotkeysCheck];
    dragDropCheck = [self mkCheck:nsTr("跨机文件拖拽", "Cross-Machine Drag & Drop") action:@selector(configControlChanged:)];
    [bv addSubview:dragDropCheck];
    wakeCheck = [self mkCheck:nsTr("切入自动唤醒屏幕", "Wake Display on Enter") action:@selector(configControlChanged:)];
    [bv addSubview:wakeCheck];
    visualCueCheck = [self mkCheck:nsTr("切屏光环视觉提示", "Visual Switch Cue") action:@selector(configControlChanged:)];
    [bv addSubview:visualCueCheck];
    autoStartCheck = [self mkCheck:nsTr("打开软件自动启动共享", "Auto-Start Sharing") action:@selector(configControlChanged:)];
    [bv addSubview:autoStartCheck];
    launchLoginCheck = [self mkCheck:nsTr("登录时开机自启", "Launch at Login") action:@selector(configControlChanged:)];
    [bv addSubview:launchLoginCheck];
    closeTrayCheck = [self mkCheck:nsTr("关闭窗口隐藏到状态栏", "Close to Menu Bar") action:@selector(configControlChanged:)];
    [bv addSubview:closeTrayCheck];

    cfgSaveBtn = [self mkButton:nsTr("保存配置", "Save Config") action:@selector(saveConfigAction:) tooltip:nullptr];
    [configRoot addSubview:cfgSaveBtn];
    cfgCloseBtn = [self mkButton:nsTr("关闭", "Close") action:@selector(closeConfigAction:) tooltip:nullptr];
    [configRoot addSubview:cfgCloseBtn];
    [configWindow center];
  }
  [self refreshAllViews];
  [self relayoutConfig];
  [configWindow makeKeyAndOrderFront:nil];
}

- (void)openServerConfigAction:(id)s { (void)s; [self openConfigWindowWithRole:YES targetRole:osyn::Role::Server]; }
- (void)openClientConfigAction:(id)s { (void)s; [self openConfigWindowWithRole:YES targetRole:osyn::Role::Client]; }
- (void)closeConfigAction:(id)s { (void)s; if (configWindow) [configWindow close]; }

- (void)relayoutConfig {
  if (!configWindow || !configRoot) return;
  NSRect cb = configWindow.contentView.bounds;
  configRoot.frame = cb;
  double W = cb.size.width, H = cb.size.height;
  double pad = 12.0, cw = W - pad * 2, y = pad;

  double roleH = 104.0;
  cfgRoleBox.frame = NSMakeRect(pad, y, cw, roleH);
  {
    cfgRoleTitle.frame = NSMakeRect(12, 8, 200, 18);
    roleSegment.frame = NSMakeRect(cw - 12 - 280, 6, 280, 24);
    roleDescLabel.frame = NSMakeRect(12, 34, cw - 24, 18);
    double ry = 62.0, x = 12.0;
    nameCaptionLabel.frame = NSMakeRect(x, ry + 3, 56, 18); x += 58;
    double nW = std::max(100.0, cw - 24 - 58 - 40 - 68 - 44 - 130 - 30);
    nameField.frame = NSMakeRect(x, ry, nW, 23); x += nW + 10;
    portLabel.frame = NSMakeRect(x, ry + 3, 36, 18); x += 40;
    portField.frame = NSMakeRect(x, ry, 68, 23); x += 78;
    backendLabel.frame = NSMakeRect(x, ry + 3, 40, 18); x += 44;
    backendPopup.frame = NSMakeRect(x, ry - 1, 130, 25);
  }
  y += roleH + 8.0;

  double roleMidH = 100.0;
  cfgServerBox.frame = NSMakeRect(pad, y, cw, roleMidH);
  {
    cfgServerTitle.frame = NSMakeRect(12, 8, cw - 24, 18);
    cfgRefreshIpBtn.frame = NSMakeRect(cw - 12 - 60, 32, 60, 24);
    cfgCopyIpBtn.frame = NSMakeRect(cw - 12 - 60 - 8 - 72, 32, 72, 24);
    cfgIpInfoLabel.frame = NSMakeRect(12, 35, cw - 170, 18);
    cfgOpenLayoutBtn.frame = NSMakeRect(12, 64, 150, 26);
    cfgOpenMachinesBtn.frame = NSMakeRect(172, 64, 150, 26);
  }
  cfgClientBox.frame = NSMakeRect(pad, y, cw, roleMidH);
  {
    cfgClientTitle.frame = NSMakeRect(12, 8, cw - 24, 18);
    serverLabel.frame = NSMakeRect(12, 34, 56, 18);
    serverHostField.frame = NSMakeRect(70, 31, 180, 23);
    clientConnLabel.frame = NSMakeRect(262, 34, cw - 274, 18);
    discLabel.frame = NSMakeRect(12, 66, 68, 18);
    discUseBtn.frame = NSMakeRect(cw - 12 - 58, 63, 58, 24);
    discScanBtn.frame = NSMakeRect(cw - 12 - 58 - 6 - 58, 63, 58, 24);
    discPopup.frame = NSMakeRect(82, 62, std::max(140.0, cw - 82 - 140), 25);
  }
  y += roleMidH + 8.0;

  double secH = 88.0;
  cfgSecBox.frame = NSMakeRect(pad, y, cw, secH);
  {
    cfgSecTitle.frame = NSMakeRect(12, 8, cw - 24, 18);
    encryptCheck.frame = NSMakeRect(12, 32, 160, 20);
    requirePairCheck.frame = NSMakeRect(176, 32, 185, 20);
    pinLabel.frame = NSMakeRect(366, 33, 56, 18);
    pinField.frame = NSMakeRect(424, 30, std::max(100.0, cw - 436), 23);
    discoveryCheck.frame = NSMakeRect(12, 58, 180, 20);
    fpLabel.frame = NSMakeRect(200, 60, cw - 212, 18);
  }
  y += secH + 8.0;

  double behavH = std::max(198.0, H - y - pad - 36.0);
  cfgBehavBox.frame = NSMakeRect(pad, y, cw, behavH);
  {
    cfgBehavTitle.frame = NSMakeRect(12, 8, cw - 24, 18);
    // Row 1: Clipboard
    clipSyncCheck.frame = NSMakeRect(12, 32, 128, 20);
    clipMaxLabel.frame = NSMakeRect(144, 34, 54, 18);
    clipMaxField.frame = NSMakeRect(200, 31, 52, 22);
    clipTextCheck.frame = NSMakeRect(262, 32, 60, 20);
    clipImgCheck.frame = NSMakeRect(326, 32, 62, 20);
    clipFileCheck.frame = NSMakeRect(392, 32, 62, 20);
    clipLazyCheck.frame = NSMakeRect(460, 32, cw - 472, 20);
    // Row 2: Edge anti-accident
    deadCornerLabel.frame = NSMakeRect(12, 64, 86, 18);
    deadCornerField.frame = NSMakeRect(100, 61, 48, 22);
    delayLabel.frame = NSMakeRect(158, 64, 90, 18);
    delayField.frame = NSMakeRect(250, 61, 52, 22);
    reqModCheck.frame = NSMakeRect(314, 62, 148, 20);
    doubleTapCheck.frame = NSMakeRect(466, 62, cw - 478, 20);
    // Row 3: Hotkeys + DragDrop
    hotkeysCheck.frame = NSMakeRect(12, 94, 340, 20);
    dragDropCheck.frame = NSMakeRect(360, 94, cw - 372, 20);
    // Row 4: Wake + Visual Cue
    wakeCheck.frame = NSMakeRect(12, 122, 200, 20);
    visualCueCheck.frame = NSMakeRect(220, 122, 200, 20);
    // Row 5: Startup & Tray
    autoStartCheck.frame = NSMakeRect(12, 150, 195, 20);
    launchLoginCheck.frame = NSMakeRect(212, 150, 170, 20);
    closeTrayCheck.frame = NSMakeRect(388, 150, cw - 400, 20);
  }

  double by = H - pad - 28.0;
  cfgCloseBtn.frame = NSMakeRect(pad + cw - 82, by, 82, 28);
  cfgSaveBtn.frame = NSMakeRect(pad + cw - 82 - 8 - 104, by, 104, 28);
}

- (void)openLayoutAction:(id)sender {
  (void)sender;
  if (!layoutWindow) {
    layoutWindow = [[NSWindow alloc] initWithContentRect:NSMakeRect(140, 110, 840, 540)
        styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
        backing:NSBackingStoreBuffered defer:NO];
    layoutWindow.title = nsTr("屏幕布局 — 主机管理", "Screen Layout — Host");
    layoutWindow.minSize = NSMakeSize(720, 420);
    layoutWindow.delegate = self;
    [layoutWindow setReleasedWhenClosed:NO];

    layoutRoot = [[[FlippedView alloc] initWithFrame:layoutWindow.contentView.bounds] autorelease];
    layoutWindow.contentView = layoutRoot;

    layoutSummaryLabel = [self mkLabel:@"" font:[NSFont boldSystemFontOfSize:13] color:[NSColor labelColor]];
    [layoutRoot addSubview:layoutSummaryLabel];
    layoutHintLabel = [self mkLabel:nsTr(osyn::ui::kServerLayoutHint, "Drag screens to snap edges; bright green edge = crossing boundary. Live updates while running.")
                               font:[NSFont systemFontOfSize:11.5] color:[NSColor secondaryLabelColor]];
    [layoutRoot addSubview:layoutHintLabel];

    layoutView = [[[LayoutView alloc] initWithFrame:NSZeroRect] autorelease];
    layoutView->screensPtr = &cfg.screens;
    layoutView->controller = self;
    [layoutRoot addSubview:layoutView];

    quickPlaceLabel = [self mkLabel:nsTr("快捷定位：", "Quick Place:") font:[NSFont systemFontOfSize:11.5] color:[NSColor secondaryLabelColor]];
    [layoutRoot addSubview:quickPlaceLabel];
    placeLeftBtn = [self mkButton:nsTr("← 放左", "← Left") action:@selector(placeLeft:) tooltip:nullptr];
    placeLeftBtn.controlSize = NSControlSizeSmall;
    [layoutRoot addSubview:placeLeftBtn];
    placeRightBtn = [self mkButton:nsTr("→ 放右", "→ Right") action:@selector(placeRight:) tooltip:nullptr];
    placeRightBtn.controlSize = NSControlSizeSmall;
    [layoutRoot addSubview:placeRightBtn];
    placeTopBtn = [self mkButton:nsTr("↑ 放上", "↑ Above") action:@selector(placeTop:) tooltip:nullptr];
    placeTopBtn.controlSize = NSControlSizeSmall;
    [layoutRoot addSubview:placeTopBtn];
    placeBottomBtn = [self mkButton:nsTr("↓ 放下", "↓ Below") action:@selector(placeBottom:) tooltip:nullptr];
    placeBottomBtn.controlSize = NSControlSizeSmall;
    [layoutRoot addSubview:placeBottomBtn];

    layoutMachinesBtn = [self mkButton:nsTr("控制机器列表...", "Machines...") action:@selector(openMachinesAction:) tooltip:nullptr];
    [layoutRoot addSubview:layoutMachinesBtn];
    layoutSaveBtn = [self mkButton:nsTr("保存配置", "Save") action:@selector(saveConfigAction:) tooltip:nullptr];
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
  quickPlaceLabel.frame = NSMakeRect(x, y + 4, 84, 18); x += 86;
  double qW = 78.0;
  placeLeftBtn.frame = NSMakeRect(x, y + 1, qW, 24); x += qW + 6;
  placeRightBtn.frame = NSMakeRect(x, y + 1, qW, 24); x += qW + 6;
  placeTopBtn.frame = NSMakeRect(x, y + 1, qW, 24); x += qW + 6;
  placeBottomBtn.frame = NSMakeRect(x, y + 1, qW, 24);

  layoutSaveBtn.frame = NSMakeRect(pad + cw - 86, y, 86, 26);
  layoutMachinesBtn.frame = NSMakeRect(pad + cw - 86 - 8 - 124, y, 124, 26);
  [layoutView setNeedsDisplay:YES];
}

- (void)openMachinesAction:(id)sender {
  (void)sender;
  if (!machinesWindow) {
    machinesWindow = [[NSWindow alloc] initWithContentRect:NSMakeRect(170, 120, 780, 520)
        styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
        backing:NSBackingStoreBuffered defer:NO];
    machinesWindow.title = nsTr("控制机器列表与单机选项 — 主机管理", "Controlled Machines & Per-Client Options");
    machinesWindow.minSize = NSMakeSize(660, 420);
    machinesWindow.delegate = self;
    [machinesWindow setReleasedWhenClosed:NO];

    machinesRoot = [[[FlippedView alloc] initWithFrame:machinesWindow.contentView.bounds] autorelease];
    machinesWindow.contentView = machinesRoot;

    machAddBox = [self mkCardBox];
    [machinesRoot addSubview:machAddBox];
    NSView* ac = machAddBox.contentView;
    addClientLabel = [self mkLabel:nsTr("添加被控机：", "Add Client:") font:[NSFont systemFontOfSize:12] color:[NSColor labelColor]];
    [ac addSubview:addClientLabel];
    newNameField = [self mkInput:@"" placeholder:nsTr("被控机名称（如 WinPC）", "Client Name (e.g. WinPC)") tooltip:nullptr];
    newNameField.target = self; newNameField.action = @selector(addClient:);
    [ac addSubview:newNameField];
    newIpField = [self mkInput:@"" placeholder:nsTr("备注 / IP（可选）", "Note / IP (optional)") tooltip:nullptr];
    newIpField.target = self; newIpField.action = @selector(addClient:);
    [ac addSubview:newIpField];
    addButton = [self mkButton:nsTr("添加 / 更新", "Add / Update") action:@selector(addClient:) tooltip:nullptr];
    [ac addSubview:addButton];

    tableView = [[[NSTableView alloc] initWithFrame:NSMakeRect(0, 0, 740, 220)] autorelease];
    tableView.usesAlternatingRowBackgroundColors = YES;
    tableView.columnAutoresizingStyle = NSTableViewUniformColumnAutoresizingStyle;
    auto addCol = [&](NSString* title, NSString* idf, double w) {
      NSTableColumn* tc = [[[NSTableColumn alloc] initWithIdentifier:idf] autorelease];
      [[tc headerCell] setStringValue:title];
      tc.width = w; tc.editable = NO;
      [tableView addTableColumn:tc];
    };
    addCol(nsTr("屏幕名称", "Screen"), @"name", 145);
    addCol(nsTr("状态", "Status"), @"status", 145);
    addCol(nsTr("备注 / IP", "Note / IP"), @"ip", 135);
    addCol(nsTr("映射选项", "Options"), @"opts", 140);
    addCol(nsTr("分辨率", "Size"), @"size", 110);
    tableView.dataSource = self; tableView.delegate = self;

    tableScroll = [[[NSScrollView alloc] initWithFrame:NSZeroRect] autorelease];
    tableScroll.hasVerticalScroller = YES; tableScroll.autohidesScrollers = YES;
    tableScroll.borderType = NSBezelBorder;
    tableScroll.documentView = tableView;
    [machinesRoot addSubview:tableScroll];

    // Per-client ergonomics card (P1)
    machOptBox = [self mkCardBox];
    [machinesRoot addSubview:machOptBox];
    NSView* oc = machOptBox.contentView;
    machOptTitle = [self mkLabel:@"" font:[NSFont boldSystemFontOfSize:12] color:[NSColor labelColor]];
    [oc addSubview:machOptTitle];
    optSwapCmdCtrl = [self mkCheck:nsTr("互换 Ctrl ↔ Cmd (Mac↔Win)", "Swap Ctrl ↔ Cmd") action:@selector(clientOptionChanged:)];
    [oc addSubview:optSwapCmdCtrl];
    optInvertScrollV = [self mkCheck:nsTr("翻转垂直滚轮", "Invert V-Scroll") action:@selector(clientOptionChanged:)];
    [oc addSubview:optInvertScrollV];
    optInvertScrollH = [self mkCheck:nsTr("翻转水平滚轮", "Invert H-Scroll") action:@selector(clientOptionChanged:)];
    [oc addSubview:optInvertScrollH];
    optScaleLabel = [self mkLabel:nsTr("指针倍率", "Speed") font:[NSFont systemFontOfSize:11.5] color:[NSColor labelColor]];
    [oc addSubview:optScaleLabel];
    optScalePopup = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
    [optScalePopup addItemsWithTitles:@[@"0.50x", @"0.75x", @"1.00x", @"1.25x", @"1.50x", @"2.00x"]];
    optScalePopup.target = self; optScalePopup.action = @selector(clientOptionChanged:);
    [oc addSubview:optScalePopup];

    removeButton = [self mkButton:nsTr("删除选中被控机", "Remove Client") action:@selector(removeClient:) tooltip:nullptr];
    [machinesRoot addSubview:removeButton];
    machLayoutBtn = [self mkButton:nsTr("屏幕布局...", "Screen Layout...") action:@selector(openLayoutAction:) tooltip:nullptr];
    [machinesRoot addSubview:machLayoutBtn];
    machSaveBtn = [self mkButton:nsTr("保存配置", "Save") action:@selector(saveConfigAction:) tooltip:nullptr];
    [machinesRoot addSubview:machSaveBtn];
    machCloseBtn = [self mkButton:nsTr("关闭", "Close") action:@selector(closeMachinesAction:) tooltip:nullptr];
    [machinesRoot addSubview:machCloseBtn];
    [machinesWindow center];
  }
  [self updateMachinesWindowState];
  [self relayoutMachinesWin];
  [machinesWindow makeKeyAndOrderFront:nil];
}

- (void)closeMachinesAction:(id)s { (void)s; if (machinesWindow) [machinesWindow close]; }

- (void)relayoutMachinesWin {
  if (!machinesWindow || !machinesRoot) return;
  NSRect cb = machinesWindow.contentView.bounds;
  machinesRoot.frame = cb;
  double W = cb.size.width, H = cb.size.height;
  double pad = 14.0, cw = W - pad * 2, y = pad;

  double addH = 48.0;
  machAddBox.frame = NSMakeRect(pad, y, cw, addH);
  {
    double addW = 96.0;
    addClientLabel.frame = NSMakeRect(12, 15, 80, 18);
    double avail = std::max(180.0, cw - 12 - 80 - 12 - addW - 16);
    double nW = avail * 0.54, iW = avail - nW - 8;
    newNameField.frame = NSMakeRect(94, 12, nW, 24);
    newIpField.frame = NSMakeRect(94 + nW + 8, 12, iW, 24);
    addButton.frame = NSMakeRect(cw - 12 - addW, 11, addW, 26);
  }
  y += addH + 10.0;

  double optH = 68.0, bottomH = 28.0;
  double tableH = std::max(120.0, H - y - pad - optH - bottomH - 20.0);
  tableScroll.frame = NSMakeRect(pad, y, cw, tableH);
  y += tableH + 10.0;

  machOptBox.frame = NSMakeRect(pad, y, cw, optH);
  {
    machOptTitle.frame = NSMakeRect(12, 8, cw - 24, 18);
    optSwapCmdCtrl.frame = NSMakeRect(12, 36, 195, 20);
    optInvertScrollV.frame = NSMakeRect(212, 36, 125, 20);
    optInvertScrollH.frame = NSMakeRect(342, 36, 125, 20);
    optScaleLabel.frame = NSMakeRect(476, 37, 56, 18);
    optScalePopup.frame = NSMakeRect(534, 33, 86, 25);
  }
  y += optH + 10.0;

  removeButton.frame = NSMakeRect(pad, y, 124, 28);
  machLayoutBtn.frame = NSMakeRect(pad + 132, y, 118, 28);
  machCloseBtn.frame = NSMakeRect(pad + cw - 80, y, 80, 28);
  machSaveBtn.frame = NSMakeRect(pad + cw - 80 - 8 - 92, y, 92, 28);
}

- (void)showHelpAction:(id)sender {
  (void)sender;
  if (helpWindow) { [helpWindow close]; [helpWindow release]; helpWindow = nil; }
  helpWindow = [[NSWindow alloc] initWithContentRect:NSMakeRect(180, 140, 680, 560)
      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
      backing:NSBackingStoreBuffered defer:NO];
  helpWindow.title = nsTr(osyn::ui::kFullHelpTitle, "OpenSynergy Help & Guide");
  helpWindow.minSize = NSMakeSize(520, 420);
  [helpWindow setReleasedWhenClosed:NO];

  NSView* hc = helpWindow.contentView;
  NSScrollView* sv = [[[NSScrollView alloc] initWithFrame:NSMakeRect(16, 52, 648, 492)] autorelease];
  sv.hasVerticalScroller = YES; sv.autohidesScrollers = YES; sv.borderType = NSBezelBorder;
  sv.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

  NSTextView* tv = [[[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 648, 492)] autorelease];
  tv.editable = NO; tv.selectable = YES;
  tv.verticallyResizable = YES; tv.horizontallyResizable = NO;
  tv.autoresizingMask = NSViewWidthSizable;
  tv.textContainerInset = NSMakeSize(12, 12);
  [[tv textContainer] setWidthTracksTextView:YES];

  NSMutableParagraphStyle* ps = [[[NSMutableParagraphStyle alloc] init] autorelease];
  ps.lineSpacing = 4.0;
  NSDictionary* attrs = @{
    NSFontAttributeName: [NSFont systemFontOfSize:13],
    NSForegroundColorAttributeName: [NSColor labelColor],
    NSParagraphStyleAttributeName: ps
  };
  NSString* fullText = [NSString stringWithFormat:@"%@\n\nConfig: %@",
                        nsStr(osyn::ui::localizedFullHelpBody()), [self defaultConfigPath]];
  [tv.textStorage setAttributedString:[[[NSAttributedString alloc] initWithString:fullText attributes:attrs] autorelease]];
  sv.documentView = tv;
  [hc addSubview:sv];

  NSButton* closeBtn = [NSButton buttonWithTitle:nsTr("我知道了", "Got It") target:helpWindow action:@selector(close)];
  closeBtn.bezelStyle = NSBezelStyleRounded;
  closeBtn.frame = NSMakeRect(574, 14, 90, 28);
  closeBtn.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
  [hc addSubview:closeBtn];
  [helpWindow center];
  [helpWindow makeKeyAndOrderFront:nil];
}

- (void)showAboutAction:(id)sender {
  (void)sender;
  NSAlert* alert = [[[NSAlert alloc] init] autorelease];
  alert.messageText = @"OpenSynergy 0.0.2";
  alert.informativeText = [NSString stringWithFormat:@"%@\n\nConfig: %@",
                           nsTr(osyn::ui::kAppSubtitle, "Cross-Platform LAN Software KVM (macOS / Windows / Linux)"),
                           [self defaultConfigPath]];
  [alert runModal];
}

// ---- TableView DataSource / Delegate ----
- (NSInteger)numberOfRowsInTableView:(NSTableView*)tv { (void)tv; return (NSInteger)cfg.screens.size(); }

- (id)tableView:(NSTableView*)tv objectValueForTableColumn:(NSTableColumn*)col row:(NSInteger)row {
  (void)tv;
  if (row < 0 || row >= (NSInteger)cfg.screens.size()) return @"";
  auto& s = cfg.screens[size_t(row)];
  bool online = !s.isHost && connectedNames.count(s.name) != 0;
  bool isActive = engine && cfg.role == osyn::Role::Server &&
                  ((s.isHost && activeScreenName.empty()) || (!s.isHost && activeScreenName == s.name));
  NSString* idf = col.identifier;
  if ([idf isEqualToString:@"name"]) return [NSString stringWithFormat:@"%@%@", s.isHost ? @"★ " : @"", nsStr(s.name)];
  if ([idf isEqualToString:@"status"]) {
    if (s.isHost) return isActive ? nsTr("主机 · ▶ 控制中", "Host · ▶ Active") : nsTr("主机（本机）", "Host");
    if (online) return isActive ? nsTr("● 在线 · ▶ 控制中", "● Online · ▶ Active") : nsTr("● 在线", "● Online");
    return nsTr("○ 等待连接", "○ Offline");
  }
  if ([idf isEqualToString:@"ip"]) return s.ip.empty() ? (s.isHost ? nsStr(primaryLanIp) : @"-") : nsStr(s.ip);
  if ([idf isEqualToString:@"opts"]) {
    if (s.isHost) return @"-";
    NSMutableArray* a = [NSMutableArray array];
    if (s.swapCmdCtrl) [a addObject:@"Ctrl⇄Cmd"];
    if (s.invertScrollV) [a addObject:@"InvV"];
    if (s.invertScrollH) [a addObject:@"InvH"];
    if (std::abs(s.mouseScale - 1.0) > 0.05) [a addObject:[NSString stringWithFormat:@"%.2fx", s.mouseScale]];
    return a.count ? [a componentsJoinedByString:@" "] : nsTr("默认", "Default");
  }
  if ([idf isEqualToString:@"size"]) return [NSString stringWithFormat:@"%d × %d", s.w, s.h];
  return @"";
}

- (void)tableViewSelectionDidChange:(NSNotification*)notification {
  (void)notification;
  NSInteger row = [tableView selectedRow];
  selectedScreenIndex = (row >= 0 && row < (NSInteger)cfg.screens.size()) ? int(row) : -1;
  [self updateMachinesWindowState];
  [self updateLayoutWindowState];
}

// ---- Menu Bar & Tray ----
- (void)setupStatusItem {
  statusItem = [[[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength] retain];
  NSImage* img = [NSImage imageNamed:@"TrayIconTemplate"];
  if (img) {
    [img setTemplate:YES];
    img.size = NSMakeSize(18, 18);
    statusItem.button.image = img;
    statusItem.button.imagePosition = NSImageLeft;
    statusItem.button.title = @"";
  } else {
    statusItem.button.title = @"OS ⇄";
  }
  trayMenu = [[NSMenu alloc] initWithTitle:@"OpenSynergy"];
  trayStatusItem = [trayMenu addItemWithTitle:nsTr("状态：未启动", "Status: Stopped") action:nil keyEquivalent:@""];
  trayStatusItem.enabled = NO;
  [trayMenu addItem:[NSMenuItem separatorItem]];
  [trayMenu addItemWithTitle:nsTr("显示主窗口", "Show Main Window") action:@selector(showMainWindowAction:) keyEquivalent:@""];
  trayStartItem = [trayMenu addItemWithTitle:nsTr("启动共享", "Start Sharing") action:@selector(startStop:) keyEquivalent:@""];
  trayLockItem = [trayMenu addItemWithTitle:nsTr("锁定光标在当前屏幕", "Lock Cursor to Screen") action:@selector(toggleLockAction:) keyEquivalent:@""];
  trayReturnHostItem = [trayMenu addItemWithTitle:nsTr("切回主机", "Return to Host") action:@selector(returnHostAction:) keyEquivalent:@""];
  trayClipItem = [trayMenu addItemWithTitle:nsTr("同步剪贴板", "Clipboard Sync") action:@selector(toggleClipSyncMenuAction:) keyEquivalent:@""];
  [trayMenu addItem:[NSMenuItem separatorItem]];
  [trayMenu addItemWithTitle:nsTr("屏幕布局...", "Screen Layout...") action:@selector(openLayoutAction:) keyEquivalent:@""];
  [trayMenu addItemWithTitle:nsTr("连接与高级配置...", "Settings...") action:@selector(openServerConfigAction:) keyEquivalent:@""];
  [trayMenu addItem:[NSMenuItem separatorItem]];
  [trayMenu addItemWithTitle:nsTr("退出 OpenSynergy", "Quit OpenSynergy") action:@selector(quitAppAction:) keyEquivalent:@""];
  statusItem.menu = trayMenu;
}

- (void)setupMenus {
  NSMenu* mainMenu = [[[NSMenu alloc] initWithTitle:@""] autorelease];

  NSMenuItem* appItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:appItem];
  NSMenu* appMenu = [[[NSMenu alloc] initWithTitle:@"OpenSynergy"] autorelease];
  [appMenu addItemWithTitle:nsTr("关于 OpenSynergy", "About OpenSynergy") action:@selector(showAboutAction:) keyEquivalent:@""];
  [appMenu addItem:[NSMenuItem separatorItem]];
  [appMenu addItemWithTitle:nsTr("退出 OpenSynergy", "Quit OpenSynergy") action:@selector(quitAppAction:) keyEquivalent:@"q"];
  appItem.submenu = appMenu;

  NSMenuItem* svcItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:svcItem];
  NSMenu* svcMenu = [[[NSMenu alloc] initWithTitle:nsTr("服务", "Service")] autorelease];
  menuStartItem = [svcMenu addItemWithTitle:nsTr("启动共享", "Start Sharing") action:@selector(startStop:) keyEquivalent:@"r"];
  menuLockItem = [svcMenu addItemWithTitle:nsTr("锁定光标在当前屏幕", "Lock Cursor to Screen") action:@selector(toggleLockAction:) keyEquivalent:@"l"];
  [svcMenu addItemWithTitle:nsTr("保存配置", "Save Config") action:@selector(saveConfigAction:) keyEquivalent:@"s"];
  [svcMenu addItem:[NSMenuItem separatorItem]];
  [svcMenu addItemWithTitle:nsTr("请求辅助功能权限...", "Request Accessibility...") action:@selector(requestPermAction:) keyEquivalent:@""];
  [svcMenu addItemWithTitle:nsTr("打开系统辅助功能设置...", "Open Accessibility Settings...") action:@selector(openPermSettingsAction:) keyEquivalent:@""];
  svcItem.submenu = svcMenu;

  NSMenuItem* cfgItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:cfgItem];
  NSMenu* cfgMenu = [[[NSMenu alloc] initWithTitle:nsTr("连接配置", "Config")] autorelease];
  [cfgMenu addItemWithTitle:nsTr("服务端配置 (主机模式)...", "Server Config (Host)...") action:@selector(openServerConfigAction:) keyEquivalent:@"1"];
  [cfgMenu addItemWithTitle:nsTr("客户端配置 (被控机模式)...", "Client Config...") action:@selector(openClientConfigAction:) keyEquivalent:@"2"];
  [cfgMenu addItem:[NSMenuItem separatorItem]];
  menuClipSyncItem = [cfgMenu addItemWithTitle:nsTr("同步剪贴板 (实时生效)", "Clipboard Sync (Live)") action:@selector(toggleClipSyncMenuAction:) keyEquivalent:@""];
  [cfgMenu addItem:[NSMenuItem separatorItem]];
  menuCopyIpItem = [cfgMenu addItemWithTitle:nsTr("复制本机局域网 IP", "Copy Local LAN IP") action:@selector(copyIpAction:) keyEquivalent:@""];
  [cfgMenu addItemWithTitle:nsTr("刷新本机局域网 IP", "Refresh LAN IP") action:@selector(refreshIpAction:) keyEquivalent:@""];
  [cfgMenu addItem:[NSMenuItem separatorItem]];
  NSMenuItem* langItem = [cfgMenu addItemWithTitle:nsTr("界面语言 / Language", "Language / 语言") action:nil keyEquivalent:@""];
  NSMenu* langMenu = [[[NSMenu alloc] initWithTitle:@"Language"] autorelease];
  menuLangAutoItem = [langMenu addItemWithTitle:nsTr("跟随系统 (Auto)", "System Auto") action:@selector(langAutoAction:) keyEquivalent:@""];
  menuLangZhItem = [langMenu addItemWithTitle:@"简体中文" action:@selector(langZhAction:) keyEquivalent:@""];
  menuLangEnItem = [langMenu addItemWithTitle:@"English" action:@selector(langEnAction:) keyEquivalent:@""];
  langItem.submenu = langMenu;
  cfgItem.submenu = cfgMenu;

  NSMenuItem* hostItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:hostItem];
  NSMenu* hostMenu = [[[NSMenu alloc] initWithTitle:nsTr("主机管理", "Host")] autorelease];
  [hostMenu addItemWithTitle:nsTr("屏幕布局...", "Screen Layout...") action:@selector(openLayoutAction:) keyEquivalent:@"3"];
  [hostMenu addItemWithTitle:nsTr("控制机器列表...", "Controlled Machines...") action:@selector(openMachinesAction:) keyEquivalent:@"4"];
  hostItem.submenu = hostMenu;

  NSMenuItem* editItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:editItem];
  NSMenu* editMenu = [[[NSMenu alloc] initWithTitle:nsTr("编辑", "Edit")] autorelease];
  [editMenu addItemWithTitle:nsTr("剪切", "Cut") action:@selector(cut:) keyEquivalent:@"x"];
  [editMenu addItemWithTitle:nsTr("复制", "Copy") action:@selector(copy:) keyEquivalent:@"c"];
  [editMenu addItemWithTitle:nsTr("粘贴", "Paste") action:@selector(paste:) keyEquivalent:@"v"];
  [editMenu addItemWithTitle:nsTr("全选", "Select All") action:@selector(selectAll:) keyEquivalent:@"a"];
  editItem.submenu = editMenu;

  NSMenuItem* helpItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:helpItem];
  NSMenu* helpMenu = [[[NSMenu alloc] initWithTitle:nsTr("帮助", "Help")] autorelease];
  [helpMenu addItemWithTitle:nsTr("使用说明与快速上手...", "User Guide...") action:@selector(showHelpAction:) keyEquivalent:@"?"];
  helpItem.submenu = helpMenu;

  [NSApp setMainMenu:mainMenu];
}

// ---- Main Window Layout ----
- (void)relayoutMain {
  if (!mainWindow || !mainRoot) return;
  NSRect cb = mainWindow.contentView.bounds;
  mainRoot.frame = cb;
  double W = cb.size.width, H = cb.size.height;
  double pad = 14.0, cw = W - pad * 2, y = pad;

  double headerH = 88.0;
  headerBox.frame = NSMakeRect(pad, y, cw, headerH);
  {
    double startW = 104.0, lockW = 86.0, copyW = 74.0;
    startButton.frame = NSMakeRect(cw - 12 - startW, 12, startW, 28);
    lockButton.frame = NSMakeRect(cw - 12 - startW - 8 - lockW, 12, lockW, 28);
    copyIpButton.frame = NSMakeRect(cw - 12 - copyW, 46, copyW, 23);

    double rightLimit = lockButton.hidden ? (cw - 12 - startW - 10) : (cw - 12 - startW - 8 - lockW - 10);
    statusDotLabel.frame = NSMakeRect(12, 14, 16, 20);
    statusLabel.frame = NSMakeRect(28, 14, std::max(160.0, rightLimit - 28), 20);
    infoSummaryLabel.frame = NSMakeRect(14, 42, std::max(180.0, cw - 12 - copyW - 26), 18);
    subInfoLabel.frame = NSMakeRect(14, 64, cw - 28, 17);
  }
  y += headerH + 8.0;

  if (!permBannerBox.hidden) {
    double banH = 40.0;
    permBannerBox.frame = NSMakeRect(pad, y, cw, banH);
    permSettingsBtn.frame = NSMakeRect(cw - 10 - 110, 7, 110, 26);
    permRequestBtn.frame = NSMakeRect(cw - 10 - 110 - 8 - 88, 7, 88, 26);
    permBannerLabel.frame = NSMakeRect(12, 11, std::max(120.0, cw - 236), 18);
    y += banH + 8.0;
  }

  if (!approveBannerBox.hidden) {
    double banH = 40.0;
    approveBannerBox.frame = NSMakeRect(pad, y, cw, banH);
    approveRejectBtn.frame = NSMakeRect(cw - 10 - 68, 7, 68, 26);
    approveAllowBtn.frame = NSMakeRect(cw - 10 - 68 - 8 - 110, 7, 110, 26);
    approveBannerLabel.frame = NSMakeRect(12, 11, std::max(120.0, cw - 216), 18);
    y += banH + 8.0;
  }

  if (!clipBannerBox.hidden) {
    double banH = 38.0;
    clipBannerBox.frame = NSMakeRect(pad, y, cw, banH);
    clipActionBtn.frame = NSMakeRect(cw - 10 - 88, 6, 88, 25);
    clipBannerLabel.frame = NSMakeRect(12, 10, std::max(120.0, cw - 120), 18);
    y += banH + 8.0;
  }

  double logH = std::max(160.0, H - y - pad);
  logBox.frame = NSMakeRect(pad, y, cw, logH);
  {
    logTitleLabel.frame = NSMakeRect(12, 9, 76, 19);
    double clrW = 68.0, cpW = 68.0, expW = 72.0, lvlW = 78.0;
    clearLogButton.frame = NSMakeRect(cw - 12 - clrW, 6, clrW, 23);
    copyLogButton.frame = NSMakeRect(cw - 12 - clrW - 6 - cpW, 6, cpW, 23);
    exportLogButton.frame = NSMakeRect(cw - 12 - clrW - 6 - cpW - 6 - expW, 6, expW, 23);
    logLevelPopup.frame = NSMakeRect(cw - 12 - clrW - 6 - cpW - 6 - expW - 8 - lvlW, 5, lvlW, 24);
    logHintLabel.frame = NSMakeRect(90, 10, std::max(80.0, cw - 90 - clrW - cpW - expW - lvlW - 44), 17);
    logScroll.frame = NSMakeRect(12, 34, cw - 24, std::max(80.0, logH - 46.0));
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

- (BOOL)windowShouldClose:(NSWindow*)sender {
  if (sender == mainWindow && cfg.closeToTray && !quittingApp) {
    [mainWindow orderOut:nil];
    return NO;
  }
  return YES;
}

- (void)windowWillClose:(NSNotification*)n {
  if (n.object == mainWindow && (!cfg.closeToTray || quittingApp)) {
    [NSApp terminate:nil];
  }
}

- (BOOL)applicationShouldHandleReopen:(NSApplication*)sender hasVisibleWindows:(BOOL)flag {
  (void)sender; (void)flag;
  [self showMainWindowAction:nil];
  return YES;
}

- (void)applicationDidFinishLaunching:(NSNotification*)n {
  (void)n;
  engine = nullptr;
  selectedScreenIndex = -1;
  localScreenW = 1920; localScreenH = 1080;
  lastPermOk = NO;
  quittingApp = NO;

  cfg = osyn::defaultConfig();
  {
    osyn::AppConfig loaded;
    std::string err;
    if (osyn::loadConfig([[self defaultConfigPath] UTF8String], loaded, err)) cfg = loaded;
  }
  [self sanitizeConfig];
  osyn::i18n::setLangFromConfig(cfg.language);
  [self setupMenus];
  [self setupStatusItem];

  if (auto sc = osyn::createScreenInfo(osyn::Backend::Real, 1920, 1080)) {
    auto vb = sc->virtualBounds();
    localScreenW = vb.w; localScreenH = vb.h;
    if (osyn::ScreenRect* h = cfg.hostScreen()) {
      h->monitors = sc->monitors();
      osyn::updateScreenSizePreserveAdjacency(cfg.screens, h->name, localScreenW, localScreenH);
    }
  }

  NSWindow* win = [[NSWindow alloc] initWithContentRect:NSMakeRect(140, 120, 820, 560)
      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
      backing:NSBackingStoreBuffered defer:NO];
  win.title = nsTr("OpenSynergy — 跨系统键鼠共享", "OpenSynergy — Cross-Platform Software KVM");
  win.minSize = NSMakeSize(680, 440);
  mainWindow = win;
  win.delegate = self;

  mainRoot = [[[FlippedView alloc] initWithFrame:win.contentView.bounds] autorelease];
  win.contentView = mainRoot;

  NSFont* bold13 = [NSFont boldSystemFontOfSize:13];
  NSFont* bold12 = [NSFont boldSystemFontOfSize:12.5];
  NSFont* reg12 = [NSFont systemFontOfSize:12];
  NSFont* small11 = [NSFont systemFontOfSize:11.5];

  headerBox = [self mkCardBox];
  [mainRoot addSubview:headerBox];
  NSView* hc = headerBox.contentView;
  statusDotLabel = [self mkLabel:@"●" font:[NSFont boldSystemFontOfSize:14] color:[NSColor tertiaryLabelColor]];
  [hc addSubview:statusDotLabel];
  statusLabel = [self mkLabel:nsTr("未启动（点击右侧「启动共享」或通过菜单「服务」开始运行）", "Stopped (click Start Sharing to begin)")
                         font:bold13 color:[NSColor labelColor]];
  [hc addSubview:statusLabel];
  infoSummaryLabel = [self mkLabel:@"" font:reg12 color:[NSColor labelColor]];
  [hc addSubview:infoSummaryLabel];
  subInfoLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  [hc addSubview:subInfoLabel];
  startButton = [self mkButton:nsTr("启动共享", "Start Sharing") action:@selector(startStop:) tooltip:nullptr];
  if (@available(macOS 11.0, *)) startButton.bezelColor = [NSColor controlAccentColor];
  [hc addSubview:startButton];
  lockButton = [self mkButton:nsTr("🔓 锁屏", "🔓 Lock") action:@selector(toggleLockAction:) tooltip:nullptr];
  lockButton.hidden = YES;
  [hc addSubview:lockButton];
  copyIpButton = [self mkButton:nsTr("复制 IP", "Copy IP") action:@selector(copyIpAction:) tooltip:nullptr];
  copyIpButton.controlSize = NSControlSizeSmall;
  [hc addSubview:copyIpButton];

  // Permission banner
  permBannerBox = [self mkCardBox];
  permBannerBox.fillColor = [NSColor colorWithCalibratedRed:0.96 green:0.58 blue:0.10 alpha:0.14];
  permBannerBox.borderColor = [NSColor systemOrangeColor];
  [mainRoot addSubview:permBannerBox];
  NSView* pc = permBannerBox.contentView;
  permBannerLabel = [self mkLabel:nsTr("⚠ 未获得「辅助功能」权限；勾选后请退出并重启应用。",
                                       "⚠ Accessibility permission required; enable & restart OpenSynergy.")
                             font:[NSFont systemFontOfSize:12 weight:NSFontWeightMedium] color:[NSColor labelColor]];
  [pc addSubview:permBannerLabel];
  permRequestBtn = [self mkButton:nsTr("请求授权", "Request") action:@selector(requestPermAction:) tooltip:nullptr];
  [pc addSubview:permRequestBtn];
  permSettingsBtn = [self mkButton:nsTr("打开系统设置", "Open Settings") action:@selector(openPermSettingsAction:) tooltip:nullptr];
  [pc addSubview:permSettingsBtn];

  // One-click pending client approval banner (P2)
  approveBannerBox = [self mkCardBox];
  approveBannerBox.fillColor = [NSColor colorWithCalibratedRed:0.16 green:0.55 blue:0.88 alpha:0.16];
  approveBannerBox.borderColor = [NSColor systemBlueColor];
  approveBannerBox.hidden = YES;
  [mainRoot addSubview:approveBannerBox];
  NSView* apc = approveBannerBox.contentView;
  approveBannerLabel = [self mkLabel:@"" font:[NSFont systemFontOfSize:12 weight:NSFontWeightMedium] color:[NSColor labelColor]];
  [apc addSubview:approveBannerLabel];
  approveAllowBtn = [self mkButton:nsTr("允许并加入", "Approve & Add") action:@selector(approvePendingAction:) tooltip:nullptr];
  [apc addSubview:approveAllowBtn];
  approveRejectBtn = [self mkButton:nsTr("拒绝", "Reject") action:@selector(rejectPendingAction:) tooltip:nullptr];
  [apc addSubview:approveRejectBtn];

  // Clipboard progress / lazy banner (P0/P2)
  clipBannerBox = [self mkCardBox];
  clipBannerBox.fillColor = [NSColor colorWithCalibratedRed:0.20 green:0.65 blue:0.38 alpha:0.14];
  clipBannerBox.borderColor = [NSColor systemGreenColor];
  clipBannerBox.hidden = YES;
  [mainRoot addSubview:clipBannerBox];
  NSView* cbc = clipBannerBox.contentView;
  clipBannerLabel = [self mkLabel:@"" font:small11 color:[NSColor labelColor]];
  [cbc addSubview:clipBannerLabel];
  clipActionBtn = [self mkButton:nsTr("取消", "Cancel") action:@selector(clipBannerAction:) tooltip:nullptr];
  clipActionBtn.controlSize = NSControlSizeSmall;
  [cbc addSubview:clipActionBtn];

  // Log card
  logBox = [self mkCardBox];
  [mainRoot addSubview:logBox];
  NSView* lc = logBox.contentView;
  logTitleLabel = [self mkLabel:nsTr("运行日志", "Logs") font:bold12 color:[NSColor labelColor]];
  [lc addSubview:logTitleLabel];
  logHintLabel = [self mkLabel:nsTr("记录连接握手、加密指纹、跨屏与剪贴板日志", "Connection, encryption, switching & clipboard logs")
                          font:small11 color:[NSColor secondaryLabelColor]];
  [lc addSubview:logHintLabel];
  logLevelPopup = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
  logLevelPopup.controlSize = NSControlSizeSmall;
  [logLevelPopup addItemsWithTitles:@[@"Debug", @"Info"]];
  [logLevelPopup selectItemAtIndex:1];
  logLevelPopup.target = self; logLevelPopup.action = @selector(logLevelChanged:);
  [lc addSubview:logLevelPopup];
  exportLogButton = [self mkButton:nsTr("导出日志", "Export") action:@selector(exportLogAction:) tooltip:nullptr];
  exportLogButton.controlSize = NSControlSizeSmall;
  [lc addSubview:exportLogButton];
  copyLogButton = [self mkButton:nsTr("复制", "Copy") action:@selector(copyLogAction:) tooltip:nullptr];
  copyLogButton.controlSize = NSControlSizeSmall;
  [lc addSubview:copyLogButton];
  clearLogButton = [self mkButton:nsTr("清空", "Clear") action:@selector(clearLogAction:) tooltip:nullptr];
  clearLogButton.controlSize = NSControlSizeSmall;
  [lc addSubview:clearLogButton];

  logScroll = [[[NSScrollView alloc] initWithFrame:NSZeroRect] autorelease];
  logScroll.hasVerticalScroller = YES; logScroll.autohidesScrollers = YES; logScroll.borderType = NSBezelBorder;
  logView = [[[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 760, 260)] autorelease];
  logView.editable = NO;
  logView.verticallyResizable = YES; logView.horizontallyResizable = NO;
  logView.autoresizingMask = NSViewWidthSizable;
  logView.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
  logView.textColor = [NSColor textColor];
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
  [self appendLog:[NSString stringWithFormat:@"OpenSynergy 0.0.2 ready. Config: %@", [self defaultConfigPath]]];

  statusTimer = [NSTimer scheduledTimerWithTimeInterval:0.5
                                                 target:self
                                               selector:@selector(updateStatusTick:)
                                               userInfo:nil
                                                repeats:YES];
  [self relayoutMain];
  [win center];
  [win makeKeyAndOrderFront:nil];
  [NSApp activateIgnoringOtherApps:YES];

  if (cfg.autoStartSharing) {
    [self startStop:nil];
  }
}

- (void)applicationWillTerminate:(NSNotification*)n {
  (void)n;
  uiDiscovery.stop();
  osyn::Logger::instance().setSink(nullptr);
  if (statusTimer) { [statusTimer invalidate]; statusTimer = nil; }
  if (engine) { engine->stop(); delete engine; engine = nullptr; }
  if (statusItem) {
    [[NSStatusBar systemStatusBar] removeStatusItem:statusItem];
    [statusItem release]; statusItem = nil;
  }
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
  (void)sender;
  return !cfg.closeToTray;
}
@end

int main(int argc, const char* argv[]) {
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
      std::printf("OpenSynergy 0.0.2 (macOS GUI). Headless runs: use open-synergy-cli --help\n");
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
