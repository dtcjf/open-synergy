// OpenSynergy macOS GUI (AppKit, zero external frameworks, MRC).
// Unified cross-platform desktop utility architecture:
// - Single master window with Left Navigation Sidebar + Persistent Header Bar + Contextual Banners
// - 5 unified views: Overview, Screens & Devices (Canvas + Table + Per-Client Options),
//   Settings (General / Input & Clipboard / Security & Advanced), Logs, Help & Guide
// - Unified Top Menu Bar (Service / View / Tools / Edit / Help) & Menu Bar Status Item (Tray)
// - Native macOS Light & Dark mode semantic colors + SF Symbols (macOS 11+)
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
using osyn::ui::NavPage;
using osyn::ui::SettingsTab;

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

static NSImage* sfSymbol(NSString* name, CGFloat ptSize = 14.0) {
  if (@available(macOS 11.0, *)) {
    NSImage* img = [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
    if (img) {
      NSImageSymbolConfiguration* cfg = [NSImageSymbolConfiguration configurationWithPointSize:ptSize
                                                                                        weight:NSFontWeightMedium];
      NSImage* styled = [img imageWithSymbolConfiguration:cfg];
      if (styled) img = styled;
      [img setTemplate:YES];
      return img;
    }
  }
  return nil;
}

@interface FlippedView : NSView
@end
@implementation FlippedView
- (BOOL)isFlipped { return YES; }
@end

// Opaque semantic background surface for right-hand content area (Light & Dark mode).
@interface SurfaceView : FlippedView {
 @public
  double headerHeight;
}
@end
@implementation SurfaceView
- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  NSRect b = [self bounds];
  [[NSColor windowBackgroundColor] setFill];
  NSRectFill(b);
  if (headerHeight > 0.0) {
    NSRect hdr = NSMakeRect(0, 0, b.size.width, headerHeight);
    [[NSColor controlBackgroundColor] setFill];
    NSRectFill(hdr);
  }
}
@end

// Subtle 1px horizontal/vertical hairline divider.
@interface HairlineView : NSView
@end
@implementation HairlineView
- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  [[NSColor separatorColor] setFill];
  NSRectFill([self bounds]);
}
@end

// Clean rounded navigation item for the left sidebar.
@interface SidebarNavItem : NSView {
 @public
  int pageIndex;
  NSString* titleText;
  NSString* symbolName;
  NSString* badgeText;
  BOOL selected;
  BOOL hovered;
  BOOL warningBadge;
  id target;
  SEL action;
  NSTrackingArea* trackArea;
}
- (void)setTitle:(NSString*)t symbol:(NSString*)sym;
- (void)setBadge:(NSString*)b warning:(BOOL)warn;
- (void)setSelected:(BOOL)sel;
@end

@implementation SidebarNavItem
- (instancetype)initWithFrame:(NSRect)f {
  self = [super initWithFrame:f];
  if (self) {
    pageIndex = 0;
    titleText = [@"" retain];
    symbolName = [@"" retain];
    badgeText = [@"" retain];
    selected = NO;
    hovered = NO;
    warningBadge = NO;
    trackArea = nil;
  }
  return self;
}
- (void)dealloc {
  if (trackArea) { [self removeTrackingArea:trackArea]; [trackArea release]; trackArea = nil; }
  [titleText release];
  [symbolName release];
  [badgeText release];
  [super dealloc];
}
- (BOOL)isFlipped { return YES; }
- (void)setTitle:(NSString*)t symbol:(NSString*)sym {
  if (t && ![t isEqualToString:titleText]) {
    [titleText release];
    titleText = [t copy];
  }
  if (sym && ![sym isEqualToString:symbolName]) {
    [symbolName release];
    symbolName = [sym copy];
  }
  [self setNeedsDisplay:YES];
}
- (void)setBadge:(NSString*)b warning:(BOOL)warn {
  NSString* nb = b ? b : @"";
  if (![nb isEqualToString:badgeText] || warningBadge != warn) {
    [badgeText release];
    badgeText = [nb copy];
    warningBadge = warn;
    [self setNeedsDisplay:YES];
  }
}
- (void)setSelected:(BOOL)sel {
  if (selected != sel) {
    selected = sel;
    [self setNeedsDisplay:YES];
  }
}
- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (trackArea) { [self removeTrackingArea:trackArea]; [trackArea release]; trackArea = nil; }
  trackArea = [[NSTrackingArea alloc] initWithRect:self.bounds
                                           options:(NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect)
                                             owner:self userInfo:nil];
  [self addTrackingArea:trackArea];
}
- (void)mouseEntered:(NSEvent*)e { (void)e; hovered = YES; [self setNeedsDisplay:YES]; }
- (void)mouseExited:(NSEvent*)e { (void)e; hovered = NO; [self setNeedsDisplay:YES]; }
- (void)mouseDown:(NSEvent*)e {
  (void)e;
  if (target && action && [target respondsToSelector:action]) {
    [target performSelector:action withObject:self];
  }
}
- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  NSRect b = [self bounds];
  NSRect pill = NSInsetRect(b, 8.0, 1.0);
  if (selected) {
    NSColor* accent = [NSColor controlAccentColor];
    [[accent colorWithAlphaComponent:0.20] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:pill xRadius:7.0 yRadius:7.0] fill];
    // Left subtle accent indicator bar
    NSRect bar = NSMakeRect(pill.origin.x + 1.0, pill.origin.y + 7.0, 3.0, pill.size.height - 14.0);
    [accent setFill];
    [[NSBezierPath bezierPathWithRoundedRect:bar xRadius:1.5 yRadius:1.5] fill];
  } else if (hovered) {
    [[[NSColor labelColor] colorWithAlphaComponent:0.07] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:pill xRadius:7.0 yRadius:7.0] fill];
  }

  NSColor* iconColor = selected ? [NSColor controlAccentColor] : [NSColor labelColor];
  NSColor* textColor = [NSColor labelColor];
  CGFloat textX = pill.origin.x + 12.0;

  NSImage* sym = (symbolName.length > 0) ? sfSymbol(symbolName, 13.5) : nil;
  if (sym) {
    NSSize isz = sym.size;
    CGFloat drawW = std::min(16.0, isz.width);
    CGFloat drawH = std::min(16.0, isz.height);
    NSRect ir = NSMakeRect(pill.origin.x + 11.0 + (16.0 - drawW) * 0.5,
                           pill.origin.y + (pill.size.height - drawH) * 0.5,
                           drawW, drawH);
    NSImage* tinted = [NSImage imageWithSize:NSMakeSize(drawW, drawH) flipped:NO drawingHandler:^BOOL(NSRect dst) {
      [sym drawInRect:dst fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0];
      [iconColor set];
      NSRectFillUsingOperation(dst, NSCompositingOperationSourceAtop);
      return YES;
    }];
    [tinted drawInRect:ir fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:(selected ? 1.0 : 0.78)];
    textX = pill.origin.x + 34.0;
  }

  CGFloat rightEdge = pill.origin.x + pill.size.width - 10.0;
  if (badgeText.length > 0) {
    NSDictionary* bAttrs = @{
      NSFontAttributeName: [NSFont monospacedDigitSystemFontOfSize:10.5 weight:NSFontWeightSemibold],
      NSForegroundColorAttributeName: warningBadge ? [NSColor systemOrangeColor] : [NSColor secondaryLabelColor]
    };
    NSSize bsz = [badgeText sizeWithAttributes:bAttrs];
    CGFloat bw = std::max(18.0, bsz.width + 10.0);
    CGFloat bh = 17.0;
    NSRect br = NSMakeRect(rightEdge - bw, pill.origin.y + (pill.size.height - bh) * 0.5, bw, bh);
    NSColor* bgCol = warningBadge
        ? [[NSColor systemOrangeColor] colorWithAlphaComponent:0.18]
        : [[NSColor labelColor] colorWithAlphaComponent:0.10];
    [bgCol setFill];
    [[NSBezierPath bezierPathWithRoundedRect:br xRadius:8.5 yRadius:8.5] fill];
    [badgeText drawAtPoint:NSMakePoint(br.origin.x + (bw - bsz.width) * 0.5, br.origin.y + (bh - bsz.height) * 0.5 - 0.5)
            withAttributes:bAttrs];
    rightEdge = br.origin.x - 6.0;
  }

  NSMutableParagraphStyle* ps = [[[NSMutableParagraphStyle alloc] init] autorelease];
  ps.lineBreakMode = NSLineBreakByTruncatingTail;
  NSDictionary* tAttrs = @{
    NSFontAttributeName: selected ? [NSFont systemFontOfSize:12.5 weight:NSFontWeightSemibold]
                                  : [NSFont systemFontOfSize:12.5 weight:NSFontWeightRegular],
    NSForegroundColorAttributeName: textColor,
    NSParagraphStyleAttributeName: ps
  };
  NSSize tsz = [titleText sizeWithAttributes:tAttrs];
  NSRect tr = NSMakeRect(textX, pill.origin.y + (pill.size.height - tsz.height) * 0.5 - 0.5,
                         std::max(20.0, rightEdge - textX), tsz.height + 2.0);
  [titleText drawInRect:tr withAttributes:tAttrs];
}
@end

@class MacController;

// Upgraded precision blueprint screen topology canvas.
@interface LayoutView : NSView {
 @public
  std::vector<osyn::ScreenRect>* screensPtr;
  std::set<std::string> connectedNames;
  std::string activeScreenName;
  BOOL engineRunning;
  int selectedIndex;
  osyn::ui::LayoutDragSession dragSession;
  id controller;
}
- (void)cancelDragIfNeeded;
@end

@implementation LayoutView
- (instancetype)initWithFrame:(NSRect)f {
  self = [super initWithFrame:f];
  selectedIndex = -1;
  dragSession.reset();
  engineRunning = NO;
  return self;
}
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)event {
  (void)event;
  return YES;
}
- (double)legendHeight { return 26.0; }

- (void)resetCursorRects {
  [super resetCursorRects];
  NSRect b = [self bounds];
  NSRect canvasRect = NSMakeRect(0, 0, b.size.width, std::max(0.0, b.size.height - [self legendHeight]));
  if (canvasRect.size.width > 0 && canvasRect.size.height > 0) {
    [self addCursorRect:canvasRect
                 cursor:(dragSession.active() ? [NSCursor closedHandCursor] : [NSCursor openHandCursor])];
  }
}

- (void)cancelDragIfNeeded {
  if (screensPtr && dragSession.active()) {
    dragSession.cancel(*screensPtr);
    [[self window] invalidateCursorRectsForView:self];
    [self setNeedsDisplay:YES];
  }
}

- (osyn::ui::CanvasTransform)currentTransform {
  NSRect b = [self bounds];
  double availH = std::max(20.0, b.size.height - [self legendHeight]);
  std::vector<osyn::ScreenRect> empty;
  return osyn::ui::computeCanvasTransform(screensPtr ? *screensPtr : empty, b.size.width, availH, 16.0);
}

- (void)drawRect:(NSRect)rect {
  (void)rect;
  NSRect b = [self bounds];
  double legH = [self legendHeight];
  NSRect canvasRect = NSMakeRect(0, 0, b.size.width, std::max(0.0, b.size.height - legH));

  NSBezierPath* outerClip = [NSBezierPath bezierPathWithRoundedRect:b xRadius:8 yRadius:8];
  [NSGraphicsContext saveGraphicsState];
  [outerClip addClip];

  // Calm precision dark slate blueprint surface
  [[NSColor colorWithCalibratedRed:0.105 green:0.125 blue:0.155 alpha:1.0] setFill];
  NSRectFill(b);

  // Subtle architectural dot grid
  [[NSColor colorWithCalibratedWhite:1.0 alpha:0.08] setFill];
  for (double gx = 20.0; gx < canvasRect.size.width; gx += 20.0) {
    for (double gy = 20.0; gy < canvasRect.size.height; gy += 20.0) {
      NSRectFill(NSMakeRect(gx, gy, 1.5, 1.5));
    }
  }

  if (screensPtr) {
    osyn::ui::CanvasTransform tf = (dragSession.active() && dragSession.tf.scale > 0) ? dragSession.tf : [self currentTransform];
    const double pad = 16.0;
    const double scale = tf.scale;
    const int ox = tf.ox, oy = tf.oy;

    if (screensPtr->size() == 1) {
      const auto& h = (*screensPtr)[0];
      NSRect ghost = NSMakeRect(pad + (h.x + h.w + 40 - ox) * scale,
                                pad + (h.y - oy) * scale,
                                std::max(84.0, h.w * scale),
                                std::max(54.0, h.h * scale));
      NSBezierPath* gp = [NSBezierPath bezierPathWithRoundedRect:ghost xRadius:6 yRadius:6];
      CGFloat dash[2] = {5.0, 4.0};
      [gp setLineDash:dash count:2 phase:0.0];
      gp.lineWidth = 1.4;
      [[NSColor colorWithCalibratedWhite:1.0 alpha:0.035] setFill];
      [gp fill];
      [[NSColor colorWithCalibratedWhite:0.78 alpha:0.42] setStroke];
      [gp stroke];

      NSMutableParagraphStyle* ps = [[[NSMutableParagraphStyle alloc] init] autorelease];
      ps.alignment = NSTextAlignmentCenter;
      NSDictionary* gAttrs = @{
        NSFontAttributeName: [NSFont systemFontOfSize:11],
        NSForegroundColorAttributeName: [NSColor colorWithCalibratedWhite:0.80 alpha:0.85],
        NSParagraphStyleAttributeName: ps
      };
      NSString* tip = nsTr("在下方添加被控机\n然后拖动至此排列边缘",
                           "Add a client below\nand drag to arrange edges");
      NSSize tsz = [tip sizeWithAttributes:gAttrs];
      NSRect trRect = NSMakeRect(ghost.origin.x + 6,
                                 ghost.origin.y + std::max(4.0, (ghost.size.height - tsz.height) * 0.5),
                                 std::max(10.0, ghost.size.width - 12), tsz.height + 4);
      [tip drawInRect:trRect withAttributes:gAttrs];
    }

    NSMutableParagraphStyle* truncPs = [[[NSMutableParagraphStyle alloc] init] autorelease];
    truncPs.lineBreakMode = NSLineBreakByTruncatingTail;
    NSDictionary* titleAttrs = @{
      NSFontAttributeName: [NSFont systemFontOfSize:12 weight:NSFontWeightSemibold],
      NSForegroundColorAttributeName: [NSColor whiteColor],
      NSParagraphStyleAttributeName: truncPs
    };
    NSDictionary* subAttrs = @{
      NSFontAttributeName: [NSFont systemFontOfSize:10.5],
      NSForegroundColorAttributeName: [NSColor colorWithCalibratedWhite:0.94 alpha:0.88],
      NSParagraphStyleAttributeName: truncPs
    };
    NSDictionary* badgeAttrs = @{
      NSFontAttributeName: [NSFont systemFontOfSize:9.5 weight:NSFontWeightBold],
      NSForegroundColorAttributeName: [NSColor colorWithCalibratedRed:0.12 green:0.10 blue:0.02 alpha:1.0]
    };

    auto drawScreenCard = [&](size_t i) {
      auto& s = (*screensPtr)[i];
      bool online = !s.isHost && connectedNames.count(s.name) != 0;
      bool isActive = engineRunning && ((s.isHost && activeScreenName.empty()) ||
                                        (!s.isHost && activeScreenName == s.name));
      bool isSelected = (int(i) == selectedIndex);
      bool isDragging = (int(i) == dragSession.draggingIndex);

      NSRect r = NSMakeRect(pad + (s.x - ox) * scale,
                            pad + (s.y - oy) * scale,
                            std::max(28.0, s.w * scale),
                            std::max(28.0, s.h * scale));
      CGFloat fillAlpha = isDragging ? 0.90 : 1.0;
      NSColor* fill = s.isHost
          ? [NSColor colorWithCalibratedRed:0.15 green:0.42 blue:0.76 alpha:fillAlpha]
          : (online ? [NSColor colorWithCalibratedRed:0.15 green:0.55 blue:0.36 alpha:fillAlpha]
                    : [NSColor colorWithCalibratedRed:0.28 green:0.33 blue:0.40 alpha:fillAlpha]);

      // Subtle card shadow
      if (isDragging || isSelected) {
        NSRect sh = NSOffsetRect(r, 0, 2);
        [[NSColor colorWithCalibratedWhite:0.0 alpha:0.32] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:sh xRadius:6 yRadius:6] fill];
      }

      NSBezierPath* card = [NSBezierPath bezierPathWithRoundedRect:r xRadius:6 yRadius:6];
      [fill setFill];
      [card fill];

      // Subtle top highlight stripe inside card
      NSRect topBar = NSMakeRect(r.origin.x + 1, r.origin.y + 1, std::max(0.0, r.size.width - 2), 2.0);
      [[NSColor colorWithCalibratedWhite:1.0 alpha:0.18] setFill];
      NSRectFill(topBar);

      // Multi-monitor sub-screen dividers
      if (s.monitors.size() > 1) {
        int minMx = s.monitors[0].x, minMy = s.monitors[0].y;
        for (const auto& m : s.monitors) {
          minMx = std::min(minMx, m.x);
          minMy = std::min(minMy, m.y);
        }
        [[NSColor colorWithCalibratedWhite:1.0 alpha:0.26] setStroke];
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
        card.lineWidth = 2.8;
      } else if (isDragging || isSelected) {
        [[NSColor colorWithCalibratedRed:0.56 green:0.84 blue:1.0 alpha:1.0] setStroke];
        card.lineWidth = isDragging ? 2.8 : 2.2;
      } else {
        [[NSColor colorWithCalibratedWhite:1.0 alpha:0.45] setStroke];
        card.lineWidth = 1.1;
      }
      [card stroke];

      [NSGraphicsContext saveGraphicsState];
      [card addClip];

      NSString* statusTag = s.isHost ? nsTr("主机", "Host")
                                     : (online ? nsTr("● 在线", "● Online") : nsTr("○ 离线", "○ Offline"));
      NSString* label = [NSString stringWithFormat:@"%@%@", s.isHost ? @"★ " : @"", nsStr(s.name)];
      double innerCardW = std::max(10.0, r.size.width - 18.0);
      [label drawInRect:NSMakeRect(r.origin.x + 9, r.origin.y + 7, innerCardW, 17) withAttributes:titleAttrs];

      if (r.size.height >= 42) {
        NSString* monStr = s.monitors.size() > 1
            ? [NSString stringWithFormat:@" (%zu %@)", s.monitors.size(), nsTr("屏", "mon")] : @"";
        NSString* sub = [NSString stringWithFormat:@"%@ · %d×%d%@", statusTag, s.w, s.h, monStr];
        [sub drawInRect:NSMakeRect(r.origin.x + 9, r.origin.y + 25, innerCardW, 15) withAttributes:subAttrs];
      }
      if (r.size.height >= 60 && !s.isHost) {
        std::string opts = osyn::ui::formatClientOptionsSummary(s);
        NSMutableArray* tags = [NSMutableArray array];
        if (opts != "-" && opts != tr("默认", "Default")) [tags addObject:nsStr(opts)];
        if (!s.ip.empty()) [tags addObject:nsStr(s.ip)];
        if (tags.count > 0) {
          [[tags componentsJoinedByString:@" · "] drawInRect:NSMakeRect(r.origin.x + 9, r.origin.y + 42, innerCardW, 15)
                                              withAttributes:subAttrs];
        }
      }
      if (isActive && r.size.width >= 70 && r.size.height >= 36) {
        NSString* pill = nsTr("▶ 控制中", "▶ Active");
        NSSize psz = [pill sizeWithAttributes:badgeAttrs];
        NSRect pr = NSMakeRect(r.origin.x + r.size.width - psz.width - 14,
                               r.origin.y + r.size.height - psz.height - 9,
                               psz.width + 10, psz.height + 4);
        [[NSColor colorWithCalibratedRed:0.98 green:0.78 blue:0.28 alpha:0.96] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:pr xRadius:4 yRadius:4] fill];
        [pill drawAtPoint:NSMakePoint(pr.origin.x + 5, pr.origin.y + 2) withAttributes:badgeAttrs];
      }
      [NSGraphicsContext restoreGraphicsState];
    };

    for (size_t i = 0; i < screensPtr->size(); ++i) {
      if (int(i) == dragSession.draggingIndex) continue;
      drawScreenCard(i);
    }
    if (dragSession.active() && size_t(dragSession.draggingIndex) < screensPtr->size()) {
      drawScreenCard(size_t(dragSession.draggingIndex));
    }

    auto edges = osyn::sharedEdges(*screensPtr);
    for (auto& e : edges) {
      NSPoint p1 = NSMakePoint(pad + (e.x1 - ox) * scale, pad + (e.y1 - oy) * scale);
      NSPoint p2 = NSMakePoint(pad + (e.x2 - ox) * scale, pad + (e.y2 - oy) * scale);
      [[NSColor colorWithCalibratedRed:0.22 green:0.95 blue:0.48 alpha:0.32] setStroke];
      NSBezierPath* glow = [NSBezierPath bezierPath];
      glow.lineWidth = 7.0;
      [glow moveToPoint:p1]; [glow lineToPoint:p2]; [glow stroke];

      [[NSColor colorWithCalibratedRed:0.28 green:0.96 blue:0.50 alpha:1.0] setStroke];
      NSBezierPath* line = [NSBezierPath bezierPath];
      line.lineWidth = 3.2;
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
      [[NSColor colorWithCalibratedRed:0.32 green:0.98 blue:0.52 alpha:1.0] setFill];
      [[NSBezierPath bezierPathWithRoundedRect:br xRadius:4 yRadius:4] fill];
      [sym drawAtPoint:NSMakePoint(br.origin.x + 3, br.origin.y + 1) withAttributes:sAttrs];
    }
  }

  // Crisp Legend Bar
  NSRect legRect = NSMakeRect(0, b.size.height - legH, b.size.width, legH);
  [[NSColor colorWithCalibratedRed:0.075 green:0.090 blue:0.115 alpha:0.96] setFill];
  NSRectFill(legRect);
  NSDictionary* legAttrs = @{
    NSFontAttributeName: [NSFont systemFontOfSize:10.5],
    NSForegroundColorAttributeName: [NSColor colorWithCalibratedWhite:0.84 alpha:1.0]
  };
  double lx = 12.0, ly = legRect.origin.y + 6.0;
  auto drawSwatch = [&](NSColor* col, NSString* text, BOOL isLine) {
    if (isLine) {
      [col setFill];
      [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(lx, ly + 5, 14, 3) xRadius:1.5 yRadius:1.5] fill];
      lx += 18;
    } else {
      [col setFill];
      [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(lx, ly + 2, 10, 10) xRadius:2.5 yRadius:2.5] fill];
      lx += 14;
    }
    [text drawAtPoint:NSMakePoint(lx, ly) withAttributes:legAttrs];
    lx += [text sizeWithAttributes:legAttrs].width + 16;
  };
  drawSwatch([NSColor colorWithCalibratedRed:0.15 green:0.42 blue:0.76 alpha:1.0], nsTr("★ 主机", "★ Host"), NO);
  drawSwatch([NSColor colorWithCalibratedRed:0.15 green:0.55 blue:0.36 alpha:1.0], nsTr("● 在线", "● Online"), NO);
  drawSwatch([NSColor colorWithCalibratedRed:0.28 green:0.33 blue:0.40 alpha:1.0], nsTr("○ 离线", "○ Offline"), NO);
  drawSwatch([NSColor colorWithCalibratedRed:0.28 green:0.96 blue:0.50 alpha:1.0], nsTr("可穿越边", "Shared Edge"), YES);
  drawSwatch([NSColor colorWithCalibratedRed:0.98 green:0.75 blue:0.24 alpha:1.0], nsTr("▶ 控制中", "▶ Active"), NO);

  [NSGraphicsContext restoreGraphicsState];
  [[NSColor colorWithCalibratedWhite:0.30 alpha:0.55] setStroke];
  outerClip.lineWidth = 1.0;
  [outerClip stroke];
}

- (void)mouseDown:(NSEvent*)event {
  NSPoint viewPt = [self convertPoint:event.locationInWindow fromView:nil];
  if (viewPt.y > [self bounds].size.height - [self legendHeight]) return;
  osyn::ui::CanvasTransform tf = [self currentTransform];
  int hit = screensPtr ? dragSession.begin(*screensPtr, tf, 16.0, viewPt.x, viewPt.y, 28.0) : -1;
  if (hit >= 0) {
    selectedIndex = hit;
    [[NSCursor closedHandCursor] set];
  }
  [self setNeedsDisplay:YES];
  if ([controller respondsToSelector:@selector(layoutSelectionChanged:)]) {
    [controller performSelector:@selector(layoutSelectionChanged:) withObject:@(selectedIndex)];
  }
}

- (void)mouseDragged:(NSEvent*)event {
  if (!screensPtr || !dragSession.active()) return;
  NSPoint cur = [self convertPoint:event.locationInWindow fromView:nil];
  if (dragSession.update(*screensPtr, cur.x, cur.y)) {
    [self setNeedsDisplay:YES];
  }
}

- (void)mouseUp:(NSEvent*)event {
  (void)event;
  bool changed = screensPtr ? dragSession.finish(*screensPtr) : false;
  [[self window] invalidateCursorRectsForView:self];
  [self setNeedsDisplay:YES];
  if (changed && [controller respondsToSelector:@selector(layoutDidChange)]) {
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
  std::vector<osyn::NetworkInterface> cachedNics;
  std::string lastNicsSig;
  std::string selectedLocalNicId;
  int nicPollCounter;
  int localScreenW;
  int localScreenH;
  BOOL lastPermOk;
  BOOL quittingApp;
  BOOL syncingUI;
  BOOL configDirty;
  NavPage activePage;
  SettingsTab activeSettingsTab;

  // Menu Bar Status Item (System Tray)
  NSStatusItem* statusItem;
  NSMenu* trayMenu;
  NSMenuItem* trayStatusItem;
  NSMenuItem* trayStartItem;
  NSMenuItem* trayReturnHostItem;
  NSMenuItem* trayClipItem;
  NSMenuItem* trayLangAutoItem;
  NSMenuItem* trayLangZhItem;
  NSMenuItem* trayLangEnItem;

  // Top Menus
  NSMenuItem* menuStartItem;
  NSMenuItem* menuReturnHostItem;
  NSMenuItem* menuNavItems[osyn::ui::kNavPageCount];
  NSMenuItem* menuRoleHostItem;
  NSMenuItem* menuRoleClientItem;
  NSMenuItem* menuClipSyncItem;
  NSMenuItem* menuCopyIpItem;
  NSMenuItem* menuLangAutoItem;
  NSMenuItem* menuLangZhItem;
  NSMenuItem* menuLangEnItem;

  // Main Unified Window
  NSWindow* mainWindow;
  FlippedView* rootView;

  // Left Sidebar
  NSVisualEffectView* sidebarBg;
  FlippedView* sidebarView;
  HairlineView* sidebarDivider;
  NSImageView* brandIconView;
  NSTextField* brandTitleLabel;
  NSTextField* brandSubLabel;
  SidebarNavItem* navItems[osyn::ui::kNavPageCount];
  HairlineView* navBottomDivider;
  NSBox* sidebarStatusBox;
  NSTextField* sidebarStatusDot;
  NSTextField* sidebarStatusTitle;
  NSTextField* sidebarStatusSub;

  // Right Content Area: Header Bar + Global Banners + Page Stage
  SurfaceView* contentArea;
  NSTextField* pageTitleLabel;
  NSTextField* pageSubtitleLabel;
  NSTextField* dirtyLabel;
  NSButton* saveButton;
  NSButton* startButton;
  HairlineView* headerDivider;

  // Global Contextual Banners
  NSBox* permBannerBox;
  NSTextField* permBannerLabel;
  NSButton* permRequestBtn;
  NSButton* permSettingsBtn;

  NSBox* approveBannerBox;
  NSTextField* approveBannerLabel;
  NSButton* approveAllowBtn;
  NSButton* approveRejectBtn;
  std::string pendingApproveName;
  std::string pendingApproveFp;

  NSBox* clipBannerBox;
  NSTextField* clipBannerLabel;
  NSButton* clipActionBtn;

  // Page 0: Overview
  FlippedView* overviewPage;
  NSBox* ovStatusCard;
  NSTextField* ovStatusDot;
  NSTextField* ovStatusLabel;
  NSButton* ovReturnHostBtn;
  NSTextField* ovRoleCaption;
  NSSegmentedControl* roleSegment;
  NSTextField* roleDescLabel;

  NSBox* ovNetCard;
  NSTextField* ovNetTitle;
  NSTextField* nameCaptionLabel;
  NSTextField* nameField;
  NSTextField* portLabel;
  NSTextField* portField;
  NSTextField* ovBindSummaryLabel;
  NSTextField* ipCaptionLabel;
  NSPopUpButton* ipPopup;
  NSButton* copyIpBtn;
  NSButton* refreshIpBtn;
  HairlineView* ovNetDivider;
  // Host sub-section
  FlippedView* ovHostSection;
  NSTextField* ovHostStatsLabel;
  NSTextField* ovHostSecLabel;
  NSButton* ovGoScreensBtn;
  NSButton* ovGoSecurityBtn;
  // Client sub-section
  FlippedView* ovClientSection;
  NSTextField* serverLabel;
  NSTextField* serverHostField;
  NSTextField* clientConnLabel;
  NSTextField* discLabel;
  NSPopUpButton* discPopup;
  NSButton* discScanBtn;
  NSButton* discUseBtn;
  NSTextField* ovClientSecLabel;

  NSBox* ovQuickCard;
  NSTextField* ovQuickTitle;
  NSButton* ovClipCheck;
  NSTextField* ovClipSummaryLabel;
  NSButton* ovClipMoreBtn;
  HairlineView* ovQuickDivider;
  NSTextField* ovLangLabel;
  NSPopUpButton* ovLangPopup;
  NSTextField* ovPermCaption;
  NSTextField* ovPermStatusLabel;
  NSButton* ovPermActionBtn;

  // Page 1: Screens & Devices (Unified Layout + Devices Table + Per-Client Options)
  FlippedView* screensPage;
  NSBox* clientModeNoticeBox;
  NSTextField* clientModeNoticeLabel;
  NSButton* switchHostQuickBtn;

  NSBox* canvasCard;
  NSTextField* layoutSummaryLabel;
  NSTextField* quickPlaceLabel;
  NSButton* placeLeftBtn;
  NSButton* placeRightBtn;
  NSButton* placeTopBtn;
  NSButton* placeBottomBtn;
  LayoutView* layoutView;
  NSTextField* layoutHintLabel;

  NSBox* devicesCard;
  NSTextField* devicesTitleLabel;
  NSTextField* newNameField;
  NSTextField* newIpField;
  NSButton* addButton;
  NSButton* removeButton;
  NSScrollView* tableScroll;
  NSTableView* tableView;
  HairlineView* optDivider;
  NSTextField* machOptTitle;
  NSButton* optSwapCmdCtrl;
  NSButton* optInvertScrollV;
  NSButton* optInvertScrollH;
  NSTextField* optScaleLabel;
  NSPopUpButton* optScalePopup;

  // Page 2: Settings (Tabbed)
  FlippedView* settingsPage;
  NSSegmentedControl* settingsTabSegment;

  // Settings Tab 0: General & System
  FlippedView* settingsGeneralTab;
  NSBox* setStartupCard;
  NSTextField* setStartupTitle;
  NSButton* autoStartCheck;
  NSButton* launchLoginCheck;
  NSButton* closeTrayCheck;

  NSBox* setLangCard;
  NSTextField* setLangTitle;
  NSTextField* cfgLangLabel;
  NSPopUpButton* cfgLangPopup;
  NSTextField* cfgLangHintLabel;

  NSBox* setSysCard;
  NSTextField* setSysTitle;
  NSTextField* setPermStatusLabel;
  NSTextField* setPermDescLabel;
  NSButton* setPermReqBtn;
  NSButton* setPermOpenBtn;

  // Settings Tab 1: Input & Clipboard
  FlippedView* settingsInputTab;
  NSBox* setClipCard;
  NSTextField* setClipTitle;
  NSButton* clipSyncCheck;
  NSTextField* clipMaxLabel;
  NSTextField* clipMaxField;
  NSTextField* clipTypesLabel;
  NSButton* clipTextCheck;
  NSButton* clipImgCheck;
  NSButton* clipFileCheck;
  NSButton* clipLazyCheck;
  NSButton* dragDropCheck;

  NSBox* setEdgeCard;
  NSTextField* setEdgeTitle;
  NSTextField* deadCornerLabel;
  NSTextField* deadCornerField;
  NSTextField* delayLabel;
  NSTextField* delayField;
  NSButton* reqModCheck;
  NSButton* doubleTapCheck;

  NSBox* setErgoCard;
  NSTextField* setErgoTitle;
  NSButton* hotkeysCheck;
  NSButton* wakeCheck;
  NSButton* visualCueCheck;

  // Settings Tab 2: Security & Advanced
  FlippedView* settingsSecTab;
  NSBox* setSecCard;
  NSTextField* setSecTitle;
  NSTextField* setSecLockHint;
  NSButton* encryptCheck;
  NSButton* requirePairCheck;
  NSTextField* pinLabel;
  NSTextField* pinField;
  NSTextField* fpCaptionLabel;
  NSTextField* fpValueLabel;

  NSBox* setAdvCard;
  NSTextField* setAdvTitle;
  NSButton* discoveryCheck;
  NSTextField* netIfaceLabel;
  NSPopUpButton* netIfacePopup;
  NSTextField* backendLabel;
  NSPopUpButton* backendPopup;
  NSTextField* configPathCaption;
  NSTextField* configPathValue;

  // Page 3: Logs
  FlippedView* logsPage;
  NSBox* logCard;
  NSTextField* logLevelLabel;
  NSPopUpButton* logLevelPopup;
  NSButton* exportLogButton;
  NSButton* copyLogButton;
  NSButton* clearLogButton;
  NSScrollView* logScroll;
  NSTextView* logView;

  // Page 4: Help & Guide
  FlippedView* helpPage;
  NSBox* helpTopCard;
  NSTextField* helpVersionLabel;
  NSTextField* helpSubtitleLabel;
  NSTextField* helpShortcutsTitle;
  NSTextField* helpShortcutsLabel;
  NSBox* helpBodyCard;
  NSScrollView* helpScroll;
  NSTextView* helpTextView;
}
- (void)appendLog:(NSString*)line;
- (void)layoutDidChange;
- (void)layoutSelectionChanged:(NSNumber*)indexNum;
- (void)selectPage:(NavPage)page;
- (void)selectSettingsTab:(SettingsTab)tab;
- (void)refreshAllViews;
- (void)relayoutMain;
- (void)applyLocalizedTexts;
@end

@implementation MacController

- (NSString*)defaultConfigPath {
  if (g_configPath) return g_configPath;
  return [NSHomeDirectory() stringByAppendingPathComponent:@".open-synergy.conf"];
}

- (BOOL)checkAccessibilityGranted {
  return AXIsProcessTrusted() && CGPreflightPostEventAccess();
}

- (void)markConfigDirty:(BOOL)dirty {
  BOOL changed = (configDirty != dirty);
  configDirty = dirty;
  [self updateHeaderDirtyState];
  if (changed) [self relayoutMain];
}

- (void)updateHeaderDirtyState {
  if (!dirtyLabel) return;
  if (configDirty) {
    dirtyLabel.stringValue = nsTr("● 未保存", "● Unsaved");
    dirtyLabel.textColor = [NSColor systemOrangeColor];
  } else {
    dirtyLabel.stringValue = @"";
  }
}

- (void)appendLog:(NSString*)line {
  if (!line || !logView) return;
  NSString* lineCopy = [line copy];
  dispatch_async(dispatch_get_main_queue(), ^{
    if (self->logView) {
      NSDictionary* attrs = @{
        NSFontAttributeName: [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightRegular],
        NSForegroundColorAttributeName: [NSColor textColor]
      };
      NSAttributedString* as = [[[NSAttributedString alloc] initWithString:[lineCopy stringByAppendingString:@"\n"]
                                                                attributes:attrs] autorelease];
      [self->logView.textStorage appendAttributedString:as];
      if (self->logView.textStorage.length > 120000) {
        [self->logView.textStorage deleteCharactersInRange:NSMakeRange(0, 24000)];
      }
      [self->logView scrollRangeToVisible:NSMakeRange(self->logView.textStorage.length, 0)];
    }
    [lineCopy release];
  });
}

- (void)appendLogFromCpp:(std::string)line {
  __block std::string copy = std::move(line);
  dispatch_async(dispatch_get_main_queue(), ^{
    @autoreleasepool {
      if (!self->logView) return;
      NSString* ns = nsStr(copy);
      if (!ns) return;
      NSDictionary* attrs = @{
        NSFontAttributeName: [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightRegular],
        NSForegroundColorAttributeName: [NSColor textColor]
      };
      NSAttributedString* as = [[[NSAttributedString alloc] initWithString:[ns stringByAppendingString:@"\n"]
                                                                attributes:attrs] autorelease];
      [self->logView.textStorage appendAttributedString:as];
      if (self->logView.textStorage.length > 120000) {
        [self->logView.textStorage deleteCharactersInRange:NSMakeRange(0, 24000)];
      }
      [self->logView scrollRangeToVisible:NSMakeRange(self->logView.textStorage.length, 0)];
    }
  });
}

- (void)sanitizeConfig {
  osyn::ui::sanitizeAppConfig(cfg, "MacPC");
  if (cfg.identityKeyPath.empty()) {
    cfg.identityKeyPath = osyn::ui::defaultIdentityKeyPath([[self defaultConfigPath] UTF8String]);
  }
}

- (void)setLiveStatusDotColor:(NSColor*)color primaryText:(NSString*)text shortTitle:(NSString*)shortTitle shortSub:(NSString*)shortSub {
  if (ovStatusDot) ovStatusDot.textColor = color;
  if (ovStatusLabel) ovStatusLabel.stringValue = text;
  if (sidebarStatusDot) sidebarStatusDot.textColor = color;
  if (sidebarStatusTitle) sidebarStatusTitle.stringValue = shortTitle;
  if (sidebarStatusSub) sidebarStatusSub.stringValue = shortSub;
}

- (void)applyFormToModel {
  if (syncingUI) return;
  if (!engine) {
    if (roleSegment) cfg.role = (roleSegment.selectedSegment == 1) ? osyn::Role::Client : osyn::Role::Server;
    if (nameField) {
      std::string nm = trimNS(nameField.stringValue);
      if (!nm.empty()) cfg.name = nm;
    }
    if (portField) {
      int p = [portField.stringValue intValue];
      if (p > 0 && p <= 65535) { cfg.port = p; cfg.serverPort = p; }
    }
    if (serverHostField) {
      std::string host = trimNS(serverHostField.stringValue);
      if (!host.empty()) cfg.serverHost = host;
    }
    if (backendPopup) cfg.backend = ([backendPopup indexOfSelectedItem] == 1) ? osyn::Backend::Null : osyn::Backend::Real;
    if (encryptCheck) cfg.encryptionEnabled = (encryptCheck.state == NSControlStateValueOn);
    if (requirePairCheck) cfg.requirePairing = (requirePairCheck.state == NSControlStateValueOn);
    if (pinField) cfg.pairingPin = trimNS(pinField.stringValue);
    if (discoveryCheck) cfg.discoveryEnabled = (discoveryCheck.state == NSControlStateValueOn);
  }
  if (clipSyncCheck) cfg.clipboardSync = (clipSyncCheck.state == NSControlStateValueOn);
  if (clipMaxField) {
    int maxMB = [clipMaxField.stringValue intValue];
    if (maxMB >= 1 && maxMB <= 1024) cfg.clipboardMaxMB = maxMB;
  }
  if (clipTextCheck) cfg.clipSyncText = (clipTextCheck.state == NSControlStateValueOn);
  if (clipImgCheck) cfg.clipSyncImage = (clipImgCheck.state == NSControlStateValueOn);
  if (clipFileCheck) cfg.clipSyncFiles = (clipFileCheck.state == NSControlStateValueOn);
  if (clipLazyCheck) cfg.clipLazy = (clipLazyCheck.state == NSControlStateValueOn);
  if (deadCornerField) cfg.deadCornerPx = std::clamp([deadCornerField.stringValue intValue], 0, 300);
  if (delayField) cfg.switchDelayMs = std::clamp([delayField.stringValue intValue], 0, 2000);
  if (reqModCheck) cfg.switchRequireMod = (reqModCheck.state == NSControlStateValueOn);
  if (doubleTapCheck) cfg.doubleTapEdge = (doubleTapCheck.state == NSControlStateValueOn);
  if (hotkeysCheck) cfg.hotkeysEnabled = (hotkeysCheck.state == NSControlStateValueOn);
  if (autoStartCheck) cfg.autoStartSharing = (autoStartCheck.state == NSControlStateValueOn);
  if (launchLoginCheck) cfg.launchAtLogin = (launchLoginCheck.state == NSControlStateValueOn);
  if (closeTrayCheck) cfg.closeToTray = (closeTrayCheck.state == NSControlStateValueOn);
  if (wakeCheck) cfg.wakeOnEnter = (wakeCheck.state == NSControlStateValueOn);
  if (visualCueCheck) cfg.visualSwitchCue = (visualCueCheck.state == NSControlStateValueOn);
  if (dragDropCheck) cfg.dragDropEnabled = (dragDropCheck.state == NSControlStateValueOn);
  if (osyn::ScreenRect* h = cfg.hostScreen()) h->name = cfg.name;

  if (engine) {
    engine->updateLiveOptions(osyn::liveOptionsFromConfig(cfg));
  }
}

- (void)syncDiscoveryBrowserState {
  BOOL wantBrowser = (!engine && cfg.discoveryEnabled && cfg.role == osyn::Role::Client &&
                      activePage == NavPage::Overview && mainWindow && mainWindow.visible);
  if (wantBrowser) {
    uiDiscovery.startClientBrowser(cfg.discoveryPort, cfg.networkInterface);
  } else if (!engine) {
    uiDiscovery.stop();
  }
}

- (void)selectPage:(NavPage)page {
  if (activePage == NavPage::Screens && page != NavPage::Screens && layoutView) {
    [layoutView cancelDragIfNeeded];
  }
  activePage = page;
  for (int i = 0; i < osyn::ui::kNavPageCount; ++i) {
    if (navItems[i]) [navItems[i] setSelected:(i == int(page))];
  }
  overviewPage.hidden = (page != NavPage::Overview);
  screensPage.hidden = (page != NavPage::Screens);
  settingsPage.hidden = (page != NavPage::Settings);
  logsPage.hidden = (page != NavPage::Logs);
  helpPage.hidden = (page != NavPage::Help);

  pageTitleLabel.stringValue = nsUtf8(osyn::ui::navPageTitle(page));
  pageSubtitleLabel.stringValue = nsUtf8(osyn::ui::navPageSubtitle(page));

  [self syncDiscoveryBrowserState];
  [self syncTrayAndMenus];
  [self relayoutMain];
}

- (void)selectSettingsTab:(SettingsTab)tab {
  activeSettingsTab = tab;
  if (settingsTabSegment) settingsTabSegment.selectedSegment = int(tab);
  settingsGeneralTab.hidden = (tab != SettingsTab::General);
  settingsInputTab.hidden = (tab != SettingsTab::InputClipboard);
  settingsSecTab.hidden = (tab != SettingsTab::SecurityNetwork);
  [self relayoutMain];
}

- (void)sidebarItemClicked:(SidebarNavItem*)sender {
  if (!sender) return;
  [self selectPage:NavPage(sender->pageIndex)];
}

- (void)settingsTabChanged:(NSSegmentedControl*)sender {
  [self selectSettingsTab:SettingsTab(sender.selectedSegment)];
}

- (void)syncTrayAndMenus {
  BOOL running = (engine != nullptr);
  BOOL isHost = (cfg.role == osyn::Role::Server);
  NSString* startTitle = running ? nsTr("停止共享", "Stop Sharing") : nsTr("启动共享", "Start Sharing");
  if (menuStartItem) menuStartItem.title = startTitle;
  if (trayStartItem) trayStartItem.title = startTitle;
  if (menuReturnHostItem) menuReturnHostItem.enabled = running && isHost;
  if (trayReturnHostItem) trayReturnHostItem.enabled = running && isHost;

  for (int i = 0; i < osyn::ui::kNavPageCount; ++i) {
    if (menuNavItems[i]) menuNavItems[i].state = (i == int(activePage)) ? NSControlStateValueOn : NSControlStateValueOff;
  }
  if (menuRoleHostItem) {
    menuRoleHostItem.state = isHost ? NSControlStateValueOn : NSControlStateValueOff;
    menuRoleHostItem.enabled = !running;
  }
  if (menuRoleClientItem) {
    menuRoleClientItem.state = !isHost ? NSControlStateValueOn : NSControlStateValueOff;
    menuRoleClientItem.enabled = !running;
  }
  if (menuClipSyncItem) {
    menuClipSyncItem.state = cfg.clipboardSync ? NSControlStateValueOn : NSControlStateValueOff;
    menuClipSyncItem.enabled = YES;
  }
  if (trayClipItem) trayClipItem.state = cfg.clipboardSync ? NSControlStateValueOn : NSControlStateValueOff;
  if (menuCopyIpItem) menuCopyIpItem.enabled = !primaryLanIp.empty();

  if (menuLangAutoItem) menuLangAutoItem.state = (cfg.language == "auto") ? NSControlStateValueOn : NSControlStateValueOff;
  if (menuLangZhItem) menuLangZhItem.state = (cfg.language == "zh") ? NSControlStateValueOn : NSControlStateValueOff;
  if (menuLangEnItem) menuLangEnItem.state = (cfg.language == "en") ? NSControlStateValueOn : NSControlStateValueOff;
  if (trayLangAutoItem) trayLangAutoItem.state = (cfg.language == "auto") ? NSControlStateValueOn : NSControlStateValueOff;
  if (trayLangZhItem) trayLangZhItem.state = (cfg.language == "zh") ? NSControlStateValueOn : NSControlStateValueOff;
  if (trayLangEnItem) trayLangEnItem.state = (cfg.language == "en") ? NSControlStateValueOn : NSControlStateValueOff;
  [self syncLangPopupSelection];

  if (statusItem && statusItem.button) {
    NSImage* img = [NSImage imageNamed:@"TrayIconTemplate"];
    if (img) {
      [img setTemplate:YES];
      img.size = NSMakeSize(18, 18);
      statusItem.button.image = img;
      statusItem.button.imagePosition = NSImageLeft;
      statusItem.button.title = running ? (activeScreenName.empty() ? @" ●" : @" ▶") : @"";
    } else {
      NSString* badge = @"⇄";
      if (running) badge = activeScreenName.empty() ? @"●" : @"▶";
      statusItem.button.title = [NSString stringWithFormat:@"OS %@", badge];
    }
  }
  if (trayStatusItem) {
    if (!running) trayStatusItem.title = nsTr("状态：未启动", "Status: Stopped");
    else if (isHost) {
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
}

- (void)refreshDiscoveredHostsPopup {
  if (!discPopup) return;
  auto list = engine ? engine->discoveredServers() : uiDiscovery.servers();
  bool same = (list.size() == cachedDiscovered.size());
  for (size_t i = 0; same && i < list.size(); ++i) {
    if (list[i].name != cachedDiscovered[i].name ||
        list[i].ip != cachedDiscovered[i].ip ||
        list[i].tcpPort != cachedDiscovered[i].tcpPort ||
        list[i].encrypted != cachedDiscovered[i].encrypted ||
        list[i].requirePairing != cachedDiscovered[i].requirePairing) {
      same = false;
    }
  }
  if (same && [discPopup numberOfItems] > 0) {
    discUseBtn.enabled = (!list.empty() && engine == nullptr);
    return;
  }
  cachedDiscovered = list;
  NSInteger prevSel = [discPopup indexOfSelectedItem];
  [discPopup removeAllItems];
  if (list.empty()) {
    [discPopup addItemWithTitle:nsTr("未发现局域网主机（点击扫描）", "No LAN host found (click Scan)")];
    discUseBtn.enabled = NO;
  } else {
    for (const auto& s : list) {
      [discPopup addItemWithTitle:nsStr(osyn::ui::formatDiscoveredServerLabel(s))];
    }
    if (prevSel >= 0 && prevSel < (NSInteger)list.size()) [discPopup selectItemAtIndex:prevSel];
    discUseBtn.enabled = (engine == nullptr);
  }
}

- (void)updatePermissionUI {
  BOOL realBackend = (cfg.backend == osyn::Backend::Real);
  BOOL granted = [self checkAccessibilityGranted];
  BOOL showBanner = realBackend && !granted;
  BOOL bannerChanged = (permBannerBox.hidden == showBanner);
  permBannerBox.hidden = !showBanner;
  lastPermOk = granted;

  if (ovPermStatusLabel) {
    if (!realBackend) {
      ovPermStatusLabel.stringValue = nsTr("虚拟测试后端", "Null Test Backend");
      ovPermStatusLabel.textColor = [NSColor secondaryLabelColor];
    } else if (granted) {
      ovPermStatusLabel.stringValue = nsTr("✓ 已授权", "✓ Granted");
      ovPermStatusLabel.textColor = [NSColor systemGreenColor];
    } else {
      ovPermStatusLabel.stringValue = nsTr("⚠ 未授权", "⚠ Required");
      ovPermStatusLabel.textColor = [NSColor systemOrangeColor];
    }
  }
  if (setPermStatusLabel) {
    setPermStatusLabel.stringValue = !realBackend
        ? nsTr("当前使用虚拟测试后端（无需系统输入权限）", "Using Null Test backend (no OS permission needed)")
        : (granted ? nsTr("● 已获得「辅助功能」与输入事件权限", "● Accessibility & input access granted")
                   : nsTr("● 尚未获得「辅助功能」权限（勾选后需重启应用）", "● Accessibility permission required (restart after enabling)"));
    setPermStatusLabel.textColor = !realBackend ? [NSColor secondaryLabelColor]
                                                : (granted ? [NSColor systemGreenColor] : [NSColor systemOrangeColor]);
  }
  if (navItems[int(NavPage::Settings)]) {
    [navItems[int(NavPage::Settings)] setBadge:(showBanner ? @"!" : @"") warning:showBanner];
  }
  if (bannerChanged) [self relayoutMain];
}

- (void)updateScreensAndDevicesState {
  BOOL runningHost = (engine != nullptr && cfg.role == osyn::Role::Server);
  BOOL isClientRole = (cfg.role == osyn::Role::Client);

  if (clientModeNoticeBox) {
    BOOL hideNotice = !isClientRole;
    BOOL changed = (clientModeNoticeBox.hidden != hideNotice);
    clientModeNoticeBox.hidden = hideNotice;
    if (switchHostQuickBtn) switchHostQuickBtn.enabled = (engine == nullptr);
    if (changed && activePage == NavPage::Screens) [self relayoutMain];
  }

  std::string summary = osyn::ui::formatScreensSummary(
      cfg.screens.size(), connectedNames.size(), activeScreenName, runningHost, cfg.name);
  if (layoutSummaryLabel) layoutSummaryLabel.stringValue = nsStr(summary);
  if (ovHostStatsLabel) ovHostStatsLabel.stringValue = nsStr(summary);

  if (layoutView) {
    layoutView->connectedNames = connectedNames;
    layoutView->activeScreenName = activeScreenName;
    layoutView->engineRunning = runningHost;
    layoutView->selectedIndex = selectedScreenIndex;
    [layoutView setNeedsDisplay:YES];
  }

  BOOL validClient = selectedScreenIndex >= 0 && selectedScreenIndex < int(cfg.screens.size()) &&
                     !cfg.screens[size_t(selectedScreenIndex)].isHost;
  placeLeftBtn.enabled = validClient;
  placeRightBtn.enabled = validClient;
  placeTopBtn.enabled = validClient;
  placeBottomBtn.enabled = validClient;
  removeButton.enabled = validClient;
  optSwapCmdCtrl.enabled = validClient;
  optInvertScrollV.enabled = validClient;
  optInvertScrollH.enabled = validClient;
  optScalePopup.enabled = validClient;

  syncingUI = YES;
  if (tableView) {
    [tableView reloadData];
    if (selectedScreenIndex >= 0 && selectedScreenIndex < int(cfg.screens.size())) {
      [tableView selectRowIndexes:[NSIndexSet indexSetWithIndex:NSUInteger(selectedScreenIndex)] byExtendingSelection:NO];
    } else {
      [tableView deselectAll:nil];
    }
  }
  if (validClient) {
    const auto& s = cfg.screens[size_t(selectedScreenIndex)];
    machOptTitle.stringValue = [NSString stringWithFormat:@"%@ · %@", nsTr("单机选项", "Per-Client"), nsStr(s.name)];
    optSwapCmdCtrl.state = s.swapCmdCtrl ? NSControlStateValueOn : NSControlStateValueOff;
    optInvertScrollV.state = s.invertScrollV ? NSControlStateValueOn : NSControlStateValueOff;
    optInvertScrollH.state = s.invertScrollH ? NSControlStateValueOn : NSControlStateValueOff;
    [optScalePopup selectItemAtIndex:osyn::ui::mouseScaleToPresetIndex(s.mouseScale)];
  } else {
    machOptTitle.stringValue = nsTr("单机选项（选中一台被控机进行调整）", "Per-Client Options (select a client row)");
    optSwapCmdCtrl.state = NSControlStateValueOff;
    optInvertScrollV.state = NSControlStateValueOff;
    optInvertScrollH.state = NSControlStateValueOff;
    [optScalePopup selectItemAtIndex:2];
  }
  syncingUI = NO;

  // Sidebar Screens badge
  if (navItems[int(NavPage::Screens)]) {
    if (runningHost && !connectedNames.empty()) {
      [navItems[int(NavPage::Screens)] setBadge:[NSString stringWithFormat:@"%zu", connectedNames.size()] warning:NO];
    } else if (cfg.screens.size() > 1) {
      [navItems[int(NavPage::Screens)] setBadge:[NSString stringWithFormat:@"%zu", cfg.screens.size() - 1] warning:NO];
    } else {
      [navItems[int(NavPage::Screens)] setBadge:@"" warning:NO];
    }
  }
}

- (void)updateControlsFromModel {
  BOOL isClient = (cfg.role == osyn::Role::Client);
  BOOL running = (engine != nullptr);

  syncingUI = YES;
  brandSubLabel.stringValue = [NSString stringWithFormat:@"v0.0.6 · %@",
                               isClient ? nsTr("被控机", "Client") : nsTr("主机", "Host")];

  roleSegment.selectedSegment = isClient ? 1 : 0;
  nameField.stringValue = nsStr(cfg.name);
  portField.stringValue = [NSString stringWithFormat:@"%d", isClient ? cfg.serverPort : cfg.port];
  serverHostField.stringValue = nsStr(cfg.serverHost);
  [backendPopup selectItemAtIndex:(cfg.backend == osyn::Backend::Null ? 1 : 0)];

  encryptCheck.state = cfg.encryptionEnabled ? NSControlStateValueOn : NSControlStateValueOff;
  requirePairCheck.state = cfg.requirePairing ? NSControlStateValueOn : NSControlStateValueOff;
  std::string fp = (engine && !engine->localFingerprint().empty()) ? engine->localFingerprint() : "";
  std::string activePin = (engine && !engine->activePairingPin().empty()) ? engine->activePairingPin() : cfg.pairingPin;
  pinField.stringValue = nsStr(activePin);
  discoveryCheck.state = cfg.discoveryEnabled ? NSControlStateValueOn : NSControlStateValueOff;

  fpValueLabel.stringValue = fp.empty()
      ? nsTr("启动共享后生成并显示 256 位身份指纹", "Generated and shown when sharing starts")
      : nsStr(fp);

  std::string secSummary = osyn::ui::formatSecuritySummary(cfg, fp, isClient ? "" : activePin);
  ovHostSecLabel.stringValue = [NSString stringWithFormat:@"%@：%@", nsTr("安全", "Security"), nsStr(secSummary)];
  ovClientSecLabel.stringValue = [NSString stringWithFormat:@"%@：%@", nsTr("安全", "Security"), nsStr(secSummary)];

  ovClipCheck.state = cfg.clipboardSync ? NSControlStateValueOn : NSControlStateValueOff;
  clipSyncCheck.state = cfg.clipboardSync ? NSControlStateValueOn : NSControlStateValueOff;
  ovClipSummaryLabel.stringValue = nsStr(osyn::ui::formatClipboardSummary(cfg));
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
  syncingUI = NO;

  // Enable / lock state while running
  roleSegment.enabled = !running;
  nameField.enabled = !running;
  portField.enabled = !running;
  serverHostField.enabled = (!running && isClient);
  backendPopup.enabled = !running;
  encryptCheck.enabled = !running;
  requirePairCheck.enabled = !running && cfg.encryptionEnabled;
  pinField.enabled = !running && cfg.encryptionEnabled && cfg.requirePairing;
  discoveryCheck.enabled = !running;
  if (netIfacePopup) netIfacePopup.enabled = !running;

  BOOL clipOn = cfg.clipboardSync;
  clipMaxField.enabled = clipOn;
  clipTextCheck.enabled = clipOn;
  clipImgCheck.enabled = clipOn;
  clipFileCheck.enabled = clipOn;
  clipLazyCheck.enabled = clipOn;

  setSecLockHint.stringValue = running
      ? nsTr("共享运行中，停止共享后可修改加密与发现选项", "Stop sharing to modify encryption or discovery settings")
      : nsTr("默认启用 OSE2（Noise_XX + ChaCha20-Poly1305）端到端加密与公钥钉扎",
             "OSE2 (Noise_XX + ChaCha20-Poly1305) end-to-end encryption & key pinning");

  roleDescLabel.stringValue = running
      ? nsUtf8(osyn::ui::roleRunningLockHint())
      : (isClient ? nsUtf8(osyn::ui::roleClientDesc())
                  : nsUtf8(osyn::ui::roleServerDesc()));

  ovHostSection.hidden = isClient;
  ovClientSection.hidden = !isClient;
  ovReturnHostBtn.hidden = !(running && !isClient && !activeScreenName.empty());

  [self rebuildNicPopups];
  if (ovBindSummaryLabel) {
    ovBindSummaryLabel.stringValue = nsStr(osyn::ui::formatBindModeSummary(cfg, cachedNics));
    BOOL offlineBind = !osyn::isWildcardInterfaceSelector(cfg.networkInterface) &&
                       osyn::ui::findInterfaceIndexBySelector(cachedNics, cfg.networkInterface) < 0;
    ovBindSummaryLabel.textColor = offlineBind ? [NSColor systemOrangeColor] : [NSColor secondaryLabelColor];
  }
  if (ipPopup) ipPopup.enabled = !cachedNics.empty();
  copyIpBtn.enabled = !primaryLanIp.empty();

  startButton.title = running ? nsTr("停止共享", "Stop Sharing") : nsTr("启动共享", "Start Sharing");
  if (@available(macOS 11.0, *)) {
    startButton.bezelColor = running ? [NSColor systemRedColor] : [NSColor controlAccentColor];
  }

  [self updateClientConnStatus];
  [self refreshDiscoveredHostsPopup];
  [self updateHeaderDirtyState];
}

- (void)updateClientConnStatus {
  if (!clientConnLabel) return;
  if (!engine || cfg.role != osyn::Role::Client) {
    clientConnLabel.stringValue = nsTr("○ 未连接", "○ Disconnected");
    clientConnLabel.textColor = [NSColor secondaryLabelColor];
  } else {
    auto [srvHost, srvPort] = engine->connectedServerEndpoint();
    if (engine->connected()) {
      NSString* enc = engine->connectionEncrypted() ? @" [E2E]" : @"";
      clientConnLabel.stringValue = [NSString stringWithFormat:@"%@ %@:%d%@",
                                     nsTr("● 已连接", "● Connected"), nsStr(srvHost), srvPort, enc];
      clientConnLabel.textColor = [NSColor systemGreenColor];
    } else {
      clientConnLabel.stringValue = [NSString stringWithFormat:@"%@ %@:%d...",
                                     nsTr("● 连接中", "● Connecting"), nsStr(srvHost), srvPort];
      clientConnLabel.textColor = [NSColor systemOrangeColor];
    }
  }
}

- (void)refreshAllViews {
  [self updateControlsFromModel];
  [self updatePermissionUI];
  [self updateScreensAndDevicesState];
  [self syncTrayAndMenus];
  if (!engine) {
    NSString* sub = primaryLanIp.empty() ? nsStr(cfg.name) : nsStr(primaryLanIp);
    [self setLiveStatusDotColor:[NSColor tertiaryLabelColor]
                    primaryText:nsTr("未启动 — 点击右上角「启动共享」开始", "Stopped — click Start Sharing to begin")
                     shortTitle:nsTr("未启动", "Stopped")
                       shortSub:sub];
  }
  [self syncDiscoveryBrowserState];
}

- (void)rebuildNicPopups {
  BOOL prevSync = syncingUI;
  syncingUI = YES;
  int boundIdx = osyn::ui::findInterfaceIndexBySelector(cachedNics, cfg.networkInterface);

  if (ipPopup) {
    [ipPopup removeAllItems];
    if (cachedNics.empty()) {
      [ipPopup addItemWithTitle:nsTr("未检测到可用网卡", "No active adapter detected")];
      primaryLanIp.clear();
    } else {
      for (size_t i = 0; i < cachedNics.size(); ++i) {
        BOOL isBound = (int(i) == boundIdx);
        [ipPopup addItemWithTitle:nsStr(osyn::ui::formatNetworkInterfaceLabel(cachedNics[i], isBound))];
      }
      int sel = -1;
      if (!selectedLocalNicId.empty()) {
        sel = osyn::ui::findInterfaceIndexBySelector(cachedNics, selectedLocalNicId);
      }
      if (sel < 0 && boundIdx >= 0) sel = boundIdx;
      if (sel < 0) sel = 0;
      [ipPopup selectItemAtIndex:sel];
      selectedLocalNicId = cachedNics[size_t(sel)].id;
      primaryLanIp = cachedNics[size_t(sel)].ip;
    }
  }

  if (netIfacePopup) {
    [netIfacePopup removeAllItems];
    [netIfacePopup addItemWithTitle:nsStr(osyn::ui::formatAutoInterfaceLabel(cachedNics))];
    for (const auto& ni : cachedNics) {
      [netIfacePopup addItemWithTitle:nsStr(osyn::ui::formatNetworkInterfaceLabel(ni, false))];
    }
    if (osyn::isWildcardInterfaceSelector(cfg.networkInterface)) {
      [netIfacePopup selectItemAtIndex:0];
    } else if (boundIdx >= 0) {
      [netIfacePopup selectItemAtIndex:boundIdx + 1];
    } else {
      NSString* offlineTitle = [NSString stringWithFormat:@"%@%@",
                                nsTr("⚠ 已绑定（当前离线）：", "⚠ Bound (offline): "),
                                nsStr(cfg.networkInterface)];
      [netIfacePopup addItemWithTitle:offlineTitle];
      [netIfacePopup selectItemAtIndex:NSInteger(cachedNics.size()) + 1];
    }
  }
  syncingUI = prevSync;
}

- (void)refreshLanIps:(BOOL)logResult {
  auto rawNics = osyn::listNetworkInterfaces(true);
  cachedNics.clear();
  for (auto& ni : rawNics) {
    if (!ni.isFakeIpTun) cachedNics.push_back(std::move(ni));
  }
  lastNicsSig = osyn::ui::computeInterfacesSignature(cachedNics);
  allLanIps.clear();
  for (size_t i = 0; i < cachedNics.size(); ++i) {
    if (i) allLanIps += " / ";
    allLanIps += cachedNics[i].displayName + " " + cachedNics[i].ip;
  }
  [self rebuildNicPopups];
  [self refreshAllViews];
  if (logResult) {
    [self appendLog:[NSString stringWithFormat:@"%@：%@", nsTr("已刷新网卡与 IP", "Refreshed NICs & IPs"),
                     allLanIps.empty() ? nsTr("未检测到", "None") : nsStr(allLanIps)]];
  }
}

// ---- Actions ----
- (void)showMainWindowAction:(id)sender {
  (void)sender;
  [mainWindow makeKeyAndOrderFront:nil];
  [NSApp activateIgnoringOtherApps:YES];
  [self syncDiscoveryBrowserState];
}

- (void)quitAppAction:(id)sender {
  (void)sender;
  quittingApp = YES;
  [NSApp terminate:nil];
}

- (void)navOverviewAction:(id)s { (void)s; [self showMainWindowAction:nil]; [self selectPage:NavPage::Overview]; }
- (void)navScreensAction:(id)s { (void)s; [self showMainWindowAction:nil]; [self selectPage:NavPage::Screens]; }
- (void)navSettingsAction:(id)s { (void)s; [self showMainWindowAction:nil]; [self selectPage:NavPage::Settings]; }
- (void)navSettingsClipAction:(id)s { (void)s; [self showMainWindowAction:nil]; [self selectPage:NavPage::Settings]; [self selectSettingsTab:SettingsTab::InputClipboard]; }
- (void)navSettingsSecAction:(id)s { (void)s; [self showMainWindowAction:nil]; [self selectPage:NavPage::Settings]; [self selectSettingsTab:SettingsTab::SecurityNetwork]; }
- (void)navLogsAction:(id)s { (void)s; [self showMainWindowAction:nil]; [self selectPage:NavPage::Logs]; }
- (void)navHelpAction:(id)s { (void)s; [self showMainWindowAction:nil]; [self selectPage:NavPage::Help]; }

- (void)switchRoleHostAction:(id)s {
  (void)s;
  if (engine) return;
  cfg.role = osyn::Role::Server;
  [self markConfigDirty:YES];
  [self refreshAllViews];
  [self relayoutMain];
}

- (void)switchRoleClientAction:(id)s {
  (void)s;
  if (engine) return;
  cfg.role = osyn::Role::Client;
  [self markConfigDirty:YES];
  [self refreshAllViews];
  [self relayoutMain];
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
    pendingApproveFp.clear();
    approveBannerBox.hidden = YES;
    clipBannerBox.hidden = YES;
    [self appendLog:nsTr("已停止键鼠共享服务。", "Sharing stopped.")];
    [self refreshAllViews];
    [self relayoutMain];
    return;
  }

  [self applyFormToModel];
  std::string rawServerHost = serverHostField ? trimNS(serverHostField.stringValue) : cfg.serverHost;
  if (cfg.role == osyn::Role::Client && (rawServerHost.empty() || rawServerHost == "0.0.0.0")) {
    [self appendLog:nsTr("启动失败：请先在「概览」页填写或扫描选择主机 IP。",
                         "Start failed: enter or scan a Host IP in Overview first.")];
    [self selectPage:NavPage::Overview];
    [mainWindow makeFirstResponder:serverHostField];
    return;
  }
  [self sanitizeConfig];
  uiDiscovery.stop();

  if (cfg.backend == osyn::Backend::Real) {
    NSDictionary* opts = @{(__bridge id)kAXTrustedCheckOptionPrompt: @YES};
    AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
    if (!CGPreflightPostEventAccess()) CGRequestPostEventAccess();
  }

  engine = new osyn::Engine(cfg);
  if (!engine->start()) {
    [self setLiveStatusDotColor:[NSColor systemRedColor]
                    primaryText:nsTr("启动失败（请查看「运行日志」排查原因）", "Start failed (check Logs for details)")
                     shortTitle:nsTr("启动失败", "Start Failed")
                       shortSub:nsTr("查看运行日志", "Check Logs")];
    delete engine;
    engine = nullptr;
    [self updateControlsFromModel];
    [self syncTrayAndMenus];
    return;
  }

  cfg.screens = engine->screensSnapshot();
  [self refreshAllViews];
  [self updateStatusTick:nil];
}

- (void)returnHostAction:(id)sender {
  (void)sender;
  if (engine && cfg.role == osyn::Role::Server) engine->returnToHost();
}

- (void)approvePendingAction:(id)sender {
  (void)sender;
  if (!engine || pendingApproveName.empty()) return;
  if (engine->approvePendingClient(pendingApproveName, true, pendingApproveFp)) {
    cfg.screens = engine->screensSnapshot();
    cfg.trustedPeers = engine->trustedPeersSnapshot();
    [self appendLog:[NSString stringWithFormat:@"%@：%@", nsTr("已批准并添加被控机", "Approved & added client"), nsStr(pendingApproveName)]];
    pendingApproveName.clear();
    pendingApproveFp.clear();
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
  pendingApproveFp.clear();
  approveBannerBox.hidden = YES;
  [self relayoutMain];
}

- (void)clipBannerAction:(id)sender {
  (void)sender;
  if (!engine) return;
  auto prog = engine->clipboardProgress();
  if (prog.active) engine->cancelClipboardTransfer();
  else engine->pullPendingClipboard();
}

- (void)saveConfigAction:(id)sender {
  (void)sender;
  [self applyFormToModel];
  [self sanitizeConfig];
  if (engine) cfg.trustedPeers = engine->trustedPeersSnapshot();
  std::string loginErr;
  NSString* bundleExe = [[NSBundle mainBundle] executablePath];
  if (bundleExe && !osyn::ui::applyLaunchAtLogin(cfg.launchAtLogin, [bundleExe UTF8String], loginErr) && !loginErr.empty()) {
    [self appendLog:[NSString stringWithFormat:@"%@：%@", nsTr("开机自启设置失败", "Launch at login failed"), nsStr(loginErr)]];
  }

  std::string err;
  NSString* path = [self defaultConfigPath];
  if (osyn::saveConfig([path UTF8String], cfg, err)) {
    [self markConfigDirty:NO];
    [self appendLog:[NSString stringWithFormat:@"%@：%@", nsTr("配置已保存", "Config saved"), path]];
  } else {
    [self appendLog:[NSString stringWithFormat:@"%@：%@", nsTr("保存配置失败", "Save failed"), nsStr(err)]];
  }
  [self refreshAllViews];
}

- (void)toggleClipSyncAction:(id)sender {
  if (syncingUI) return;
  if (sender == ovClipCheck) cfg.clipboardSync = (ovClipCheck.state == NSControlStateValueOn);
  else if (sender == clipSyncCheck) cfg.clipboardSync = (clipSyncCheck.state == NSControlStateValueOn);
  else cfg.clipboardSync = !cfg.clipboardSync;
  if (engine) engine->setClipboardSyncLive(cfg.clipboardSync);
  [self markConfigDirty:YES];
  [self refreshAllViews];
}

- (void)rebuildLangPopups {
  syncingUI = YES;
  int idx = osyn::i18n::langPrefToIndex(cfg.language);
  if (ovLangPopup) {
    [ovLangPopup removeAllItems];
    [ovLangPopup addItemsWithTitles:@[nsTr("跟随系统 (Auto)", "System Auto"), @"简体中文", @"English"]];
    [ovLangPopup selectItemAtIndex:idx];
  }
  if (cfgLangPopup) {
    [cfgLangPopup removeAllItems];
    [cfgLangPopup addItemsWithTitles:@[nsTr("跟随系统 (Auto)", "System Auto"), @"简体中文", @"English"]];
    [cfgLangPopup selectItemAtIndex:idx];
  }
  syncingUI = NO;
}

- (void)syncLangPopupSelection {
  syncingUI = YES;
  int idx = osyn::i18n::langPrefToIndex(cfg.language);
  if (ovLangPopup && [ovLangPopup numberOfItems] == 3 && [ovLangPopup indexOfSelectedItem] != idx) {
    [ovLangPopup selectItemAtIndex:idx];
  }
  if (cfgLangPopup && [cfgLangPopup numberOfItems] == 3 && [cfgLangPopup indexOfSelectedItem] != idx) {
    [cfgLangPopup selectItemAtIndex:idx];
  }
  syncingUI = NO;
}

- (void)setLangPref:(const std::string&)pref {
  std::string norm = osyn::i18n::normalizeLangPref(pref);
  cfg.language = norm;
  osyn::i18n::setLangFromConfig(norm);
  [self applyLocalizedTexts];

  [self applyFormToModel];
  [self sanitizeConfig];
  if (engine) cfg.trustedPeers = engine->trustedPeersSnapshot();
  std::string err;
  if (osyn::saveConfig([[self defaultConfigPath] UTF8String], cfg, err)) {
    [self markConfigDirty:NO];
  }
  [self appendLog:[NSString stringWithFormat:@"%@：%@",
                   nsTr("界面语言已切换为", "UI language switched to"),
                   nsStr(osyn::i18n::langPrefDisplayName(norm))]];
}

- (void)langAutoAction:(id)s { (void)s; [self setLangPref:"auto"]; }
- (void)langZhAction:(id)s { (void)s; [self setLangPref:"zh"]; }
- (void)langEnAction:(id)s { (void)s; [self setLangPref:"en"]; }
- (void)langPopupChanged:(NSPopUpButton*)sender {
  if (syncingUI) return;
  [self setLangPref:osyn::i18n::langPrefFromIndex(int([sender indexOfSelectedItem]))];
}

- (void)ipPopupChanged:(NSPopUpButton*)sender {
  if (syncingUI || !sender) return;
  NSInteger idx = [sender indexOfSelectedItem];
  if (idx >= 0 && idx < (NSInteger)cachedNics.size()) {
    selectedLocalNicId = cachedNics[size_t(idx)].id;
    primaryLanIp = cachedNics[size_t(idx)].ip;
    copyIpBtn.enabled = !primaryLanIp.empty();
    [self syncTrayAndMenus];
    if (tableView) [tableView reloadData];
    if (!engine) {
      [self setLiveStatusDotColor:[NSColor tertiaryLabelColor]
                      primaryText:nsTr("未启动 — 点击右上角「启动共享」开始", "Stopped — click Start Sharing to begin")
                       shortTitle:nsTr("未启动", "Stopped")
                         shortSub:nsStr(primaryLanIp)];
    }
  }
}

- (void)netIfacePopupChanged:(NSPopUpButton*)sender {
  if (syncingUI || engine || !sender) return;
  NSInteger idx = [sender indexOfSelectedItem];
  if (idx <= 0) {
    cfg.networkInterface.clear();
    if (!osyn::isWildcardInterfaceSelector(cfg.listenHost)) cfg.listenHost = "0.0.0.0";
  } else if (idx <= (NSInteger)cachedNics.size()) {
    cfg.networkInterface = cachedNics[size_t(idx - 1)].id;
    cfg.listenHost = "0.0.0.0";
    selectedLocalNicId = cfg.networkInterface;
  } else {
    return;  // Offline placeholder selected; preserve current selector unchanged.
  }
  [self markConfigDirty:YES];
  [self refreshAllViews];
}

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
    uiDiscovery.startClientBrowser(cfg.discoveryPort, cfg.networkInterface);
    uiDiscovery.sendProbeNow();
  }
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(0.6 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
    [self refreshDiscoveredHostsPopup];
  });
}

- (void)menuScanLanAction:(id)sender {
  (void)sender;
  [self showMainWindowAction:nil];
  [self selectPage:NavPage::Overview];
  [self scanLanAction:nil];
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
  [self markConfigDirty:YES];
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
  if (syncingUI) return;
  [self applyFormToModel];
  [self markConfigDirty:YES];
  [self refreshAllViews];
  [self relayoutMain];
}

- (void)controlTextDidChange:(NSNotification*)note {
  if (syncingUI) return;
  id obj = note.object;
  if (obj == newNameField || obj == newIpField) return;
  [self applyFormToModel];
  [self markConfigDirty:YES];
  [self updateHeaderDirtyState];
}

- (void)layoutDidChange {
  if (engine && cfg.role == osyn::Role::Server) engine->updateScreens(cfg.screens);
  if (layoutView) selectedScreenIndex = layoutView->selectedIndex;
  [self markConfigDirty:YES];
  [self updateScreensAndDevicesState];
}

- (void)layoutSelectionChanged:(NSNumber*)indexNum {
  selectedScreenIndex = [indexNum intValue];
  [self updateScreensAndDevicesState];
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
  if (syncingUI) return;
  if (selectedScreenIndex < 0 || selectedScreenIndex >= int(cfg.screens.size())) return;
  auto& s = cfg.screens[size_t(selectedScreenIndex)];
  if (s.isHost) return;
  s.swapCmdCtrl = (optSwapCmdCtrl.state == NSControlStateValueOn);
  s.invertScrollV = (optInvertScrollV.state == NSControlStateValueOn);
  s.invertScrollH = (optInvertScrollH.state == NSControlStateValueOn);
  s.mouseScale = osyn::ui::mouseScaleFromPresetIndex(int([optScalePopup indexOfSelectedItem]));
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
  if (idx < 0) {
    [self appendLog:nsStr(err)];
    NSAlert* a = [[[NSAlert alloc] init] autorelease];
    a.alertStyle = NSAlertStyleInformational;
    a.messageText = nsTr("无法添加被控机", "Cannot Add Client");
    a.informativeText = nsStr(err);
    [a beginSheetModalForWindow:mainWindow completionHandler:nil];
    return;
  }
  selectedScreenIndex = idx;
  if (layoutView) layoutView->dragSession.reset();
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
  if (layoutView) layoutView->dragSession.reset();
  [self layoutDidChange];
  [self appendLog:[NSString stringWithFormat:@"%@「%@」", nsTr("已移除被控机", "Removed client"), nsStr(removedName)]];
}

- (void)showAboutAction:(id)sender {
  (void)sender;
  NSAlert* alert = [[[NSAlert alloc] init] autorelease];
  alert.messageText = @"OpenSynergy 0.0.6";
  alert.informativeText = [NSString stringWithFormat:@"%@\n\n%@: %@",
                           nsUtf8(osyn::ui::appSubtitle()),
                           nsTr("配置文件", "Config"), [self defaultConfigPath]];
  [alert runModal];
}

- (void)updateHelpContent {
  if (!helpTextView) return;
  NSMutableParagraphStyle* ps = [[[NSMutableParagraphStyle alloc] init] autorelease];
  ps.lineSpacing = 4.5;
  NSDictionary* attrs = @{
    NSFontAttributeName: [NSFont systemFontOfSize:12.5],
    NSForegroundColorAttributeName: [NSColor labelColor],
    NSParagraphStyleAttributeName: ps
  };
  NSString* fullText = [NSString stringWithFormat:@"%@\n\n%@: %@",
                        nsStr(osyn::ui::localizedFullHelpBody()),
                        nsTr("配置文件", "Config"), [self defaultConfigPath]];
  [helpTextView.textStorage setAttributedString:[[[NSAttributedString alloc] initWithString:fullText attributes:attrs] autorelease]];
}

- (void)applyLocalizedTexts {
  [self setupMenus];
  [self rebuildTrayMenu];
  [self rebuildLangPopups];

  if (mainWindow) {
    mainWindow.title = @"OpenSynergy";
  }

  static NSString* const kSymbols[osyn::ui::kNavPageCount] = {
    @"square.grid.2x2", @"display.2", @"gearshape", @"terminal", @"questionmark.circle"
  };
  for (int i = 0; i < osyn::ui::kNavPageCount; ++i) {
    if (navItems[i]) {
      [navItems[i] setTitle:nsUtf8(osyn::ui::navPageLabel(NavPage(i))) symbol:kSymbols[i]];
    }
  }
  pageTitleLabel.stringValue = nsUtf8(osyn::ui::navPageTitle(activePage));
  pageSubtitleLabel.stringValue = nsUtf8(osyn::ui::navPageSubtitle(activePage));
  saveButton.title = nsTr("保存配置", "Save Config");
  saveButton.toolTip = nsUtf8(osyn::ui::tooltipSaveConfig());

  // Banners
  permBannerLabel.stringValue = nsTr("⚠ 未获得「辅助功能」权限；勾选后请完全退出并重启应用。",
                                     "⚠ Accessibility permission required; enable & restart OpenSynergy.");
  permRequestBtn.title = nsTr("请求授权", "Request");
  permSettingsBtn.title = nsTr("打开系统设置", "Open Settings");
  approveAllowBtn.title = nsTr("允许并加入", "Approve & Add");
  approveRejectBtn.title = nsTr("拒绝", "Reject");
  if (!engine) clipActionBtn.title = nsTr("取消", "Cancel");

  // Overview
  ovReturnHostBtn.title = nsTr("切回主机", "Return to Host");
  ovRoleCaption.stringValue = nsTr("本机角色", "Role");
  [roleSegment setLabel:nsTr("主机 (Server)", "Host (Server)") forSegment:0];
  [roleSegment setLabel:nsTr("被控机 (Client)", "Client") forSegment:1];
  roleSegment.toolTip = nsUtf8(osyn::ui::tooltipRole());

  ovNetTitle.stringValue = nsTr("网络与连接", "Network & Connection");
  nameCaptionLabel.stringValue = nsTr("本机名称", "Name");
  nameField.toolTip = nsUtf8(osyn::ui::tooltipName());
  portLabel.stringValue = nsTr("端口", "Port");
  portField.toolTip = nsUtf8(osyn::ui::tooltipPort());
  ipCaptionLabel.stringValue = nsTr("本机 IP", "LAN IP");
  if (ipPopup) ipPopup.toolTip = nsUtf8(osyn::ui::tooltipCopyIp());
  copyIpBtn.title = nsTr("复制", "Copy");
  copyIpBtn.toolTip = nsUtf8(osyn::ui::tooltipCopyIp());
  refreshIpBtn.title = nsTr("刷新", "Refresh");
  ovGoScreensBtn.title = nsTr("排列屏幕与设备 →", "Arrange Screens & Devices →");
  ovGoSecurityBtn.title = nsTr("安全与配对设置 →", "Security & Pairing →");

  serverLabel.stringValue = nsTr("主机 IP", "Host IP");
  serverHostField.toolTip = nsUtf8(osyn::ui::tooltipServerHost());
  discLabel.stringValue = nsTr("局域网发现", "LAN Hosts");
  discScanBtn.title = nsTr("扫描", "Scan");
  discUseBtn.title = nsTr("填入", "Use");

  ovQuickTitle.stringValue = nsTr("快捷控制与系统状态", "Quick Controls & System");
  ovClipCheck.title = nsTr("启用剪贴板同步（实时生效）", "Clipboard Sync (Live)");
  ovClipCheck.toolTip = nsUtf8(osyn::ui::tooltipClipboardSync());
  ovClipMoreBtn.title = nsTr("更多设置...", "Options...");
  ovLangLabel.stringValue = nsTr("界面语言 / Language", "Language / 界面语言");
  ovLangPopup.toolTip = nsUtf8(osyn::ui::tooltipLanguage());
  ovPermCaption.stringValue = nsTr("辅助功能", "Accessibility");
  ovPermActionBtn.title = nsTr("检查权限", "Check");

  // Screens & Devices
  clientModeNoticeLabel.stringValue = nsTr("当前为被控机模式；屏幕布局与受控设备列表仅在主机模式下生效。",
                                           "Client mode is active; screen layout and managed devices apply in Host mode.");
  switchHostQuickBtn.title = nsTr("切换为主机模式", "Switch to Host");
  quickPlaceLabel.stringValue = nsTr("快捷贴边：", "Quick Place:");
  placeLeftBtn.title = nsTr("← 左", "← Left");
  placeLeftBtn.toolTip = nsUtf8(osyn::ui::tooltipQuickPlace());
  placeRightBtn.title = nsTr("→ 右", "→ Right");
  placeRightBtn.toolTip = nsUtf8(osyn::ui::tooltipQuickPlace());
  placeTopBtn.title = nsTr("↑ 上", "↑ Above");
  placeTopBtn.toolTip = nsUtf8(osyn::ui::tooltipQuickPlace());
  placeBottomBtn.title = nsTr("↓ 下", "↓ Below");
  placeBottomBtn.toolTip = nsUtf8(osyn::ui::tooltipQuickPlace());
  layoutView.toolTip = nsUtf8(osyn::ui::tooltipLayoutCanvas());
  layoutHintLabel.stringValue = nsUtf8(osyn::ui::serverLayoutHint());

  devicesTitleLabel.stringValue = nsTr("受控设备管理", "Managed Devices");
  newNameField.placeholderString = nsTr("被控机名称（如 WinPC）", "Client name (e.g. WinPC)");
  newIpField.placeholderString = nsTr("备注 / IP（可选）", "Note / IP (optional)");
  addButton.title = nsTr("添加 / 更新", "Add / Update");
  removeButton.title = nsTr("删除选中", "Remove");
  for (NSTableColumn* tc in [tableView tableColumns]) {
    NSString* idf = tc.identifier;
    if ([idf isEqualToString:@"name"]) [[tc headerCell] setStringValue:nsTr("屏幕名称", "Screen")];
    else if ([idf isEqualToString:@"status"]) [[tc headerCell] setStringValue:nsTr("状态", "Status")];
    else if ([idf isEqualToString:@"ip"]) [[tc headerCell] setStringValue:nsTr("备注 / IP", "Note / IP")];
    else if ([idf isEqualToString:@"opts"]) [[tc headerCell] setStringValue:nsTr("独立选项", "Options")];
    else if ([idf isEqualToString:@"size"]) [[tc headerCell] setStringValue:nsTr("分辨率", "Resolution")];
  }
  [[tableView headerView] setNeedsDisplay:YES];
  optSwapCmdCtrl.title = nsTr("互换 Ctrl ↔ Cmd", "Swap Ctrl ↔ Cmd");
  optInvertScrollV.title = nsTr("翻转垂直滚轮", "Invert V-Scroll");
  optInvertScrollH.title = nsTr("翻转水平滚轮", "Invert H-Scroll");
  optScaleLabel.stringValue = nsTr("指针倍率", "Speed");

  // Settings
  for (int i = 0; i < osyn::ui::kSettingsTabCount; ++i) {
    [settingsTabSegment setLabel:nsUtf8(osyn::ui::settingsTabLabel(SettingsTab(i))) forSegment:i];
  }
  setStartupTitle.stringValue = nsTr("启动与状态栏", "Startup & Menu Bar");
  autoStartCheck.title = nsTr("打开软件时自动启动共享", "Auto-start sharing when app launches");
  launchLoginCheck.title = nsTr("登录系统时开机自启动", "Launch OpenSynergy at login");
  closeTrayCheck.title = nsTr("关闭主窗口时最小化到顶部状态栏", "Minimize to Menu Bar when closing window");
  setLangTitle.stringValue = nsTr("界面语言", "Display Language");
  cfgLangLabel.stringValue = nsTr("语言偏好 / Language", "Language / 语言");
  cfgLangPopup.toolTip = nsUtf8(osyn::ui::tooltipLanguage());
  cfgLangHintLabel.stringValue = nsTr("切换后所有页面与菜单实时刷新并自动保存", "Updates all pages & menus immediately and saves automatically");
  setSysTitle.stringValue = nsTr("macOS 辅助功能权限", "macOS Accessibility Permission");
  setPermDescLabel.stringValue = nsTr("无论作为主机还是被控机，都需要允许 OpenSynergy 使用辅助功能以捕获/注入键鼠事件。",
                                      "Required in both Host and Client modes so macOS allows capturing and injecting keyboard/mouse input.");
  setPermReqBtn.title = nsTr("请求系统授权", "Request Permission");
  setPermOpenBtn.title = nsTr("打开辅助功能设置...", "Open System Settings...");

  setClipTitle.stringValue = nsTr("剪贴板同步与跨机拖拽", "Clipboard Sync & Drag-and-Drop");
  clipSyncCheck.title = nsTr("启用剪贴板同步（实时生效）", "Enable Clipboard Sync (Live)");
  clipSyncCheck.toolTip = nsUtf8(osyn::ui::tooltipClipboardSync());
  clipMaxLabel.stringValue = nsTr("单次上限 (MB)", "Max Size (MB)");
  clipTypesLabel.stringValue = nsTr("同步类型：", "Content Types:");
  clipTextCheck.title = nsTr("文字", "Text");
  clipImgCheck.title = nsTr("图片", "Image");
  clipFileCheck.title = nsTr("文件", "Files");
  clipLazyCheck.title = nsTr("大文件按需拉取 (Lazy)", "Lazy Transfer (metadata first)");
  dragDropCheck.title = nsTr("启用跨机文件拖拽（按住左键将文件拖过绿色共享边）",
                             "Enable cross-machine file drag-and-drop across green edges");

  setEdgeTitle.stringValue = nsTr("边缘切屏与防误触", "Edge Switching & Anti-Accident");
  deadCornerLabel.stringValue = nsTr("死角保护 (px)", "Dead Corner (px)");
  delayLabel.stringValue = nsTr("切屏延迟 (ms)", "Switch Delay (ms)");
  reqModCheck.title = nsTr("切屏时需按住 Alt / Ctrl 键", "Require holding Alt / Ctrl to cross edge");
  doubleTapCheck.title = nsTr("双击屏幕边缘触发切屏", "Double-tap screen edge to switch");

  setErgoTitle.stringValue = nsTr("快捷键与视觉反馈", "Hotkeys & Feedback");
  hotkeysCheck.title = nsTr("启用全局快捷键（Ctrl+Alt+Esc 返回主机，Ctrl+Alt+1..9 / 方向键切屏）",
                            "Enable global hotkeys (Ctrl+Alt+Esc return, Ctrl+Alt+1..9 / Arrows switch)");
  wakeCheck.title = nsTr("光标切入时自动唤醒目标屏幕", "Wake display automatically on enter");
  visualCueCheck.title = nsTr("切屏时显示边缘光环视觉提示", "Show visual switch cue halo");

  setSecTitle.stringValue = nsTr("端到端加密与设备配对 (OSE2 / Noise_XX)", "End-to-End Encryption & Pairing (OSE2 / Noise_XX)");
  encryptCheck.title = nsTr("启用端到端加密（Noise_XX + ChaCha20-Poly1305）", "Enable E2E Encryption (Noise_XX + ChaCha20-Poly1305)");
  requirePairCheck.title = nsTr("启用 PIN 配对与新设备信任验证", "Require PIN Pairing / Trusted Peer Verification");
  pinLabel.stringValue = nsTr("配对 PIN 码", "Pairing PIN");
  pinField.placeholderString = nsTr("6 位数字（留空启动时自动生成）", "6 digits (auto-generated if empty)");
  fpCaptionLabel.stringValue = nsTr("本机身份指纹", "Local Identity FP");

  setAdvTitle.stringValue = nsTr("局域网发现、网卡绑定与高级参数", "LAN Discovery, Network Interface & Advanced");
  discoveryCheck.title = nsTr("启用局域网 UDP 自动发现（多网卡并发扫描主机并追踪 IP 变化）",
                              "Enable LAN UDP Auto-Discovery (multi-NIC scan & track IP changes)");
  netIfaceLabel.stringValue = nsTr("绑定网卡", "Bind NIC");
  if (netIfacePopup) netIfacePopup.toolTip = nsUtf8(osyn::ui::tooltipNetworkInterface());
  backendLabel.stringValue = nsTr("输入捕获后端", "Input Backend");
  syncingUI = YES;
  [backendPopup removeAllItems];
  [backendPopup addItemsWithTitles:@[nsTr("真实键鼠 (默认)", "Real Keyboard & Mouse (Default)"),
                                     nsTr("虚拟测试 (Null)", "Null Test (No Real Input)")]];
  [backendPopup selectItemAtIndex:(cfg.backend == osyn::Backend::Null ? 1 : 0)];
  syncingUI = NO;
  backendPopup.toolTip = nsUtf8(osyn::ui::tooltipBackend());
  configPathCaption.stringValue = nsTr("配置文件路径", "Config File");
  configPathValue.stringValue = [self defaultConfigPath];

  // Logs
  logLevelLabel.stringValue = nsTr("日志级别", "Log Level");
  exportLogButton.title = nsTr("导出日志...", "Export...");
  copyLogButton.title = nsTr("复制全部", "Copy All");
  clearLogButton.title = nsTr("清空", "Clear");

  // Help
  helpVersionLabel.stringValue = @"OpenSynergy 0.0.6";
  helpSubtitleLabel.stringValue = nsUtf8(osyn::ui::appSubtitle());
  helpShortcutsTitle.stringValue = nsTr("主机端全局快捷键", "Host Global Hotkeys");
  helpShortcutsLabel.stringValue = nsStr(osyn::ui::localizedShortcutsGuide());
  [self updateHelpContent];

  [self refreshAllViews];
  if (engine) [self updateStatusTick:nil];
  [self relayoutMain];
}

// ---- Periodic Runtime Tick ----
- (void)updateStatusTick:(NSTimer*)timer {
  (void)timer;
  BOOL permNow = [self checkAccessibilityGranted];
  if (permNow != lastPermOk) [self updatePermissionUI];
  if (mainWindow && mainWindow.visible && (++nicPollCounter % 6) == 0) {
    auto rawNics = osyn::listNetworkInterfaces(true);
    std::vector<osyn::NetworkInterface> filtered;
    for (auto& ni : rawNics) if (!ni.isFakeIpTun) filtered.push_back(std::move(ni));
    if (osyn::ui::computeInterfacesSignature(filtered) != lastNicsSig) {
      [self refreshLanIps:NO];
    }
  }
  if (activePage == NavPage::Overview && cfg.role == osyn::Role::Client && mainWindow.visible) {
    [self refreshDiscoveredHostsPopup];
  }
  if (!engine) return;

  BOOL needRelayout = NO;

  // Clipboard transfer progress / lazy offer banner
  auto prog = engine->clipboardProgress();
  auto offer = engine->pendingClipboardOffer();
  BOOL showClip = prog.active || offer.available;
  if (clipBannerBox.hidden == showClip) { clipBannerBox.hidden = !showClip; needRelayout = YES; }
  if (prog.active) {
    clipBannerLabel.stringValue = nsStr(osyn::ui::formatClipboardProgressText(
        prog.sending, prog.peer, prog.summary, prog.bytesDone, prog.bytesTotal));
    clipActionBtn.title = nsTr("取消传输", "Cancel");
  } else if (offer.available) {
    clipBannerLabel.stringValue = nsStr(osyn::ui::formatClipboardOfferText(
        offer.from, offer.summary, offer.totalBytes));
    clipActionBtn.title = nsTr("立即拉取", "Pull Now");
  }

  if (cfg.role == osyn::Role::Server) {
    auto clients = engine->connectedClients();
    std::set<std::string> connSet(clients.begin(), clients.end());
    std::string act = engine->activeScreen();
    bool changed = (connSet != connectedNames) || (act != activeScreenName);
    connectedNames = std::move(connSet);
    activeScreenName = act;

    auto reqs = engine->pendingClientRequests();
    BOOL showApprove = !reqs.empty();
    if (approveBannerBox.hidden == showApprove) { approveBannerBox.hidden = !showApprove; needRelayout = YES; }
    if (showApprove) {
      const auto& req = reqs.front();
      pendingApproveName = req.name;
      pendingApproveFp = req.fingerprint;
      approveBannerLabel.stringValue = nsStr(osyn::ui::formatPendingClientPrompt(
          req.name, req.ip, req.screenW, req.screenH, req.fingerprint));
    }

    if (!layoutView || !layoutView->dragSession.active()) {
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

    ovReturnHostBtn.hidden = activeScreenName.empty();
    if (changed) [self updateScreensAndDevicesState];
    else if (layoutView && activePage == NavPage::Screens) [layoutView setNeedsDisplay:YES];
    [self syncTrayAndMenus];

    // Refresh fingerprint/PIN summary once engine provides them
    std::string fp = engine->localFingerprint();
    std::string pin = engine->activePairingPin();
    ovHostSecLabel.stringValue = [NSString stringWithFormat:@"%@：%@", nsTr("安全", "Security"),
                                  nsStr(osyn::ui::formatSecuritySummary(cfg, fp, pin))];
    if (!fp.empty()) fpValueLabel.stringValue = nsStr(fp);

    if (cfg.backend == osyn::Backend::Real && !engine->captureActive()) {
      [self setLiveStatusDotColor:[NSColor systemRedColor]
                      primaryText:nsTr("主机运行异常：未获得辅助功能权限", "Host error: Accessibility permission required")
                       shortTitle:nsTr("权限异常", "Perm Error")
                         shortSub:nsTr("请授予辅助功能", "Enable Accessibility")];
    } else {
      NSString* activeDesc = act.empty() ? nsTr("本机", "Host") : nsStr(act);
      NSString* fullText = [NSString stringWithFormat:@"%@ · %@ %d · %zu %@ · %@：%@",
                            nsTr("主机运行中", "Host Running"), nsTr("端口", "Port"),
                            engine->boundPort(), clients.size(), nsTr("在线", "online"),
                            nsTr("控制", "Active"), activeDesc];
      NSString* subText = [NSString stringWithFormat:@"%zu %@ · %@", clients.size(), nsTr("在线", "online"), activeDesc];
      [self setLiveStatusDotColor:[NSColor systemGreenColor]
                      primaryText:fullText
                       shortTitle:nsTr("主机运行中", "Host Running")
                         shortSub:subText];
    }
  } else {
    auto [srvHost, srvPort] = engine->connectedServerEndpoint();
    [self syncTrayAndMenus];
    [self updateClientConnStatus];

    std::string fp = engine->localFingerprint();
    ovClientSecLabel.stringValue = [NSString stringWithFormat:@"%@：%@", nsTr("安全", "Security"),
                                    nsStr(osyn::ui::formatSecuritySummary(cfg, fp, ""))];
    if (!fp.empty()) fpValueLabel.stringValue = nsStr(fp);

    if (cfg.backend == osyn::Backend::Real && !engine->permissionOk()) {
      [self setLiveStatusDotColor:[NSColor systemRedColor]
                      primaryText:nsTr("被控机运行异常：未获得辅助功能权限", "Client error: Accessibility permission required")
                       shortTitle:nsTr("权限异常", "Perm Error")
                         shortSub:nsTr("请授予辅助功能", "Enable Accessibility")];
    } else if (engine->connected()) {
      NSString* enc = engine->connectionEncrypted() ? @" 🔒" : @"";
      NSString* fullText = [NSString stringWithFormat:@"%@ %@:%d%@",
                            nsTr("已连接主机", "Connected to Host"), nsStr(srvHost), srvPort, enc];
      [self setLiveStatusDotColor:[NSColor systemGreenColor]
                      primaryText:fullText
                       shortTitle:nsTr("已连接主机", "Connected")
                         shortSub:[NSString stringWithFormat:@"%@:%d", nsStr(srvHost), srvPort]];
    } else {
      NSString* fullText = [NSString stringWithFormat:@"%@ %@:%d...",
                            nsTr("正在连接主机", "Connecting to Host"), nsStr(srvHost), srvPort];
      [self setLiveStatusDotColor:[NSColor systemOrangeColor]
                      primaryText:fullText
                       shortTitle:nsTr("连接中...", "Connecting...")
                         shortSub:[NSString stringWithFormat:@"%@:%d", nsStr(srvHost), srvPort]];
    }
  }
  if (needRelayout) [self relayoutMain];
}

// ---- TableView DataSource / Delegate ----
- (NSInteger)numberOfRowsInTableView:(NSTableView*)tv { (void)tv; return (NSInteger)cfg.screens.size(); }

- (id)tableView:(NSTableView*)tv objectValueForTableColumn:(NSTableColumn*)col row:(NSInteger)row {
  (void)tv;
  if (row < 0 || row >= (NSInteger)cfg.screens.size()) return @"";
  const auto& s = cfg.screens[size_t(row)];
  bool online = !s.isHost && connectedNames.count(s.name) != 0;
  bool isActive = engine && cfg.role == osyn::Role::Server &&
                  ((s.isHost && activeScreenName.empty()) || (!s.isHost && activeScreenName == s.name));
  NSString* idf = col.identifier;
  if ([idf isEqualToString:@"name"]) return [NSString stringWithFormat:@"%@%@", s.isHost ? @"★ " : @"", nsStr(s.name)];
  if ([idf isEqualToString:@"status"]) return nsStr(osyn::ui::formatScreenStatusText(s, online, isActive));
  if ([idf isEqualToString:@"ip"]) {
    if (s.isHost) return nsStr(osyn::ui::formatHostTableIp(cfg, cachedNics, primaryLanIp));
    return s.ip.empty() ? @"-" : nsStr(s.ip);
  }
  if ([idf isEqualToString:@"opts"]) return nsStr(osyn::ui::formatClientOptionsSummary(s));
  if ([idf isEqualToString:@"size"]) return [NSString stringWithFormat:@"%d × %d", s.w, s.h];
  return @"";
}

- (void)tableViewSelectionDidChange:(NSNotification*)notification {
  (void)notification;
  if (syncingUI) return;
  NSInteger row = [tableView selectedRow];
  selectedScreenIndex = (row >= 0 && row < (NSInteger)cfg.screens.size()) ? int(row) : -1;
  [self updateScreensAndDevicesState];
}

// ---- UI Factory Helpers ----
- (NSBox*)mkCardBox {
  NSBox* box = [[[NSBox alloc] initWithFrame:NSZeroRect] autorelease];
  box.boxType = NSBoxCustom;
  box.cornerRadius = 9.0;
  box.borderWidth = 1.0;
  box.borderColor = [NSColor separatorColor];
  box.fillColor = [NSColor controlBackgroundColor];
  box.titlePosition = NSNoTitle;
  box.contentViewMargins = NSMakeSize(0, 0);
  box.contentView = [[[FlippedView alloc] initWithFrame:NSZeroRect] autorelease];
  return box;
}
- (NSTextField*)mkLabel:(NSString*)text font:(NSFont*)font color:(NSColor*)color {
  NSTextField* f = [NSTextField labelWithString:text ? text : @""];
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
  f.bezelStyle = NSTextFieldRoundedBezel;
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
  b.font = [NSFont systemFontOfSize:12];
  return b;
}

// ---- Unified Menu Bar & Tray ----
- (void)rebuildTrayMenu {
  if (!statusItem) return;
  NSMenu* oldMenu = trayMenu;
  trayMenu = [[NSMenu alloc] initWithTitle:@"OpenSynergy"];
  trayMenu.autoenablesItems = NO;

  trayStatusItem = [trayMenu addItemWithTitle:nsTr("状态：未启动", "Status: Stopped") action:nil keyEquivalent:@""];
  trayStatusItem.enabled = NO;
  [trayMenu addItem:[NSMenuItem separatorItem]];

  [[trayMenu addItemWithTitle:nsTr("显示主窗口", "Show Main Window") action:@selector(showMainWindowAction:) keyEquivalent:@""] setTarget:self];
  trayStartItem = [trayMenu addItemWithTitle:nsTr("启动共享", "Start Sharing") action:@selector(startStop:) keyEquivalent:@""];
  trayStartItem.target = self;
  trayReturnHostItem = [trayMenu addItemWithTitle:nsTr("切回主机", "Return to Host") action:@selector(returnHostAction:) keyEquivalent:@""];
  trayReturnHostItem.target = self;
  trayClipItem = [trayMenu addItemWithTitle:nsTr("同步剪贴板", "Clipboard Sync") action:@selector(toggleClipSyncAction:) keyEquivalent:@""];
  trayClipItem.target = self;
  [trayMenu addItem:[NSMenuItem separatorItem]];

  [[trayMenu addItemWithTitle:nsTr("屏幕与设备", "Screens & Devices") action:@selector(navScreensAction:) keyEquivalent:@""] setTarget:self];
  [[trayMenu addItemWithTitle:nsTr("偏好设置", "Settings") action:@selector(navSettingsAction:) keyEquivalent:@""] setTarget:self];
  [[trayMenu addItemWithTitle:nsTr("运行日志", "Logs") action:@selector(navLogsAction:) keyEquivalent:@""] setTarget:self];

  NSMenuItem* trayLangItem = [trayMenu addItemWithTitle:nsTr("界面语言 / Language", "Language / 语言") action:nil keyEquivalent:@""];
  NSMenu* trayLangSub = [[[NSMenu alloc] initWithTitle:@"Language"] autorelease];
  trayLangSub.autoenablesItems = NO;
  trayLangAutoItem = [trayLangSub addItemWithTitle:nsTr("跟随系统 (Auto)", "System Auto") action:@selector(langAutoAction:) keyEquivalent:@""];
  trayLangAutoItem.target = self;
  trayLangZhItem = [trayLangSub addItemWithTitle:@"简体中文" action:@selector(langZhAction:) keyEquivalent:@""];
  trayLangZhItem.target = self;
  trayLangEnItem = [trayLangSub addItemWithTitle:@"English" action:@selector(langEnAction:) keyEquivalent:@""];
  trayLangEnItem.target = self;
  trayLangItem.submenu = trayLangSub;

  [trayMenu addItem:[NSMenuItem separatorItem]];
  [[trayMenu addItemWithTitle:nsTr("退出 OpenSynergy", "Quit OpenSynergy") action:@selector(quitAppAction:) keyEquivalent:@""] setTarget:self];

  statusItem.menu = trayMenu;
  if (oldMenu) [oldMenu release];
}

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
  [self rebuildTrayMenu];
}

- (void)setupMenus {
  NSMenu* mainMenu = [[[NSMenu alloc] initWithTitle:@""] autorelease];

  // App Menu (macOS HIG)
  NSMenuItem* appItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:appItem];
  NSMenu* appMenu = [[[NSMenu alloc] initWithTitle:@"OpenSynergy"] autorelease];
  [[appMenu addItemWithTitle:nsTr("关于 OpenSynergy", "About OpenSynergy") action:@selector(showAboutAction:) keyEquivalent:@""] setTarget:self];
  [appMenu addItem:[NSMenuItem separatorItem]];
  [[appMenu addItemWithTitle:nsTr("偏好设置...", "Settings...") action:@selector(navSettingsAction:) keyEquivalent:@","] setTarget:self];
  [appMenu addItem:[NSMenuItem separatorItem]];
  [appMenu addItemWithTitle:nsTr("隐藏 OpenSynergy", "Hide OpenSynergy") action:@selector(hide:) keyEquivalent:@"h"];
  NSMenuItem* hideOthers = [appMenu addItemWithTitle:nsTr("隐藏其他", "Hide Others") action:@selector(hideOtherApplications:) keyEquivalent:@"h"];
  hideOthers.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagOption;
  [appMenu addItemWithTitle:nsTr("显示全部", "Show All") action:@selector(unhideAllApplications:) keyEquivalent:@""];
  [appMenu addItem:[NSMenuItem separatorItem]];
  [[appMenu addItemWithTitle:nsTr("退出 OpenSynergy", "Quit OpenSynergy") action:@selector(quitAppAction:) keyEquivalent:@"q"] setTarget:self];
  appItem.submenu = appMenu;

  // 1. Service Menu (Unified across macOS & Windows)
  NSMenuItem* svcItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:svcItem];
  NSMenu* svcMenu = [[[NSMenu alloc] initWithTitle:nsTr("服务", "Service")] autorelease];
  svcMenu.autoenablesItems = NO;
  menuStartItem = [svcMenu addItemWithTitle:nsTr("启动共享", "Start Sharing") action:@selector(startStop:) keyEquivalent:@"r"];
  menuStartItem.target = self;
  menuReturnHostItem = [svcMenu addItemWithTitle:nsTr("切回主机", "Return to Host") action:@selector(returnHostAction:) keyEquivalent:@"H"];
  menuReturnHostItem.target = self;
  [svcMenu addItem:[NSMenuItem separatorItem]];
  [[svcMenu addItemWithTitle:nsTr("保存配置", "Save Config") action:@selector(saveConfigAction:) keyEquivalent:@"s"] setTarget:self];
  [[svcMenu addItemWithTitle:nsTr("导出运行日志...", "Export Logs...") action:@selector(exportLogAction:) keyEquivalent:@"e"] setTarget:self];
  [svcMenu addItem:[NSMenuItem separatorItem]];
  [[svcMenu addItemWithTitle:nsTr("请求辅助功能权限...", "Request Accessibility...") action:@selector(requestPermAction:) keyEquivalent:@""] setTarget:self];
  [[svcMenu addItemWithTitle:nsTr("打开系统辅助功能设置...", "Open Accessibility Settings...") action:@selector(openPermSettingsAction:) keyEquivalent:@""] setTarget:self];
  svcItem.submenu = svcMenu;

  // 2. View Menu (Unified Navigation + Role + Language)
  NSMenuItem* viewItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:viewItem];
  NSMenu* viewMenu = [[[NSMenu alloc] initWithTitle:nsTr("视图", "View")] autorelease];
  viewMenu.autoenablesItems = NO;
  SEL navSels[osyn::ui::kNavPageCount] = {
    @selector(navOverviewAction:), @selector(navScreensAction:),
    @selector(navSettingsAction:), @selector(navLogsAction:), @selector(navHelpAction:)
  };
  NSString* navKeys[osyn::ui::kNavPageCount] = {@"1", @"2", @"3", @"4", @"5"};
  for (int i = 0; i < osyn::ui::kNavPageCount; ++i) {
    menuNavItems[i] = [viewMenu addItemWithTitle:nsUtf8(osyn::ui::navPageLabel(NavPage(i)))
                                          action:navSels[i] keyEquivalent:navKeys[i]];
    menuNavItems[i].target = self;
  }
  [viewMenu addItem:[NSMenuItem separatorItem]];
  menuRoleHostItem = [viewMenu addItemWithTitle:nsTr("主机模式 (Server)", "Host Mode (Server)") action:@selector(switchRoleHostAction:) keyEquivalent:@""];
  menuRoleHostItem.target = self;
  menuRoleClientItem = [viewMenu addItemWithTitle:nsTr("被控机模式 (Client)", "Client Mode (Client)") action:@selector(switchRoleClientAction:) keyEquivalent:@""];
  menuRoleClientItem.target = self;
  [viewMenu addItem:[NSMenuItem separatorItem]];
  NSMenuItem* langItem = [viewMenu addItemWithTitle:nsTr("界面语言 / Language", "Language / 语言") action:nil keyEquivalent:@""];
  NSMenu* langMenu = [[[NSMenu alloc] initWithTitle:@"Language"] autorelease];
  langMenu.autoenablesItems = NO;
  menuLangAutoItem = [langMenu addItemWithTitle:nsTr("跟随系统 (Auto)", "System Auto") action:@selector(langAutoAction:) keyEquivalent:@""];
  menuLangAutoItem.target = self;
  menuLangZhItem = [langMenu addItemWithTitle:@"简体中文" action:@selector(langZhAction:) keyEquivalent:@""];
  menuLangZhItem.target = self;
  menuLangEnItem = [langMenu addItemWithTitle:@"English" action:@selector(langEnAction:) keyEquivalent:@""];
  menuLangEnItem.target = self;
  langItem.submenu = langMenu;
  viewItem.submenu = viewMenu;

  // 3. Tools Menu (Unified Quick Actions)
  NSMenuItem* toolsItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:toolsItem];
  NSMenu* toolsMenu = [[[NSMenu alloc] initWithTitle:nsTr("工具", "Tools")] autorelease];
  toolsMenu.autoenablesItems = NO;
  menuClipSyncItem = [toolsMenu addItemWithTitle:nsTr("同步剪贴板 (实时生效)", "Clipboard Sync (Live)") action:@selector(toggleClipSyncAction:) keyEquivalent:@""];
  menuClipSyncItem.target = self;
  [toolsMenu addItem:[NSMenuItem separatorItem]];
  menuCopyIpItem = [toolsMenu addItemWithTitle:nsTr("复制本机局域网 IP", "Copy Local LAN IP") action:@selector(copyIpAction:) keyEquivalent:@""];
  menuCopyIpItem.target = self;
  [[toolsMenu addItemWithTitle:nsTr("刷新本机局域网 IP", "Refresh LAN IP") action:@selector(refreshIpAction:) keyEquivalent:@""] setTarget:self];
  [[toolsMenu addItemWithTitle:nsTr("扫描局域网主机", "Scan LAN Hosts") action:@selector(menuScanLanAction:) keyEquivalent:@""] setTarget:self];
  toolsItem.submenu = toolsMenu;

  // 4. Edit Menu (Standard macOS text responder actions)
  NSMenuItem* editItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:editItem];
  NSMenu* editMenu = [[[NSMenu alloc] initWithTitle:nsTr("编辑", "Edit")] autorelease];
  [editMenu addItemWithTitle:nsTr("剪切", "Cut") action:@selector(cut:) keyEquivalent:@"x"];
  [editMenu addItemWithTitle:nsTr("复制", "Copy") action:@selector(copy:) keyEquivalent:@"c"];
  [editMenu addItemWithTitle:nsTr("粘贴", "Paste") action:@selector(paste:) keyEquivalent:@"v"];
  [editMenu addItemWithTitle:nsTr("全选", "Select All") action:@selector(selectAll:) keyEquivalent:@"a"];
  editItem.submenu = editMenu;

  // 5. Help Menu
  NSMenuItem* helpItem = [[[NSMenuItem alloc] init] autorelease];
  [mainMenu addItem:helpItem];
  NSMenu* helpMenu = [[[NSMenu alloc] initWithTitle:nsTr("帮助", "Help")] autorelease];
  [[helpMenu addItemWithTitle:nsTr("使用说明与快捷键", "User Guide & Shortcuts") action:@selector(navHelpAction:) keyEquivalent:@"?"] setTarget:self];
  [helpMenu addItem:[NSMenuItem separatorItem]];
  [[helpMenu addItemWithTitle:nsTr("关于 OpenSynergy", "About OpenSynergy") action:@selector(showAboutAction:) keyEquivalent:@""] setTarget:self];
  helpItem.submenu = helpMenu;

  [NSApp setMainMenu:mainMenu];
}

// ---- Responsive Layout Engine ----
- (void)relayoutMain {
  if (!mainWindow || !rootView) return;
  NSRect cb = mainWindow.contentView.bounds;
  rootView.frame = cb;
  double W = cb.size.width, H = cb.size.height;
  double sideW = 208.0;

  // Sidebar
  sidebarBg.frame = NSMakeRect(0, 0, sideW, H);
  sidebarView.frame = NSMakeRect(0, 0, sideW, H);
  sidebarDivider.frame = NSMakeRect(sideW, 0, 1.0, H);

  brandIconView.frame = NSMakeRect(16, 16, 32, 32);
  brandTitleLabel.frame = NSMakeRect(56, 15, sideW - 66, 19);
  brandSubLabel.frame = NSMakeRect(56, 34, sideW - 66, 15);

  double ny = 64.0;
  for (int i = 0; i < 4; ++i) {
    navItems[i].frame = NSMakeRect(0, ny, sideW, 35.0);
    ny += 38.0;
  }

  double statusCardH = 62.0;
  double statusCardY = H - 14.0 - statusCardH;
  sidebarStatusBox.frame = NSMakeRect(12, statusCardY, sideW - 24, statusCardH);
  {
    double sw = sideW - 24;
    sidebarStatusDot.frame = NSMakeRect(10, 11, 14, 18);
    sidebarStatusTitle.frame = NSMakeRect(26, 11, sw - 34, 18);
    sidebarStatusSub.frame = NSMakeRect(12, 33, sw - 22, 17);
  }

  double helpNavY = statusCardY - 12.0 - 35.0;
  navItems[4].frame = NSMakeRect(0, helpNavY, sideW, 35.0);
  navBottomDivider.frame = NSMakeRect(14, helpNavY - 10.0, sideW - 28, 1.0);

  // Content area
  double cx = sideW + 1.0;
  double cW = std::max(540.0, W - cx);
  double headerH = 64.0;
  contentArea->headerHeight = headerH;
  contentArea.frame = NSMakeRect(cx, 0, cW, H);
  [contentArea setNeedsDisplay:YES];

  // Persistent Header Bar
  double pad = 20.0;
  double startW = 112.0, saveW = 94.0, dirtyW = configDirty ? 74.0 : 0.0;
  startButton.frame = NSMakeRect(cW - pad - startW, 17, startW, 30);
  saveButton.frame = NSMakeRect(cW - pad - startW - 8 - saveW, 18, saveW, 28);
  dirtyLabel.hidden = !configDirty;
  dirtyLabel.frame = NSMakeRect(cW - pad - startW - 8 - saveW - 6 - dirtyW, 24, dirtyW, 16);
  double titleMaxW = std::max(180.0, cW - pad * 2 - startW - saveW - (configDirty ? dirtyW + 10.0 : 0.0) - 20.0);
  pageTitleLabel.frame = NSMakeRect(pad, 13, titleMaxW, 22);
  pageSubtitleLabel.frame = NSMakeRect(pad, 36, titleMaxW, 16);
  headerDivider.frame = NSMakeRect(0, headerH, cW, 1.0);

  // Contextual Banners
  double y = headerH + 12.0;
  double innerW = cW - pad * 2;

  if (!permBannerBox.hidden) {
    double bh = 40.0;
    permBannerBox.frame = NSMakeRect(pad, y, innerW, bh);
    permSettingsBtn.frame = NSMakeRect(innerW - 10 - 110, 7, 110, 26);
    permRequestBtn.frame = NSMakeRect(innerW - 10 - 110 - 8 - 84, 7, 84, 26);
    permBannerLabel.frame = NSMakeRect(12, 11, std::max(120.0, innerW - 230), 18);
    y += bh + 10.0;
  }
  if (!approveBannerBox.hidden) {
    double bh = 40.0;
    approveBannerBox.frame = NSMakeRect(pad, y, innerW, bh);
    approveRejectBtn.frame = NSMakeRect(innerW - 10 - 66, 7, 66, 26);
    approveAllowBtn.frame = NSMakeRect(innerW - 10 - 66 - 8 - 106, 7, 106, 26);
    approveBannerLabel.frame = NSMakeRect(12, 11, std::max(120.0, innerW - 208), 18);
    y += bh + 10.0;
  }
  if (!clipBannerBox.hidden) {
    double bh = 38.0;
    clipBannerBox.frame = NSMakeRect(pad, y, innerW, bh);
    clipActionBtn.frame = NSMakeRect(innerW - 10 - 88, 6, 88, 25);
    clipBannerLabel.frame = NSMakeRect(12, 10, std::max(120.0, innerW - 120), 18);
    y += bh + 10.0;
  }

  NSRect stageRect = NSMakeRect(pad, y, innerW, std::max(240.0, H - y - 16.0));
  double sW = stageRect.size.width, sH = stageRect.size.height;

  // ---- Layout Page 0: Overview ----
  overviewPage.frame = stageRect;
  {
    double py = 0.0;
    double card1H = 108.0;
    ovStatusCard.frame = NSMakeRect(0, py, sW, card1H);
    {
      double retW = 92.0;
      ovReturnHostBtn.frame = NSMakeRect(sW - 16 - retW, 11, retW, 26);
      ovStatusDot.frame = NSMakeRect(16, 13, 16, 20);
      ovStatusLabel.frame = NSMakeRect(34, 13, std::max(180.0, sW - 50 - (ovReturnHostBtn.hidden ? 0 : retW + 10)), 20);

      ovRoleCaption.frame = NSMakeRect(16, 47, 76, 18);
      roleSegment.frame = NSMakeRect(96, 42, 276, 26);
      roleDescLabel.frame = NSMakeRect(16, 76, sW - 32, 22);
    }
    py += card1H + 10.0;

    double card2H = (cfg.role == osyn::Role::Client) ? 204.0 : 192.0;
    ovNetCard.frame = NSMakeRect(0, py, sW, card2H);
    {
      ovNetTitle.frame = NSMakeRect(16, 10, sW - 32, 18);
      double ry1 = 36.0;
      nameCaptionLabel.frame = NSMakeRect(16, ry1 + 3, 62, 18);
      double nameW = std::min(190.0, std::max(120.0, sW * 0.28));
      nameField.frame = NSMakeRect(80, ry1, nameW, 24);
      double px = 80 + nameW + 14;
      portLabel.frame = NSMakeRect(px, ry1 + 3, 38, 18);
      portField.frame = NSMakeRect(px + 40, ry1, 68, 24);
      double bindX = px + 40 + 68 + 14;
      ovBindSummaryLabel.frame = NSMakeRect(bindX, ry1 + 3, std::max(100.0, sW - 16 - bindX), 18);

      double ry2 = 68.0;
      double refW = 56.0, cpW = 56.0;
      refreshIpBtn.frame = NSMakeRect(sW - 16 - refW, ry2, refW, 24);
      copyIpBtn.frame = NSMakeRect(sW - 16 - refW - 6 - cpW, ry2, cpW, 24);
      ipCaptionLabel.frame = NSMakeRect(16, ry2 + 3, 62, 18);
      ipPopup.frame = NSMakeRect(80, ry2 - 1, std::max(160.0, sW - 16 - refW - 6 - cpW - 8 - 80), 25);

      ovNetDivider.frame = NSMakeRect(16, 102, sW - 32, 1.0);

      ovHostSection.frame = NSMakeRect(0, 110, sW, card2H - 110);
      {
        ovHostStatsLabel.frame = NSMakeRect(16, 2, sW - 32, 18);
        ovHostSecLabel.frame = NSMakeRect(16, 24, sW - 32, 18);
        ovGoScreensBtn.frame = NSMakeRect(16, 48, 206, 26);
        ovGoSecurityBtn.frame = NSMakeRect(230, 48, 174, 26);
      }
      ovClientSection.frame = NSMakeRect(0, 110, sW, card2H - 110);
      {
        serverLabel.frame = NSMakeRect(16, 5, 62, 18);
        serverHostField.frame = NSMakeRect(80, 2, 220, 24);
        clientConnLabel.frame = NSMakeRect(312, 5, std::max(120.0, sW - 328), 18);

        discLabel.frame = NSMakeRect(16, 37, 74, 18);
        double uW = 60.0, scW = 60.0;
        discUseBtn.frame = NSMakeRect(sW - 16 - uW, 34, uW, 24);
        discScanBtn.frame = NSMakeRect(sW - 16 - uW - 6 - scW, 34, scW, 24);
        discPopup.frame = NSMakeRect(92, 33, std::max(140.0, sW - 92 - 16 - uW - scW - 14), 25);

        ovClientSecLabel.frame = NSMakeRect(16, 68, sW - 32, 18);
      }
    }
    py += card2H + 10.0;

    double card3H = 114.0;
    ovQuickCard.frame = NSMakeRect(0, py, sW, card3H);
    {
      ovQuickTitle.frame = NSMakeRect(16, 10, sW - 32, 18);
      double moreW = 86.0;
      ovClipMoreBtn.frame = NSMakeRect(sW - 16 - moreW, 33, moreW, 24);
      ovClipCheck.frame = NSMakeRect(16, 35, 200, 20);
      ovClipSummaryLabel.frame = NSMakeRect(220, 37, std::max(100.0, sW - 220 - 16 - moreW - 10), 17);

      ovQuickDivider.frame = NSMakeRect(16, 66, sW - 32, 1.0);

      ovLangLabel.frame = NSMakeRect(16, 79, 134, 18);
      ovLangPopup.frame = NSMakeRect(154, 75, 168, 25);

      double permBtnW = 86.0;
      ovPermActionBtn.frame = NSMakeRect(sW - 16 - permBtnW, 76, permBtnW, 24);
      double permAreaX = std::max(344.0, sW - 16 - permBtnW - 196);
      ovPermCaption.frame = NSMakeRect(permAreaX, 79, 86, 18);
      ovPermStatusLabel.frame = NSMakeRect(permAreaX + 88, 79, std::max(60.0, sW - 16 - permBtnW - 8 - (permAreaX + 88)), 18);
    }
  }

  // ---- Layout Page 1: Screens & Devices ----
  screensPage.frame = stageRect;
  {
    double py = 0.0;
    if (!clientModeNoticeBox.hidden) {
      double nh = 38.0;
      clientModeNoticeBox.frame = NSMakeRect(0, py, sW, nh);
      double btnW = 124.0;
      switchHostQuickBtn.frame = NSMakeRect(sW - 10 - btnW, 6, btnW, 25);
      clientModeNoticeLabel.frame = NSMakeRect(12, 10, std::max(120.0, sW - 150), 18);
      py += nh + 10.0;
    }

    double remH = std::max(360.0, sH - py);
    double canvasCardH = std::max(210.0, std::floor(remH * 0.54));
    double devCardH = std::max(170.0, remH - canvasCardH - 10.0);

    canvasCard.frame = NSMakeRect(0, py, sW, canvasCardH);
    {
      double qW = 62.0, qGap = 5.0;
      double qTotal = qW * 4 + qGap * 3;
      double qx = sW - 12 - qTotal;
      placeLeftBtn.frame = NSMakeRect(qx, 9, qW, 23);
      placeRightBtn.frame = NSMakeRect(qx + (qW + qGap), 9, qW, 23);
      placeTopBtn.frame = NSMakeRect(qx + (qW + qGap) * 2, 9, qW, 23);
      placeBottomBtn.frame = NSMakeRect(qx + (qW + qGap) * 3, 9, qW, 23);
      quickPlaceLabel.frame = NSMakeRect(qx - 74, 12, 72, 18);
      layoutSummaryLabel.frame = NSMakeRect(14, 12, std::max(140.0, qx - 86), 18);

      double canvasY = 39.0;
      double hintH = 18.0;
      double cvH = std::max(130.0, canvasCardH - canvasY - hintH - 14.0);
      layoutView.frame = NSMakeRect(12, canvasY, sW - 24, cvH);
      layoutHintLabel.frame = NSMakeRect(14, canvasY + cvH + 5, sW - 28, hintH);
    }
    py += canvasCardH + 10.0;

    devicesCard.frame = NSMakeRect(0, py, sW, devCardH);
    {
      // Top inline bar: title + add fields + add/remove buttons
      devicesTitleLabel.frame = NSMakeRect(14, 13, 124, 18);
      double remW = 78.0, addW = 94.0;
      removeButton.frame = NSMakeRect(sW - 12 - remW, 9, remW, 25);
      addButton.frame = NSMakeRect(sW - 12 - remW - 6 - addW, 9, addW, 25);
      double availF = std::max(140.0, sW - 12 - remW - 6 - addW - 10 - 142);
      double nW = availF * 0.52, iW = availF - nW - 6;
      newNameField.frame = NSMakeRect(142, 10, nW, 23);
      newIpField.frame = NSMakeRect(142 + nW + 6, 10, iW, 23);

      double optBarH = 54.0;
      double tblY = 42.0;
      double tblH = std::max(64.0, devCardH - tblY - optBarH - 8.0);
      tableScroll.frame = NSMakeRect(12, tblY, sW - 24, tblH);
      [tableView sizeLastColumnToFit];

      double oy = tblY + tblH + 6.0;
      optDivider.frame = NSMakeRect(12, oy, sW - 24, 1.0);
      machOptTitle.frame = NSMakeRect(14, oy + 6, sW - 28, 16);
      double cy = oy + 26.0;
      optSwapCmdCtrl.frame = NSMakeRect(14, cy, 152, 20);
      optInvertScrollV.frame = NSMakeRect(172, cy, 118, 20);
      optInvertScrollH.frame = NSMakeRect(296, cy, 118, 20);
      optScaleLabel.frame = NSMakeRect(424, cy + 1, 58, 18);
      optScalePopup.frame = NSMakeRect(484, cy - 3, 84, 24);
    }
  }

  // ---- Layout Page 2: Settings ----
  settingsPage.frame = stageRect;
  {
    double tabBarH = 28.0;
    double segW = std::min(sW, 460.0);
    settingsTabSegment.frame = NSMakeRect(0, 0, segW, tabBarH);

    NSRect tabRect = NSMakeRect(0, tabBarH + 14.0, sW, std::max(260.0, sH - tabBarH - 14.0));
    settingsGeneralTab.frame = tabRect;
    settingsInputTab.frame = tabRect;
    settingsSecTab.frame = tabRect;

    // Tab 0: General & System
    {
      double ty = 0.0;
      double c1H = 122.0;
      setStartupCard.frame = NSMakeRect(0, ty, sW, c1H);
      setStartupTitle.frame = NSMakeRect(16, 12, sW - 32, 18);
      autoStartCheck.frame = NSMakeRect(16, 38, sW - 32, 20);
      launchLoginCheck.frame = NSMakeRect(16, 64, sW - 32, 20);
      closeTrayCheck.frame = NSMakeRect(16, 90, sW - 32, 20);
      ty += c1H + 12.0;

      double c2H = 82.0;
      setLangCard.frame = NSMakeRect(0, ty, sW, c2H);
      setLangTitle.frame = NSMakeRect(16, 12, sW - 32, 18);
      cfgLangLabel.frame = NSMakeRect(16, 44, 134, 18);
      cfgLangPopup.frame = NSMakeRect(154, 40, 184, 25);
      cfgLangHintLabel.frame = NSMakeRect(348, 44, std::max(120.0, sW - 364), 18);
      ty += c2H + 12.0;

      double c3H = 124.0;
      setSysCard.frame = NSMakeRect(0, ty, sW, c3H);
      setSysTitle.frame = NSMakeRect(16, 12, sW - 32, 18);
      setPermStatusLabel.frame = NSMakeRect(16, 38, sW - 32, 18);
      setPermDescLabel.frame = NSMakeRect(16, 60, sW - 32, 18);
      setPermReqBtn.frame = NSMakeRect(16, 86, 140, 26);
      setPermOpenBtn.frame = NSMakeRect(164, 86, 172, 26);
    }

    // Tab 1: Input & Clipboard
    {
      double ty = 0.0;
      double c1H = 148.0;
      setClipCard.frame = NSMakeRect(0, ty, sW, c1H);
      setClipTitle.frame = NSMakeRect(16, 12, sW - 32, 18);
      clipSyncCheck.frame = NSMakeRect(16, 38, 224, 20);
      clipMaxLabel.frame = NSMakeRect(256, 39, 98, 18);
      clipMaxField.frame = NSMakeRect(358, 36, 66, 23);
      clipTypesLabel.frame = NSMakeRect(16, 70, 94, 18);
      clipTextCheck.frame = NSMakeRect(114, 69, 68, 20);
      clipImgCheck.frame = NSMakeRect(186, 69, 72, 20);
      clipFileCheck.frame = NSMakeRect(262, 69, 72, 20);
      clipLazyCheck.frame = NSMakeRect(344, 69, std::max(160.0, sW - 360), 20);
      dragDropCheck.frame = NSMakeRect(16, 102, sW - 32, 20);
      ty += c1H + 12.0;

      double c2H = 112.0;
      setEdgeCard.frame = NSMakeRect(0, ty, sW, c2H);
      setEdgeTitle.frame = NSMakeRect(16, 12, sW - 32, 18);
      deadCornerLabel.frame = NSMakeRect(16, 42, 108, 18);
      deadCornerField.frame = NSMakeRect(128, 39, 64, 23);
      delayLabel.frame = NSMakeRect(216, 42, 112, 18);
      delayField.frame = NSMakeRect(332, 39, 68, 23);
      reqModCheck.frame = NSMakeRect(16, 76, 250, 20);
      doubleTapCheck.frame = NSMakeRect(276, 76, std::max(180.0, sW - 292), 20);
      ty += c2H + 12.0;

      double c3H = 104.0;
      setErgoCard.frame = NSMakeRect(0, ty, sW, c3H);
      setErgoTitle.frame = NSMakeRect(16, 12, sW - 32, 18);
      hotkeysCheck.frame = NSMakeRect(16, 38, sW - 32, 20);
      wakeCheck.frame = NSMakeRect(16, 66, 250, 20);
      visualCueCheck.frame = NSMakeRect(276, 66, std::max(180.0, sW - 292), 20);
    }

    // Tab 2: Security & Advanced
    {
      double ty = 0.0;
      double c1H = 176.0;
      setSecCard.frame = NSMakeRect(0, ty, sW, c1H);
      setSecTitle.frame = NSMakeRect(16, 12, sW - 32, 18);
      setSecLockHint.frame = NSMakeRect(16, 33, sW - 32, 16);
      encryptCheck.frame = NSMakeRect(16, 56, sW - 32, 20);
      requirePairCheck.frame = NSMakeRect(16, 82, sW - 32, 20);
      pinLabel.frame = NSMakeRect(16, 112, 92, 18);
      pinField.frame = NSMakeRect(112, 109, 240, 23);
      fpCaptionLabel.frame = NSMakeRect(16, 144, 92, 18);
      fpValueLabel.frame = NSMakeRect(112, 144, std::max(160.0, sW - 128), 18);
      ty += c1H + 12.0;

      double c2H = 166.0;
      setAdvCard.frame = NSMakeRect(0, ty, sW, c2H);
      setAdvTitle.frame = NSMakeRect(16, 12, sW - 32, 18);
      discoveryCheck.frame = NSMakeRect(16, 38, sW - 32, 20);
      netIfaceLabel.frame = NSMakeRect(16, 70, 98, 18);
      netIfacePopup.frame = NSMakeRect(118, 66, std::max(240.0, sW - 134), 25);
      backendLabel.frame = NSMakeRect(16, 103, 98, 18);
      backendPopup.frame = NSMakeRect(118, 99, 246, 25);
      configPathCaption.frame = NSMakeRect(16, 134, 98, 18);
      configPathValue.frame = NSMakeRect(118, 134, std::max(160.0, sW - 134), 18);
    }
  }

  // ---- Layout Page 3: Logs ----
  logsPage.frame = stageRect;
  {
    logCard.frame = NSMakeRect(0, 0, sW, sH);
    double clrW = 64.0, cpW = 78.0, expW = 84.0;
    clearLogButton.frame = NSMakeRect(sW - 12 - clrW, 10, clrW, 24);
    copyLogButton.frame = NSMakeRect(sW - 12 - clrW - 6 - cpW, 10, cpW, 24);
    exportLogButton.frame = NSMakeRect(sW - 12 - clrW - 6 - cpW - 6 - expW, 10, expW, 24);
    logLevelLabel.frame = NSMakeRect(14, 13, 66, 18);
    logLevelPopup.frame = NSMakeRect(82, 10, 88, 24);

    logScroll.frame = NSMakeRect(12, 42, sW - 24, std::max(100.0, sH - 54.0));
    NSSize lsz = logScroll.contentSize;
    [logView setFrameSize:NSMakeSize(lsz.width, std::max(lsz.height, logView.frame.size.height))];
  }

  // ---- Layout Page 4: Help & Guide ----
  helpPage.frame = stageRect;
  {
    double topH = 96.0;
    helpTopCard.frame = NSMakeRect(0, 0, sW, topH);
    helpVersionLabel.frame = NSMakeRect(16, 12, 200, 20);
    helpSubtitleLabel.frame = NSMakeRect(16, 33, sW - 32, 17);
    helpShortcutsTitle.frame = NSMakeRect(16, 56, 130, 16);
    helpShortcutsLabel.frame = NSMakeRect(16, 73, sW - 32, 17);

    double bodyY = topH + 12.0;
    double bodyH = std::max(160.0, sH - bodyY);
    helpBodyCard.frame = NSMakeRect(0, bodyY, sW, bodyH);
    helpScroll.frame = NSMakeRect(12, 12, sW - 24, std::max(100.0, bodyH - 24.0));
    NSSize hsz = helpScroll.contentSize;
    [helpTextView setFrameSize:NSMakeSize(hsz.width, std::max(hsz.height, helpTextView.frame.size.height))];
  }
}

// ---- Window & App Lifecycle ----
- (void)windowDidResize:(NSNotification*)n {
  if (n.object == mainWindow) [self relayoutMain];
}

- (void)windowDidResignKey:(NSNotification*)n {
  if (n.object == mainWindow && layoutView) [layoutView cancelDragIfNeeded];
}

- (BOOL)windowShouldClose:(NSWindow*)sender {
  if (sender == mainWindow && cfg.closeToTray && !quittingApp) {
    if (layoutView) [layoutView cancelDragIfNeeded];
    uiDiscovery.stop();
    [mainWindow orderOut:nil];
    return NO;
  }
  return YES;
}

- (void)windowWillClose:(NSNotification*)n {
  if (n.object == mainWindow) {
    if (layoutView) [layoutView cancelDragIfNeeded];
    uiDiscovery.stop();
    if (!cfg.closeToTray || quittingApp) [NSApp terminate:nil];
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
  nicPollCounter = 0;
  localScreenW = 1920; localScreenH = 1080;
  lastPermOk = NO;
  quittingApp = NO;
  syncingUI = NO;
  configDirty = NO;
  activePage = NavPage::Overview;
  activeSettingsTab = SettingsTab::General;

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

  NSWindow* win = [[NSWindow alloc] initWithContentRect:NSMakeRect(120, 100, 960, 640)
      styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
      backing:NSBackingStoreBuffered defer:NO];
  win.title = @"OpenSynergy";
  win.minSize = NSMakeSize(840, 560);
  [win setReleasedWhenClosed:NO];
  mainWindow = win;
  win.delegate = self;

  rootView = [[[FlippedView alloc] initWithFrame:win.contentView.bounds] autorelease];
  win.contentView = rootView;

  NSFont* title17 = [NSFont systemFontOfSize:17 weight:NSFontWeightBold];
  NSFont* bold13 = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
  NSFont* bold12 = [NSFont systemFontOfSize:12.5 weight:NSFontWeightSemibold];
  NSFont* reg12 = [NSFont systemFontOfSize:12];
  NSFont* small11 = [NSFont systemFontOfSize:11.5];
  NSFont* mono12 = [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightMedium];
  NSFont* mono11 = [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightRegular];

  // ---- Left Sidebar ----
  sidebarBg = [[[NSVisualEffectView alloc] initWithFrame:NSZeroRect] autorelease];
  sidebarBg.material = NSVisualEffectMaterialSidebar;
  sidebarBg.blendingMode = NSVisualEffectBlendingModeBehindWindow;
  sidebarBg.state = NSVisualEffectStateFollowsWindowActiveState;
  [rootView addSubview:sidebarBg];

  sidebarView = [[[FlippedView alloc] initWithFrame:NSZeroRect] autorelease];
  [rootView addSubview:sidebarView];

  sidebarDivider = [[[HairlineView alloc] initWithFrame:NSZeroRect] autorelease];
  [rootView addSubview:sidebarDivider];

  brandIconView = [[[NSImageView alloc] initWithFrame:NSZeroRect] autorelease];
  brandIconView.imageScaling = NSImageScaleProportionallyUpOrDown;
  brandIconView.image = [NSApp applicationIconImage];
  [sidebarView addSubview:brandIconView];

  brandTitleLabel = [self mkLabel:@"OpenSynergy" font:[NSFont systemFontOfSize:14.5 weight:NSFontWeightBold] color:[NSColor labelColor]];
  [sidebarView addSubview:brandTitleLabel];
  brandSubLabel = [self mkLabel:@"v0.0.6" font:[NSFont systemFontOfSize:11] color:[NSColor secondaryLabelColor]];
  [sidebarView addSubview:brandSubLabel];

  for (int i = 0; i < osyn::ui::kNavPageCount; ++i) {
    SidebarNavItem* item = [[[SidebarNavItem alloc] initWithFrame:NSZeroRect] autorelease];
    item->pageIndex = i;
    item->target = self;
    item->action = @selector(sidebarItemClicked:);
    navItems[i] = item;
    [sidebarView addSubview:item];
  }
  navBottomDivider = [[[HairlineView alloc] initWithFrame:NSZeroRect] autorelease];
  [sidebarView addSubview:navBottomDivider];

  sidebarStatusBox = [self mkCardBox];
  sidebarStatusBox.cornerRadius = 8.0;
  [sidebarView addSubview:sidebarStatusBox];
  NSView* sbc = sidebarStatusBox.contentView;
  sidebarStatusDot = [self mkLabel:@"●" font:[NSFont boldSystemFontOfSize:12] color:[NSColor tertiaryLabelColor]];
  [sbc addSubview:sidebarStatusDot];
  sidebarStatusTitle = [self mkLabel:@"" font:[NSFont systemFontOfSize:12 weight:NSFontWeightSemibold] color:[NSColor labelColor]];
  [sbc addSubview:sidebarStatusTitle];
  sidebarStatusSub = [self mkLabel:@"" font:[NSFont systemFontOfSize:10.5] color:[NSColor secondaryLabelColor]];
  [sbc addSubview:sidebarStatusSub];

  // ---- Right Content Area ----
  contentArea = [[[SurfaceView alloc] initWithFrame:NSZeroRect] autorelease];
  contentArea->headerHeight = 64.0;
  [rootView addSubview:contentArea];

  pageTitleLabel = [self mkLabel:@"" font:title17 color:[NSColor labelColor]];
  [contentArea addSubview:pageTitleLabel];
  pageSubtitleLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  [contentArea addSubview:pageSubtitleLabel];
  dirtyLabel = [self mkLabel:@"" font:[NSFont systemFontOfSize:11 weight:NSFontWeightMedium] color:[NSColor systemOrangeColor]];
  dirtyLabel.alignment = NSTextAlignmentRight;
  [contentArea addSubview:dirtyLabel];
  saveButton = [self mkButton:@"" action:@selector(saveConfigAction:) tooltip:nullptr];
  [contentArea addSubview:saveButton];
  startButton = [self mkButton:@"" action:@selector(startStop:) tooltip:nullptr];
  if (@available(macOS 11.0, *)) startButton.bezelColor = [NSColor controlAccentColor];
  [contentArea addSubview:startButton];
  headerDivider = [[[HairlineView alloc] initWithFrame:NSZeroRect] autorelease];
  [contentArea addSubview:headerDivider];

  // Global Contextual Banners
  permBannerBox = [self mkCardBox];
  permBannerBox.fillColor = [NSColor colorWithCalibratedRed:0.96 green:0.58 blue:0.10 alpha:0.14];
  permBannerBox.borderColor = [NSColor systemOrangeColor];
  permBannerBox.hidden = YES;
  [contentArea addSubview:permBannerBox];
  permBannerLabel = [self mkLabel:@"" font:[NSFont systemFontOfSize:12 weight:NSFontWeightMedium] color:[NSColor labelColor]];
  [permBannerBox.contentView addSubview:permBannerLabel];
  permRequestBtn = [self mkButton:@"" action:@selector(requestPermAction:) tooltip:nullptr];
  [permBannerBox.contentView addSubview:permRequestBtn];
  permSettingsBtn = [self mkButton:@"" action:@selector(openPermSettingsAction:) tooltip:nullptr];
  [permBannerBox.contentView addSubview:permSettingsBtn];

  approveBannerBox = [self mkCardBox];
  approveBannerBox.fillColor = [NSColor colorWithCalibratedRed:0.16 green:0.55 blue:0.88 alpha:0.16];
  approveBannerBox.borderColor = [NSColor systemBlueColor];
  approveBannerBox.hidden = YES;
  [contentArea addSubview:approveBannerBox];
  approveBannerLabel = [self mkLabel:@"" font:[NSFont systemFontOfSize:12 weight:NSFontWeightMedium] color:[NSColor labelColor]];
  [approveBannerBox.contentView addSubview:approveBannerLabel];
  approveAllowBtn = [self mkButton:@"" action:@selector(approvePendingAction:) tooltip:nullptr];
  [approveBannerBox.contentView addSubview:approveAllowBtn];
  approveRejectBtn = [self mkButton:@"" action:@selector(rejectPendingAction:) tooltip:nullptr];
  [approveBannerBox.contentView addSubview:approveRejectBtn];

  clipBannerBox = [self mkCardBox];
  clipBannerBox.fillColor = [NSColor colorWithCalibratedRed:0.20 green:0.65 blue:0.38 alpha:0.14];
  clipBannerBox.borderColor = [NSColor systemGreenColor];
  clipBannerBox.hidden = YES;
  [contentArea addSubview:clipBannerBox];
  clipBannerLabel = [self mkLabel:@"" font:small11 color:[NSColor labelColor]];
  [clipBannerBox.contentView addSubview:clipBannerLabel];
  clipActionBtn = [self mkButton:@"" action:@selector(clipBannerAction:) tooltip:nullptr];
  clipActionBtn.controlSize = NSControlSizeSmall;
  [clipBannerBox.contentView addSubview:clipActionBtn];

  // ==== Page 0: Overview ====
  overviewPage = [[[FlippedView alloc] initWithFrame:NSZeroRect] autorelease];
  [contentArea addSubview:overviewPage];

  ovStatusCard = [self mkCardBox];
  [overviewPage addSubview:ovStatusCard];
  ovStatusDot = [self mkLabel:@"●" font:[NSFont boldSystemFontOfSize:14] color:[NSColor tertiaryLabelColor]];
  [ovStatusCard.contentView addSubview:ovStatusDot];
  ovStatusLabel = [self mkLabel:@"" font:bold13 color:[NSColor labelColor]];
  [ovStatusCard.contentView addSubview:ovStatusLabel];
  ovReturnHostBtn = [self mkButton:@"" action:@selector(returnHostAction:) tooltip:nullptr];
  ovReturnHostBtn.hidden = YES;
  [ovStatusCard.contentView addSubview:ovReturnHostBtn];
  ovRoleCaption = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [ovStatusCard.contentView addSubview:ovRoleCaption];
  roleSegment = [NSSegmentedControl segmentedControlWithLabels:@[@"Host", @"Client"]
                                                  trackingMode:NSSegmentSwitchTrackingSelectOne
                                                        target:self action:@selector(configControlChanged:)];
  [ovStatusCard.contentView addSubview:roleSegment];
  roleDescLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  [ovStatusCard.contentView addSubview:roleDescLabel];

  ovNetCard = [self mkCardBox];
  [overviewPage addSubview:ovNetCard];
  ovNetTitle = [self mkLabel:@"" font:bold12 color:[NSColor labelColor]];
  [ovNetCard.contentView addSubview:ovNetTitle];
  nameCaptionLabel = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [ovNetCard.contentView addSubview:nameCaptionLabel];
  nameField = [self mkInput:@"" placeholder:@"MacPC" tooltip:nullptr];
  [ovNetCard.contentView addSubview:nameField];
  portLabel = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [ovNetCard.contentView addSubview:portLabel];
  portField = [self mkInput:@"24800" placeholder:@"24800" tooltip:nullptr];
  [ovNetCard.contentView addSubview:portField];
  ovBindSummaryLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  ovBindSummaryLabel.alignment = NSTextAlignmentRight;
  [ovNetCard.contentView addSubview:ovBindSummaryLabel];
  ipCaptionLabel = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [ovNetCard.contentView addSubview:ipCaptionLabel];
  ipPopup = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
  ipPopup.font = mono12;
  ipPopup.target = self;
  ipPopup.action = @selector(ipPopupChanged:);
  [ovNetCard.contentView addSubview:ipPopup];
  copyIpBtn = [self mkButton:@"" action:@selector(copyIpAction:) tooltip:nullptr];
  copyIpBtn.controlSize = NSControlSizeSmall;
  [ovNetCard.contentView addSubview:copyIpBtn];
  refreshIpBtn = [self mkButton:@"" action:@selector(refreshIpAction:) tooltip:nullptr];
  refreshIpBtn.controlSize = NSControlSizeSmall;
  [ovNetCard.contentView addSubview:refreshIpBtn];
  ovNetDivider = [[[HairlineView alloc] initWithFrame:NSZeroRect] autorelease];
  [ovNetCard.contentView addSubview:ovNetDivider];

  ovHostSection = [[[FlippedView alloc] initWithFrame:NSZeroRect] autorelease];
  [ovNetCard.contentView addSubview:ovHostSection];
  ovHostStatsLabel = [self mkLabel:@"" font:reg12 color:[NSColor labelColor]];
  [ovHostSection addSubview:ovHostStatsLabel];
  ovHostSecLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  [ovHostSection addSubview:ovHostSecLabel];
  ovGoScreensBtn = [self mkButton:@"" action:@selector(navScreensAction:) tooltip:nullptr];
  [ovHostSection addSubview:ovGoScreensBtn];
  ovGoSecurityBtn = [self mkButton:@"" action:@selector(navSettingsSecAction:) tooltip:nullptr];
  [ovHostSection addSubview:ovGoSecurityBtn];

  ovClientSection = [[[FlippedView alloc] initWithFrame:NSZeroRect] autorelease];
  [ovNetCard.contentView addSubview:ovClientSection];
  serverLabel = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [ovClientSection addSubview:serverLabel];
  serverHostField = [self mkInput:@"127.0.0.1" placeholder:@"192.168.1.20 (or ip1, ip2)" tooltip:nullptr];
  [ovClientSection addSubview:serverHostField];
  clientConnLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  [ovClientSection addSubview:clientConnLabel];
  discLabel = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [ovClientSection addSubview:discLabel];
  discPopup = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
  [ovClientSection addSubview:discPopup];
  discScanBtn = [self mkButton:@"" action:@selector(scanLanAction:) tooltip:nullptr];
  discScanBtn.controlSize = NSControlSizeSmall;
  [ovClientSection addSubview:discScanBtn];
  discUseBtn = [self mkButton:@"" action:@selector(useDiscoveredHostAction:) tooltip:nullptr];
  discUseBtn.controlSize = NSControlSizeSmall;
  [ovClientSection addSubview:discUseBtn];
  ovClientSecLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  [ovClientSection addSubview:ovClientSecLabel];

  ovQuickCard = [self mkCardBox];
  [overviewPage addSubview:ovQuickCard];
  ovQuickTitle = [self mkLabel:@"" font:bold12 color:[NSColor labelColor]];
  [ovQuickCard.contentView addSubview:ovQuickTitle];
  ovClipCheck = [self mkCheck:@"" action:@selector(toggleClipSyncAction:)];
  [ovQuickCard.contentView addSubview:ovClipCheck];
  ovClipSummaryLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  [ovQuickCard.contentView addSubview:ovClipSummaryLabel];
  ovClipMoreBtn = [self mkButton:@"" action:@selector(navSettingsClipAction:) tooltip:nullptr];
  ovClipMoreBtn.controlSize = NSControlSizeSmall;
  [ovQuickCard.contentView addSubview:ovClipMoreBtn];
  ovQuickDivider = [[[HairlineView alloc] initWithFrame:NSZeroRect] autorelease];
  [ovQuickCard.contentView addSubview:ovQuickDivider];
  ovLangLabel = [self mkLabel:@"" font:reg12 color:[NSColor labelColor]];
  [ovQuickCard.contentView addSubview:ovLangLabel];
  ovLangPopup = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
  ovLangPopup.target = self;
  ovLangPopup.action = @selector(langPopupChanged:);
  [ovQuickCard.contentView addSubview:ovLangPopup];
  ovPermCaption = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [ovQuickCard.contentView addSubview:ovPermCaption];
  ovPermStatusLabel = [self mkLabel:@"" font:[NSFont systemFontOfSize:12 weight:NSFontWeightMedium] color:[NSColor labelColor]];
  [ovQuickCard.contentView addSubview:ovPermStatusLabel];
  ovPermActionBtn = [self mkButton:@"" action:@selector(requestPermAction:) tooltip:nullptr];
  ovPermActionBtn.controlSize = NSControlSizeSmall;
  [ovQuickCard.contentView addSubview:ovPermActionBtn];

  // ==== Page 1: Screens & Devices ====
  screensPage = [[[FlippedView alloc] initWithFrame:NSZeroRect] autorelease];
  [contentArea addSubview:screensPage];

  clientModeNoticeBox = [self mkCardBox];
  clientModeNoticeBox.fillColor = [NSColor colorWithCalibratedRed:0.16 green:0.55 blue:0.88 alpha:0.10];
  clientModeNoticeBox.borderColor = [NSColor systemBlueColor];
  clientModeNoticeBox.hidden = YES;
  [screensPage addSubview:clientModeNoticeBox];
  clientModeNoticeLabel = [self mkLabel:@"" font:small11 color:[NSColor labelColor]];
  [clientModeNoticeBox.contentView addSubview:clientModeNoticeLabel];
  switchHostQuickBtn = [self mkButton:@"" action:@selector(switchRoleHostAction:) tooltip:nullptr];
  switchHostQuickBtn.controlSize = NSControlSizeSmall;
  [clientModeNoticeBox.contentView addSubview:switchHostQuickBtn];

  canvasCard = [self mkCardBox];
  [screensPage addSubview:canvasCard];
  layoutSummaryLabel = [self mkLabel:@"" font:bold12 color:[NSColor labelColor]];
  [canvasCard.contentView addSubview:layoutSummaryLabel];
  quickPlaceLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  quickPlaceLabel.alignment = NSTextAlignmentRight;
  [canvasCard.contentView addSubview:quickPlaceLabel];
  placeLeftBtn = [self mkButton:@"" action:@selector(placeLeft:) tooltip:nullptr];
  placeLeftBtn.controlSize = NSControlSizeSmall;
  [canvasCard.contentView addSubview:placeLeftBtn];
  placeRightBtn = [self mkButton:@"" action:@selector(placeRight:) tooltip:nullptr];
  placeRightBtn.controlSize = NSControlSizeSmall;
  [canvasCard.contentView addSubview:placeRightBtn];
  placeTopBtn = [self mkButton:@"" action:@selector(placeTop:) tooltip:nullptr];
  placeTopBtn.controlSize = NSControlSizeSmall;
  [canvasCard.contentView addSubview:placeTopBtn];
  placeBottomBtn = [self mkButton:@"" action:@selector(placeBottom:) tooltip:nullptr];
  placeBottomBtn.controlSize = NSControlSizeSmall;
  [canvasCard.contentView addSubview:placeBottomBtn];

  layoutView = [[[LayoutView alloc] initWithFrame:NSZeroRect] autorelease];
  layoutView->screensPtr = &cfg.screens;
  layoutView->controller = self;
  [canvasCard.contentView addSubview:layoutView];
  layoutHintLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  [canvasCard.contentView addSubview:layoutHintLabel];

  devicesCard = [self mkCardBox];
  [screensPage addSubview:devicesCard];
  devicesTitleLabel = [self mkLabel:@"" font:bold12 color:[NSColor labelColor]];
  [devicesCard.contentView addSubview:devicesTitleLabel];
  newNameField = [self mkInput:@"" placeholder:@"" tooltip:nullptr];
  newNameField.target = self; newNameField.action = @selector(addClient:);
  [devicesCard.contentView addSubview:newNameField];
  newIpField = [self mkInput:@"" placeholder:@"" tooltip:nullptr];
  newIpField.target = self; newIpField.action = @selector(addClient:);
  [devicesCard.contentView addSubview:newIpField];
  addButton = [self mkButton:@"" action:@selector(addClient:) tooltip:nullptr];
  addButton.controlSize = NSControlSizeSmall;
  [devicesCard.contentView addSubview:addButton];
  removeButton = [self mkButton:@"" action:@selector(removeClient:) tooltip:nullptr];
  removeButton.controlSize = NSControlSizeSmall;
  [devicesCard.contentView addSubview:removeButton];

  tableView = [[[NSTableView alloc] initWithFrame:NSMakeRect(0, 0, 680, 120)] autorelease];
  tableView.usesAlternatingRowBackgroundColors = YES;
  tableView.columnAutoresizingStyle = NSTableViewUniformColumnAutoresizingStyle;
  tableView.rowHeight = 22.0;
  auto addCol = [&](NSString* title, NSString* idf, double w) {
    NSTableColumn* tc = [[[NSTableColumn alloc] initWithIdentifier:idf] autorelease];
    [[tc headerCell] setStringValue:title];
    tc.width = w; tc.editable = NO;
    [tableView addTableColumn:tc];
  };
  addCol(@"Screen", @"name", 130);
  addCol(@"Status", @"status", 135);
  addCol(@"Note / IP", @"ip", 125);
  addCol(@"Options", @"opts", 145);
  addCol(@"Size", @"size", 100);
  tableView.dataSource = self; tableView.delegate = self;

  tableScroll = [[[NSScrollView alloc] initWithFrame:NSZeroRect] autorelease];
  tableScroll.hasVerticalScroller = YES; tableScroll.autohidesScrollers = YES;
  tableScroll.borderType = NSBezelBorder;
  tableScroll.documentView = tableView;
  [devicesCard.contentView addSubview:tableScroll];

  optDivider = [[[HairlineView alloc] initWithFrame:NSZeroRect] autorelease];
  [devicesCard.contentView addSubview:optDivider];
  machOptTitle = [self mkLabel:@"" font:[NSFont systemFontOfSize:11.5 weight:NSFontWeightSemibold] color:[NSColor secondaryLabelColor]];
  [devicesCard.contentView addSubview:machOptTitle];
  optSwapCmdCtrl = [self mkCheck:@"" action:@selector(clientOptionChanged:)];
  [devicesCard.contentView addSubview:optSwapCmdCtrl];
  optInvertScrollV = [self mkCheck:@"" action:@selector(clientOptionChanged:)];
  [devicesCard.contentView addSubview:optInvertScrollV];
  optInvertScrollH = [self mkCheck:@"" action:@selector(clientOptionChanged:)];
  [devicesCard.contentView addSubview:optInvertScrollH];
  optScaleLabel = [self mkLabel:@"" font:small11 color:[NSColor labelColor]];
  [devicesCard.contentView addSubview:optScaleLabel];
  optScalePopup = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
  optScalePopup.controlSize = NSControlSizeSmall;
  [optScalePopup addItemsWithTitles:@[@"0.50x", @"0.75x", @"1.00x", @"1.25x", @"1.50x", @"2.00x"]];
  optScalePopup.target = self; optScalePopup.action = @selector(clientOptionChanged:);
  [devicesCard.contentView addSubview:optScalePopup];

  // ==== Page 2: Settings ====
  settingsPage = [[[FlippedView alloc] initWithFrame:NSZeroRect] autorelease];
  [contentArea addSubview:settingsPage];

  settingsTabSegment = [NSSegmentedControl segmentedControlWithLabels:@[@"General", @"Input", @"Security"]
                                                         trackingMode:NSSegmentSwitchTrackingSelectOne
                                                               target:self action:@selector(settingsTabChanged:)];
  [settingsPage addSubview:settingsTabSegment];

  // Settings Tab 0: General
  settingsGeneralTab = [[[FlippedView alloc] initWithFrame:NSZeroRect] autorelease];
  [settingsPage addSubview:settingsGeneralTab];

  setStartupCard = [self mkCardBox];
  [settingsGeneralTab addSubview:setStartupCard];
  setStartupTitle = [self mkLabel:@"" font:bold12 color:[NSColor labelColor]];
  [setStartupCard.contentView addSubview:setStartupTitle];
  autoStartCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setStartupCard.contentView addSubview:autoStartCheck];
  launchLoginCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setStartupCard.contentView addSubview:launchLoginCheck];
  closeTrayCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setStartupCard.contentView addSubview:closeTrayCheck];

  setLangCard = [self mkCardBox];
  [settingsGeneralTab addSubview:setLangCard];
  setLangTitle = [self mkLabel:@"" font:bold12 color:[NSColor labelColor]];
  [setLangCard.contentView addSubview:setLangTitle];
  cfgLangLabel = [self mkLabel:@"" font:reg12 color:[NSColor labelColor]];
  [setLangCard.contentView addSubview:cfgLangLabel];
  cfgLangPopup = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
  cfgLangPopup.target = self; cfgLangPopup.action = @selector(langPopupChanged:);
  [setLangCard.contentView addSubview:cfgLangPopup];
  cfgLangHintLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  [setLangCard.contentView addSubview:cfgLangHintLabel];

  setSysCard = [self mkCardBox];
  [settingsGeneralTab addSubview:setSysCard];
  setSysTitle = [self mkLabel:@"" font:bold12 color:[NSColor labelColor]];
  [setSysCard.contentView addSubview:setSysTitle];
  setPermStatusLabel = [self mkLabel:@"" font:[NSFont systemFontOfSize:12 weight:NSFontWeightMedium] color:[NSColor labelColor]];
  [setSysCard.contentView addSubview:setPermStatusLabel];
  setPermDescLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  [setSysCard.contentView addSubview:setPermDescLabel];
  setPermReqBtn = [self mkButton:@"" action:@selector(requestPermAction:) tooltip:nullptr];
  [setSysCard.contentView addSubview:setPermReqBtn];
  setPermOpenBtn = [self mkButton:@"" action:@selector(openPermSettingsAction:) tooltip:nullptr];
  [setSysCard.contentView addSubview:setPermOpenBtn];

  // Settings Tab 1: Input & Clipboard
  settingsInputTab = [[[FlippedView alloc] initWithFrame:NSZeroRect] autorelease];
  [settingsPage addSubview:settingsInputTab];

  setClipCard = [self mkCardBox];
  [settingsInputTab addSubview:setClipCard];
  setClipTitle = [self mkLabel:@"" font:bold12 color:[NSColor labelColor]];
  [setClipCard.contentView addSubview:setClipTitle];
  clipSyncCheck = [self mkCheck:@"" action:@selector(toggleClipSyncAction:)];
  [setClipCard.contentView addSubview:clipSyncCheck];
  clipMaxLabel = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [setClipCard.contentView addSubview:clipMaxLabel];
  clipMaxField = [self mkInput:@"100" placeholder:@"100" tooltip:nullptr];
  [setClipCard.contentView addSubview:clipMaxField];
  clipTypesLabel = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [setClipCard.contentView addSubview:clipTypesLabel];
  clipTextCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setClipCard.contentView addSubview:clipTextCheck];
  clipImgCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setClipCard.contentView addSubview:clipImgCheck];
  clipFileCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setClipCard.contentView addSubview:clipFileCheck];
  clipLazyCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setClipCard.contentView addSubview:clipLazyCheck];
  dragDropCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setClipCard.contentView addSubview:dragDropCheck];

  setEdgeCard = [self mkCardBox];
  [settingsInputTab addSubview:setEdgeCard];
  setEdgeTitle = [self mkLabel:@"" font:bold12 color:[NSColor labelColor]];
  [setEdgeCard.contentView addSubview:setEdgeTitle];
  deadCornerLabel = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [setEdgeCard.contentView addSubview:deadCornerLabel];
  deadCornerField = [self mkInput:@"32" placeholder:@"32" tooltip:nullptr];
  [setEdgeCard.contentView addSubview:deadCornerField];
  delayLabel = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [setEdgeCard.contentView addSubview:delayLabel];
  delayField = [self mkInput:@"0" placeholder:@"0" tooltip:nullptr];
  [setEdgeCard.contentView addSubview:delayField];
  reqModCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setEdgeCard.contentView addSubview:reqModCheck];
  doubleTapCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setEdgeCard.contentView addSubview:doubleTapCheck];

  setErgoCard = [self mkCardBox];
  [settingsInputTab addSubview:setErgoCard];
  setErgoTitle = [self mkLabel:@"" font:bold12 color:[NSColor labelColor]];
  [setErgoCard.contentView addSubview:setErgoTitle];
  hotkeysCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setErgoCard.contentView addSubview:hotkeysCheck];
  wakeCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setErgoCard.contentView addSubview:wakeCheck];
  visualCueCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setErgoCard.contentView addSubview:visualCueCheck];

  // Settings Tab 2: Security & Advanced
  settingsSecTab = [[[FlippedView alloc] initWithFrame:NSZeroRect] autorelease];
  [settingsPage addSubview:settingsSecTab];

  setSecCard = [self mkCardBox];
  [settingsSecTab addSubview:setSecCard];
  setSecTitle = [self mkLabel:@"" font:bold12 color:[NSColor labelColor]];
  [setSecCard.contentView addSubview:setSecTitle];
  setSecLockHint = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  [setSecCard.contentView addSubview:setSecLockHint];
  encryptCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setSecCard.contentView addSubview:encryptCheck];
  requirePairCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setSecCard.contentView addSubview:requirePairCheck];
  pinLabel = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [setSecCard.contentView addSubview:pinLabel];
  pinField = [self mkInput:@"" placeholder:@"" tooltip:nullptr];
  [setSecCard.contentView addSubview:pinField];
  fpCaptionLabel = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [setSecCard.contentView addSubview:fpCaptionLabel];
  fpValueLabel = [self mkLabel:@"" font:mono11 color:[NSColor labelColor]];
  fpValueLabel.selectable = YES;
  [setSecCard.contentView addSubview:fpValueLabel];

  setAdvCard = [self mkCardBox];
  [settingsSecTab addSubview:setAdvCard];
  setAdvTitle = [self mkLabel:@"" font:bold12 color:[NSColor labelColor]];
  [setAdvCard.contentView addSubview:setAdvTitle];
  discoveryCheck = [self mkCheck:@"" action:@selector(configControlChanged:)];
  [setAdvCard.contentView addSubview:discoveryCheck];
  netIfaceLabel = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [setAdvCard.contentView addSubview:netIfaceLabel];
  netIfacePopup = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
  netIfacePopup.target = self;
  netIfacePopup.action = @selector(netIfacePopupChanged:);
  [setAdvCard.contentView addSubview:netIfacePopup];
  backendLabel = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [setAdvCard.contentView addSubview:backendLabel];
  backendPopup = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
  backendPopup.target = self; backendPopup.action = @selector(configControlChanged:);
  [setAdvCard.contentView addSubview:backendPopup];
  configPathCaption = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [setAdvCard.contentView addSubview:configPathCaption];
  configPathValue = [self mkLabel:@"" font:mono11 color:[NSColor secondaryLabelColor]];
  configPathValue.selectable = YES;
  [setAdvCard.contentView addSubview:configPathValue];

  // ==== Page 3: Logs ====
  logsPage = [[[FlippedView alloc] initWithFrame:NSZeroRect] autorelease];
  [contentArea addSubview:logsPage];

  logCard = [self mkCardBox];
  [logsPage addSubview:logCard];
  logLevelLabel = [self mkLabel:@"" font:reg12 color:[NSColor secondaryLabelColor]];
  [logCard.contentView addSubview:logLevelLabel];
  logLevelPopup = [[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO] autorelease];
  logLevelPopup.controlSize = NSControlSizeSmall;
  [logLevelPopup addItemsWithTitles:@[@"Debug", @"Info"]];
  [logLevelPopup selectItemAtIndex:1];
  logLevelPopup.target = self; logLevelPopup.action = @selector(logLevelChanged:);
  [logCard.contentView addSubview:logLevelPopup];
  exportLogButton = [self mkButton:@"" action:@selector(exportLogAction:) tooltip:nullptr];
  exportLogButton.controlSize = NSControlSizeSmall;
  [logCard.contentView addSubview:exportLogButton];
  copyLogButton = [self mkButton:@"" action:@selector(copyLogAction:) tooltip:nullptr];
  copyLogButton.controlSize = NSControlSizeSmall;
  [logCard.contentView addSubview:copyLogButton];
  clearLogButton = [self mkButton:@"" action:@selector(clearLogAction:) tooltip:nullptr];
  clearLogButton.controlSize = NSControlSizeSmall;
  [logCard.contentView addSubview:clearLogButton];

  logScroll = [[[NSScrollView alloc] initWithFrame:NSZeroRect] autorelease];
  logScroll.hasVerticalScroller = YES; logScroll.autohidesScrollers = YES; logScroll.borderType = NSBezelBorder;
  logView = [[[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 680, 420)] autorelease];
  logView.editable = NO;
  logView.verticallyResizable = YES; logView.horizontallyResizable = NO;
  logView.autoresizingMask = NSViewWidthSizable;
  logView.textContainerInset = NSMakeSize(8, 8);
  logView.font = mono11;
  logView.textColor = [NSColor textColor];
  [[logView textContainer] setWidthTracksTextView:YES];
  logScroll.documentView = logView;
  [logCard.contentView addSubview:logScroll];

  // ==== Page 4: Help & Guide ====
  helpPage = [[[FlippedView alloc] initWithFrame:NSZeroRect] autorelease];
  [contentArea addSubview:helpPage];

  helpTopCard = [self mkCardBox];
  [helpPage addSubview:helpTopCard];
  helpVersionLabel = [self mkLabel:@"OpenSynergy 0.0.6" font:[NSFont systemFontOfSize:14 weight:NSFontWeightBold] color:[NSColor labelColor]];
  [helpTopCard.contentView addSubview:helpVersionLabel];
  helpSubtitleLabel = [self mkLabel:@"" font:small11 color:[NSColor secondaryLabelColor]];
  [helpTopCard.contentView addSubview:helpSubtitleLabel];
  helpShortcutsTitle = [self mkLabel:@"" font:[NSFont systemFontOfSize:11.5 weight:NSFontWeightSemibold] color:[NSColor controlAccentColor]];
  [helpTopCard.contentView addSubview:helpShortcutsTitle];
  helpShortcutsLabel = [self mkLabel:@"" font:small11 color:[NSColor labelColor]];
  [helpTopCard.contentView addSubview:helpShortcutsLabel];

  helpBodyCard = [self mkCardBox];
  [helpPage addSubview:helpBodyCard];
  helpScroll = [[[NSScrollView alloc] initWithFrame:NSZeroRect] autorelease];
  helpScroll.hasVerticalScroller = YES; helpScroll.autohidesScrollers = YES; helpScroll.borderType = NSNoBorder;
  helpScroll.drawsBackground = NO;
  helpTextView = [[[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 680, 400)] autorelease];
  helpTextView.editable = NO; helpTextView.selectable = YES;
  helpTextView.drawsBackground = NO;
  helpTextView.verticallyResizable = YES; helpTextView.horizontallyResizable = NO;
  helpTextView.autoresizingMask = NSViewWidthSizable;
  helpTextView.textContainerInset = NSMakeSize(6, 6);
  [[helpTextView textContainer] setWidthTracksTextView:YES];
  helpScroll.documentView = helpTextView;
  [helpBodyCard.contentView addSubview:helpScroll];

  osyn::Logger::instance().setSink([](const std::string& line) {
    MacController* ctrl = g_controller;
    if (!ctrl) return;
    [ctrl appendLogFromCpp:line];
  });

  [self applyLocalizedTexts];
  [self selectSettingsTab:SettingsTab::General];
  [self selectPage:NavPage::Overview];
  [self refreshLanIps:NO];
  [self appendLog:[NSString stringWithFormat:nsTr("OpenSynergy 0.0.6 已就绪。配置文件：%@",
                                                  "OpenSynergy 0.0.6 ready. Config: %@"), [self defaultConfigPath]]];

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
  g_controller = nil;
  if (statusTimer) { [statusTimer invalidate]; statusTimer = nil; }
  if (engine) { engine->stop(); delete engine; engine = nullptr; }
  if (statusItem) {
    [[NSStatusBar systemStatusBar] removeStatusItem:statusItem];
    [statusItem release]; statusItem = nil;
  }
  if (trayMenu) { [trayMenu release]; trayMenu = nil; }
  logView = nil;
  mainWindow = nil;
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
  (void)sender;
  return !cfg.closeToTray;
}
@end

int main(int argc, const char* argv[]) {
  const char* cfgArg = nullptr;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0) {
      std::printf("OpenSynergy 0.0.6 (macOS GUI). Headless runs: use open-synergy-cli --help\n");
      return 0;
    }
    if (std::strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
      cfgArg = argv[++i];
    }
  }
  @autoreleasepool {
    if (cfgArg) {
      g_configPath = [[NSString alloc] initWithUTF8String:cfgArg];
    }
    NSApplication* app = [NSApplication sharedApplication];
    [app setActivationPolicy:NSApplicationActivationPolicyRegular];
    MacController* controller = [[MacController alloc] init];
    g_controller = controller;
    app.delegate = controller;
    [app run];
  }
  return 0;
}
