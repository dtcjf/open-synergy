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

bool overlapsAnyOther(const std::vector<ScreenRect>& screens, size_t idx, const ScreenRect& cand) {
  for (size_t k = 0; k < screens.size(); ++k) {
    if (k != idx && rectsOverlapInterior(cand, screens[k])) return true;
  }
  return false;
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

std::optional<std::string> neighborAtPoint(const std::vector<ScreenRect>& screens,
                                           const std::string& from, Direction dir, int vx, int vy) {
  const ScreenRect* f = nullptr;
  for (auto& s : screens) if (s.name == from) f = &s;
  if (!f) return std::nullopt;

  // Clamp perpendicular coordinate into `f`'s own span so corner exits like (-1, -1)
  // still match an Up/Left neighbour starting at edge 0.
  int perp = (dir == Direction::Left || dir == Direction::Right)
                 ? std::clamp(vy, f->y, f->y + std::max(0, f->h - 1))
                 : std::clamp(vx, f->x, f->x + std::max(0, f->w - 1));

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
    int s0 = (dir == Direction::Left || dir == Direction::Right) ? s.y : s.x;
    int s1 = (dir == Direction::Left || dir == Direction::Right) ? (s.y + s.h) : (s.x + s.w);
    if (perp < s0 || perp >= s1) continue;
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
    auto found = neighborAtPoint(screens, current, cand.dir, vx, vy);
    if (found) {
      dir = cand.dir;
      nbName = found;
      break;
    }
  }
  if (!nbName) return c;

  const ScreenRect* nb = nullptr;
  for (auto& s : screens) if (s.name == *nbName) nb = &s;
  if (!nb) return c;

  c.crossed = true;
  c.dir = dir;
  c.neighbor = *nbName;

  // Map 1:1 along the shared perpendicular interval so staggered and multi-neighbor
  // layouts preserve spatial continuity without sudden jumps.
  auto mapShared = [](int pos, int cur0, int curLen, int nb0, int nbLen) {
    int ov0 = std::max(cur0, nb0);
    int ov1 = std::min(cur0 + curLen, nb0 + nbLen);
    if (ov1 > ov0) {
      return std::clamp(pos, ov0, ov1 - 1);
    }
    if (nbLen <= 1) return nb0;
    double p = curLen > 1 ? double(pos - cur0) / double(curLen - 1) : 0.5;
    p = std::min(1.0, std::max(0.0, p));
    return nb0 + int(std::lround(p * double(nbLen - 1)));
  };

  switch (dir) {
    case Direction::Right:
      c.virtualX = nb->x;
      c.virtualY = mapShared(vy, cur->y, cur->h, nb->y, nb->h);
      break;
    case Direction::Left:
      c.virtualX = nb->x + nb->w - 1;
      c.virtualY = mapShared(vy, cur->y, cur->h, nb->y, nb->h);
      break;
    case Direction::Down:
      c.virtualX = mapShared(vx, cur->x, cur->w, nb->x, nb->w);
      c.virtualY = nb->y;
      break;
    case Direction::Up:
      c.virtualX = mapShared(vx, cur->x, cur->w, nb->x, nb->w);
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

  int bestDist = snapDist + 1;
  int bestX = s.x, bestY = s.y;
  bool snapped = false;

  for (size_t j = 0; j < screens.size(); ++j) {
    if (j == idx) continue;
    const ScreenRect& o = screens[j];
    bool vNear = (s.y + s.h >= o.y - snapDist) && (s.y <= o.y + o.h + snapDist);
    if (vNear) {
      int dRight = std::abs(s.x - (o.x + o.w));
      if (dRight < bestDist) {
        int ny = s.y;
        snapPerp(ny, s.h, o.y, o.h, snapDist);
        ensureOverlap(ny, s.h, o.y, o.h);
        ScreenRect cand = s; cand.x = o.x + o.w; cand.y = ny;
        if (!overlapsAnyOther(screens, idx, cand)) {
          bestDist = dRight; bestX = cand.x; bestY = cand.y; snapped = true;
        }
      }
      int dLeft = std::abs((s.x + s.w) - o.x);
      if (dLeft < bestDist) {
        int ny = s.y;
        snapPerp(ny, s.h, o.y, o.h, snapDist);
        ensureOverlap(ny, s.h, o.y, o.h);
        ScreenRect cand = s; cand.x = o.x - s.w; cand.y = ny;
        if (!overlapsAnyOther(screens, idx, cand)) {
          bestDist = dLeft; bestX = cand.x; bestY = cand.y; snapped = true;
        }
      }
    }
    bool hNear = (s.x + s.w >= o.x - snapDist) && (s.x <= o.x + o.w + snapDist);
    if (hNear) {
      int dDown = std::abs(s.y - (o.y + o.h));
      if (dDown < bestDist) {
        int nx = s.x;
        snapPerp(nx, s.w, o.x, o.w, snapDist);
        ensureOverlap(nx, s.w, o.x, o.w);
        ScreenRect cand = s; cand.x = nx; cand.y = o.y + o.h;
        if (!overlapsAnyOther(screens, idx, cand)) {
          bestDist = dDown; bestX = cand.x; bestY = cand.y; snapped = true;
        }
      }
      int dUp = std::abs((s.y + s.h) - o.y);
      if (dUp < bestDist) {
        int nx = s.x;
        snapPerp(nx, s.w, o.x, o.w, snapDist);
        ensureOverlap(nx, s.w, o.x, o.w);
        ScreenRect cand = s; cand.x = nx; cand.y = o.y - s.h;
        if (!overlapsAnyOther(screens, idx, cand)) {
          bestDist = dUp; bestX = cand.x; bestY = cand.y; snapped = true;
        }
      }
    }
  }

  if (snapped) {
    s.x = bestX;
    s.y = bestY;
    return;
  }

  if (!forceTouch) return;

  bool overlapping = false;
  bool touchingAny = false;
  for (size_t j = 0; j < screens.size(); ++j) {
    if (j == idx) continue;
    if (rectsOverlapInterior(s, screens[j])) overlapping = true;
    if (screensTouch(s, screens[j])) touchingAny = true;
  }
  if (touchingAny && !overlapping) return;

  double bestCost = std::numeric_limits<double>::max();
  int cx = s.x + s.w / 2, cy = s.y + s.h / 2;
  bool found = false;
  for (size_t j = 0; j < screens.size(); ++j) {
    if (j == idx) continue;
    const ScreenRect& o = screens[j];
    ScreenRect cands[4] = {s, s, s, s};
    cands[0].x = o.x + o.w; cands[0].y = s.y;
    snapPerp(cands[0].y, s.h, o.y, o.h, snapDist);
    ensureOverlap(cands[0].y, s.h, o.y, o.h);

    cands[1].x = o.x - s.w; cands[1].y = s.y;
    snapPerp(cands[1].y, s.h, o.y, o.h, snapDist);
    ensureOverlap(cands[1].y, s.h, o.y, o.h);

    cands[2].x = s.x; cands[2].y = o.y + o.h;
    snapPerp(cands[2].x, s.w, o.x, o.w, snapDist);
    ensureOverlap(cands[2].x, s.w, o.x, o.w);

    cands[3].x = s.x; cands[3].y = o.y - s.h;
    snapPerp(cands[3].x, s.w, o.x, o.w, snapDist);
    ensureOverlap(cands[3].x, s.w, o.x, o.w);

    for (auto& cand : cands) {
      if (overlapsAnyOther(screens, idx, cand)) continue;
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
  int oldX = screens[tidx].x, oldY = screens[tidx].y;
  int oldW = screens[tidx].w, oldH = screens[tidx].h;
  if (oldW == newW && oldH == newH) return;

  // Snapshot ALL near/touching adjacency links (supports multiple neighbours per edge & L-shapes).
  struct Link { size_t from; size_t to; Direction dir; };
  std::vector<Link> links;
  const Direction dirs[4] = {Direction::Right, Direction::Left, Direction::Down, Direction::Up};
  for (size_t i = 0; i < screens.size(); ++i) {
    for (size_t j = 0; j < screens.size(); ++j) {
      if (i == j) continue;
      for (Direction d : dirs) {
        int ov = 0;
        int gap = edgeGap(screens[i], screens[j], d, ov);
        if (ov > 0 && std::abs(gap) <= kNearEdgeTolerance) {
          links.push_back({i, j, d});
        }
      }
    }
  }

  int dw = newW - oldW;
  int dh = newH - oldH;
  ScreenRect& t = screens[tidx];
  t.w = newW;
  t.h = newH;

  // Compute screens reachable from Host without going through `start` (anchored side) so we
  // never drag Host-anchored screens while shifting an L-shaped branch attached to `start`.
  auto computeHostSide = [&](size_t blocked) {
    std::vector<bool> onHostSide(screens.size(), false);
    size_t hostIdx = screens.size();
    for (size_t i = 0; i < screens.size(); ++i) if (screens[i].isHost) { hostIdx = i; break; }
    if (hostIdx == screens.size() || hostIdx == blocked) return onHostSide;
    std::queue<size_t> q;
    onHostSide[hostIdx] = true;
    q.push(hostIdx);
    while (!q.empty()) {
      size_t u = q.front(); q.pop();
      for (const auto& l : links) {
        if (l.from == u && l.to != blocked && !onHostSide[l.to]) {
          onHostSide[l.to] = true;
          q.push(l.to);
        }
      }
    }
    return onHostSide;
  };

  // Shift all direct neighbours of `start` in `dir`, plus their entire downstream subtree
  // (including perpendicular L-shaped children) not anchored independently to Host.
  auto shiftSubtree = [&](size_t start, Direction dir, int sx, int sy) {
    if (sx == 0 && sy == 0) return;
    auto hostSide = computeHostSide(start);
    std::vector<bool> visited(screens.size(), false);
    visited[start] = true;
    std::queue<size_t> q;
    for (const auto& l : links) {
      if (l.from == start && l.dir == dir && !visited[l.to] && !screens[l.to].isHost) {
        // When shifting away from Host, avoid dragging nodes on the opposite side of a cycle back to Host.
        if (!screens[start].isHost && hostSide[l.to]) continue;
        visited[l.to] = true;
        q.push(l.to);
      }
    }
    while (!q.empty()) {
      size_t u = q.front(); q.pop();
      screens[u].x += sx;
      screens[u].y += sy;
      for (const auto& l : links) {
        if (l.from == u && !visited[l.to] && !screens[l.to].isHost) {
          if (!screens[start].isHost && hostSide[l.to]) continue;
          // Follow both same-direction chains and perpendicular L-shaped children
          // (do not backtrack in the opposite direction into siblings of `start`).
          bool opposite = (dir == Direction::Right && l.dir == Direction::Left) ||
                          (dir == Direction::Left && l.dir == Direction::Right) ||
                          (dir == Direction::Down && l.dir == Direction::Up) ||
                          (dir == Direction::Up && l.dir == Direction::Down);
          if (opposite) continue;
          visited[l.to] = true;
          q.push(l.to);
        }
      }
    }
  };

  if (t.isHost) {
    shiftSubtree(tidx, Direction::Right, dw, 0);
    shiftSubtree(tidx, Direction::Down, 0, dh);
  } else {
    bool hasLeft = false, hasUp = false;
    bool anchoredRight = false, anchoredDown = false;
    size_t anchorRightIdx = tidx, anchorDownIdx = tidx;
    for (const auto& l : links) {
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
      t.x = screens[anchorRightIdx].x - newW;
      int leftShift = t.x - oldX;  // exact shift (accounts for any pre-existing small gap)
      shiftSubtree(tidx, Direction::Left, leftShift, 0);
    } else {
      shiftSubtree(tidx, Direction::Right, dw, 0);
    }
    if (anchorOnDown) {
      t.y = screens[anchorDownIdx].y - newH;
      int upShift = t.y - oldY;
      shiftSubtree(tidx, Direction::Up, 0, upShift);
    } else {
      shiftSubtree(tidx, Direction::Down, 0, dh);
    }
  }

  // Ensure previously adjacent non-host screens still maintain perpendicular overlap after shrink,
  // only applying shifts that do not introduce new overlaps.
  for (const auto& l : links) {
    const ScreenRect& a = screens[l.from];
    ScreenRect cand = screens[l.to];
    if (cand.isHost) continue;
    if (l.dir == Direction::Right || l.dir == Direction::Left) {
      if (overlapLen(a.y, a.y + a.h, cand.y, cand.y + cand.h) == 0) {
        ensureOverlap(cand.y, cand.h, a.y, a.h);
        if (!overlapsAnyOther(screens, l.to, cand)) screens[l.to].y = cand.y;
      }
    } else if (l.dir == Direction::Up || l.dir == Direction::Down) {
      if (overlapLen(a.x, a.x + a.w, cand.x, cand.x + cand.w) == 0) {
        ensureOverlap(cand.x, cand.w, a.x, a.w);
        if (!overlapsAnyOther(screens, l.to, cand)) screens[l.to].x = cand.x;
      }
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
