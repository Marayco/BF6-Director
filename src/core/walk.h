#pragma once

// An actor's walk, as the film keeps it. How long it lasts and where he is along it:
// core/walk_plan.h.

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace bf6d {

// How he goes: the game's own walk or run (the path follower's DesiredMoveSpeed, see
// GaitMoveSpeed), or crouched, in the game's crouched sneak; a crouched walk is always glided (the
// path follower takes no stance).
enum class Gait { Walk, Run, Crouch };

const char* GaitName(Gait gait);   // "walk", "run", "crouch": as a film saves it and commands name it
bool GaitFromName(std::string_view name, Gait* out);
Gait NextGait(Gait gait);   // walk, run, crouch, walk: what a click on a walk's gait gives

// A place on the floor (x, y, z: y up), as a mark is.
using WalkPoint = std::array<float, 3>;

// A place he passed and the way he faced there in a take, `seconds` after it began (heading in
// radians, as a mark's facing: he looks along (-sin h, 0, -cos h)).
struct BodyKey {
  float seconds = 0;
  WalkPoint place{};
  float heading = 0;
};

// A change of gait on the way: `at` frames after the walk's start he goes the way `gait` says,
// gathering or losing speed as that gait does, until the next key. Kept with the walk (a walk moved
// along the timeline takes its keys with it).
struct GaitKey {
  int at = 1;
  Gait gait = Gait::Walk;
  bool operator==(const GaitKey& other) const { return at == other.at && gait == other.gait; }
};

// A path he walks from the frame `start`: he sets off from where he stands then (his mark, or where
// the walk before left him), so the first point of the path is never stored, and goes through
// `points` in order. Its length on the timeline follows from the path and the gait.
struct Walk {
  int start = 0;
  Gait gait = Gait::Walk;
  // How he goes from then on, key by key, in the order of their frames (core/walk_plan.h SettleGaitKeys);
  // `gait` is how he sets off. A take has none.
  std::vector<GaitKey> gait_keys;
  std::vector<WalkPoint> points;
  // How round its corners are: 0 straight through each point, 1 as round as the legs allow.
  // core/walk_plan.h RoundedPath.
  float curve = 0.0f;
  // How fast he goes, as a share of the gait's own speed. core/walk_plan.h PacedTiming.
  float pace = 1.0f;
  // A take: the way the person went in record mode, at the pace they went it, played from where he
  // stands when it begins. When it has keys, the walk is the take: gait, points, curve and pace are
  // not used.
  std::string name;
  std::vector<BodyKey> take;
};

}  // namespace bf6d
