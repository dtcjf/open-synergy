#include "Layout.h"
#include <algorithm>
#include <cmath>

namespace osyn {

bool pointInRect(const ScreenRect& r, int x, int y) {
  return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

namespace {
int overlapLen(int a0, int a1, int b0, int b1) {
  return std::max(0, std::min(a1, b1) - std::max(a0, b0));
}
}  // namespace

std::optional<std::string> neighborInDirection(const std::vector<ScreenRect>& screens,
                                               const std::string& from, Direction dir) {
  const ScreenRect* f = nullptr;
  for (auto& s : screens) if (s.name == from) f = &s;
  if (!f) return std::nullopt;
  std::optional<std::string> best;
  int bestOverlap = 0;
  for (auto& s : screens) {
    if (s.name == from) continue;
    bool touching = false;
    int ov = 0;
    switch (dir) {
      case Direction::Right: touching = (s.x == f->x + f->w); ov = overlapLen(f->y, f->y + f->h, s.y, s.y + s.h); break;
      case Direction::Left:  touching = (s.x + s.w == f->x); ov = overlapLen(f->y, f->y + f->h, s.y, s.y + s.h); break;
      case Direction::Down:  touching = (s.y == f->y + f->h); ov = overlapLen(f->x, f->x + f->w, s.x, s.x + s.w); break;
      case Direction::Up:    touching = (s.y + s.h == f->y); ov = overlapLen(f->x, f->x + f->w, s.x, s.x + s.w); break;
      default: break;
    }
    if (touching && ov > bestOverlap) { bestOverlap = ov; best = s.name; }
  }
  return best;
}

Crossing checkCrossing(const std::vector<ScreenRect>& screens, const std::string& current,
                       int vx, int vy) {
  Crossing c;
  const ScreenRect* cur = nullptr;
  for (auto& s : screens) if (s.name == current) cur = &s;
  if (!cur || pointInRect(*cur, vx, vy)) return c;

  // Determine the dominant exit edge.
  Direction dir = Direction::None;
  int dxl = cur->x - vx;
  int dxr = vx - (cur->x + cur->w - 1);
  int dyu = cur->y - vy;
  int dyd = vy - (cur->y + cur->h - 1);
  int m = std::max(std::max(dxl, dxr), std::max(dyu, dyd));
  if (m == dxl) dir = Direction::Left;
  else if (m == dxr) dir = Direction::Right;
  else if (m == dyu) dir = Direction::Up;
  else dir = Direction::Down;

  auto nbName = neighborInDirection(screens, current, dir);
  if (!nbName) return c;  // no neighbour that way: caller clamps
  const ScreenRect* nb = nullptr;
  for (auto& s : screens) if (s.name == *nbName) nb = &s;
  if (!nb) return c;

  c.crossed = true;
  c.dir = dir;
  c.neighbor = *nbName;
  auto mapAlong = [](int pos, int from0, int fromLen, int to0, int toLen) {
    double p = fromLen > 0 ? double(pos - from0) / double(fromLen) : 0.5;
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

}  // namespace osyn
