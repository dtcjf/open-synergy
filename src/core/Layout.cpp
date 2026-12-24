#include "Layout.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <queue>

namespace osyn {

bool pointInRect(const ScreenRect& r, int x, int y) {
  return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

namespace {

constexpr int kNearEdgeTolerance = 32;

int overlapLen(int a0, int a1, int b0, int b1) {
  return std::max(0, std::min(a1, b1) - std::max(a0, b0));
}

bool rectsOverlapInterior(const ScreenRect& a, const ScreenRect& b) {
  return overlapLen(a.x, a.x + a.w, b.x, b.x + b.w) > 0 &&
         overlapLen(a.y, a.y + a.h, b.y, b.y + b.h) > 0;
}

bool screensTouch(const ScreenRect& a, const ScreenRect& b) {
  if (a.x + a.w == b.x || b.x + b.w == a.x)
    return overlapLen(a.y, a.y + a.h, b.y, b.y + b.h) > 0;
  if (a.y + a.h == b.y || b.y + b.h == a.y)
    return overlapLen(a.x, a.x + a.w, b.x, b.x + b.w) > 0;
  return false;
}

int edgeGap(const ScreenRect& f, const ScreenRect& s, Direction dir, int& ov) {
  switch (dir) {
    case Direction::Right:
      ov = overlapLen(f.y, f.y + f.h, s.y, s.y + s.h);
      return s.x - (f.x + f.w);
    case Direction::Left:
      ov = overlapLen(f.y, f.y + f.h, s.y, s.y + s.h);
      return f.x - (s.x + s.w);
    case Direction::Down:
      ov = overlapLen(f.x, f.x + f.w, s.x, s.x + s.w);
      return s.y - (f.y + f.h);
    case Direction::Up:
      ov = overlapLen(f.x, f.x + f.w, s.x, s.x + s.w);
      return f.y - (s.y + s.h);
    default:
      ov = 0;
      return std::numeric_limits<int>::max();
  }
}

void snapPerp(int& pos, int len, int oPos, int oLen, int snapDist) {
  // Snap top/left, bottom/right, or center alignment if within snapDist.
  int dStart = std::abs(pos - oPos);
  int dEnd = std::abs((pos + len) - (oPos + oLen));
  int dCenter = std::abs((pos + len / 2) - (oPos + oLen / 2));
  int best = snapDist + 1;
  int target = pos;
  if (dStart < best) { best = dStart; target = oPos; }
  if (dEnd < best) { best = dEnd; target = oPos + oLen - len; }
  if (dCenter < best) { best = dCenter; target = oPos + (oLen - len) / 2; }
  if (best <= snapDist) pos = target;
}

void ensureOverlap(int& pos, int len, int oPos, int oLen) {
  int minOv = std::max(1, std::min({64, len / 2, oLen / 2}));
  if (pos + len < oPos + minOv) pos = oPos + minOv - len;
  if (pos > oPos + oLen - minOv) pos = oPos + oLen - minOv;
}

}  // namespace

std::optional<std::string> neighborInDirection(const std::vector<ScreenRect>& screens,
                                               const std::string& from, Direction dir) {
  const ScreenRect* f = nullptr;
  for (auto& s : screens) if (s.name == from) f = &s;
  if (!f) return std::nullopt;

  std::optional<std::string> best;
  int bestAbsGap = kNearEdgeTolerance + 1;
  int bestOverlap = 0;
  for (auto& s : screens) {
    if (s.name == from) continue;
    int ov = 0;
    int gap = edgeGap(*f, s, dir, ov);
    if (ov <= 0) continue;
    int ag = std::abs(gap);
    if (ag > kNearEdgeTolerance) continue;
    if (ag < bestAbsGap || (ag == bestAbsGap && ov > bestOverlap)) {
      bestAbsGap = ag;
      bestOverlap = ov;
      best = s.name;
    }
  }
  return best;
}

Crossing checkCrossing(const std::vector<ScreenRect>& screens, const std::string& current,
                       int vx, int vy) {
  Crossing c;
  const ScreenRect* cur = nullptr;
  for (auto& s : screens) if (s.name == current) cur = &s;
  if (!cur || pointInRect(*cur, vx, vy)) return c;

  struct Cand { Direction dir; int excess; };
  std::vector<Cand> cands;
  int dxl = cur->x - vx;
  int dxr = vx - (cur->x + cur->w - 1);
  int dyu = cur->y - vy;
  int dyd = vy - (cur->y + cur->h - 1);
  if (dxl > 0) cands.push_back({Direction::Left, dxl});
  if (dxr > 0) cands.push_back({Direction::Right, dxr});
  if (dyu > 0) cands.push_back({Direction::Up, dyu});
  if (dyd > 0) cands.push_back({Direction::Down, dyd});
  std::stable_sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
    return a.excess > b.excess;
  });

  Direction dir = Direction::None;
  std::optional<std::string> nbName;
  for (auto& cand : cands) {
    auto found = neighborInDirection(screens, current, cand.dir);
    if (found) {
      dir = cand.dir;
      nbName = found;
      break;
    }
  }
  if (!nbName) return c;  // no neighbour along any exceeded edge

  const ScreenRect* nb = nullptr;
  for (auto& s : screens) if (s.name == *nbName) nb = &s;
  if (!nb) return c;

  c.crossed = true;
  c.dir = dir;
  c.neighbor = *nbName;
  auto mapAlong = [](int pos, int from0, int fromLen, int to0, int toLen) {
    if (toLen <= 1) return to0;
    double p = fromLen > 1 ? double(pos - from0) / double(fromLen - 1) : 0.5;
    p = std::min(1.0, std::max(0.0, p));
    return to0 + int(std::lround(p * double(toLen - 1)));
  };
  switch (dir) {
    case Direction::Right:
      c.virtualX = nb->x;
      c.virtualY = mapAlong(vy, cur->y, cur->h, nb->y, nb->h);
      break;
    case Direction::Left:
      c.virtualX = nb->x + nb->w - 1;
      c.virtualY = mapAlong(vy, cur->y, cur->h, nb->y, nb->h);
      break;
    case Direction::Down:
      c.virtualX = mapAlong(vx, cur->x, cur->w, nb->x, nb->w);
      c.virtualY = nb->y;
      break;
    case Direction::Up:
      c.virtualX = mapAlong(vx, cur->x, cur->w, nb->x, nb->w);
      c.virtualY = nb->y + nb->h - 1;
      break;
    default: break;
  }
  return c;
}

void snapScreenToNeighbors(std::vector<ScreenRect>& screens, size_t idx,
                           int snapDist, bool forceTouch) {
  if (idx >= screens.size() || screens.size() < 2) return;
  ScreenRect& s = screens[idx];

  // Try magnetic snap to any nearby edge of another screen.
  int bestDist = snapDist + 1;
  int bestX = s.x, bestY = s.y;
  bool snapped = false;

  for (size_t j = 0; j < screens.size(); ++j) {
    if (j == idx) continue;
    const ScreenRect& o = screens[j];
    // Horizontal edges (s to right or left of o) if vertically close
    bool vNear = (s.y + s.h >= o.y - snapDist) && (s.y <= o.y + o.h + snapDist);
    if (vNear) {
      int dRight = std::abs(s.x - (o.x + o.w));
      if (dRight < bestDist) {
        int ny = s.y;
        snapPerp(ny, s.h, o.y, o.h, snapDist);
        ensureOverlap(ny, s.h, o.y, o.h);
        ScreenRect cand = s; cand.x = o.x + o.w; cand.y = ny;
        bool ok = true;
        for (size_t k = 0; k < screens.size(); ++k) if (k != idx && rectsOverlapInterior(cand, screens[k])) ok = false;
        if (ok) { bestDist = dRight; bestX = cand.x; bestY = cand.y; snapped = true; }
      }
      int dLeft = std::abs((s.x + s.w) - o.x);
      if (dLeft < bestDist) {
        int ny = s.y;
        snapPerp(ny, s.h, o.y, o.h, snapDist);
        ensureOverlap(ny, s.h, o.y, o.h);
        ScreenRect cand = s; cand.x = o.x - s.w; cand.y = ny;
        bool ok = true;
        for (size_t k = 0; k < screens.size(); ++k) if (k != idx && rectsOverlapInterior(cand, screens[k])) ok = false;
        if (ok) { bestDist = dLeft; bestX = cand.x; bestY = cand.y; snapped = true; }
      }
    }
    // Vertical edges (s below or above o) if horizontally close
    bool hNear = (s.x + s.w >= o.x - snapDist) && (s.x <= o.x + o.w + snapDist);
    if (hNear) {
      int dDown = std::abs(s.y - (o.y + o.h));
      if (dDown < bestDist) {
        int nx = s.x;
        snapPerp(nx, s.w, o.x, o.w, snapDist);
        ensureOverlap(nx, s.w, o.x, o.w);
        ScreenRect cand = s; cand.x = nx; cand.y = o.y + o.h;
        bool ok = true;
        for (size_t k = 0; k < screens.size(); ++k) if (k != idx && rectsOverlapInterior(cand, screens[k])) ok = false;
        if (ok) { bestDist = dDown; bestX = cand.x; bestY = cand.y; snapped = true; }
      }
      int dUp = std::abs((s.y + s.h) - o.y);
      if (dUp < bestDist) {
        int nx = s.x;
        snapPerp(nx, s.w, o.x, o.w, snapDist);
        ensureOverlap(nx, s.w, o.x, o.w);
        ScreenRect cand = s; cand.x = nx; cand.y = o.y - s.h;
        bool ok = true;
        for (size_t k = 0; k < screens.size(); ++k) if (k != idx && rectsOverlapInterior(cand, screens[k])) ok = false;
        if (ok) { bestDist = dUp; bestX = cand.x; bestY = cand.y; snapped = true; }
      }
    }
  }

  if (snapped) {
    s.x = bestX;
    s.y = bestY;
    return;
  }

  if (!forceTouch) return;

  // On drop, check if s already cleanly touches a neighbour without overlapping anything.
  bool overlapping = false;
  bool touchingAny = false;
  for (size_t j = 0; j < screens.size(); ++j) {
    if (j == idx) continue;
    if (rectsOverlapInterior(s, screens[j])) overlapping = true;
    if (screensTouch(s, screens[j])) touchingAny = true;
  }
  if (touchingAny && !overlapping) return;

  // Otherwise, snap s to the nearest non-overlapping flush side of any existing screen.
  double bestCost = std::numeric_limits<double>::max();
  int cx = s.x + s.w / 2, cy = s.y + s.h / 2;
  bool found = false;
  for (size_t j = 0; j < screens.size(); ++j) {
    if (j == idx) continue;
    const ScreenRect& o = screens[j];
    ScreenRect cands[4] = {s, s, s, s};
    // Right of o
    cands[0].x = o.x + o.w; cands[0].y = s.y;
    snapPerp(cands[0].y, s.h, o.y, o.h, snapDist);
    ensureOverlap(cands[0].y, s.h, o.y, o.h);
    // Left of o
    cands[1].x = o.x - s.w; cands[1].y = s.y;
    snapPerp(cands[1].y, s.h, o.y, o.h, snapDist);
    ensureOverlap(cands[1].y, s.h, o.y, o.h);
    // Below o
    cands[2].x = s.x; cands[2].y = o.y + o.h;
    snapPerp(cands[2].x, s.w, o.x, o.w, snapDist);
    ensureOverlap(cands[2].x, s.w, o.x, o.w);
    // Above o
    cands[3].x = s.x; cands[3].y = o.y - s.h;
    snapPerp(cands[3].x, s.w, o.x, o.w, snapDist);
    ensureOverlap(cands[3].x, s.w, o.x, o.w);

    for (auto& cand : cands) {
      bool ok = true;
      for (size_t k = 0; k < screens.size(); ++k) {
        if (k != idx && rectsOverlapInterior(cand, screens[k])) { ok = false; break; }
      }
      if (!ok) continue;
      double dx = double((cand.x + cand.w / 2) - cx);
      double dy = double((cand.y + cand.h / 2) - cy);
      double cost = dx * dx + dy * dy;
      if (cost < bestCost) {
        bestCost = cost;
        bestX = cand.x;
        bestY = cand.y;
        found = true;
      }
    }
  }
  if (found) {
    s.x = bestX;
    s.y = bestY;
  }
}

void updateScreenSizePreserveAdjacency(std::vector<ScreenRect>& screens,
                                       const std::string& name, int newW, int newH) {
  if (newW <= 0 || newH <= 0) return;
  size_t tidx = screens.size();
  for (size_t i = 0; i < screens.size(); ++i) {
    if (screens[i].name == name) { tidx = i; break; }
  }
  if (tidx == screens.size()) return;
  int oldW = screens[tidx].w, oldH = screens[tidx].h;
  if (oldW == newW && oldH == newH) return;

  // Snapshot adjacency relationships BEFORE changing dimensions.
  struct Link { size_t from; size_t to; Direction dir; };
  std::vector<Link> links;
  const Direction dirs[4] = {Direction::Right, Direction::Left, Direction::Down, Direction::Up};
  for (size_t i = 0; i < screens.size(); ++i) {
    for (Direction d : dirs) {
      auto nb = neighborInDirection(screens, screens[i].name, d);
      if (!nb) continue;
      for (size_t j = 0; j < screens.size(); ++j) {
        if (screens[j].name == *nb) { links.push_back({i, j, d}); break; }
      }
    }
  }

  int dw = newW - oldW;
  int dh = newH - oldH;
  ScreenRect& t = screens[tidx];
  t.w = newW;
  t.h = newH;

  // Helper: transitively shift screens attached to `start` in direction `dir` by (sx, sy).
  auto shiftChain = [&](size_t start, Direction dir, int sx, int sy) {
    if (sx == 0 && sy == 0) return;
    std::vector<bool> visited(screens.size(), false);
    visited[start] = true;
    std::queue<size_t> q;
    for (auto& l : links) {
      if (l.from == start && l.dir == dir && !visited[l.to] && !screens[l.to].isHost) {
        visited[l.to] = true;
        q.push(l.to);
      }
    }
    while (!q.empty()) {
      size_t u = q.front(); q.pop();
      screens[u].x += sx;
      screens[u].y += sy;
      for (auto& l : links) {
        if (l.from == u && l.dir == dir && !visited[l.to] && !screens[l.to].isHost) {
          visited[l.to] = true;
          q.push(l.to);
        }
      }
    }
  };

  if (t.isHost) {
    // Host origin stays anchored; push screens on its Right/Bottom edges by (dw, dh).
    shiftChain(tidx, Direction::Right, dw, 0);
    shiftChain(tidx, Direction::Down, 0, dh);
  } else {
    // Anchor to Right/Down ONLY if attached directly to Host on that side, or not
    // already anchored on Left/Up (so in `Host | ClientA | ClientB`, resizing ClientA
    // keeps ClientA flush with Host and pushes ClientB outward rather than overlapping Host).
    bool hasLeft = false, hasUp = false;
    bool anchoredRight = false, anchoredDown = false;
    size_t anchorRightIdx = tidx, anchorDownIdx = tidx;
    for (auto& l : links) {
      if (l.from == tidx && l.dir == Direction::Left) hasLeft = true;
      if (l.from == tidx && l.dir == Direction::Up) hasUp = true;
      if (l.from == tidx && l.dir == Direction::Right) {
        if (!anchoredRight || screens[l.to].isHost) { anchoredRight = true; anchorRightIdx = l.to; }
      }
      if (l.from == tidx && l.dir == Direction::Down) {
        if (!anchoredDown || screens[l.to].isHost) { anchoredDown = true; anchorDownIdx = l.to; }
      }
    }
    bool anchorOnRight = anchoredRight && (screens[anchorRightIdx].isHost || !hasLeft);
    bool anchorOnDown = anchoredDown && (screens[anchorDownIdx].isHost || !hasUp);
    if (anchorOnRight) {
      // Target is to the left of anchor: keep target's right edge flush with anchor's left edge.
      t.x = screens[anchorRightIdx].x - newW;
      shiftChain(tidx, Direction::Left, -dw, 0);
    } else {
      shiftChain(tidx, Direction::Right, dw, 0);
    }
    if (anchorOnDown) {
      // Target is above anchor: keep target's bottom edge flush with anchor's top edge.
      t.y = screens[anchorDownIdx].y - newH;
      shiftChain(tidx, Direction::Up, 0, -dh);
    } else {
      shiftChain(tidx, Direction::Down, 0, dh);
    }
  }

  // Ensure previously adjacent non-host screens still maintain perpendicular overlap after shrink.
  for (auto& l : links) {
    const ScreenRect& a = screens[l.from];
    ScreenRect& b = screens[l.to];
    if (b.isHost) continue;
    if (l.dir == Direction::Right || l.dir == Direction::Left) {
      if (overlapLen(a.y, a.y + a.h, b.y, b.y + b.h) == 0) ensureOverlap(b.y, b.h, a.y, a.h);
    } else if (l.dir == Direction::Up || l.dir == Direction::Down) {
      if (overlapLen(a.x, a.x + a.w, b.x, b.x + b.w) == 0) ensureOverlap(b.x, b.w, a.x, a.w);
    }
  }
}

std::vector<SharedEdge> sharedEdges(const std::vector<ScreenRect>& screens) {
  std::vector<SharedEdge> out;
  for (size_t i = 0; i < screens.size(); ++i) {
    for (size_t j = i + 1; j < screens.size(); ++j) {
      const auto& a = screens[i];
      const auto& b = screens[j];
      if (a.x + a.w == b.x || b.x + b.w == a.x) {
        int y0 = std::max(a.y, b.y), y1 = std::min(a.y + a.h, b.y + b.h);
        if (y1 > y0) {
          int x = (a.x + a.w == b.x) ? b.x : a.x;
          out.push_back({x, y0, x, y1});
        }
      } else if (a.y + a.h == b.y || b.y + b.h == a.y) {
        int x0 = std::max(a.x, b.x), x1 = std::min(a.x + a.w, b.x + b.w);
        if (x1 > x0) {
          int y = (a.y + a.h == b.y) ? b.y : a.y;
          out.push_back({x0, y, x1, y});
        }
      }
    }
  }
  return out;
}

}  // namespace osyn
