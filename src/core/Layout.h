#pragma once
#include "Types.h"
#include <optional>
#include <string>
#include <vector>

namespace osyn {

enum class Direction { None, Left, Right, Up, Down };

struct Crossing {
  bool crossed = false;
  Direction dir = Direction::None;
  std::string neighbor;            // screen being entered
  int virtualX = 0, virtualY = 0;  // entry point, layout (virtual) coordinates
};

struct SharedEdge {
  int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
};

// Neighbour of `from` in direction `dir`: rectangles touching that edge
// (or within a small tolerance if none touch exactly) whose projection overlaps
// the edge. Exact touching always wins over near-touching; ties pick greatest overlap.
std::optional<std::string> neighborInDirection(const std::vector<ScreenRect>& screens,
                                               const std::string& from, Direction dir);

// Cursor-aware neighbour lookup along `dir` that matches the neighbour whose perpendicular
// edge interval covers `(vx, vy)` (supporting multiple stacked/side-by-side neighbours).
std::optional<std::string> neighborAtPoint(const std::vector<ScreenRect>& screens,
                                           const std::string& from, Direction dir, int vx, int vy);

// If (vx,vy) is outside `current`'s rect, report which edge was exited,
// which neighbour is entered, and the mapped entry point in virtual
// coordinates (along-edge position mapped proportionally).
Crossing checkCrossing(const std::vector<ScreenRect>& screens, const std::string& current,
                       int vx, int vy);

bool pointInRect(const ScreenRect& r, int x, int y);

// Snap screens[idx] magnetically to edges of other screens within snapDist.
// When forceTouch is true (e.g. on mouse release), guarantees screens[idx]
// touches a neighbour edge without overlapping any other screen.
void snapScreenToNeighbors(std::vector<ScreenRect>& screens, size_t idx,
                           int snapDist = 120, bool forceTouch = false);

// Update a screen's width/height while preserving all existing edge adjacencies.
void updateScreenSizePreserveAdjacency(std::vector<ScreenRect>& screens,
                                       const std::string& name, int newW, int newH);

// Return all touching shared edge segments between screen pairs (for GUI visualization).
std::vector<SharedEdge> sharedEdges(const std::vector<ScreenRect>& screens);

}  // namespace osyn
