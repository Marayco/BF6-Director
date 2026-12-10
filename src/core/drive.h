#pragma once

// A film vehicle's drive, as the film keeps it. How long it lasts, where the vehicle is along it
// and how it leans: core/drive_plan.h.

#include <string>
#include <vector>

#include "core/walk.h"

namespace bf6d {

// How round a new drive's corners are (Drive::curve): rounder than a walk's, as a vehicle cannot turn
// on the spot.
inline constexpr float kDriveCurve = 0.6f;

// A path a vehicle goes from the frame `start`: it sets off from where it stands then (its mark, or
// where the drive before left it), along the way it faces, so the first point of the path is never
// stored, and goes through `points` in order. The points are absolute, as Item::position is: on the
// ground and on the water the floor under the point (the vehicle's own rest above it is added when it
// is placed), in the air the height it flies at. Its length on the timeline follows from the path and
// the speed.
struct Drive {
  int start = 0;
  std::vector<WalkPoint> points;
  // How round its corners are: 0 straight through each point, 1 as round as the legs allow
  // (core/walk_plan.h RoundedPath).
  float curve = kDriveCurve;
  // How fast it goes once under way, in metres a second; 0 for its kind's own speed. Kept inside its
  // kind's range when it is used (core/drive_plan.h DriveSpeed).
  float speed = 0;
  // Whether it is already at speed when the drive begins, and still at speed when it ends: a jet's
  // drive starts and ends in flight.
  bool rolling_start = false;
  bool rolling_end = false;
  // A drive recorded by hand (not built yet; the place is kept as a walk's take is, core/walk.h): the
  // way the vehicle went, at the pace it went it, played from where it stands when it begins. When it
  // has keys, the drive is the take: points, curve, speed and the rolling ends are not used.
  std::string name;
  std::vector<BodyKey> take;
};

}  // namespace bf6d
