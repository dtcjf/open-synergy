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
  std::string neighbor;        // screen being entered
  int virtualX = 0, virtualY = 0;  // entry point, layout (virtual) coordinates
};

// Neighbour of `from` in direction `dir`: rectangles touching that edge
// whose projection overlaps the edge. Picks the candidate with the
// greatest overlap when several qualify.
std::optional<std::string> neighborInDirection(const std::vector<ScreenRect>& screens,
                                                const std::string& from, Direction dir);

// If (vx,vy) is outside `current`'s rect, report which edge was exited,
// which neighbour is entered, and the mapped entry point in virtual
// coordinates (along-edge position mapped proportionally).
Crossing checkCrossing(const std::vector<ScreenRect>& screens, const std::string& current,
                       int vx, int vy);

bool pointInRect(const ScreenRect& r, int x, int y);

}  // namespace osyn
