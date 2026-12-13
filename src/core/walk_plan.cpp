#include "core/walk_plan.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "core/cast.h"

namespace bf6d {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kRadiansPerDegree = kPi / 180.0;
// Points closer than this along the ground are one place: no way to face between them.
constexpr double kSamePlace = 1e-4;
// A point less than this ahead counts as reached (PointsAhead).
constexpr double kReached = 0.01;

double Wrapped(double a) { return std::remainder(a, 2 * kPi); }

// The heading of a soldier going from a to b along the ground (core/cast.h: forward is
// (-sin h, 0, -cos h)).
float HeadingAlong(const WalkPoint& a, const WalkPoint& b) {
  return static_cast<float>(std::atan2(-(static_cast<double>(b[0]) - a[0]), -(static_cast<double>(b[2]) - a[2])));
}

double Ground(const WalkPoint& a, const WalkPoint& b) {
  return std::hypot(static_cast<double>(b[0]) - a[0], static_cast<double>(b[2]) - a[2]);
}

// A path's legs that go somewhere along the ground, each with where it begins along the path.
struct Leg {
  WalkPoint a{};
  WalkPoint b{};
  double begins = 0;
  double length = 0;
  float heading = 0;
};
std::vector<Leg> Legs(const WalkPoint& from, const std::vector<WalkPoint>& points) {
  std::vector<Leg> legs;
  WalkPoint at = from;
  double along = 0;
  for (const WalkPoint& point : points) {
    const double length = Ground(at, point);
    if (length > kSamePlace) {
      legs.push_back(Leg{at, point, along, length, HeadingAlong(at, point)});
      along += length;
    } else if (!legs.empty()) {
      legs.back().b[1] = point[1];   // the same place, a new height: the leg ends at it
    }
    at = point;
  }
  return legs;
}

// The speed he reaches on a walk of `metres` (the gait's own when the walk is long enough), and how
// long he gathers it, holds it and loses it.
struct Profile {
  double peak = 0;
  double up = 0;
  double cruise = 0;
  double down = 0;
};
Profile ProfileOf(double metres, const GaitTiming& timing) {
  Profile p;
  const double speed = std::max(0.01, static_cast<double>(timing.speed));
  const double up = std::max(0.0, static_cast<double>(timing.speed_up));
  const double down = std::max(0.0, static_cast<double>(timing.slow_down));
  const double edge = speed * (up + down) / 2.0;   // the shortest walk that reaches full speed
  if (metres >= edge) {
    p.peak = speed;
    p.up = up;
    p.down = down;
    p.cruise = (metres - edge) / speed;
  } else {
    p.peak = std::sqrt(2.0 * metres * speed / (up + down));
    p.up = p.peak * up / speed;
    p.down = p.peak * down / speed;
  }
  return p;
}

WalkPoint EndOf(const WalkPoint& from, const std::vector<WalkPoint>& points) {
  return points.empty() ? from : points.back();
}

// --- takes ---

// Where a place of a take comes out when it is played from `from`, facing `facing`: moved so that its
// first place is `from` and turned about it by the turn from its first heading to `facing` (a turn of
// d takes a soldier's forward (-sin h, -cos h) to that of h + d).
WalkPoint TakePlace(const std::vector<BodyKey>& take, const WalkPoint& from, float facing, const WalkPoint& place) {
  const BodyKey& first = take.front();
  const double d = static_cast<double>(facing) - first.heading;
  const double x = static_cast<double>(place[0]) - first.place[0];
  const double z = static_cast<double>(place[2]) - first.place[2];
  return {static_cast<float>(from[0] + x * std::cos(d) + z * std::sin(d)),
          static_cast<float>(from[1] + (static_cast<double>(place[1]) - first.place[1])),
          static_cast<float>(from[2] - x * std::sin(d) + z * std::cos(d))};
}

// The key a moment of the take lies after (the last before it), and how far on to the next.
size_t KeyBefore(const std::vector<BodyKey>& take, double seconds, double* f) {
  size_t k = 0;
  while (k + 2 < take.size() && take[k + 1].seconds <= seconds) ++k;
  *f = 0;
  if (k + 1 < take.size()) {
    const double span = static_cast<double>(take[k + 1].seconds) - take[k].seconds;
    *f = span > 0 ? std::clamp((seconds - take[k].seconds) / span, 0.0, 1.0) : 1.0;
  }
  return k;
}

}  // namespace

double TakeSeconds(const std::vector<BodyKey>& take) {
  return take.empty() ? 0.0 : std::max(0.0, static_cast<double>(take.back().seconds));
}

double TakeMetres(const std::vector<BodyKey>& take, double seconds) {
  if (take.size() < 2) return 0;
  double f = 0;
  const size_t k = KeyBefore(take, seconds, &f);
  double metres = 0;
  for (size_t i = 0; i < k; ++i) metres += Ground(take[i].place, take[i + 1].place);
  if (k + 1 < take.size()) metres += Ground(take[k].place, take[k + 1].place) * f;
  return metres;
}

OnPath TakeAt(const std::vector<BodyKey>& take, const WalkPoint& from, float facing, double seconds) {
  OnPath on;
  on.position = from;
  on.heading = facing;
  if (take.empty()) return on;
  double f = 0;
  const size_t k = KeyBefore(take, seconds, &f);
  const BodyKey& a = take[k];
  const BodyKey& b = k + 1 < take.size() ? take[k + 1] : take[k];
  WalkPoint place{};
  for (int i = 0; i < 3; ++i) place[i] = static_cast<float>(a.place[i] + (static_cast<double>(b.place[i]) - a.place[i]) * f);
  const double heading = a.heading + Wrapped(static_cast<double>(b.heading) - a.heading) * f;
  on.position = TakePlace(take, from, facing, place);
  on.heading = static_cast<float>(Wrapped(heading + (static_cast<double>(facing) - take.front().heading)));
  return on;
}

namespace {

// A take's stretches that his legs go through (walking or running), by how fast he went between its
// keys: still under kStillSpeed, a run from halfway between the gaits' speeds. One shorter than
// kShortestStretch joins the one before it (or the one after, at the start).
struct Stretch {
  double from = 0;
  double to = 0;
  int kind = 0;   // 0 still, 1 walk, 2 run
};
constexpr double kStillSpeed = 0.4;
constexpr double kShortestStretch = 0.3;
std::vector<Stretch> StretchesOf(const std::vector<BodyKey>& take, const GaitTable& gaits) {
  const double run = (static_cast<double>(gaits.walk.speed) + gaits.run.speed) / 2.0;
  std::vector<Stretch> all;
  for (size_t i = 0; i + 1 < take.size(); ++i) {
    const double dt = static_cast<double>(take[i + 1].seconds) - take[i].seconds;
    if (!(dt > 0)) continue;
    const double speed = Ground(take[i].place, take[i + 1].place) / dt;
    const int kind = speed < kStillSpeed ? 0 : speed < run ? 1 : 2;
    if (!all.empty() && all.back().kind == kind) {
      all.back().to = take[i + 1].seconds;
    } else {
      all.push_back(Stretch{take[i].seconds, take[i + 1].seconds, kind});
    }
  }
  std::vector<Stretch> merged;
  for (size_t i = 0; i < all.size(); ++i) {
    Stretch s = all[i];
    if (s.to - s.from < kShortestStretch) {
      if (!merged.empty()) {
        merged.back().to = s.to;
        continue;
      }
      if (i + 1 < all.size()) {
        all[i + 1].from = s.from;
        continue;
      }
    }
    if (!merged.empty() && merged.back().kind == s.kind) {
      merged.back().to = s.to;
    } else {
      merged.push_back(s);
    }
  }
  return merged;
}

}  // namespace

std::vector<BodySample> FromArrival(const std::vector<BodySample>& samples, const WalkPoint& at, float reach) {
  const auto arrived = std::find_if(samples.begin(), samples.end(), [&](const BodySample& s) {
    double apart = 0;
    for (size_t i = 0; i < 3; ++i) apart += (static_cast<double>(s.place[i]) - at[i]) * (static_cast<double>(s.place[i]) - at[i]);
    return std::sqrt(apart) <= reach;
  });
  if (arrived == samples.end()) return samples;
  return std::vector<BodySample>(arrived, samples.end());
}

std::vector<BodyKey> KeysOfBody(const std::vector<BodySample>& samples) {
  std::vector<BodySample> clean;
  clean.reserve(samples.size());
  for (const BodySample& s : samples) {
    if (clean.empty() || s.seconds > clean.back().seconds) clean.push_back(s);
  }
  if (clean.size() < 2) return {};
  const double t0 = clean.front().seconds;
  const auto key = [t0](const BodySample& s) {
    BodyKey k;
    k.seconds = static_cast<float>(s.seconds - t0);
    k.place = s.place;
    k.heading = s.heading;
    return k;
  };
  // Whether a line from sample a to sample b passes every sample between them closely enough.
  const auto fits = [&clean](size_t a, size_t b) {
    if (clean[b].seconds - clean[a].seconds > kTakeMostSeconds + 1e-6) return false;
    const double span = clean[b].seconds - clean[a].seconds;
    const double turn = Wrapped(static_cast<double>(clean[b].heading) - clean[a].heading);
    for (size_t k = a + 1; k < b; ++k) {
      const double f = (clean[k].seconds - clean[a].seconds) / span;
      double apart = 0;
      for (int i = 0; i < 3; ++i) {
        const double on = clean[a].place[i] + (static_cast<double>(clean[b].place[i]) - clean[a].place[i]) * f;
        apart += (on - clean[k].place[i]) * (on - clean[k].place[i]);
      }
      if (std::sqrt(apart) > kTakeMetres) return false;
      if (std::fabs(Wrapped(clean[a].heading + turn * f - clean[k].heading)) > kTakeRadians) return false;
    }
    return true;
  };
  std::vector<BodyKey> keys = {key(clean.front())};
  size_t anchor = 0;
  for (size_t j = 2; j < clean.size(); ++j) {
    if (!fits(anchor, j)) {
      anchor = j - 1;
      keys.push_back(key(clean[anchor]));
    }
  }
  keys.push_back(key(clean.back()));
  return keys;
}

bool IsTake(const Walk& walk) { return !walk.take.empty(); }

std::vector<WalkPoint> PathOfWalk(const Walk& walk, const WalkBlock& block) {
  if (!IsTake(walk)) return RoundedPath(block.from, walk.points, walk.curve);
  std::vector<WalkPoint> path;
  for (size_t i = 1; i < walk.take.size(); ++i) path.push_back(TakePlace(walk.take, block.from, block.from_heading, walk.take[i].place));
  return path;
}

const char* GaitName(Gait gait) { return gait == Gait::Run ? "run" : gait == Gait::Crouch ? "crouch" : "walk"; }

bool GaitFromName(std::string_view name, Gait* out) {
  Gait gait = Gait::Walk;
  if (name == "walk" || name == "walking") {
    gait = Gait::Walk;
  } else if (name == "run" || name == "running") {
    gait = Gait::Run;
  } else if (name == "crouch" || name == "crouching") {
    gait = Gait::Crouch;
  } else {
    return false;
  }
  if (out) *out = gait;
  return true;
}

Gait NextGait(Gait gait) {
  switch (gait) {
    case Gait::Walk: return Gait::Run;
    case Gait::Run: return Gait::Crouch;
    case Gait::Crouch: return Gait::Walk;
  }
  return Gait::Walk;
}

// The follower's request has no stance: a crouched walk is never the game's, only glided.
int GaitMoveSpeed(Gait gait) { return gait == Gait::Run ? 4 : 3; }

// W4, 2026-12-08: a made Friendlies Assault US on the navmesh, sent straight 5, 10 and 15 m with his AI
// order's speed set to the gait (walker.cpp) and an arrival radius of 0.1 m. Walk: cruise 2.16 m/s,
// 10 m in 4.93 s (5 m 2.4 s and 15 m 7.1 s at radius 0.5). Run: cruise 3.05 m/s, 10 m in 3.90 s (5 m
// 2.2 s, 15 m 5.5 s). He moves 0.1 m after 0.13 s walking and 0.20 s running; the rest of the time
// past L / v (0.30 s and 0.63 s) is split between gathering speed and coming to a stand.
GaitTable MeasuredGaits() {
  // The rifle's sneak forward takes him 5.2484 m in its 150 sixtieths (`stage travel <its path>`,
  // 2026-12-08), its diagonal as far: 2.10 m/s.
  constexpr float kCrouchSpeed = 5.2484f / 2.5f;
  GaitTable table;
  // Smooth cinematic start/stop ramps (S-curve velocity profile, DistanceAt / RunOf): gentler stopping
  // than the raw AI navmesh walker (0.2 s) so actors ease naturally to rest instead of stopping abruptly.
  table.walk = GaitTiming{2.16f, 0.1f, 0.35f, 0.70f};
  table.run = GaitTiming{3.06f, 0.17f, 0.55f, 0.90f};
  table.crouch = GaitTiming{kCrouchSpeed, 0.1f, 0.35f, 0.70f};
  return table;
}

float ClampedPace(float pace) {
  if (!std::isfinite(pace)) return 1.0f;
  return std::clamp(pace, kSlowestPace, kFastestPace);
}

GaitTiming PacedTiming(const GaitTiming& timing, float pace) {
  GaitTiming paced = timing;
  paced.speed = timing.speed * ClampedPace(pace);
  return paced;
}

std::vector<WalkPoint> RoundedPath(const WalkPoint& from, const std::vector<WalkPoint>& points, float curve) {
  const float c = std::isfinite(curve) ? std::clamp(curve, 0.0f, 1.0f) : 0.0f;
  if (!(c > 0.0f) || points.size() < 2) return points;
  // Each corner takes up to half of each of its OWN legs independently (so a short leg never chokes a long
  // neighbour into a sharp kink; at c == 1 adjacent legs meet at their midpoints with exact C1 tangent
  // continuity, forming a smooth non-uniform quadratic B-spline). Sampled every 5 degrees for silky arcs.
  constexpr double kPiece = 5.0 * kRadiansPerDegree;
  std::vector<WalkPoint> out;
  const auto push = [&](const WalkPoint& p) {
    if (!out.empty()) {
      const WalkPoint& last = out.back();
      if (Ground(last, p) < kSamePlace && std::fabs(static_cast<double>(last[1]) - p[1]) < kSamePlace) return;
    }
    out.push_back(p);
  };
  for (size_t i = 0; i + 1 < points.size(); ++i) {
    const WalkPoint& a = i == 0 ? from : points[i - 1];
    const WalkPoint& p = points[i];
    const WalkPoint& b = points[i + 1];
    const double la = Ground(a, p), lb = Ground(p, b);
    const double turn = la > kSamePlace && lb > kSamePlace
                            ? std::fabs(Wrapped(static_cast<double>(HeadingAlong(p, b)) - HeadingAlong(a, p)))
                            : 0.0;
    if (turn < 1.0 * kRadiansPerDegree) {
      push(p);
      continue;
    }
    const double cut_a = c * 0.5 * la;
    const double cut_b = c * 0.5 * lb;
    WalkPoint enter{}, leave{};
    for (int k = 0; k < 3; ++k) {
      enter[k] = static_cast<float>(p[k] + (static_cast<double>(a[k]) - p[k]) * cut_a / la);
      leave[k] = static_cast<float>(p[k] + (static_cast<double>(b[k]) - p[k]) * cut_b / lb);
    }
    // A quadratic curve from where the corner is cut, drawn towards the point, to where it rejoins.
    const int pieces = std::clamp(static_cast<int>(std::ceil(turn / kPiece)), 2, 32);
    for (int s = 0; s <= pieces; ++s) {
      const double t = static_cast<double>(s) / pieces;
      WalkPoint q{};
      for (int k = 0; k < 3; ++k) {
        q[k] = static_cast<float>((1 - t) * (1 - t) * enter[k] + 2 * (1 - t) * t * p[k] + t * t * leave[k]);
      }
      push(q);
    }
  }
  push(points.back());
  if (out.back() != points.back()) out.push_back(points.back());
  return out;
}

double PathLength(const WalkPoint& from, const std::vector<WalkPoint>& points) {
  double metres = 0;
  WalkPoint at = from;
  for (const WalkPoint& point : points) {
    metres += Ground(at, point);
    at = point;
  }
  return metres;
}

double WalkSeconds(double metres, const GaitTiming& timing) {
  if (!(metres > 0)) return 0;
  const Profile p = ProfileOf(metres, timing);
  return std::max(0.0, static_cast<double>(timing.delay)) + p.up + p.cruise + p.down;
}

namespace {

// A walk with gait keys, stepped: the metres gone at each step of kRunStep seconds, from his setting off
// to his coming to rest on the end of the path.
constexpr double kRunStep = 1.0 / 240.0;
constexpr double kGaitChange = 0.50;   // seconds to settle into the new speed

bool WalkRunChange(Gait from, Gait to) {
  return (from == Gait::Walk && to == Gait::Run) || (from == Gait::Run && to == Gait::Walk);
}
struct KeyedRun {
  std::vector<float> metres;   // index n: after n * kRunStep seconds
  double seconds = 0;
};

std::shared_ptr<const KeyedRun> RunOf(const Walk& walk, double metres, const GaitTable& gaits, int fps) {
  // A few of the last asked kept: a frame of the editor asks the same walk several times.
  struct Entry {
    std::string key;
    std::shared_ptr<const KeyedRun> run;
  };
  static thread_local std::vector<Entry> cache;
  char text[512];
  int n = std::snprintf(text, sizeof(text), "%.6f|%d|%.4f|%d|", metres, static_cast<int>(walk.gait), static_cast<double>(walk.pace), fps);
  for (const Gait g : {Gait::Walk, Gait::Run, Gait::Crouch}) {
    const GaitTiming& t = gaits[g];
    n += std::snprintf(text + n, sizeof(text) - static_cast<size_t>(n), "%.4f,%.4f,%.4f,%.4f|", static_cast<double>(t.speed),
                       static_cast<double>(t.delay), static_cast<double>(t.speed_up), static_cast<double>(t.slow_down));
  }
  std::string key(text);
  for (const GaitKey& k : walk.gait_keys) key += std::to_string(k.at) + ":" + std::to_string(static_cast<int>(k.gait)) + ",";
  for (const Entry& entry : cache) {
    if (entry.key == key) return entry.run;
  }
  auto run = std::make_shared<KeyedRun>();
  run->metres.push_back(0.0f);
  const double delay = std::max(0.0, static_cast<double>(gaits[walk.gait].delay));
  double t = 0, d = 0, v = 0;
  size_t next_key = 0;
  Gait previous = walk.gait;
  double ramp_start = -kGaitChange, ramp_speed = 0;
  // Smooth S-curve stop (3y^2 - 2y^3) once the remaining distance reaches the gait's stopping stretch.
  double brake_v = 0, brake_t = 0, brake_elapsed = 0;
  for (int steps = 0; steps < 240 * 900; ++steps) {
    t += kRunStep;
    if (t <= delay) {
      run->metres.push_back(0.0f);
      continue;
    }
    while (next_key < walk.gait_keys.size() && walk.gait_keys[next_key].at <= t * fps + 1e-7) ++next_key;
    const Gait gait = next_key ? walk.gait_keys[next_key - 1].gait : walk.gait;
    const GaitTiming timing = PacedTiming(gaits[gait], walk.pace);
    const double cruise = std::max(0.01, static_cast<double>(timing.speed));
    if (gait != previous) {
      // Retarget from the speed actually reached, including between close keys.
      // A key in the initial delay starts from rest on the normal launch profile.
      ramp_start = v > 0 && WalkRunChange(previous, gait) ? t : -kGaitChange;
      ramp_speed = v;
      previous = gait;
    }
    const double u = std::clamp((t - ramp_start) / kGaitChange, 0.0, 1.0);
    double speed = u < 1 ? ramp_speed + (cruise - ramp_speed) * u * u * (3.0 - 2.0 * u) : cruise;
    // Two explicit keys are the ends of the dissolve. A repeated key deliberately
    // marks its start. A single change without a leading key keeps the short ease.
    if (next_key && next_key < walk.gait_keys.size()) {
      const GaitKey& a = walk.gait_keys[next_key - 1];
      const GaitKey& b = walk.gait_keys[next_key];
      if (WalkRunChange(a.gait, b.gait) && b.at > a.at) {
        const double p = std::clamp((t * fps - a.at) / (b.at - a.at), 0.0, 1.0);
        const double target = PacedTiming(gaits[b.gait], walk.pace).speed;
        speed = cruise + (target - cruise) * p * p * (3.0 - 2.0 * p);
      }
    }
    const double up = timing.speed_up > 1e-6f ? speed / timing.speed_up : 1e9;
    const double down = timing.slow_down > 1e-6f ? speed / timing.slow_down : 1e9;
    const double stop = v * v / (2.0 * down);   // the way he needs to come to rest at this gait's rate
    if (brake_t == 0.0 && metres - d <= stop && v > 1e-6) {
      brake_v = v;
      brake_t = std::max(kRunStep, 2.0 * std::max(1e-9, metres - d) / brake_v);
      brake_elapsed = 0.0;
    }
    const double before = v;
    if (brake_t > 0.0) {
      brake_elapsed += kRunStep;
      const double y = std::clamp(1.0 - brake_elapsed / brake_t, 0.0, 1.0);
      v = brake_v * y * y * (3.0 - 2.0 * y);
    } else if (v < speed) {
      v = std::min(speed, v + up * kRunStep);
    } else if (v > speed) {
      v = std::max(speed, v - down * kRunStep);
    }
    d += (before + v) * 0.5 * kRunStep;
    if (d >= metres - 1e-9 || (brake_t > 0.0 && brake_elapsed >= brake_t)) {
      d = metres;
      run->metres.push_back(static_cast<float>(d));
      break;
    }
    run->metres.push_back(static_cast<float>(d));
  }
  run->seconds = static_cast<double>(run->metres.size() - 1) * kRunStep;
  if (cache.size() >= 8) cache.erase(cache.begin());
  cache.push_back(Entry{key, run});
  return run;
}

}  // namespace

Gait GaitAtSeconds(const Walk& walk, double seconds, int fps) {
  Gait gait = walk.gait;
  const double rate = static_cast<double>(std::max(1, fps));
  for (const GaitKey& key : walk.gait_keys) {
    if (static_cast<double>(key.at) / rate <= seconds + 1e-9) gait = key.gait;
  }
  return gait;
}

void SettleGaitKeys(std::vector<GaitKey>* keys) {
  if (!keys) return;
  for (GaitKey& key : *keys) key.at = std::max(1, key.at);
  std::stable_sort(keys->begin(), keys->end(), [](const GaitKey& a, const GaitKey& b) { return a.at < b.at; });
  std::vector<GaitKey> kept;
  for (const GaitKey& key : *keys) {
    if (!kept.empty() && kept.back().at == key.at) {
      kept.back() = key;   // the later says it
    } else {
      kept.push_back(key);
    }
  }
  *keys = std::move(kept);
}

double WalkSecondsOf(const Walk& walk, double metres, const GaitTable& gaits, int fps) {
  if (walk.gait_keys.empty()) return WalkSeconds(metres, PacedTiming(gaits[walk.gait], walk.pace));
  if (!(metres > 0)) return 0;
  return RunOf(walk, metres, gaits, fps)->seconds;
}

double DistanceAtOf(const Walk& walk, double seconds, double metres, const GaitTable& gaits, int fps) {
  if (walk.gait_keys.empty()) return DistanceAt(seconds, metres, PacedTiming(gaits[walk.gait], walk.pace));
  if (!(metres > 0) || !(seconds > 0)) return 0;
  const std::shared_ptr<const KeyedRun> run = RunOf(walk, metres, gaits, fps);
  if (seconds >= run->seconds) return metres;
  const double at = seconds / kRunStep;
  const size_t i = static_cast<size_t>(at);
  const double f = at - static_cast<double>(i);
  const double a = run->metres[i];
  const double b = i + 1 < run->metres.size() ? run->metres[i + 1] : metres;
  return std::clamp(a + (b - a) * f, 0.0, metres);
}

double DistanceAt(double seconds, double metres, const GaitTiming& timing) {
  if (!(metres > 0)) return 0;
  double s = seconds - std::max(0.0, static_cast<double>(timing.delay));
  if (!(s > 0)) return 0;
  const Profile p = ProfileOf(metres, timing);
  // Smooth S-curve velocity profile v(x) = peak * (3x^2 - 2x^3) -> d(x) = peak * T * (x^3 - 0.5 x^4).
  // Covers the exact same 0.5 * peak * T distance as linear ramping (so WalkSeconds is unchanged) with
  // zero jerk at start and stop.
  double d = 0;
  if (s < p.up) {
    const double x = s / p.up;
    d = p.peak * p.up * x * x * x * (1.0 - 0.5 * x);
  } else if ((s -= p.up) < p.cruise) {
    d = 0.5 * p.peak * p.up + p.peak * s;
  } else if ((s -= p.cruise) < p.down) {
    const double y = 1.0 - s / p.down;
    const double rem = p.peak * p.down * y * y * y * (1.0 - 0.5 * y);
    d = metres - rem;
  } else {
    d = metres;
  }
  return std::clamp(d, 0.0, metres);
}

OnPath AlongPath(const WalkPoint& from, const std::vector<WalkPoint>& points, double metres) {
  OnPath on;
  on.position = from;
  const std::vector<Leg> legs = Legs(from, points);
  if (legs.empty()) {
    on.position = EndOf(from, points);
    return on;
  }
  const double total = legs.back().begins + legs.back().length;
  const auto pos_at = [&](double s) -> WalkPoint {
    if (s < 0.0) {
      const double h = legs.front().heading;
      return {static_cast<float>(legs.front().a[0] - std::sin(h) * s), legs.front().a[1],
              static_cast<float>(legs.front().a[2] - std::cos(h) * s)};
    }
    if (s >= total) {
      const WalkPoint end = EndOf(from, points);
      if (s == total) return end;
      const double h = legs.back().heading;
      const double over = s - total;
      return {static_cast<float>(end[0] - std::sin(h) * over), end[1],
              static_cast<float>(end[2] - std::cos(h) * over)};
    }
    size_t idx = 0;
    while (idx + 1 < legs.size() && s >= legs[idx + 1].begins) ++idx;
    const Leg& lg = legs[idx];
    const double frac = std::clamp((s - lg.begins) / lg.length, 0.0, 1.0);
    return {static_cast<float>(lg.a[0] + (static_cast<double>(lg.b[0]) - lg.a[0]) * frac),
            static_cast<float>(lg.a[1] + (static_cast<double>(lg.b[1]) - lg.a[1]) * frac),
            static_cast<float>(lg.a[2] + (static_cast<double>(lg.b[2]) - lg.a[2]) * frac)};
  };
  const double m = std::clamp(metres, 0.0, total);
  on.position = pos_at(m);
  if (metres >= total) on.position = EndOf(from, points);
  // Smooth chord-window heading across the path (matching drive_plan.cpp ChordHeading): eliminates sudden
  // heading snaps when short curved segments or uneven legs meet.
  constexpr double kWalkChordHalf = 0.6;
  const WalkPoint back = pos_at(m - kWalkChordHalf);
  const WalkPoint front = pos_at(m + kWalkChordHalf);
  double heading = legs.back().heading;
  if (Ground(back, front) > 1e-4) {
    heading = HeadingAlong(back, front);
  } else {
    size_t idx = 0;
    while (idx + 1 < legs.size() && m >= legs[idx + 1].begins) ++idx;
    heading = legs[idx].heading;
  }
  on.heading = static_cast<float>(Wrapped(heading));
  return on;
}

std::vector<WalkPoint> PointsAhead(const WalkPoint& from, const std::vector<WalkPoint>& points, double metres) {
  std::vector<WalkPoint> ahead;
  double along = 0;
  WalkPoint at = from;
  for (const WalkPoint& point : points) {
    along += Ground(at, point);
    at = point;
    if (along > metres + kReached) ahead.push_back(point);
  }
  return ahead;
}

std::vector<WalkBlock> WalkBlocks(const std::vector<Walk>& walks, const WalkPoint& mark, float heading, int fps,
                                  const GaitTable& gaits) {
  std::vector<WalkBlock> blocks;
  blocks.reserve(walks.size());
  const int rate = std::max(1, fps);
  WalkPoint at = mark;
  float facing = heading;
  for (const Walk& walk : walks) {
    WalkBlock block;
    block.start = walk.start;
    block.from = at;
    block.from_heading = facing;
    if (IsTake(walk)) {
      block.seconds = TakeSeconds(walk.take);
      block.metres = TakeMetres(walk.take, block.seconds);
      block.frames = std::max(1, static_cast<int>(std::ceil(block.seconds * rate - 1e-9)));
      blocks.push_back(block);
      const OnPath end = TakeAt(walk.take, at, facing, block.seconds);
      at = end.position;
      facing = end.heading;
      continue;
    }
    const std::vector<WalkPoint> path = RoundedPath(at, walk.points, walk.curve);
    block.metres = PathLength(at, path);
    block.seconds = WalkSecondsOf(walk, block.metres, gaits, rate);
    block.frames = std::max(1, static_cast<int>(std::ceil(block.seconds * rate - 1e-9)));
    blocks.push_back(block);
    if (block.metres > kSamePlace) facing = AlongPath(at, path, block.metres).heading;
    at = EndOf(at, walk.points);
  }
  return blocks;
}

int WalkAt(const std::vector<WalkBlock>& blocks, double time) {
  for (size_t i = 0; i < blocks.size(); ++i) {
    if (time >= blocks[i].start && time < static_cast<double>(blocks[i].start) + blocks[i].frames) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

Stand StandAt(const std::vector<Walk>& walks, const WalkPoint& mark, float heading, double time, int fps,
              const GaitTable& gaits) {
  Stand stand;
  stand.position = mark;
  stand.heading = heading;
  const std::vector<WalkBlock> blocks = WalkBlocks(walks, mark, heading, fps, gaits);
  const int rate = std::max(1, fps);
  for (size_t i = 0; i < blocks.size(); ++i) {
    const WalkBlock& block = blocks[i];
    if (time < block.start) break;
    const Walk& walk = walks[i];
    if (time < static_cast<double>(block.start) + block.frames && IsTake(walk)) {
      stand.walk = static_cast<int>(i);
      stand.seconds = (time - block.start) / rate;
      stand.metres = TakeMetres(walk.take, stand.seconds);
      const OnPath on = TakeAt(walk.take, block.from, block.from_heading, stand.seconds);
      stand.position = on.position;
      stand.heading = on.heading;
      return stand;
    }
    if (time < static_cast<double>(block.start) + block.frames) {
      stand.walk = static_cast<int>(i);
      stand.seconds = (time - block.start) / rate;
      stand.metres = DistanceAtOf(walk, stand.seconds, block.metres, gaits, rate);
      const OnPath on = AlongPath(block.from, RoundedPath(block.from, walk.points, walk.curve), stand.metres);
      stand.position = on.position;
      stand.heading = on.heading;
      if (block.metres > kSamePlace) {
        // He turns smoothly into his way over the first steps, from the way he faced (no snap as he sets off).
        const double u = std::min(1.0, stand.metres / kCornerTurn);
        const double f = u * u * (3.0 - 2.0 * u);
        const double turn = Wrapped(static_cast<double>(on.heading) - block.from_heading);
        stand.heading = static_cast<float>(Wrapped(block.from_heading + turn * f));
      } else {
        stand.heading = block.from_heading;
      }
      return stand;
    }
    // Past it: where it left him, facing the way he went.
    if (i + 1 < blocks.size()) {
      stand.position = blocks[i + 1].from;
      stand.heading = blocks[i + 1].from_heading;
    } else if (IsTake(walk)) {
      const OnPath end = TakeAt(walk.take, block.from, block.from_heading, block.seconds);
      stand.position = end.position;
      stand.heading = end.heading;
    } else {
      stand.position = EndOf(block.from, walk.points);
      stand.heading = block.metres > kSamePlace
                          ? AlongPath(block.from, RoundedPath(block.from, walk.points, walk.curve), block.metres).heading
                          : block.from_heading;
    }
  }
  return stand;
}

void SettleWalks(std::vector<Walk>* walks, const WalkPoint& mark, float heading, int fps, const GaitTable& gaits) {
  if (!walks) return;
  std::stable_sort(walks->begin(), walks->end(), [](const Walk& a, const Walk& b) { return a.start < b.start; });
  const std::vector<WalkBlock> blocks = WalkBlocks(*walks, mark, heading, fps, gaits);
  int free_from = 0;
  for (size_t i = 0; i < walks->size(); ++i) {
    Walk& walk = (*walks)[i];
    walk.start = std::max(walk.start, free_from);
    free_from = walk.start + blocks[i].frames;
  }
}

int PlaceWalk(std::vector<Walk>* walks, Walk walk, const WalkPoint& mark, float heading, int fps, const GaitTable& gaits) {
  if (!walks) return -1;
  SettleWalks(walks, mark, heading, fps, gaits);
  const auto at = std::upper_bound(walks->begin(), walks->end(), walk.start,
                                   [](int start, const Walk& w) { return start < w.start; });
  const int index = static_cast<int>(at - walks->begin());
  walks->insert(at, std::move(walk));
  SettleWalks(walks, mark, heading, fps, gaits);
  return index;
}

WalkPoint MarkOf(const Item& item) { return {item.position[0], item.position[1], item.position[2]}; }

float MarkHeading(const Item& item) { return item.heading * 3.14159265f / 180.0f; }

std::vector<WalkBlock> WalkBlocksOf(const Item& item, int fps, const GaitTable& gaits) {
  return WalkBlocks(item.walks, MarkOf(item), MarkHeading(item), fps, gaits);
}

Stand StandOf(const Item& item, double time, int fps, const GaitTable& gaits) {
  return StandAt(item.walks, MarkOf(item), MarkHeading(item), time, fps, gaits);
}

int WalksEnd(const std::vector<WalkBlock>& blocks) {
  int end = 0;
  for (const WalkBlock& block : blocks) end = std::max(end, block.start + block.frames);
  return end;
}

WalkPick WalkPointAt(const std::vector<Walk>& walks, const CameraView& view, float aspect, float u, float v, float reach) {
  WalkPick best;
  float nearest = reach;
  for (size_t w = 0; w < walks.size(); ++w) {
    for (size_t p = 0; p < walks[w].points.size(); ++p) {
      float pu = 0, pv = 0;
      if (!PictureOf(view, aspect, walks[w].points[p].data(), &pu, &pv)) continue;
      // Measured in the picture's height both ways, so a circle around the point is a circle.
      const float apart = std::hypot((u - pu) * aspect, v - pv);
      if (apart <= nearest) {
        nearest = apart;
        best.walk = static_cast<int>(w);
        best.point = static_cast<int>(p);
      }
    }
  }
  return best;
}

// --- the game walking him ---

std::vector<WalkOrder> WalkFollower::Tick(const Shot& shot, double time, int fps, bool game_walks,
                                          const SoldierOf& soldier_of, const GaitTable& gaits) {
  std::vector<WalkOrder> orders;
  const int rate = std::max(1, fps);
  const bool jumped = ticked_ && std::fabs(time - time_) > kJump * rate;
  time_ = time;
  ticked_ = true;
  const auto halt = [&](int item, const Going& going) {
    WalkOrder order;
    order.item = item;
    order.soldier = going.soldier;
    order.what = WalkOrder::What::Halt;
    order.walk = going.walk;
    orders.push_back(order);
  };
  std::set<int> seen;
  for (const Item& item : shot.items) {
    if (item.kind != ItemKind::Actor) continue;
    seen.insert(item.id);
    auto going = going_.find(item.id);
    const uint64_t soldier = item.marked && !item.walks.empty() && soldier_of ? soldier_of(item.id) : 0;
    if (going != going_.end() && (!game_walks || !soldier || going->second.soldier != soldier)) {
      halt(item.id, going->second);
      going_.erase(going);
      going = going_.end();
    }
    if (!game_walks || !soldier) continue;
    const WalkPoint mark{item.position[0], item.position[1], item.position[2]};
    const float heading = static_cast<float>(item.heading * kRadiansPerDegree);
    const std::vector<WalkBlock> blocks = WalkBlocks(item.walks, mark, heading, rate, gaits);
    const int w = WalkAt(blocks, time);
    if (going != going_.end()) {
      const Going& now = going->second;
      if (w == now.walk && !jumped) continue;
      if (w < 0) {
        // He may still be arriving a moment after the walk's end.
        if (time >= now.end && time < now.end + kArriving * rate) continue;
        halt(item.id, now);
        going_.erase(going);
        continue;
      }
    }
    if (w < 0) continue;
    const Walk& walk = item.walks[static_cast<size_t>(w)];
    const Stand stand = StandAt(item.walks, mark, heading, time, rate, gaits);
    const WalkPoint& from = blocks[static_cast<size_t>(w)].from;
    std::vector<WalkPoint> ahead = PointsAhead(from, RoundedPath(from, walk.points, walk.curve), stand.metres);
    if (ahead.empty()) continue;   // nothing left to walk: the keeper stands him at its end
    WalkOrder order;
    order.item = item.id;
    order.soldier = soldier;
    order.what = WalkOrder::What::Go;
    order.walk = w;
    order.gait = walk.gait;
    order.pace = ClampedPace(walk.pace);
    order.points = std::move(ahead);
    order.from = stand.position;
    order.heading = stand.heading;
    orders.push_back(std::move(order));
    going_[item.id] = Going{soldier, w, blocks[static_cast<size_t>(w)].start + blocks[static_cast<size_t>(w)].frames};
  }
  // Actors gone from the shot are let go.
  for (auto going = going_.begin(); going != going_.end();) {
    if (seen.count(going->first)) {
      ++going;
      continue;
    }
    halt(going->first, going->second);
    going = going_.erase(going);
  }
  return orders;
}

std::vector<WalkOrder> WalkFollower::Leave() {
  std::vector<WalkOrder> orders;
  for (const auto& [item, going] : going_) {
    WalkOrder order;
    order.item = item;
    order.soldier = going.soldier;
    order.what = WalkOrder::What::Halt;
    order.walk = going.walk;
    orders.push_back(order);
  }
  going_.clear();
  ticked_ = false;
  return orders;
}

bool WalkFollower::Walking(int item) const {
  const auto going = going_.find(item);
  return going != going_.end() && !going->second.refused;
}

void WalkFollower::Refuse(int item) {
  const auto going = going_.find(item);
  if (going != going_.end()) going->second.refused = true;
}

int WalkFollower::GaveUp(int item) const {
  const auto going = going_.find(item);
  return going != going_.end() && going->second.refused ? going->second.walk : -1;
}

// --- his legs along a walk he is glided along ---

StrideCycles GameStrideCycles() {
  const std::string loco = "Animations/Glacier/Assets/3P/Common/";
  StrideCycles cycles;
  for (const char* body : {"Rifle", "Sniper", "Unarmed"}) {
    cycles.walk.push_back(loco + body + "/Loco/C_3P_" + body + "_Stand_Walk_Fwd_01");
    cycles.run.push_back(loco + body + "/Loco/C_3P_" + body + "_Stand_Run_Fwd_01");
  }
  for (const char* body : {"Rifle", "Sniper", "Unarmed"}) {
    for (const char* aside : {"FwdRight", "FwdLeft"}) {
      cycles.walk.push_back(loco + body + "/Loco/C_3P_" + body + "_Stand_Walk_" + aside + "_01");
      cycles.run.push_back(loco + body + "/Loco/C_3P_" + body + "_Stand_Run_" + aside + "_01");
    }
  }
  // Crouched: no crouched walk exists; the sneak forward is the nearest (`anim list crouch sneak`,
  // 2026-12-08: the rifle's sneak, 150 sixtieths a cycle). Only cycles at its speed: the slow sneak
  // (1.05 m/s) would slide his feet at the gait's.
  cycles.crouch.push_back(loco + "Rifle/Loco/C_3P_Rifle_Crouch_Sneak_Fwd_01");
  cycles.crouch.push_back(loco + "Rifle/Loco/C_3P_Rifle_Crouch_Sneak_FwdRight_01");
  cycles.fast_walk.push_back("Animations/Glacier/Assets/Campaign/AI/Loco/Sniper/AI_3P_SP_Alert_Sniper_Stand_FastWalk_Fwd");
  cycles.stance.push_back({"Animations/Glacier/Assets/Campaign/AI/Loco/Rifle/AI_3P_SP_Alert_Rifle_Stand_to_Crouch_01", true});
  for (const char* body : {"Rifle", "Sniper", "LMG", "Unarmed"}) {
    cycles.stance.push_back({loco + body + "/Loco/T_3P_" + body + "_CrouchToStand_01", false});
  }
  return cycles;
}

Strides ChooseStrides(const StrideCycles& cycles, const std::function<bool(const std::string& path)>& loaded,
                      const Strides& before) {
  const auto choose = [&](const std::vector<std::string>& paths, const std::string& had) {
    if (!loaded) return std::string();
    // The one chosen before, while it is still in memory: a new one mid-walk is a blend mid-step.
    if (!had.empty() && std::find(paths.begin(), paths.end(), had) != paths.end() && loaded(had)) return had;
    for (const std::string& path : paths) {
      if (loaded(path)) return path;
    }
    return std::string();
  };
  Strides strides;
  strides.walk = choose(cycles.walk, before.walk);
  strides.run = choose(cycles.run, before.run);
  strides.fast_walk = choose(cycles.fast_walk, before.fast_walk);
  strides.crouch = choose(cycles.crouch, before.crouch);
  if (loaded) {
    for (const StanceTransition& motion : cycles.stance) {
      if (!loaded(motion.path)) continue;
      if (strides.stance.path.empty() || motion.path == before.stance.path) strides.stance = motion;
    }
  }
  return strides;
}

Shot WithStrides(const Shot& shot, int fps, const GaitTable& gaits, const Strides& strides, const GlidedWalk& glided,
                 double time) {
  Shot seen = shot;
  const double rate = static_cast<double>(std::max(1, fps));
  for (Item& item : seen.items) {
    if (item.kind != ItemKind::Actor || item.walks.empty()) continue;
    const std::vector<WalkBlock> blocks = WalkBlocksOf(item, fps, gaits);
    for (size_t w = 0; w < blocks.size() && w < item.walks.size(); ++w) {
      const Walk& walk = item.walks[w];
      if (IsTake(walk)) {
        // A take's legs: a stride for each stretch he walked or ran, locked to the ground covered in it.
        if (glided && !glided(item.id, static_cast<int>(w))) continue;
        const WalkBlock& block = blocks[w];
        const double now = (time - static_cast<double>(block.start)) / rate;
        for (const Stretch& stretch : StretchesOf(walk.take, gaits)) {
          if (stretch.kind == 0) continue;
          const Gait gait = stretch.kind == 2 ? Gait::Run : Gait::Walk;
          const std::string& cycle = strides[gait];
          const double speed = static_cast<double>(gaits[gait].speed);
          if (cycle.empty() || !(speed > 0)) continue;
          const int first = block.start + static_cast<int>(std::floor(stretch.from * rate + 1e-9));
          const int last = block.start + static_cast<int>(std::ceil(stretch.to * rate - 1e-9));
          const double before = TakeMetres(walk.take, stretch.from);
          const double metres = TakeMetres(walk.take, stretch.to) - before;
          Clip stride;
          stride.start = first;
          stride.length = std::max(1, last - first);
          stride.label = cycle;
          stride.rate = ClampedPace(static_cast<float>(metres / std::max(1e-6, stretch.to - stretch.from) / speed));
          const double covered = TakeMetres(walk.take, std::clamp(now, stretch.from, stretch.to)) - before;
          stride.moment = std::max(0.0, covered) / speed * 60.0;
          item.clips.push_back(std::move(stride));
        }
        continue;
      }
      if (!walk.gait_keys.empty()) {
        // Gait keys: a stride for each stretch, in its gait's cycle, the moment locked to the ground covered in it.
        if (glided && !glided(item.id, static_cast<int>(w))) continue;
        const WalkBlock& block = blocks[w];
        const double now = std::clamp((time - static_cast<double>(block.start)) / rate, 0.0, std::max(0.0, block.seconds));
        std::vector<double> edges = {0.0};
        std::vector<Gait> gaits_at = {walk.gait};
        std::vector<bool> bridge = {false};
        Gait current = walk.gait;
        int prior = -1;
        for (const GaitKey& key : walk.gait_keys) {
          const int start = prior;
          prior = key.at;
          const double at = static_cast<double>(key.at) / rate;
          // A repeated gait stays editable, but mustn't cut a stance change or restart a step.
          if (key.gait == current || at <= edges.back() + 1e-9 || at >= block.seconds - 1e-9) continue;
          // Use the intermediate moving pose *between* the keys. Sampling all
          // three cycles by distance keeps foot phase continuous on reverse seeks.
          double change = at;
          if (start >= 0 && key.at - start >= 3 && WalkRunChange(current, key.gait)) {
            const int span = key.at - start;
            if (strides.fast_walk_length > 0 && !strides.fast_walk.empty()) {
              edges.push_back((start + span / 3) / rate);
              gaits_at.push_back(current);
              bridge.push_back(true);
              change = (key.at - span / 3) / rate;
            } else {
              change = (start + span / 2) / rate;
            }
          }
          edges.push_back(change);
          gaits_at.push_back(key.gait);
          bridge.push_back(false);
          current = key.gait;
        }
        edges.push_back(block.seconds);
        // The share of a step he has reached when a stretch begins, carried into the next cycle so that a
        // change of gait keeps his feet where they were in their stride (both cycles' lengths known).
        double carried = 0.0;
        for (size_t s = 0; s + 1 < edges.size(); ++s) {
          const Gait gait = gaits_at[s];
          const std::string& cycle = bridge[s] ? strides.fast_walk : strides[gait];
          const double speed = bridge[s] ? 0.5 * (gaits.walk.speed + gaits.run.speed) : gaits[gait].speed;
          if (cycle.empty() || !(speed > 0)) continue;
          int first = block.start + static_cast<int>(std::floor(edges[s] * rate + 1e-9));
          const int last = s + 2 == edges.size() ? block.start + block.frames
                                                  : block.start + static_cast<int>(std::floor(edges[s + 1] * rate + 1e-9));
          const Gait previous = s > 0 ? gaits_at[s - 1] : gait;
          const bool from_bridge = s > 0 && bridge[s - 1];
          const bool lowers = previous == Gait::Walk && gait == Gait::Crouch;
          const bool rises = previous == Gait::Crouch && gait == Gait::Walk;
          if ((lowers || rises) && !strides[previous].empty() && !strides.stance.path.empty() &&
              strides.stance_length > 0 && last - first > 1) {
            // Pose the stance change by film time, with room for the new cycle before the next key.
            // The route and the cycle phase continue to use the full distance covered by this stretch.
            constexpr double kStanceSeconds = 0.60;
            const int frames = std::clamp(static_cast<int>(std::lround(kStanceSeconds * rate)), 1, last - first - 1);
            const double progress = std::clamp((time - first) / frames, 0.0, 1.0);
            Clip transition;
            transition.start = first;
            transition.length = frames;
            transition.label = strides.stance.path;
            transition.moment = (strides.stance.lowers == lowers ? progress : 1.0 - progress) * strides.stance_length;
            item.clips.push_back(std::move(transition));
            first += frames;
          }
          Clip stride;
          stride.start = first;
          stride.length = std::max(1, last - first);
          stride.label = cycle;
          stride.rate = ClampedPace(walk.pace);
          const double before = DistanceAtOf(walk, edges[s], block.metres, gaits, fps);
          const double covered = DistanceAtOf(walk, std::clamp(now, edges[s], edges[s + 1]), block.metres, gaits, fps) - before;
          const double whole = DistanceAtOf(walk, edges[s + 1], block.metres, gaits, fps) - before;
          const int length = bridge[s] ? strides.fast_walk_length : strides.LengthOf(gait);
          const double offset = length > 0 ? carried * length : 0.0;
          // The intermediate clip is shorter than either neighbouring step.
          // Its nominal speed made both the incoming and the fading feet
          // lurch at the handoffs. Integrate a smooth change in cycles per
          // metre, with the actual walk/run cadence at either end. Evaluate
          // from distance so fractional seeks and reverse travel agree.
          const auto moment_at = [&](double metres) {
            const double d = std::max(0.0, metres);
            if (bridge[s] && whole > 1e-6) {
              const Gait next = gaits_at[s + 1];
              const double a = static_cast<double>(gaits[previous].speed) * strides.LengthOf(previous);
              const double b = static_cast<double>(gaits[next].speed) * strides.LengthOf(next);
              if (a > 0 && b > 0) {
                const double u = std::clamp(d / whole, 0.0, 1.0);
                const double weight = u * u * (1.0 - 0.5 * u);
                return offset + d * 60.0 * length * ((1.0 - weight) / a + weight / b);
              }
            }
            return offset + d / speed * 60.0;
          };
          stride.moment = moment_at(covered);
          if (bridge[s]) stride.moment = std::fmod(stride.moment, static_cast<double>(length));
          // Keep the outgoing legs moving through the game's state blend. Sampling by
          // distance also holds both legs still on pause and works at fractional frames.
          if ((bridge[s] || WalkRunChange(previous, gait)) && length > 0 && strides.LengthOf(previous) > 0 &&
              !strides[previous].empty() && now >= edges[s] && now < edges[s + 1] && now < edges[s] + kGaitChange) {
            stride.fade.cue = from_bridge ? strides.fast_walk : strides[previous];
            stride.fade.phase = std::fmod(stride.moment, static_cast<double>(length)) / length;
          }
          // Where this stretch leaves his step, for the next.
          const double end_moment = moment_at(whole);
          carried = length > 0 ? std::fmod(end_moment, static_cast<double>(length)) / length : 0.0;
          item.clips.push_back(std::move(stride));
        }
        continue;
      }
      const std::string& cycle = strides[walk.gait];
      if (cycle.empty() || (glided && !glided(item.id, static_cast<int>(w)))) continue;
      const WalkBlock& block = blocks[w];
      Clip stride;
      stride.start = block.start;
      stride.length = std::max(1, block.frames);
      stride.label = cycle;
      stride.rate = ClampedPace(walk.pace);   // his legs keep to a gentler pace
      // Locked to the ground he has covered by `time`: the game's walk plays its cycle at its own
      // rate at the gait's own speed, so a metre is the same share of the cycle at any pace, and the
      // stride stands still where he does (before the walk, the cycle's first moment; after it, the
      // moment it ends on).
      const double seconds = std::clamp((time - static_cast<double>(block.start)) / rate, 0.0, std::max(0.0, block.seconds));
      const double metres = DistanceAt(seconds, block.metres, PacedTiming(gaits[walk.gait], walk.pace));
      const double speed = static_cast<double>(gaits[walk.gait].speed);
      stride.moment = speed > 0.0 ? std::max(0.0, metres) / speed * 60.0 : -1.0;
      item.clips.push_back(std::move(stride));
    }
  }
  return seen;
}

}  // namespace bf6d
