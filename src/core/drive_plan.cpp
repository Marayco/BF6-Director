#include "core/drive_plan.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

#include "core/cast.h"
#include "core/performance.h"
#include "core/walk_plan.h"

namespace bf6d {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegree = kPi / 180.0;
constexpr double kGravity = 9.81;
// Points closer than this are one place (as core/walk_plan.cpp has it).
constexpr double kSamePlace = 1e-4;
// A flight's floor rises no more steeply than this (tan of kMostAirPitch): it climbs before a cliff.
constexpr double kAirClimb = 1.0;
// The least stretch over which the turn of a flight's way is read for its bank (metres either side). At
// speed the stretch is what it covers in kEaseSeconds, so that a corner rounded into straight pieces
// (core/walk_plan RoundedPath) reads as the one even turn it stands for and not as a kink at each joint.
constexpr double kTurnReach = 0.5;
// A flight's bank and lean are eased over this many seconds either side of a moment, so that it rolls
// into a turn before it comes to it rather than at once.
constexpr double kEaseSeconds = 0.5;
constexpr float kNoFloor = -std::numeric_limits<float>::infinity();

double Wrapped(double a) { return std::remainder(a, 2 * kPi); }

double Ground(const WalkPoint& a, const WalkPoint& b) {
  return std::hypot(static_cast<double>(b[0]) - a[0], static_cast<double>(b[2]) - a[2]);
}
double Spatial(const WalkPoint& a, const WalkPoint& b) {
  const double dx = static_cast<double>(b[0]) - a[0], dy = static_cast<double>(b[1]) - a[1],
               dz = static_cast<double>(b[2]) - a[2];
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}
// The heading of a vehicle going from a to b along the ground (forward is (-sin h, 0, -cos h)).
double HeadingAlong(const WalkPoint& a, const WalkPoint& b) {
  return std::atan2(-(static_cast<double>(b[0]) - a[0]), -(static_cast<double>(b[2]) - a[2]));
}

DriveTiming Row(VehicleMover mover, float cruise, float slowest, float fastest, float accel, float decel, bool rolling,
                double bank_degrees, double lean_degrees, bool climbs) {
  DriveTiming timing;
  timing.mover = mover;
  timing.cruise = cruise;
  timing.slowest = slowest;
  timing.fastest = fastest;
  timing.accel = accel;
  timing.decel = decel;
  timing.rolling = rolling;
  timing.bank_cap = static_cast<float>(bank_degrees * kDegree);
  timing.cruise_lean = static_cast<float>(lean_degrees * kDegree);
  timing.climbs = climbs;
  return timing;
}

bool IsTakeDrive(const Drive& drive) { return drive.take.size() >= 2; }

bool FliesDirect(const DriveTiming& timing) { return timing.mover == VehicleMover::Air && !timing.climbs; }

// --- the run ---

// A run's phases: it gathers speed for `up_t` seconds over `up_d` metres (none when it starts at speed),
// holds `peak` for `cruise_t`, and loses it over `down_t` and `down_d` (none when it ends at speed).
struct Phases {
  double metres = 0;
  double peak = 0;
  double up_t = 0;
  double up_d = 0;
  double cruise_t = 0;
  double down_t = 0;
  double down_d = 0;
  double start_v = 0;
};
Phases PhasesOf(double metres, const DriveRun& run) {
  Phases p;
  if (!(metres > 0) || !std::isfinite(metres)) return p;
  p.metres = metres;
  const double v = std::isfinite(run.speed) ? std::max(0.01, run.speed) : 0.01;
  const double a = std::isfinite(run.accel) ? std::max(0.01, run.accel) : 0.01;
  const double d = std::isfinite(run.decel) ? std::max(0.01, run.decel) : 0.01;
  const bool rs = run.rolling_start, re = run.rolling_end;
  double peak = v;
  const double need = (rs ? 0.0 : v * v / (2 * a)) + (re ? 0.0 : v * v / (2 * d));
  if (need > metres) {
    if (!rs && !re) {
      peak = std::sqrt(metres / (1.0 / (2 * a) + 1.0 / (2 * d)));
    } else if (rs && !re) {
      peak = std::sqrt(2 * d * metres);   // at the speed it can stop from in the stretch it has
    } else if (!rs && re) {
      peak = std::sqrt(2 * a * metres);
    }
  }
  p.peak = peak;
  p.up_t = rs ? 0.0 : peak / a;
  p.up_d = rs ? 0.0 : peak * peak / (2 * a);
  p.down_t = re ? 0.0 : peak / d;
  p.down_d = re ? 0.0 : peak * peak / (2 * d);
  p.cruise_t = std::max(0.0, metres - p.up_d - p.down_d) / peak;
  p.start_v = rs ? peak : 0.0;
  return p;
}

// Its gathering or losing of speed (m/s each second): the S's, 1.5 times the even rate at its steepest.
double AccelAt(double t, const Phases& p) {
  if (!(p.metres > 0) || !(t >= 0)) return 0;
  if (t < p.up_t) {
    const double x = t / p.up_t;
    return 6.0 * p.peak / p.up_t * (x - x * x);
  }
  t -= p.up_t;
  if (t < p.cruise_t) return 0;
  t -= p.cruise_t;
  if (t < p.down_t) {
    const double y = 1.0 - t / p.down_t;
    return -6.0 * p.peak / p.down_t * (y - y * y);
  }
  return 0;
}

// --- the way ---

// The path a drive takes, ready to be read at any distance along it: `from`, then its points, each with
// how far along it lies (along the ground; in the air through the air, so that a helicopter rising
// straight up goes somewhere). Behind its start it goes on back the way it faced, past its end on the way
// it ended: the chord a heading is read over reaches there.
struct Way {
  std::vector<WalkPoint> at;
  std::vector<double> along;
  std::vector<double> heading;   // the way along the ground into each point (from the last leg that went somewhere)
  double total = 0;
  double from_heading = 0;
  double end_heading = 0;
  double chord = kCornerTurn;
  double start_turn = 0;   // what the chord turns where it sets off (HeadingOn)
};
WalkPoint Ahead(const WalkPoint& p, double heading, double metres) {
  return {static_cast<float>(p[0] - std::sin(heading) * metres), p[1], static_cast<float>(p[2] - std::cos(heading) * metres)};
}

// Where the way is `s` metres along it.
WalkPoint PointAt(const Way& way, double s) {
  if (s < 0) return Ahead(way.at.front(), way.from_heading, s);
  if (s >= way.total) return s > way.total ? Ahead(way.at.back(), way.end_heading, s - way.total) : way.at.back();
  const size_t i = static_cast<size_t>(std::upper_bound(way.along.begin(), way.along.end(), s) - way.along.begin()) - 1;
  const double f = (s - way.along[i]) / (way.along[i + 1] - way.along[i]);
  WalkPoint out{};
  for (int k = 0; k < 3; ++k) {
    out[k] = static_cast<float>(way.at[i][k] + (static_cast<double>(way.at[i + 1][k]) - way.at[i][k]) * f);
  }
  return out;
}

// The way of the leg `s` is on (or the last before it that went anywhere along the ground).
double LegHeading(const Way& way, double s) {
  if (way.at.size() < 2 || s <= 0) return way.from_heading;
  if (s >= way.total) return way.end_heading;
  const size_t i = static_cast<size_t>(std::upper_bound(way.along.begin(), way.along.end(), s) - way.along.begin());
  return way.heading[std::min(i, way.heading.size() - 1)];
}

// The way its nose points along the ground `s` metres along: from its back wheels to its front ones (the
// chord, kDriveWheelbase of its length, centred on it), so that it turns into a corner as a car does.
double ChordHeading(const Way& way, double s) {
  const WalkPoint back = PointAt(way, s - way.chord / 2), front = PointAt(way, s + way.chord / 2);
  if (Ground(back, front) > 1e-3 * way.chord) return HeadingAlong(back, front);
  return LegHeading(way, s);   // straight up or down: the way it went last
}

// The heading `s` metres along: the chord's, with what the chord turns at the start (a first point less
// than its wheelbase away) eased out over half the chord, so that it sets off exactly as it stood.
double HeadingOn(const Way& way, double s) {
  if (!(s > 0)) return way.from_heading;
  const double ease = std::max(0.0, 1.0 - s / (way.chord / 2));
  return Wrapped(ChordHeading(way, s) - way.start_turn * ease);
}

Way WayOf(const WalkPoint& from, float from_heading, const std::vector<WalkPoint>& path, bool through_air, float length) {
  Way way;
  way.from_heading = from_heading;
  way.end_heading = from_heading;
  way.chord = std::max(kCornerTurn, kDriveWheelbase * std::max(0.0f, length));
  way.at.push_back(from);
  way.along.push_back(0);
  way.heading.push_back(from_heading);
  for (const WalkPoint& p : path) {
    const double ground = Ground(way.at.back(), p);
    const double step = through_air ? Spatial(way.at.back(), p) : ground;
    if (step > kSamePlace) {
      if (ground > kSamePlace) way.end_heading = HeadingAlong(way.at.back(), p);
      way.total += step;
      way.at.push_back(p);
      way.along.push_back(way.total);
      way.heading.push_back(way.end_heading);
    } else if (way.at.size() > 1) {
      way.at.back()[1] = p[1];   // the same place, a new height: the leg before ends at it
    }
  }
  way.start_turn = Wrapped(ChordHeading(way, 0) - way.from_heading);
  return way;
}

Way WayForDrive(const WalkPoint& from, float facing, const Drive& drive, const DriveTiming& timing, float length) {
  const std::vector<WalkPoint> path = DrivePath(from, facing, drive, length, timing);
  if (FliesDirect(timing)) {
    const auto first = std::find_if(path.begin(), path.end(), [&](const WalkPoint& point) { return Ground(from, point) > kSamePlace; });
    if (first != path.end()) facing = static_cast<float>(HeadingAlong(from, *first));
  }
  return WayOf(from, facing, path, timing.mover == VehicleMover::Air, length);
}

// --- the ground ---

// A flight's floor along its way, on its profile's grid: kAirClearance over the ground read, reached no
// more steeply than kAirClimb, and taken over the probe either side (the ground between two probes is no
// higher than the higher of them). kNoFloor where nothing was found near.
std::vector<float> FloorOf(const GroundProfile& profile) {
  const size_t n = profile.heights.size();
  std::vector<float> floor(n, kNoFloor);
  for (size_t i = 0; i < n; ++i) {
    if (std::isfinite(profile.heights[i])) floor[i] = profile.heights[i] + kAirClearance;
  }
  const float fall = static_cast<float>(kAirClimb * profile.step);
  for (size_t i = 1; i < n; ++i) floor[i] = std::max(floor[i], floor[i - 1] - fall);
  for (size_t i = n; i-- > 1;) floor[i - 1] = std::max(floor[i - 1], floor[i] - fall);
  std::vector<float> wide(floor);
  for (size_t i = 0; i < n; ++i) {
    if (i > 0) wide[i] = std::max(wide[i], floor[i - 1]);
    if (i + 1 < n) wide[i] = std::max(wide[i], floor[i + 1]);
  }
  return wide;
}
float FloorAt(const GroundProfile& profile, const std::vector<float>& floor, double s) {
  if (floor.empty() || !(profile.step > 0)) return kNoFloor;
  const double x = (s - profile.begins) / profile.step;
  if (!(x >= -1e-6) || x > static_cast<double>(floor.size() - 1) + 1e-6) return kNoFloor;
  const size_t i = std::min(static_cast<size_t>(std::max(0.0, std::floor(x))), floor.size() - 1);
  const double f = std::clamp(x - static_cast<double>(i), 0.0, 1.0);
  const float a = floor[i], b = floor[std::min(i + 1, floor.size() - 1)];
  if (std::isfinite(a) && std::isfinite(b)) return static_cast<float>(a + (b - a) * f);
  return std::max(a, b);
}

uint64_t Mix(uint64_t hash, const void* data, size_t size) {
  const unsigned char* bytes = static_cast<const unsigned char*>(data);
  for (size_t i = 0; i < size; ++i) {
    hash ^= bytes[i];
    hash *= 1099511628211ull;
  }
  return hash;
}
uint64_t MixFloat(uint64_t hash, float value) { return Mix(hash, &value, sizeof(value)); }
uint64_t MixInt(uint64_t hash, int64_t value) { return Mix(hash, &value, sizeof(value)); }
uint64_t MixText(uint64_t hash, const std::string& text) {
  hash = MixInt(hash, static_cast<int64_t>(text.size()));
  return Mix(hash, text.data(), text.size());
}
constexpr uint64_t kHashStart = 1469598103934665603ull;

// What a drive's ground depends on: the vehicle, the drive, and its way.
uint64_t PathHash(const DriveTiming& timing, const WalkPoint& from, float from_heading, const Drive& drive, float length) {
  uint64_t h = MixInt(kHashStart, static_cast<int64_t>(timing.mover));
  h = MixInt(h, FliesDirect(timing));
  for (const float v : from) h = MixFloat(h, v);
  h = MixFloat(h, from_heading);
  h = MixFloat(h, length);
  h = MixFloat(h, drive.curve);
  for (const WalkPoint& point : drive.points) {
    for (const float v : point) h = MixFloat(h, v);
  }
  return h;
}

// --- the bake ---

// A drive of a vehicle, ready to be read at any moment of it.
struct Plan {
  const Drive* drive = nullptr;
  DriveBlock block;
  bool take = false;
  Way way;
  DriveRun run;
  Phases phases;
  const GroundProfile* profile = nullptr;
  std::vector<float> floor;
  bool buried_start = false;
};

// A vehicle of the film as the bake sees it.
struct Vehicle {
  const Item* item = nullptr;
  DriveTiming timing;
  VehicleSize size;
  VehiclePose mark;
  std::vector<Plan> plans;
  int end = 0;
  int touchdown = -1;
  bool profiled = true;
  bool moves = false;
  std::vector<VehiclePose> wanted;   // its pose at each frame from 0 to `end`, before anything holds it
};

VehiclePose MarkPose(const Item& item) {
  VehiclePose pose;
  pose.position[0] = item.position[0];
  pose.position[1] = item.position[1] + kVehicleRest;
  pose.position[2] = item.position[2];
  pose.heading = MarkHeading(item);
  VehicleTurn(pose.heading, pose.rotation);
  return pose;
}

bool SamePose(const VehiclePose& a, const VehiclePose& b) {
  for (int i = 0; i < 3; ++i) {
    if (a.position[i] != b.position[i]) return false;
  }
  for (int i = 0; i < 4; ++i) {
    if (a.rotation[i] != b.rotation[i]) return false;
  }
  return a.heading == b.heading && a.pitch == b.pitch && a.bank == b.bank;
}

bool SameTrack(const DriveTrack& a, const DriveTrack& b) {
  if (a.touchdown != b.touchdown || a.item != b.item || a.fps != b.fps || a.profiled != b.profiled || a.moves_from != b.moves_from ||
      a.clash.item != b.clash.item || a.clash.frame != b.clash.frame || a.clash.blocker != b.clash.blocker ||
      a.clash.still != b.clash.still || a.poses.size() != b.poses.size()) {
    return false;
  }
  for (size_t i = 0; i < a.poses.size(); ++i) {
    if (!SamePose(a.poses[i], b.poses[i])) return false;
  }
  return true;
}

// How far into its tilt and lift a vehicle is `s` metres along a drive of `total`: none where it sets off
// and where it stops (as it stands on its mark, or where the drive before left it), all of it a length of
// itself in.
double Ramp(double s, double total, float length) {
  const double reach = std::max(0.5, static_cast<double>(length));
  return std::clamp(std::min(s, total - s) / reach, 0.0, 1.0);
}

// The height of its way `s` metres along (on the ground the ground's, in the air never under its floor),
// before kVehicleRest.
double HeightAt(const Vehicle& v, const Plan& plan, double s) {
  const double clamped = std::clamp(s, 0.0, plan.way.total);
  const double own = PointAt(plan.way, clamped)[1];
  if (!plan.profile) return own;
  double lift = 0;
  if (v.timing.mover == VehicleMover::Ground) {
    const float ride = RideHeight(*plan.profile, clamped, v.size.length);
    if (std::isfinite(ride)) lift = ride - own;
  } else if (v.timing.mover == VehicleMover::Air) {
    const float floor = FloorAt(*plan.profile, plan.floor, clamped);
    if (std::isfinite(floor)) lift = std::max(0.0, floor - own);
  }
  // A rolling flight that would start underground needs clearance immediately.
  // Keep the normal ramp down to its destination, including on short paths.
  const double ramp = plan.buried_start
      ? std::clamp((plan.way.total - clamped) / std::max(0.5, static_cast<double>(v.size.length)), 0.0, 1.0)
      : Ramp(clamped, plan.way.total, v.size.length);
  return own + ramp * lift;
}

// Where a vehicle is `t` seconds into a drive, and how it leans there before easing (`pitch` and `bank`
// are what it would lean at that moment; the caller eases a flight's over time).
struct Moment {
  VehiclePose pose;
  double ramp = 0;   // Ramp: none at either end
};
Moment MomentOf(const Vehicle& v, const Plan& plan, double t, bool tilt) {
  Moment m;
  VehiclePose& pose = m.pose;
  if (plan.take) {
    const OnPath on = TakeAt(plan.drive->take, plan.block.from, plan.block.from_heading, std::min(t, plan.block.seconds));
    pose.position[0] = on.position[0];
    pose.position[1] = on.position[1] + kVehicleRest;
    pose.position[2] = on.position[2];
    pose.heading = on.heading;
    VehicleAttitude(pose.heading, 0, 0, pose.rotation);
    return m;
  }
  const double total = plan.way.total;
  const double s = t >= plan.block.seconds ? total : std::clamp(DriveDistanceAt(t, total, plan.run), 0.0, total);
  const WalkPoint at = PointAt(plan.way, s);
  pose.position[0] = at[0];
  pose.position[2] = at[2];
  pose.position[1] = static_cast<float>(HeightAt(v, plan, s) + kVehicleRest);
  const float course = static_cast<float>(HeadingOn(plan.way, s));
  pose.heading = s >= total && total > 0 ? plan.block.to_heading : course;
  if (FliesDirect(v.timing)) {
    if (!plan.run.rolling_start && t < kEaseSeconds) {
      const double blend = std::clamp(t / kEaseSeconds, 0.0, 1.0);
      pose.heading = static_cast<float>(Wrapped(plan.block.from_heading +
          Wrapped(course - plan.block.from_heading) * blend * blend * (3.0 - 2.0 * blend)));
    }
  } else if (!(s > 0)) {
    pose.heading = plan.block.from_heading;
  }
  m.ramp = Ramp(s, total, v.size.length);
  if (FliesDirect(v.timing) && plan.run.rolling_start && total > 0) {
    m.ramp = std::clamp((total - s) / std::max(0.5, static_cast<double>(v.size.length)), 0.0, 1.0);
  }
  if (tilt && m.ramp > 0) {
    if (v.timing.mover == VehicleMover::Ground && plan.profile) {
      pose.pitch = static_cast<float>(m.ramp * LandPitch(*plan.profile, s, v.size.length));
    } else if (v.timing.mover == VehicleMover::Air) {
      const double speed = DriveSpeedAt(t, total, plan.run);
      const double half = plan.way.chord / 2;
      const double rise = HeightAt(v, plan, s + half) - HeightAt(v, plan, s - half);
      const double run = Ground(PointAt(plan.way, s - half), PointAt(plan.way, s + half));
      if (v.timing.climbs) {
        pose.pitch = static_cast<float>(std::atan2(rise, std::max(run, 1e-3)));
      } else {
        // Forward thrust must overcome drag as well as accelerate the aircraft. Use the horizontal
        // component of its route so a steep climb or descent does not pitch like level flight.
        const double horizontal = run / std::max(1e-3, std::hypot(run, rise));
        const double cruise_share = horizontal * speed / std::max(0.01, static_cast<double>(v.timing.cruise));
        const double drag = kGravity * std::tan(v.timing.cruise_lean) * cruise_share * cruise_share;
        const double thrust = drag + horizontal * AccelAt(t, plan.phases);
        const double forward = std::max(0.0, std::cos(Wrapped(pose.heading - course)));
        pose.pitch = static_cast<float>(-std::atan2(thrust * forward, kGravity));
      }
      pose.pitch = std::clamp(pose.pitch, -kMostAirPitch, kMostAirPitch);
      // Into a turn as a turn at that speed asks (tan bank = v^2 / (r g)), its right side down to the right.
      const double reach = std::max(kTurnReach, speed * kEaseSeconds);
      const double ahead = std::min(total, s + reach), behind = std::max(0.0, s - reach);
      const double turning = -Wrapped(HeadingOn(plan.way, ahead) - HeadingOn(plan.way, behind)) / std::max(1e-6, ahead - behind);
      const double cap = v.timing.bank_cap;
      pose.bank = static_cast<float>(std::clamp(std::atan(speed * speed * turning / kGravity), -cap, cap));
    }
  }
  return m;
}

// Eases a flight's pitch and bank over kEaseSeconds either side of each frame, then takes as much of
// them as each frame's ramp allows.
void EaseFlight(std::vector<VehiclePose>* poses, const std::vector<double>& ramps, int fps, double cap) {
  const int n = static_cast<int>(poses->size());
  const int reach = std::max(1, static_cast<int>(std::lround(kEaseSeconds * fps)));
  std::vector<double> pitch_sum(static_cast<size_t>(n) + 1, 0), bank_sum(static_cast<size_t>(n) + 1, 0);
  for (int i = 0; i < n; ++i) {
    pitch_sum[static_cast<size_t>(i) + 1] = pitch_sum[static_cast<size_t>(i)] + (*poses)[static_cast<size_t>(i)].pitch;
    bank_sum[static_cast<size_t>(i) + 1] = bank_sum[static_cast<size_t>(i)] + (*poses)[static_cast<size_t>(i)].bank;
  }
  const double width = 2.0 * reach + 1;   // frames outside the track lean none
  std::vector<VehiclePose>& out = *poses;
  for (int i = 0; i < n; ++i) {
    const size_t lo = static_cast<size_t>(std::max(0, i - reach)), hi = static_cast<size_t>(std::min(n, i + reach + 1));
    const double ramp = ramps[static_cast<size_t>(i)];
    VehiclePose& pose = out[static_cast<size_t>(i)];
    pose.pitch = static_cast<float>(std::clamp(ramp * (pitch_sum[hi] - pitch_sum[lo]) / width,
                                               -static_cast<double>(kMostAirPitch), static_cast<double>(kMostAirPitch)));
    pose.bank = static_cast<float>(std::clamp(ramp * (bank_sum[hi] - bank_sum[lo]) / width, -cap, cap));
    if (!(ramp > 0)) pose.pitch = pose.bank = 0;
  }
}

// Bake the loss of control and the frame where the helicopter hits the ground.
void SpinOut(Vehicle* v, int fps) {
  const int start = v->item->spin_out;
  if (start < 0 || start >= v->end || v->plans.empty() || start < v->plans.front().block.start) return;
  VehicleKind kind;
  if (!ParseVehicleKind(v->item->kit, &kind) || kind.group != VehicleGroup::Helicopters) return;
  const VehiclePose entry = v->wanted[start];
  const Plan* active = &v->plans.front();
  for (const Plan& plan : v->plans) if (plan.block.start <= start) active = &plan;
  float ground = v->mark.position[1];
  if (active->profile && !active->take) {
    const double t0 = static_cast<double>(start - active->block.start) / fps;
    const double s0 = DriveDistanceAt(t0, active->way.total, active->run);
    const float y0 = ProfileHeight(*active->profile, s0);
    // Also sample terrain slightly ahead along the coast direction so a spin-out gliding uphill
    // never clips beneath rising ground.
    const double coast_est = DriveSpeedAt(t0, active->way.total, active->run) / 1.35;
    const float y1 = ProfileHeight(*active->profile, std::min(active->way.total, s0 + coast_est));
    float surface = y0;
    if (std::isfinite(y1) && (!std::isfinite(surface) || y1 > surface)) surface = y1;
    if (std::isfinite(surface)) ground = surface + kVehicleRest;
  }
  ground += kSpinOutClearance;
  const double drop = entry.position[1] - ground;
  if (drop <= 0) return;
  const double duration = std::clamp(std::sqrt(2.0 * drop / kGravity), 1.0, 6.0);
  const int steps = std::max(1, static_cast<int>(std::ceil(duration * fps)));
  const int end = start + steps;
  const VehiclePose next = v->wanted[start + 1];
  v->touchdown = end;
  v->end = std::max(v->end, end);
  v->wanted.resize(static_cast<size_t>(v->end) + 1);
  for (int f = start + 1; f <= v->end; ++f) {
    const double p = std::min(1.0, static_cast<double>(f - start) / steps);
    const double t = p * duration;
    const double angle = 2 * kPi * duration * 0.78 * p * p * (2 - p);
    const double curl = 1.5 * p * p;
    VehiclePose& pose = v->wanted[f];
    pose = entry;
    const double coast = (1 - std::exp(-1.35 * t)) / 1.35;
    pose.position[0] += static_cast<float>((next.position[0] - entry.position[0]) * fps * coast + curl * std::sin(angle));
    pose.position[2] += static_cast<float>((next.position[2] - entry.position[2]) * fps * coast + curl * (std::cos(angle) - 1));
    pose.position[1] -= static_cast<float>(drop * p * p);
    pose.heading = static_cast<float>(Wrapped(entry.heading + angle));
    pose.pitch += static_cast<float>(p * (0.28 * std::sin(angle) - 0.24));
    // Bank into the spin without adding a full roll to an already banked approach.
    pose.bank = std::clamp(entry.bank + static_cast<float>(p * (0.95 + 0.32 * std::sin(angle * 0.5))),
                           -1.16f, 1.16f);
    pose.pitch = std::clamp(pose.pitch, -0.95f, 0.95f);
    // Carry the bank and angular momentum into contact. The native wreck
    // takes over here, including during a seek to a later frame.
    if (f >= end) pose.position[1] = ground;
  }
}

// The poses a vehicle wants at each frame of its track, nothing holding it.
void WantedPoses(Vehicle* v, int fps, bool tilt) {
  const int frames = v->end + 1;
  v->wanted.assign(static_cast<size_t>(frames), v->mark);
  std::vector<double> ramps(static_cast<size_t>(frames), 0.0);
  size_t next = 0;
  int current = -1;
  for (int f = 0; f < frames; ++f) {
    while (next < v->plans.size() && v->plans[next].block.start <= f) current = static_cast<int>(next++);
    if (current < 0) continue;
    const Plan& plan = v->plans[static_cast<size_t>(current)];
    const double t = std::min(plan.block.seconds, static_cast<double>(f - plan.block.start) / fps);
    const Moment m = MomentOf(*v, plan, t, tilt);
    v->wanted[static_cast<size_t>(f)] = m.pose;
    ramps[static_cast<size_t>(f)] = m.ramp;
  }
  if (v->timing.mover == VehicleMover::Air && tilt) EaseFlight(&v->wanted, ramps, fps, v->timing.bank_cap);
  if (v->timing.mover == VehicleMover::Air) SpinOut(v, fps);
  for (VehiclePose& pose : v->wanted) VehicleAttitude(pose.heading, pose.pitch, pose.bank, pose.rotation);
}

bool OnOwnSoldier(const DriveWorld& world, const VehiclePose& pose, VehicleSize size) {
  if (!world.has_own) return false;
  if (std::fabs(pose.position[1] - kVehicleRest - world.own[1]) > kVehicleApartInHeight) return false;
  return OnVehicleFootprint(world.own, pose.position, pose.heading, size, kOwnSoldierRadius + kVehicleClearance);
}

}  // namespace

// --- timing ---

DriveTiming DriveTimingOf(const std::string& path) {
  VehicleKind kind;
  const bool known = ParseVehicleKind(path, &kind);
  if (known && kind.group == VehicleGroup::Tanks) return Row(VehicleMover::Ground, 8, 1, 19, 1.5f, 3, false, 0, 0, false);
  if (known && kind.group == VehicleGroup::Helicopters) return Row(VehicleMover::Air, 20, 0.5f, 80, 2.5f, 2.5f, false, 30, 14, false);
  if (known && kind.group == VehicleGroup::Jets) return Row(VehicleMover::Air, 120, 60, 300, 8, 8, true, 60, 0, true);
  const DriveTiming car = Row(VehicleMover::Ground, 14, 1, 33, 3, 6, false, 0, 0, false);
  switch (MoverOf(path)) {
    case VehicleMover::Water: return Row(VehicleMover::Water, 10, 1, 20, 2, 3, false, 0, 0, false);
    case VehicleMover::Air: return Row(VehicleMover::Air, 8, 0.5f, 20, 4, 4, false, 20, 10, false);   // a drone
    case VehicleMover::Fixed: {
      DriveTiming fixed = car;
      fixed.mover = VehicleMover::Fixed;
      return fixed;
    }
    case VehicleMover::Ground: break;
  }
  return car;
}

float DriveSpeed(const Drive& drive, const DriveTiming& timing) {
  if (!std::isfinite(drive.speed) || !(drive.speed > 0)) return timing.cruise;
  return std::clamp(drive.speed, timing.slowest, std::max(timing.slowest, timing.fastest));
}

Drive NewDrive(const DriveTiming& timing) {
  Drive drive;
  drive.curve = kDriveCurve;
  drive.speed = 0;
  drive.rolling_start = drive.rolling_end = timing.rolling;
  return drive;
}

DriveRun RunOf(const Drive& drive, const DriveTiming& timing) {
  DriveRun run;
  run.speed = DriveSpeed(drive, timing);
  run.accel = timing.accel;
  run.decel = timing.decel;
  run.rolling_start = drive.rolling_start;
  run.rolling_end = drive.rolling_end;
  return run;
}

double DriveSeconds(double metres, const DriveRun& run) {
  const Phases p = PhasesOf(metres, run);
  return p.metres > 0 ? p.up_t + p.cruise_t + p.down_t : 0.0;
}

double DriveDistanceAt(double seconds, double metres, const DriveRun& run) {
  const Phases p = PhasesOf(metres, run);
  if (!(p.metres > 0) || !(seconds > 0)) return 0;
  double t = seconds;
  if (t < p.up_t) {
    const double x = t / p.up_t;
    return p.up_d * (2 * x * x * x - x * x * x * x);
  }
  t -= p.up_t;
  if (t < p.cruise_t) return std::min(metres, p.up_d + p.peak * t);
  t -= p.cruise_t;
  if (t < p.down_t) {
    const double y = 1.0 - t / p.down_t;
    return std::clamp(metres - p.down_d * (2 * y * y * y - y * y * y * y), 0.0, metres);
  }
  return metres;
}

double DriveSpeedAt(double seconds, double metres, const DriveRun& run) {
  const Phases p = PhasesOf(metres, run);
  if (!(p.metres > 0)) return 0;
  if (seconds < 0) return p.start_v;
  double t = seconds;
  if (t < p.up_t) {
    const double x = t / p.up_t;
    return p.peak * (3 * x * x - 2 * x * x * x);
  }
  t -= p.up_t;
  if (t < p.cruise_t) return p.peak;
  t -= p.cruise_t;
  if (t < p.down_t) {
    const double y = 1.0 - t / p.down_t;
    return p.peak * (3 * y * y - 2 * y * y * y);
  }
  return 0;
}

float SpeedForSeconds(double metres, double seconds, const Drive& drive, const DriveTiming& timing) {
  const double lo = std::max(0.01, static_cast<double>(timing.slowest));
  const double hi = std::max(lo, static_cast<double>(timing.fastest));
  if (!(metres > 0)) return DriveSpeed(drive, timing);
  DriveRun run = RunOf(drive, timing);
  const auto time_at = [&](double speed) {
    run.speed = speed;
    return DriveSeconds(metres, run);
  };
  // Its time only shortens as it goes faster, and stops shortening at the speed a short drive peaks at.
  double target = time_at(hi);
  if (seconds > target) target = seconds;
  if (time_at(lo) <= target) return static_cast<float>(lo);
  double slow = lo, fast = hi;   // time_at(slow) > target >= time_at(fast)
  for (int i = 0; i < 100; ++i) {
    const double middle = 0.5 * (slow + fast);
    if (time_at(middle) <= target) {
      fast = middle;
    } else {
      slow = middle;
    }
  }
  return static_cast<float>(fast);
}

// --- the path ---

std::vector<WalkPoint> DrivePath(const WalkPoint& from, float from_heading, const Drive& drive, float length,
                                const DriveTiming& timing) {
  if (drive.points.empty()) return {};
  if (FliesDirect(timing)) return RoundedPath(from, drive.points, drive.curve);
  std::vector<WalkPoint> points;
  points.reserve(drive.points.size() + 1);
  const double first = Ground(from, drive.points.front());
  const double lead = std::min(0.5 * static_cast<double>(length), 0.5 * first);
  if (std::isfinite(lead) && lead >= kDriveLeadIn) {
    WalkPoint in = Ahead(from, from_heading, lead);
    in[1] = static_cast<float>(from[1] + (static_cast<double>(drive.points.front()[1]) - from[1]) * lead / first);
    points.push_back(in);
  }
  points.insert(points.end(), drive.points.begin(), drive.points.end());
  return RoundedPath(from, points, drive.curve);
}

// --- blocks ---

std::vector<DriveBlock> DriveBlocks(const Item& item, int fps) {
  std::vector<DriveBlock> blocks;
  blocks.reserve(item.drives.size());
  const int rate = std::max(1, fps);
  const DriveTiming timing = DriveTimingOf(item.kit);
  const float length = VehicleSizeOf(item.kit).length;
  WalkPoint at = MarkOf(item);
  float facing = MarkHeading(item);
  for (const Drive& drive : item.drives) {
    DriveBlock block;
    block.start = drive.start;
    block.from = at;
    block.from_heading = facing;
    if (IsTakeDrive(drive)) {
      block.seconds = TakeSeconds(drive.take);
      block.metres = TakeMetres(drive.take, block.seconds);
      const OnPath end = TakeAt(drive.take, at, facing, block.seconds);
      block.to = end.position;
      block.to_heading = end.heading;
    } else {
      const Way way = WayForDrive(at, facing, drive, timing, length);
      block.metres = way.total;
      block.seconds = DriveSeconds(block.metres, RunOf(drive, timing));
      block.to = drive.points.empty() ? at : drive.points.back();
      block.to_heading = block.metres > kSamePlace ? static_cast<float>(HeadingOn(way, way.total)) : facing;
    }
    block.frames = std::max(1, static_cast<int>(std::ceil(block.seconds * rate - 1e-9)));
    blocks.push_back(block);
    at = block.to;
    facing = block.to_heading;
  }
  return blocks;
}

int DrivesEnd(const std::vector<DriveBlock>& blocks) {
  int end = 0;
  for (const DriveBlock& block : blocks) end = std::max(end, block.start + block.frames);
  return end;
}

int DriveAt(const std::vector<DriveBlock>& blocks, double time) {
  for (size_t i = 0; i < blocks.size(); ++i) {
    if (time >= blocks[i].start && time < static_cast<double>(blocks[i].start) + blocks[i].frames) return static_cast<int>(i);
  }
  return -1;
}

void SettleDrives(Item* item, int fps) {
  if (!item) return;
  std::stable_sort(item->drives.begin(), item->drives.end(), [](const Drive& a, const Drive& b) { return a.start < b.start; });
  const std::vector<DriveBlock> blocks = DriveBlocks(*item, fps);
  int free_from = 0;
  for (size_t i = 0; i < item->drives.size(); ++i) {
    Drive& drive = item->drives[i];
    drive.start = std::max(drive.start, free_from);
    free_from = drive.start + blocks[i].frames;
  }
}

int PlaceDrive(Item* item, Drive drive, int fps) {
  if (!item) return -1;
  SettleDrives(item, fps);
  const auto at = std::upper_bound(item->drives.begin(), item->drives.end(), drive.start,
                                   [](int start, const Drive& d) { return start < d.start; });
  const int index = static_cast<int>(at - item->drives.begin());
  item->drives.insert(at, std::move(drive));
  SettleDrives(item, fps);
  return index;
}

// --- the ground ---

bool ProfileKey::operator<(const ProfileKey& other) const {
  if (item != other.item) return item < other.item;
  if (drive != other.drive) return drive < other.drive;
  return path_hash < other.path_hash;
}

bool ProfileKey::operator==(const ProfileKey& other) const {
  return item == other.item && drive == other.drive && path_hash == other.path_hash;
}

void OwnSoldierSpot(const float raw[3], float out[3]) {
  for (int i = 0; i < 3; ++i) out[i] = std::isfinite(raw[i]) ? std::round(raw[i]) : 0.0f;
}

std::vector<ProfileWant> ProfilesWanted(const std::vector<Item>& items, int fps, const DriveWorld& world) {
  std::vector<ProfileWant> wanted;
  for (const Item& item : items) {
    if (item.kind != ItemKind::Vehicle || item.drives.empty()) continue;
    const DriveTiming timing = DriveTimingOf(item.kit);
    if (timing.mover != VehicleMover::Ground && timing.mover != VehicleMover::Air) continue;
    const float length = VehicleSizeOf(item.kit).length;
    const bool air = timing.mover == VehicleMover::Air;
    const std::vector<DriveBlock> blocks = DriveBlocks(item, fps);
    for (size_t k = 0; k < item.drives.size(); ++k) {
      const Drive& drive = item.drives[k];
      const DriveBlock& block = blocks[k];
      if (IsTakeDrive(drive) || !(block.metres > kSamePlace)) continue;
      ProfileWant want;
      want.key = ProfileKey{item.id, static_cast<int>(k), PathHash(timing, block.from, block.from_heading, drive, length)};
      if (world.profiles.count(want.key)) continue;
      const Way way = WayForDrive(block.from, block.from_heading, drive, timing, length);
      const double span = way.total + length;
      const int steps = std::max(1, static_cast<int>(std::ceil(span / kProfileStep - 1e-9)));
      want.begins = -0.5f * length;
      want.step = static_cast<float>(span / steps);
      want.over = air ? kAirLookOver : kProfileOver;
      want.retry = air ? 0.0f : kProfileRetry;
      want.probes.reserve(static_cast<size_t>(steps) + 1);
      for (int i = 0; i <= steps; ++i) {
        const WalkPoint p = PointAt(way, want.begins + static_cast<double>(want.step) * i);
        want.probes.push_back({p[0], p[2], p[1]});
      }
      wanted.push_back(std::move(want));
    }
  }
  return wanted;
}

ProfileReader::ProfileReader(ProfileWant want) : want_(std::move(want)) {
  heights_.assign(want_.probes.size(), std::numeric_limits<float>::quiet_NaN());
}

bool ProfileReader::NextCast(Cast* out) const {
  if (next_ >= want_.probes.size() || !out) return false;
  const std::array<float, 3>& probe = want_.probes[next_];
  const float base = found_any_ ? std::max(probe[2], last_found_) : probe[2];
  out->x = probe[0];
  out->z = probe[1];
  out->from_y = base + (attempt_ == 0 ? want_.over : want_.retry);
  // Down to the same depth under the path whichever height it looks from.
  out->depth = out->from_y - probe[2] + (kProfileDepth - want_.over);
  return true;
}

void ProfileReader::Took(bool hit, float y) {
  if (next_ >= want_.probes.size()) return;
  if (hit && std::isfinite(y)) {
    heights_[next_] = y;
    found_any_ = true;
    last_found_ = y;
  } else if (attempt_ == 0 && want_.retry > 0) {
    attempt_ = 1;
    return;
  }
  ++next_;
  attempt_ = 0;
}

bool ProfileReader::Done() const { return next_ >= want_.probes.size(); }

GroundProfile ProfileReader::Profile() const {
  GroundProfile profile;
  profile.begins = want_.begins;
  profile.step = want_.step;
  profile.heights = heights_;
  for (size_t i = 1; i + 1 < heights_.size(); ++i) {
    if (std::isnan(heights_[i]) && std::isfinite(heights_[i - 1]) && std::isfinite(heights_[i + 1])) {
      profile.heights[i] = 0.5f * (heights_[i - 1] + heights_[i + 1]);
    }
  }
  return profile;
}

float ProfileHeight(const GroundProfile& profile, double metres) {
  const float none = std::numeric_limits<float>::quiet_NaN();
  const size_t n = profile.heights.size();
  if (n == 0 || !(profile.step > 0) || !std::isfinite(metres)) return none;
  const double x = (metres - profile.begins) / profile.step;
  if (x < -1e-6 || x > static_cast<double>(n - 1) + 1e-6) return none;
  const size_t i = std::min(static_cast<size_t>(std::max(0.0, std::floor(x))), n - 1);
  const double f = std::clamp(x - static_cast<double>(i), 0.0, 1.0);
  if (f == 0.0 || i + 1 >= n) return profile.heights[i];
  return static_cast<float>(profile.heights[i] + (static_cast<double>(profile.heights[i + 1]) - profile.heights[i]) * f);
}

float RideHeight(const GroundProfile& profile, double metres, float length) {
  const float under = ProfileHeight(profile, metres);
  const float back = ProfileHeight(profile, metres - 0.5 * length);
  const float front = ProfileHeight(profile, metres + 0.5 * length);
  float ends = std::numeric_limits<float>::quiet_NaN();
  if (std::isfinite(back) && std::isfinite(front)) {
    ends = 0.5f * (back + front);
  } else if (std::isfinite(back)) {
    ends = back;
  } else if (std::isfinite(front)) {
    ends = front;
  }
  if (std::isfinite(under) && std::isfinite(ends)) return std::max(under, ends);
  return std::isfinite(under) ? under : ends;
}

float LandPitch(const GroundProfile& profile, double metres, float length) {
  const float back = ProfileHeight(profile, metres - 0.5 * length);
  const float front = ProfileHeight(profile, metres + 0.5 * length);
  if (!std::isfinite(back) || !std::isfinite(front) || !(length > 0)) return 0;
  const float pitch = static_cast<float>(std::atan2(static_cast<double>(front) - back, static_cast<double>(length)));
  return std::clamp(pitch, -kMostLandPitch, kMostLandPitch);
}

// --- the track ---

VehiclePose TrackAt(const DriveTrack& track, double frame) {
  if (track.poses.empty()) return {};
  if (!(frame > 0)) return track.poses.front();
  const double last = static_cast<double>(track.poses.size() - 1);
  if (frame >= last) return track.poses.back();
  const size_t i = static_cast<size_t>(std::floor(frame));
  const double f = frame - static_cast<double>(i);
  const VehiclePose& a = track.poses[i];
  const VehiclePose& b = track.poses[i + 1];
  if (f == 0.0) return a;
  VehiclePose out;
  for (int k = 0; k < 3; ++k) out.position[k] = static_cast<float>(a.position[k] + (static_cast<double>(b.position[k]) - a.position[k]) * f);
  out.heading = static_cast<float>(Wrapped(a.heading + Wrapped(static_cast<double>(b.heading) - a.heading) * f));
  out.pitch = static_cast<float>(a.pitch + (static_cast<double>(b.pitch) - a.pitch) * f);
  out.bank = static_cast<float>(a.bank + (static_cast<double>(b.bank) - a.bank) * f);
  double dot = 0;
  for (int k = 0; k < 4; ++k) dot += static_cast<double>(a.rotation[k]) * b.rotation[k];
  const double sign = dot < 0 ? -1.0 : 1.0;   // q and -q are one turn: the short way
  double q[4], length = 0;
  for (int k = 0; k < 4; ++k) {
    q[k] = a.rotation[k] + (sign * b.rotation[k] - a.rotation[k]) * f;
    length += q[k] * q[k];
  }
  length = std::sqrt(length);
  for (int k = 0; k < 4; ++k) out.rotation[k] = static_cast<float>(length > 1e-12 ? q[k] / length : a.rotation[k]);
  return out;
}

void TrackMotion(const DriveTrack& track, double frame, double rate, float velocity[3], float spin[3]) {
  for (int k = 0; k < 3; ++k) velocity[k] = spin[k] = 0;
  if (track.poses.size() < 2 || !std::isfinite(rate) || std::fabs(rate) <= 1e-9 || !(frame >= 0)) return;
  const double last = static_cast<double>(track.poses.size() - 1);
  if (frame >= last) return;
  const double from = std::max(0.0, frame - 0.5), to = std::min(last, frame + 0.5);
  const double span = to - from;
  if (!(span > 0)) return;
  // Signed `rate` (frames/sec): negative when scrubbing backwards so wheels roll in reverse.
  const double inv_seconds = rate / span;
  const VehiclePose a = TrackAt(track, from), b = TrackAt(track, to);
  for (int k = 0; k < 3; ++k) velocity[k] = static_cast<float>((static_cast<double>(b.position[k]) - a.position[k]) * inv_seconds);
  // The turn from a to b: b * conj(a), the short way round.
  const double ax = -a.rotation[0], ay = -a.rotation[1], az = -a.rotation[2], aw = a.rotation[3];
  const double bx = b.rotation[0], by = b.rotation[1], bz = b.rotation[2], bw = b.rotation[3];
  double d[4] = {bw * ax + bx * aw + by * az - bz * ay, bw * ay - bx * az + by * aw + bz * ax,
                 bw * az + bx * ay - by * ax + bz * aw, bw * aw - bx * ax - by * ay - bz * az};
  if (d[3] < 0) {
    for (double& q : d) q = -q;
  }
  const double sine = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  if (sine < 1e-12) return;
  const double angle = 2.0 * std::atan2(sine, d[3]);
  for (int k = 0; k < 3; ++k) spin[k] = static_cast<float>(d[k] / sine * angle * inv_seconds);
}

void WorldToVehicleLocal(const float rotation[4], const float world[3], float local[3]) {
  const double len = std::sqrt(static_cast<double>(rotation[0]) * rotation[0] +
                               static_cast<double>(rotation[1]) * rotation[1] +
                               static_cast<double>(rotation[2]) * rotation[2] +
                               static_cast<double>(rotation[3]) * rotation[3]);
  if (!(len > 1e-12)) {
    for (int k = 0; k < 3; ++k) local[k] = world[k];
    return;
  }
  // Conjugate of unit quaternion: p = (-x, -y, -z, w); v' = v + w * t + cross(p.xyz, t), t = 2 * cross(p.xyz, v).
  const double px = -rotation[0] / len, py = -rotation[1] / len, pz = -rotation[2] / len, pw = rotation[3] / len;
  const double vx = world[0], vy = world[1], vz = world[2];
  const double tx = 2.0 * (py * vz - pz * vy);
  const double ty = 2.0 * (pz * vx - px * vz);
  const double tz = 2.0 * (px * vy - py * vx);
  local[0] = static_cast<float>(vx + pw * tx + (py * tz - pz * ty));
  local[1] = static_cast<float>(vy + pw * ty + (pz * tx - px * tz));
  local[2] = static_cast<float>(vz + pw * tz + (px * ty - py * tx));
}

float TrackSteering(const DriveTrack& track, double frame, float wheelbase) {
  if (track.poses.size() < 2 || !(frame >= 0) || !(wheelbase > 0) || !std::isfinite(wheelbase)) return 0.0f;
  const double last = static_cast<double>(track.poses.size() - 1);
  if (frame >= last) return 0.0f;
  const double half = std::max(1.0, 0.1 * static_cast<double>(std::max(1, track.fps)));
  const double from = std::max(0.0, frame - half), to = std::min(last, frame + half);
  if (!(to > from)) return 0.0f;
  const VehiclePose a = TrackAt(track, from), b = TrackAt(track, to);
  const double dx = static_cast<double>(b.position[0]) - a.position[0];
  const double dz = static_cast<double>(b.position[2]) - a.position[2];
  const double ds = std::hypot(dx, dz);
  if (ds < 0.02) return 0.0f;
  const double dh = std::remainder(static_cast<double>(b.heading) - static_cast<double>(a.heading), 2.0 * kPi);
  const double angle = std::atan(static_cast<double>(wheelbase) * (dh / ds));
  double steer = std::clamp(angle / static_cast<double>(kMaxSteerRadians), -1.0, 1.0);
  if (ds < 0.20) steer *= (ds - 0.02) / 0.18;
  return static_cast<float>(steer);
}

float MachineSteeringAngle(float track_steer) {
  if (!std::isfinite(track_steer)) return 0.0f;
  const float out = std::clamp(-track_steer, -1.0f, 1.0f);
  return std::fabs(out) < 1e-6f ? 0.0f : out;
}

void BlastReaction(const std::vector<Item>& items, const DriveTracks* tracks, const Clip& death,
                   double frame, int fps, float position[3]) {
  if (frame < death.start || death.label.find("Explosion") == std::string::npos) return;
  const int rate = std::max(1, fps);
  float nearest = kBlastRange, dx = 0, dz = 0;
  for (const Item& item : items) {
    // Visibility mutes the vehicle and its effects, not the independently
    // authored actor track. Use the same baked impact point for clean passes.
    if (item.kind != ItemKind::Vehicle) continue;
    const auto track = tracks ? TrackOf(*tracks, item.id) : nullptr;
    const int burst = FirstExplodeFrame(PlaybackCues(item, track.get()));
    if (burst < 0 || burst > death.start || death.start - burst > rate / 4) continue;
    VehiclePose pose;
    if (track) pose = TrackAt(*track, burst);
    const float* source = track ? pose.position : item.position;
    const float x = position[0] - source[0], z = position[2] - source[2];
    const float d = std::hypot(x, z);
    if (d < 0.01f || std::hypot(d, position[1] - source[1]) >= nearest) continue;
    nearest = std::hypot(d, position[1] - source[1]);
    dx = x / d;
    dz = z / d;
  }
  // Carry horizontal momentum through the roll. The shoulders contact the
  // ground before the legs settle. Lose speed on contact, then slide to rest.
  // Use the same source time as FallHeight, including trims and retiming.
  const double end = static_cast<double>(death.start) + std::max(0, death.length - 1);
  const double t = ClipMoment(death, std::min(frame, end), rate) / 60.0;
  constexpr double contact = 0.63, skid = 0.36;
  const double slide = std::clamp(t - contact, 0.0, skid);
  const double travel = std::min(t, contact) + 0.52 * slide * (1.0 - 0.5 * slide / skid);
  double distance = 2.3 * travel;
  if (death.label.find("Stand_Death_Right_Explosion_02") != std::string::npos) {
    // Integrate a short acceleration, free flight, then shoulder contact
    // over eleven source frames. Keep velocity continuous into the skid.
    constexpr double launch = 2.0 / 60, land = 27.0 / 60, down = 38.0 / 60, rest = 60.0 / 60;
    const double push = std::clamp(t, 0.0, launch);
    const double air = std::clamp(t - launch, 0.0, land - launch);
    const double hit = std::clamp(t - land, 0.0, down - land);
    const double drag = std::clamp(t - down, 0.0, rest - down);
    distance = 4.6 * (0.5 * push * push / launch + air + hit * (1 - 0.32 * hit / (down - land)) +
                      0.36 * drag * (1 - 0.5 * drag / (rest - down)));
  }
  const float shift = static_cast<float>(distance * (1.0 - nearest / kBlastRange));
  position[0] += dx * shift;
  position[2] += dz * shift;
}

bool NeedsMotionClock(const std::vector<Item>& items, const DriveTracks* tracks) {
  for (const Item& item : items) {
    if (item.hidden) continue;
    if (item.kind == ItemKind::Actor && !item.walks.empty()) return true;
    if (item.kind != ItemKind::Vehicle || !tracks) continue;
    const auto track = TrackOf(*tracks, item.id);
    if (track && !track->flies && track->poses.size() > 1) return true;
  }
  return false;
}

std::shared_ptr<const DriveTrack> TrackOf(const DriveTracks& tracks, int item) {
  const auto found = tracks.by_item.find(item);
  return found == tracks.by_item.end() ? nullptr : found->second;
}

DriveTracks BakeDrives(const std::vector<Item>& items, int fps, const DriveWorld& world) {
  DriveTracks tracks;
  const int rate = std::max(1, fps);
  std::vector<Vehicle> vehicles;
  for (const Item& item : items) {
    if (item.kind != ItemKind::Vehicle) continue;
    Vehicle v;
    v.item = &item;
    v.timing = DriveTimingOf(item.kit);
    v.size = VehicleSizeOf(item.kit);
    v.mark = MarkPose(item);
    v.moves = !item.drives.empty() && v.timing.mover != VehicleMover::Fixed;
    vehicles.push_back(std::move(v));
  }
  std::stable_sort(vehicles.begin(), vehicles.end(), [](const Vehicle& a, const Vehicle& b) { return a.item->id < b.item->id; });

  // Each mover's drives, its ground and the poses it wants.
  for (Vehicle& v : vehicles) {
    if (!v.moves) continue;
    const Item& item = *v.item;
    const bool air = v.timing.mover == VehicleMover::Air;
    const std::vector<DriveBlock> blocks = DriveBlocks(item, rate);
    v.end = DrivesEnd(blocks);
    for (size_t k = 0; k < item.drives.size(); ++k) {
      Plan plan;
      plan.drive = &item.drives[k];
      plan.block = blocks[k];
      plan.take = IsTakeDrive(item.drives[k]);
      if (!plan.take) {
        plan.way = WayForDrive(plan.block.from, plan.block.from_heading, *plan.drive, v.timing, v.size.length);
        plan.run = RunOf(item.drives[k], v.timing);
        plan.phases = PhasesOf(plan.way.total, plan.run);
        if ((v.timing.mover == VehicleMover::Ground || air) && plan.way.total > kSamePlace) {
          const ProfileKey key{item.id, static_cast<int>(k),
                               PathHash(v.timing, plan.block.from, plan.block.from_heading, *plan.drive, v.size.length)};
          const auto found = world.profiles.find(key);
          if (found == world.profiles.end()) {
            v.profiled = false;
          } else {
            plan.profile = &found->second;
            if (air) plan.floor = FloorOf(found->second);
            if (air && k == 0 && plan.run.rolling_start) {
              const float surface = ProfileHeight(*plan.profile, 0);
              if (std::isfinite(surface) && v.mark.position[1] < surface) {
                // The pre-roll, initial collision check and first flight sample must agree.
                plan.buried_start = true;
                v.mark.position[1] = static_cast<float>(HeightAt(v, plan, 0) + kVehicleRest);
              }
            }
          }
        }
      }
      v.plans.push_back(std::move(plan));
    }
    WantedPoses(&v, rate, world.tilt);
  }

  // A mover that stands inside something on its mark goes nowhere: it is a still vehicle, and the
  // keeper's ClearVehicleSpots sorts it out with the one it stands in.
  for (Vehicle& v : vehicles) {
    if (!v.moves) continue;
    int blocker = 0;
    for (const Vehicle& other : vehicles) {
      if (&other == &v) continue;
      if (VehiclesOverlap(v.mark.position, v.mark.heading, v.size, other.mark.position, other.mark.heading, other.size)) {
        blocker = other.item->id;
        break;
      }
    }
    if (blocker == 0 && OnOwnSoldier(world, v.mark, v.size)) blocker = kOwnSoldier;
    if (blocker == 0) continue;
    DriveClash clash;
    clash.item = v.item->id;
    clash.frame = v.plans.empty() ? 0 : v.plans.front().block.start;
    clash.blocker = blocker;
    clash.still = true;
    tracks.clashes.push_back(clash);
    v.moves = false;
  }

  // Frame by frame, in the order of their ids, each mover goes where it wants unless that is inside
  // something: then it holds where it was for the rest of its track.
  std::vector<Vehicle*> movers;
  std::vector<const Vehicle*> still;
  for (Vehicle& v : vehicles) {
    if (v.moves) {
      movers.push_back(&v);
    } else {
      still.push_back(&v);
    }
  }
  const size_t count = movers.size();
  std::vector<VehiclePose> now(count);
  std::vector<DriveClash> held(count);
  std::vector<std::vector<VehiclePose>> poses(count);
  int last = 0;
  for (size_t i = 0; i < count; ++i) {
    last = std::max(last, movers[i]->end);
    now[i] = movers[i]->wanted.front();
    poses[i].reserve(movers[i]->wanted.size());
  }
  for (int f = 0; f <= last; ++f) {
    for (size_t i = 0; i < count; ++i) {
      const Vehicle& v = *movers[i];
      if (f > v.end) continue;
      VehiclePose want = held[i].item != 0 ? now[i] : v.wanted[static_cast<size_t>(f)];
      if (f > 0 && held[i].item == 0 && !SamePose(want, now[i])) {
        int blocker = 0;
        if (OnOwnSoldier(world, want, v.size)) blocker = kOwnSoldier;
        for (size_t s = 0; s < still.size() && blocker == 0; ++s) {
          const VehiclePose& mark = still[s]->mark;
          if (VehiclesOverlap(want.position, want.heading, v.size, mark.position, mark.heading, still[s]->size)) {
            blocker = still[s]->item->id;
          }
        }
        for (size_t j = 0; j < count && blocker == 0; ++j) {
          if (j == i) continue;
          // Those before it in the order where they are at this frame, the others where they were.
          if (VehiclesOverlap(want.position, want.heading, v.size, now[j].position, now[j].heading, movers[j]->size)) {
            blocker = movers[j]->item->id;
          }
        }
        if (blocker != 0) {
          held[i].item = v.item->id;
          held[i].frame = f;
          held[i].blocker = blocker;
          want = now[i];
        }
      }
      now[i] = want;
      poses[i].push_back(want);
    }
  }

  // Actors of the film in a mover's way, told of once each.
  std::vector<const Item*> actors;
  for (const Item& item : items) {
    if (item.kind == ItemKind::Actor && item.marked) actors.push_back(&item);
  }
  const GaitTable gaits = MeasuredGaits();
  for (size_t i = 0; i < count; ++i) {
    const Vehicle& v = *movers[i];
    const int from = v.plans.empty() ? 0 : v.plans.front().block.start;
    for (const Item* actor : actors) {
      for (int f = from; f < static_cast<int>(poses[i].size()); ++f) {
        const VehiclePose& pose = poses[i][static_cast<size_t>(f)];
        const WalkPoint place = actor->walks.empty() ? MarkOf(*actor) : StandOf(*actor, f, rate, gaits).position;
        const float at[3] = {place[0], place[1], place[2]};
        if (std::fabs(pose.position[1] - kVehicleRest - at[1]) > kVehicleApartInHeight) continue;
        if (!OnVehicleFootprint(at, pose.position, pose.heading, v.size, kOwnSoldierRadius)) continue;
        tracks.warnings.push_back(DriveWarning{v.item->id, f, actor->id});
        break;
      }
    }
  }

  for (size_t i = 0; i < count; ++i) {
    const Vehicle& v = *movers[i];
    auto track = std::make_shared<DriveTrack>();
    track->item = v.item->id;
    track->fps = rate;
    track->poses = std::move(poses[i]);
    track->profiled = v.profiled;
    track->moves_from = v.plans.empty() ? 0 : v.plans.front().block.start;
    track->flies = v.timing.mover == VehicleMover::Air;
    if (!held[i].item || held[i].frame > v.touchdown) track->touchdown = v.touchdown;
    if (track->touchdown >= 0) track->impact.push_back({track->touchdown, VehicleCueKind::Explode});
    if (held[i].item != 0) {
      track->clash = held[i];
      tracks.clashes.push_back(held[i]);
    }
    tracks.profiled = tracks.profiled && v.profiled;
    tracks.by_item[track->item] = std::move(track);
  }
  std::stable_sort(tracks.clashes.begin(), tracks.clashes.end(),
                   [](const DriveClash& a, const DriveClash& b) { return a.item < b.item; });
  return tracks;
}

// --- the baker ---

namespace {

// What the tracks of a shot depend on, besides the world: its vehicles and its actors (for the warnings).
uint64_t FingerprintOf(const Document& doc) {
  uint64_t h = MixInt(kHashStart, doc.shot_index());
  h = MixInt(h, doc.film().fps);
  for (const Item& item : doc.shot().items) {
    if (item.kind != ItemKind::Vehicle && item.kind != ItemKind::Actor) continue;
    h = MixInt(h, item.id);
    h = MixInt(h, static_cast<int64_t>(item.kind));
    h = MixText(h, item.kit);
    h = MixInt(h, item.spin_out);
    for (const float v : item.position) h = MixFloat(h, v);
    h = MixFloat(h, item.heading);
    h = MixInt(h, item.marked ? 1 : 0);
    for (const Drive& drive : item.drives) {
      h = MixInt(h, drive.start);
      h = MixFloat(h, drive.curve);
      h = MixFloat(h, drive.speed);
      h = MixInt(h, (drive.rolling_start ? 1 : 0) | (drive.rolling_end ? 2 : 0));
      h = MixInt(h, static_cast<int64_t>(drive.points.size()));
      for (const WalkPoint& point : drive.points) {
        for (const float v : point) h = MixFloat(h, v);
      }
      h = MixInt(h, static_cast<int64_t>(drive.take.size()));
      for (const BodyKey& key : drive.take) {
        h = MixFloat(h, key.seconds);
        for (const float v : key.place) h = MixFloat(h, v);
        h = MixFloat(h, key.heading);
      }
    }
    h = MixInt(h, static_cast<int64_t>(item.walks.size()));
    for (const Walk& walk : item.walks) {
      h = MixInt(h, walk.start);
      h = MixInt(h, static_cast<int64_t>(walk.gait));
      for (const GaitKey& key : walk.gait_keys) {
        h = MixInt(h, key.at);
        h = MixInt(h, static_cast<int64_t>(key.gait));
      }
      h = MixFloat(h, walk.curve);
      h = MixFloat(h, walk.pace);
      for (const WalkPoint& point : walk.points) {
        for (const float v : point) h = MixFloat(h, v);
      }
      for (const BodyKey& key : walk.take) {
        h = MixFloat(h, key.seconds);
        for (const float v : key.place) h = MixFloat(h, v);
        h = MixFloat(h, key.heading);
      }
    }
  }
  return h;
}

}  // namespace

std::shared_ptr<const DriveTracks> DriveBakery::Get(const Document& doc, const DriveWorld& world) {
  std::lock_guard<std::mutex> lock(mutex_);
  const bool same_world = baked_ && world.serial == world_serial_ && world.tilt == tilt_;
  if (same_world && doc.serial() == serial_ && doc.revision() == revision_ && doc.shot_index() == shot_) return tracks_;
  const uint64_t fingerprint = FingerprintOf(doc);
  serial_ = doc.serial();
  revision_ = doc.revision();
  shot_ = doc.shot_index();
  if (same_world && fingerprint == fingerprint_) return tracks_;
  DriveTracks fresh = BakeDrives(doc.shot().items, doc.film().fps, world);
  // A track that came out the same is the one it had: whoever holds it sees no change.
  if (tracks_) {
    for (auto& [item, track] : fresh.by_item) {
      const std::shared_ptr<const DriveTrack> before = TrackOf(*tracks_, item);
      if (before && SameTrack(*before, *track)) track = before;
    }
  }
  tracks_ = std::make_shared<const DriveTracks>(std::move(fresh));
  fingerprint_ = fingerprint;
  world_serial_ = world.serial;
  tilt_ = world.tilt;
  baked_ = true;
  ++bakes_;
  return tracks_;
}

uint64_t DriveBakery::bakes() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return bakes_;
}

// --- the picture ---

bool AirPointAt(const CameraView& view, float aspect, float u, float v, float ground_y, float height, float farthest,
                float out[3]) {
  if (!GroundAt(view, aspect, u, v, ground_y, farthest, out)) return false;
  out[1] = ground_y + height;
  return true;
}

}  // namespace bf6d
