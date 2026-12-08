#pragma once

// An actor's walk, as the film keeps it. How long it lasts and where he is along it:
// core/walk_plan.h.

#include <array>
#include <string_view>
#include <vector>

namespace bf6d {

// How he goes: the game's own walk or run (the path follower's DesiredMoveSpeed, see GaitMoveSpeed).
enum class Gait { Walk, Run };

const char* GaitName(Gait gait);   // "walk", "run": as a film saves it and commands name it
bool GaitFromName(std::string_view name, Gait* out);

// A place on the floor (x, y, z: y up), as a mark is.
using WalkPoint = std::array<float, 3>;

// A path he walks from the frame `start`: he sets off from where he stands then (his mark, or where
// the walk before left him), so the first point of the path is never stored, and goes through
// `points` in order. Its length on the timeline follows from the path and the gait.
struct Walk {
  int start = 0;
  Gait gait = Gait::Walk;
  std::vector<WalkPoint> points;
  // How round its corners are: 0 straight through each point, 1 as round as the legs allow.
  // core/walk_plan.h RoundedPath.
  float curve = 0.0f;
  // How fast he goes, as a share of the gait's own speed. core/walk_plan.h PacedTiming.
  float pace = 1.0f;
};

}  // namespace bf6d
