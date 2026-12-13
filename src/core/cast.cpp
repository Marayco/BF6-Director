#include "core/cast.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

#include "core/fly_camera.h"

namespace bf6d {
namespace {

constexpr float kChest = 1.2f;            // metres above the feet: the middle of a soldier
constexpr float kNearest = 0.1f;          // metres in front of the camera: anything closer is not seen
constexpr float kOneDegree = 0.01745329252f;
constexpr float kHalf = 0.00872664626f;   // radians in half a degree of field of view

float Dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

}  // namespace

bool WantDrawn(const Cast& cast, Role role, bool actor_hidden) {
  switch (role) {
    case Role::Actor:
      return !actor_hidden;
    case Role::Own:
      return !cast.own_hidden;
    case Role::Level:
    default:
      return !cast.level_hidden;
  }
}

CastWrite CastFor(bool want, bool drawn, bool hid) {
  if (want == drawn) return CastWrite::None;
  if (!want) return CastWrite::Hide;
  return hid ? CastWrite::Draw : CastWrite::None;
}

ShowingAgain ShowAgain(const std::vector<uint64_t>& hidden, const std::vector<uint64_t>& listed, bool whole,
                       const std::vector<uint64_t>& stay) {
  const auto holds = [](const std::vector<uint64_t>& list, uint64_t one) {
    return std::find(list.begin(), list.end(), one) != list.end();
  };
  ShowingAgain out;
  for (const uint64_t one : hidden) {
    const bool found = holds(listed, one);
    if (found && !holds(stay, one)) {
      out.draw.push_back(one);
    } else if (!ForgetHidden(found, whole)) {
      out.kept.push_back(one);   // stays hidden, or a cut look did not reach him: draw him later
    }
  }
  return out;
}

bool ForgetHidden(bool found, bool whole) { return !found && whole; }

std::vector<uint64_t> KeptFromAClear(const std::vector<uint64_t>& leased, const std::vector<uint64_t>& carried,
                                     uint64_t booth, const std::vector<uint64_t>& looked) {
  std::vector<uint64_t> keep;
  const auto add = [&](uint64_t one) {
    if (one != 0 && std::find(keep.begin(), keep.end(), one) == keep.end()) keep.push_back(one);
  };
  for (const uint64_t one : leased) add(one);
  for (const uint64_t one : carried) add(one);
  add(booth);
  for (const uint64_t one : looked) add(one);
  return keep;
}

uint64_t SoldierInTheMiddle(const CameraView& view, float aspect, const std::vector<Candidate>& soldiers) {
  // The view's axes, as the fly camera has them (core/fly_camera.h): it looks along -back.
  const float sy = std::sin(view.yaw), cy = std::cos(view.yaw);
  const float sp = std::sin(view.pitch), cp = std::cos(view.pitch);
  const float back[3] = {sy * cp, -sp, cy * cp};
  const float right[3] = {cy, 0.0f, -sy};
  const float up[3] = {back[1] * right[2] - back[2] * right[1], back[2] * right[0] - back[0] * right[2],
                       back[0] * right[1] - back[1] * right[0]};
  const float fov = view.fov > 1.0f && view.fov < 179.0f ? view.fov : 55.0f;
  const float tall = std::tan(fov * kHalf);
  const float wide = tall * (aspect > 0.0f ? aspect : 1.0f);

  struct Seen {
    uint64_t id;
    float angle;
    float distance;
  };
  std::vector<Seen> seen;
  for (const Candidate& soldier : soldiers) {
    const float to[3] = {soldier.position[0] - view.position[0], soldier.position[1] + kChest - view.position[1],
                         soldier.position[2] - view.position[2]};
    const float depth = -Dot(to, back);
    if (!(depth > kNearest)) continue;
    const float across = Dot(to, right);
    const float above = Dot(to, up);
    if (std::fabs(across) > wide * depth || std::fabs(above) > tall * depth) continue;
    const float distance = std::sqrt(Dot(to, to));
    seen.push_back({soldier.id, std::acos(std::fmin(1.0f, depth / distance)), distance});
  }
  if (seen.empty()) return 0;
  float least = seen.front().angle;
  for (const Seen& one : seen) least = std::fmin(least, one.angle);
  const Seen* chosen = nullptr;
  for (const Seen& one : seen) {
    if (one.angle > least + kOneDegree) continue;
    if (!chosen || one.distance < chosen->distance) chosen = &one;
  }
  return chosen ? chosen->id : 0;
}

namespace {

constexpr float kHeight = 1.8f;      // metres from a soldier's feet to the top of his head
constexpr float kHalfWidth = 0.3f;   // metres either side of his middle

struct Axes {
  float right[3];
  float up[3];
  float back[3];
  float tall;   // tan of half the field of view
};

// The view's axes with its roll, as the engine's matrix has them (core/fly_camera.h).
Axes AxesOf(const CameraView& view) {
  FlyPose pose;
  pose.yaw = view.yaw;
  pose.pitch = view.pitch;
  pose.roll = view.roll;
  float m[16];
  WriteFlyMatrix(pose, m);
  Axes axes;
  for (int i = 0; i < 3; ++i) {
    axes.right[i] = m[i];
    axes.up[i] = m[4 + i];
    axes.back[i] = m[8 + i];
  }
  const float fov = view.fov > 1.0f && view.fov < 179.0f ? view.fov : 55.0f;
  axes.tall = std::tan(fov * kHalf);
  return axes;
}

float Wide(float aspect) { return aspect > 0.0f ? aspect : 1.0f; }

// The point in the picture, in units of the picture's height from its top left (x across, y
// down), and how far in front of the camera it is.
bool Project(const CameraView& view, const Axes& axes, float aspect, const float world[3], float* x, float* y,
             float* depth) {
  const float to[3] = {world[0] - view.position[0], world[1] - view.position[1], world[2] - view.position[2]};
  const float d = -Dot(to, axes.back);
  if (!(d > kNearest)) return false;
  const float across = Dot(to, axes.right) / (d * axes.tall);   // -1..1 over the height
  const float above = Dot(to, axes.up) / (d * axes.tall);
  *x = (across + Wide(aspect)) * 0.5f;
  *y = (1.0f - above) * 0.5f;
  *depth = d;
  return true;
}

}  // namespace

bool PictureSegment(const CameraView& view, float aspect, const float a[3], const float b[3], float uv[4]) {
  const Axes axes = AxesOf(view);
  // Homogeneous coordinates with the origin at the centre of the image.
  double p[2][3];
  for (int i = 0; i < 2; ++i) {
    const float* v = i ? b : a;
    const float to[3] = {v[0] - view.position[0], v[1] - view.position[1], v[2] - view.position[2]};
    p[i][0] = Dot(to, axes.right) / (axes.tall * Wide(aspect));
    p[i][1] = -Dot(to, axes.up) / axes.tall;
    p[i][2] = -Dot(to, axes.back);
  }
  double lo = 0, hi = 1;
  const auto cut = [&](double x, double y) {
    if (x < 0 && y < 0) return false;
    if (x < 0) lo = std::max(lo, x / (x - y));
    if (y < 0) hi = std::min(hi, x / (x - y));
    return lo <= hi;
  };
  if (!cut(p[0][2] - kNearest, p[1][2] - kNearest)) return false;
  for (int axis = 0; axis < 2; ++axis) {
    for (int sign : {-1, 1}) {
      if (!cut(p[0][2] + sign * p[0][axis], p[1][2] + sign * p[1][axis])) return false;
    }
  }
  for (int i = 0; i < 2; ++i) {
    const double f = i ? hi : lo;
    const auto at = [&](int j) { return p[0][j] + (p[1][j] - p[0][j]) * f; };
    for (int axis = 0; axis < 2; ++axis) {
      const double n = 0.5 + 0.5 * at(axis) / at(2);
      if (!std::isfinite(n)) return false;
      uv[2 * i + axis] = static_cast<float>(n);
    }
  }
  return true;
}

bool PictureOf(const CameraView& view, float aspect, const float world[3], float* u, float* v) {
  const Axes axes = AxesOf(view);
  float x = 0, y = 0, depth = 0;
  if (!Project(view, axes, aspect, world, &x, &y, &depth)) return false;
  *u = x / Wide(aspect);
  *v = y;
  return true;
}

bool GroundAt(const CameraView& view, float aspect, float u, float v, float height, float farthest, float out[3]) {
  const Axes axes = AxesOf(view);
  const float across = (u * 2.0f - 1.0f) * axes.tall * Wide(aspect);
  const float above = (1.0f - v * 2.0f) * axes.tall;
  float direction[3];
  for (int i = 0; i < 3; ++i) direction[i] = -axes.back[i] + axes.right[i] * across + axes.up[i] * above;
  if (std::fabs(direction[1]) < 1e-6f) return false;
  const float t = (height - view.position[1]) / direction[1];
  if (!(t > 0.0f)) return false;
  if (t * std::sqrt(Dot(direction, direction)) > farthest) return false;
  for (int i = 0; i < 3; ++i) out[i] = view.position[i] + direction[i] * t;
  out[1] = height;
  return true;
}

void RayThrough(const CameraView& view, float aspect, float u, float v, float origin[3], float direction[3]) {
  const Axes axes = AxesOf(view);
  const float across = (u * 2.0f - 1.0f) * axes.tall * Wide(aspect);
  const float above = (1.0f - v * 2.0f) * axes.tall;
  for (int i = 0; i < 3; ++i) {
    origin[i] = view.position[i];
    direction[i] = -axes.back[i] + axes.right[i] * across + axes.up[i] * above;
  }
  const float length = std::sqrt(Dot(direction, direction));
  for (int i = 0; i < 3; ++i) direction[i] /= length;
}

bool RingInPicture(const CameraView& view, float aspect, const float centre[3], float radius, int count, float* uv) {
  const Axes axes = AxesOf(view);
  for (int i = 0; i < count; ++i) {
    const float angle = 6.28318531f * static_cast<float>(i) / static_cast<float>(count);
    const float world[3] = {centre[0] + std::cos(angle) * radius, centre[1], centre[2] + std::sin(angle) * radius};
    float x = 0, y = 0, depth = 0;
    if (!Project(view, axes, aspect, world, &x, &y, &depth)) return false;
    uv[2 * i] = x / Wide(aspect);
    uv[2 * i + 1] = y;
  }
  return true;
}

bool FigureInPicture(const CameraView& view, float aspect, const float feet[3], Figure* out) {
  // A standing soldier's outline, metres across and up from between his feet: up one side to the
  // shoulder, across the neck, down the other, and the gap between his legs.
  static constexpr float kOutline[][2] = {
      {-0.21f, 0.0f},  {-0.19f, 0.5f}, {-0.20f, 0.95f}, {-0.28f, 1.40f}, {-0.20f, 1.50f}, {-0.08f, 1.53f},
      {0.08f, 1.53f},  {0.20f, 1.50f}, {0.28f, 1.40f},  {0.20f, 0.95f},  {0.19f, 0.5f},   {0.21f, 0.0f},
      {0.04f, 0.0f},   {0.0f, 0.82f},  {-0.04f, 0.0f}};
  constexpr float kHeadAt = 1.67f, kHeadRadius = 0.13f;   // the top of his head 1.8 m up
  const Axes axes = AxesOf(view);
  // Flat towards the camera: across is level and square to the line from the camera to him.
  float across[3] = {feet[2] - view.position[2], 0.0f, -(feet[0] - view.position[0])};
  float length = std::sqrt(across[0] * across[0] + across[2] * across[2]);
  if (length < 1e-4f) {   // straight above or below him: the camera's own right, levelled
    across[0] = axes.right[0], across[2] = axes.right[2];
    length = std::sqrt(across[0] * across[0] + across[2] * across[2]);
    if (length < 1e-4f) across[0] = 1.0f, across[2] = 0.0f, length = 1.0f;
  }
  across[0] /= length, across[2] /= length;
  const auto at = [&](float x, float y, float* u, float* v) {
    const float world[3] = {feet[0] + across[0] * x, feet[1] + y, feet[2] + across[2] * x};
    float px = 0, py = 0, depth = 0;
    if (!Project(view, axes, aspect, world, &px, &py, &depth)) return false;
    *u = px / Wide(aspect);
    *v = py;
    return true;
  };
  out->body.clear();
  for (const auto& point : kOutline) {
    float u = 0, v = 0;
    if (!at(point[0], point[1], &u, &v)) return false;
    out->body.push_back(u);
    out->body.push_back(v);
  }
  float top_u = 0, top_v = 0;
  if (!at(0.0f, kHeadAt, &out->head[0], &out->head[1]) || !at(0.0f, kHeadAt + kHeadRadius, &top_u, &top_v)) return false;
  const float du = (top_u - out->head[0]) * Wide(aspect), dv = top_v - out->head[1];
  out->head_radius = std::sqrt(du * du + dv * dv);
  return true;
}

uint64_t SoldierAt(const CameraView& view, float aspect, float u, float v, const std::vector<Candidate>& soldiers,
                   float reach) {
  const Axes axes = AxesOf(view);
  const float px = u * Wide(aspect);
  const float py = v;
  uint64_t chosen = 0;
  float chosen_depth = 0;
  for (const Candidate& soldier : soldiers) {
    const float head[3] = {soldier.position[0], soldier.position[1] + kHeight, soldier.position[2]};
    float fx = 0, fy = 0, hx = 0, hy = 0, feet_depth = 0, head_depth = 0;
    if (!Project(view, axes, aspect, soldier.position, &fx, &fy, &feet_depth) ||
        !Project(view, axes, aspect, head, &hx, &hy, &head_depth)) {
      continue;
    }
    // The distance from the click to the line from his feet to his head, in the picture.
    const float sx = hx - fx, sy = hy - fy;
    const float length2 = sx * sx + sy * sy;
    float along = length2 > 0.0f ? ((px - fx) * sx + (py - fy) * sy) / length2 : 0.0f;
    along = std::fmax(0.0f, std::fmin(1.0f, along));
    const float dx = px - (fx + sx * along), dy = py - (fy + sy * along);
    const float distance = std::sqrt(dx * dx + dy * dy);
    const float half_width = std::sqrt(length2) * (kHalfWidth / kHeight);
    if (distance > half_width + reach) continue;
    const float depth = (feet_depth + head_depth) * 0.5f;
    if (!chosen || depth < chosen_depth) {
      chosen = soldier.id;
      chosen_depth = depth;
    }
  }
  return chosen;
}

bool CueStaysInPlace(std::string_view name) {
  std::string lower(name);
  for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (lower.empty() || lower == "player") return false;   // the person's own states: to the origin
  for (const char* warps : {"warp", "patrol"}) {           // to a post of the cue's own
    if (lower.find(warps) != std::string::npos) return false;
  }
  return true;
}

namespace {
constexpr float kPi = 3.14159265358979f;

// Into (-pi, pi].
float Wrapped(float angle) {
  angle = std::fmod(angle, 2 * kPi);
  if (angle > kPi) angle -= 2 * kPi;
  if (angle <= -kPi) angle += 2 * kPi;
  return angle;
}
}  // namespace

// Measured: the stored turn is half a turn past the heading the client shows.
void HeadingRotation(float heading, float q[4]) {
  const float half = (heading + kPi) * 0.5f;
  q[0] = 0;
  q[1] = std::sin(half);
  q[2] = 0;
  q[3] = std::cos(half);
}

float HeadingOfRotation(const float q[4]) { return Wrapped(2 * std::atan2(q[1], q[3]) - kPi); }

float FacingToward(const float from[3], const float to[3]) {
  return std::atan2(-(to[0] - from[0]), -(to[2] - from[2]));
}

float HeadingApart(float a, float b) { return std::fabs(Wrapped(a - b)); }

float AimYaw(float heading) {
  float yaw = std::fmod(kPi - heading, 2 * kPi);
  if (yaw < 0) yaw += 2 * kPi;
  return yaw < 2 * kPi ? yaw : 0.0f;   // a hair under 0 rounds up to the whole turn
}

bool ShouldRelease(const Tug& tug, double now, bool made) {
  if (made) return false;
  constexpr double kWindow = 8.0;     // seconds the put-backs are counted over
  constexpr double kRest = 20.0;      // seconds between two releases
  constexpr int kPutBacks = 3;
  constexpr int kFailedTurns = 2;
  if (now - tug.released_at < kRest) return false;
  int recent = 0;
  for (double at : tug.put_backs) {
    if (now - at <= kWindow) ++recent;
  }
  return recent >= kPutBacks || tug.failed_turns >= kFailedTurns;
}

PinStep NextForPinned(const Pin& pin, double now) {
  if (pin.failed >= kPinTries && !pin.released) return PinStep::Release;
  return now < pin.next ? PinStep::Wait : PinStep::Settle;
}

void NoteSettle(Pin* pin, bool held, double now) {
  if (held) {
    *pin = Pin{};
    return;
  }
  ++pin->failed;
  // Before the release he is tried again at the keeper's own pace; after it, less and less often.
  if (!pin->released) return;
  pin->rest = pin->rest <= 0 ? kPinRest : std::min(pin->rest * 2, kPinRestMost);
  pin->next = now + pin->rest;
}

void NoteRelease(Pin* pin) { pin->released = true; }

bool PinnedNow(const Pin& pin) { return pin.failed >= kPinTries; }

std::vector<size_t> ReleaseCues(const std::vector<std::string>& names) {
  const auto rank = [](const std::string& name) {
    std::string lower(name);
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower.find("react_explosion_from_front") != std::string::npos) return 0;
    if (lower.find("react") != std::string::npos) return 1;
    return 2;
  };
  std::vector<size_t> order;
  for (int wanted = 0; wanted <= 2; ++wanted) {
    for (size_t i = 0; i < names.size(); ++i) {
      if (rank(names[i]) == wanted) order.push_back(i);
    }
  }
  return order;
}

bool PlayedByTheLevel(uint64_t in_mailbox, uint64_t played) { return in_mailbox != 0 && in_mailbox != played; }

bool ShouldClearMailbox(uint64_t in_mailbox, uint64_t played, bool performing) {
  return in_mailbox != 0 && (in_mailbox != played || !performing);
}

bool Walks(const float before[3], const float after[3], float seconds) {
  if (!(seconds > 0)) return false;
  const float dx = after[0] - before[0], dz = after[2] - before[2];
  return std::sqrt(dx * dx + dz * dz) / seconds > 0.3f;   // a walk is 1.7 m/s, the game's unrest under 0.1
}

float WalkLookSeconds(float time_scale) {
  constexpr float kTicks = 0.066f, kLongest = 0.4f, kLeastOfTheWorlds = 0.02f;
  if (!(time_scale * kLongest >= kLeastOfTheWorlds)) return 0.0f;   // a NaN fails this too
  return std::min(std::max(kTicks / time_scale, kTicks), kLongest);
}

bool AskOut(uint64_t in_mailbox, uint64_t asked, double since, bool frozen) {
  if (in_mailbox != asked) return true;
  return !frozen && since >= 2.0;
}

Settle NextToSettle(const Standing& standing, const Tried& tried) {
  if (standing.mailbox && tried.cleared < kSettleTries) return Settle::ClearMailbox;
  const bool unsettled = standing.walking || standing.refused || (standing.fresh && tried.stilled == 0);
  if (unsettled && tried.stilled < kSettleTries) return Settle::Still;
  if (standing.off > kOffMark && tried.put_back < kSettleTries) return Settle::PutBack;
  if (!standing.turned && tried.turned < kSettleTries) return Settle::Turn;
  return Settle::Done;
}

bool SweepDue(double age, double since) { return age < kFreshSeconds || since >= 1.0; }

bool ShouldPausePath(int32_t path, uint32_t flags) { return path != -1 && (flags & kPathPaused) == 0; }

uint64_t OwnSoldier(uint64_t named, const std::vector<uint64_t>& all, const std::vector<uint64_t>& of_own_class) {
  if (named != 0 && std::find(all.begin(), all.end(), named) != all.end()) return named;
  return of_own_class.size() == 1 ? of_own_class.front() : 0;
}

uint64_t DefaultSpawner(const std::vector<SpawnerChoice>& spawners, uint64_t preferred) {
  const SpawnerChoice* first_ready = nullptr;
  for (const SpawnerChoice& one : spawners) {
    if (!one.ready) continue;
    if (one.id == preferred && preferred != 0) return one.id;
    if (!first_ready) first_ready = &one;
  }
  if (!first_ready) return 0;
  // The kind most spawners are, the earlier one of two as common.
  uint64_t common = 0;
  size_t most = 0;
  for (const SpawnerChoice& one : spawners) {
    size_t count = 0;
    for (const SpawnerChoice& other : spawners) count += other.kind == one.kind ? 1 : 0;
    if (count > most) {
      most = count;
      common = one.kind;
    }
  }
  for (const SpawnerChoice& one : spawners) {
    if (one.ready && one.kind == common) return one.id;
  }
  return first_ready->id;
}

uint64_t SpawnerOfKind(const std::vector<SpawnerChoice>& spawners, uint64_t kind, uint64_t preferred) {
  uint64_t first = 0;
  for (const SpawnerChoice& one : spawners) {
    if (!one.ready || one.kind != kind) continue;
    if (one.id == preferred && preferred != 0) return one.id;
    if (first == 0) first = one.id;
  }
  return first;
}

std::string KitLabel(std::string_view path) {
  const size_t slash = path.find_last_of('/');
  std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
  // The engine's marks on a kit's name say nothing about who he is.
  static constexpr std::string_view kMarks[] = {"PDAISC", "SP", "Build", "Random", "Testrange"};
  std::string label;
  while (!name.empty()) {
    const size_t bar = name.find('_');
    const std::string_view word = name.substr(0, bar);
    name = bar == std::string_view::npos ? std::string_view() : name.substr(bar + 1);
    if (word.empty()) continue;
    bool mark = false;
    for (std::string_view one : kMarks) mark = mark || word == one;
    if (mark) continue;
    if (!label.empty()) label += ' ';
    label += word;
  }
  return label.empty() ? std::string("Soldier") : label;
}

namespace {

bool Has(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

}  // namespace

bool KitOffered(std::string_view path) { return !path.empty() && !Has(path, "GlacierMP/"); }

Arms ArmsSeen(Arms known, bool armed, bool ours) {
  if (!ours && known != Arms::Unknown) return known;
  return armed ? Arms::Armed : Arms::Unarmed;
}

WeaponLook WeaponSeen(bool in_hands, int as_it_is_ms, int quiet_ms) {
  if (in_hands) return as_it_is_ms >= kWeaponSteadyMs ? WeaponLook::InHands : WeaponLook::Wait;
  return std::min(as_it_is_ms, quiet_ms) >= kWeaponWatchMs ? WeaponLook::PutAway : WeaponLook::Wait;
}

namespace {

// The best of `slots` for a soldier of `kit`, the spawners in `skip` left out. `ordinary_kit` is the
// level's ordinary soldier's (CommonestKit of all its spawners, `skip` among them). Spawners under
// kSpawnerMaxAlive always beat full ones (ServerDiceAISpawnerEntity refuses spawns once it holds 4),
// and among equally good spawners the one with fewer living soldiers wins to spread actors across spawners.
bool ChooseAmong(const std::vector<SpawnerSlot>& slots, std::string_view kit, std::string_view ordinary_kit,
                 const std::vector<uint64_t>& skip, SlotChoice* out) {
  if (kit.empty()) return false;
  int best = -1;
  int best_alive = 1 << 20;
  for (const SpawnerSlot& slot : slots) {
    if (!slot.ready || slot.id == 0) continue;
    if (std::find(skip.begin(), skip.end(), slot.id) != skip.end()) continue;
    SlotChoice choice;
    choice.spawner = slot.id;
    choice.swap_kit = slot.kit != kit;
    choice.lift_limit = slot.alive > 0;
    choice.alone = slot.alive <= 0;
    choice.ordinary = !slot.kit.empty() && slot.kit == ordinary_kit;
    choice.walks = slot.walks;
    choice.arms = slot.arms;
    choice.kits = slot.kits;
    const bool only_ours = slot.ours >= slot.alive;
    const bool proven = slot.kits == Kits::Given && slot.arms == Arms::Armed;
    const bool has_room = slot.alive < kSpawnerMaxAlive;
    const int worth = (has_room ? 1024 : 0) + (slot.kits != Kits::Ignored ? 512 : 0) + (choice.ordinary ? 256 : 0) +
                      (slot.walks ? 0 : 128) + (slot.arms != Arms::Unarmed ? 64 : 0) + (choice.alone ? 32 : 0) +
                      (proven ? 16 : 0) + (slot.arms == Arms::Armed ? 8 : 0) + (slot.kits == Kits::Given ? 4 : 0) +
                      (only_ours ? 2 : 0) + (choice.swap_kit ? 0 : 1);
    if (worth > best || (worth == best && slot.alive < best_alive)) {
      best = worth;
      best_alive = slot.alive;
      *out = choice;
    }
  }
  return best >= 0;
}

}  // namespace

bool ChooseSlot(const std::vector<SpawnerSlot>& slots, std::string_view kit, SlotChoice* out) {
  return ChooseAmong(slots, kit, CommonestKit(slots), {}, out);
}

bool ChooseSlot(const std::vector<SpawnerSlot>& slots, std::string_view kit, const std::vector<uint64_t>& skip,
                SlotChoice* out) {
  return ChooseAmong(slots, kit, CommonestKit(slots), skip, out);
}

Kits KitsSeen(Kits known, bool given, bool ours) {
  if (!ours && known != Kits::Unknown) return known;
  return given ? Kits::Given : Kits::Ignored;
}

namespace {

// What a spawner promises a soldier, by what it is known for: his kit, then that he stands where
// he is put (one of the level's ordinary spawners), then his weapon.
int Promise(Kits kits, bool ordinary, Arms arms) {
  return (kits != Kits::Ignored ? 4 : 0) + (ordinary ? 2 : 0) + (arms != Arms::Unarmed ? 1 : 0);
}

}  // namespace

bool WorthMakingAgain(const std::vector<SpawnerSlot>& slots, uint64_t spawner, std::string_view kit) {
  const SpawnerSlot* his = nullptr;
  for (const SpawnerSlot& slot : slots) {
    if (slot.id == spawner && spawner != 0) his = &slot;
  }
  if (!his || his->alive != 1 || his->ours != 1) return false;
  const std::string ordinary_kit = CommonestKit(slots);
  const bool ordinary = !his->kit.empty() && his->kit == ordinary_kit;
  SlotChoice next;
  return ChooseAmong(slots, kit, ordinary_kit, {spawner}, &next) &&
         Promise(next.kits, next.ordinary, next.arms) > Promise(his->kits, ordinary, his->arms);
}

std::string CommonestKit(const std::vector<SpawnerSlot>& slots) {
  std::string common;
  size_t most = 0;
  for (const SpawnerSlot& one : slots) {
    if (one.kit.empty()) continue;
    size_t count = 0;
    for (const SpawnerSlot& other : slots) count += other.kit == one.kit ? 1 : 0;
    if (count > most) {
      most = count;
      common = one.kit;
    }
  }
  return common;
}

bool MayUnspawn(const SpawnerSlot& slot) { return slot.alive > 0 && slot.ours >= slot.alive; }

uint64_t ChooseReclaimSpawner(const std::vector<SpawnerSlot>& slots, const std::vector<uint64_t>& skip) {
  const std::string ordinary_kit = CommonestKit(slots);
  uint64_t best = 0;
  int best_score = -1;
  int best_alive = 1 << 20;
  for (const SpawnerSlot& slot : slots) {
    if (slot.id == 0 || slot.alive <= 0 || slot.ours > 0) continue;
    if (std::find(skip.begin(), skip.end(), slot.id) != skip.end()) continue;
    const bool ordinary = !ordinary_kit.empty() && slot.kit == ordinary_kit;
    const int score = (ordinary ? 4 : 0) + (slot.ready ? 2 : 0) + (slot.walks ? 1 : 0);
    if (score > best_score || (score == best_score && slot.alive < best_alive)) {
      best = slot.id;
      best_score = score;
      best_alive = slot.alive;
    }
  }
  return best;
}

CastPlan PlanCast(const std::vector<CastActor>& actors, const std::vector<CastSoldier>& made, uint64_t keep) {
  CastPlan plan;
  const auto taken = [&](uint64_t soldier) {
    for (const CastActor& actor : actors) {
      if (actor.soldier == soldier) return true;
    }
    return false;
  };
  for (const CastActor& actor : actors) {
    if (actor.kit.empty() || actor.soldier != 0) continue;
    for (const CastSoldier& one : made) {
      if (one.kit != actor.kit || one.soldier == 0 || one.unseen || one.soldier == keep || taken(one.soldier)) continue;
      plan.give_item = actor.item;
      plan.give_soldier = one.soldier;
      return plan;
    }
    plan.make_item = actor.item;
    return plan;
  }
  // Every actor has his soldier: the spawners whose soldiers are all spare take them away.
  for (const CastSoldier& one : made) {
    if (one.spawner == 0) continue;
    bool seen = false;
    for (uint64_t spawner : plan.unspawn) seen = seen || spawner == one.spawner;
    if (seen) continue;
    bool all_spare = true;
    for (const CastSoldier& other : made) {
      if (other.spawner != one.spawner) continue;
      if (!other.removable || other.fresh || other.unseen || other.soldier == keep || taken(other.soldier)) all_spare = false;
    }
    if (all_spare) plan.unspawn.push_back(one.spawner);
  }
  return plan;
}

void LookAtSpares(SpareWatch* watch, const std::vector<uint64_t>& spare, double now) {
  std::vector<double> since;
  since.reserve(spare.size());
  for (const uint64_t soldier : spare) {
    double first = now;
    for (size_t i = 0; i < watch->soldiers.size(); ++i) {
      if (watch->soldiers[i] == soldier) first = watch->since[i];
    }
    since.push_back(first);
  }
  watch->soldiers = spare;
  watch->since = std::move(since);
}

bool Fresh(const SpareWatch& watch, uint64_t soldier, double now) {
  for (size_t i = 0; i < watch.soldiers.size(); ++i) {
    if (watch.soldiers[i] == soldier) return now - watch.since[i] < kSpareGrace;
  }
  return true;
}

bool KeepsActors(bool flying, bool recording) { return flying || recording; }

bool LetGoOfSoldier(std::string_view actor_kit, bool made, std::string_view made_kit) {
  return !actor_kit.empty() && made && !made_kit.empty() && made_kit != actor_kit;
}

bool DrawnInTake(Role role, bool actor_hidden, bool spare) {
  switch (role) {
    case Role::Own:
      return true;
    case Role::Actor:
      return !actor_hidden;
    case Role::Level:
      return !spare;
  }
  return true;
}

bool MayAsk(const CastAsks& asks, double now) {
  if (now < asks.again) return false;
  return asks.asks < kCastAsksMost || now - asks.first >= kCastWindow;
}

void Asked(CastAsks* asks, double now) {
  if (asks->asks == 0 || now - asks->first >= kCastWindow) {
    asks->asks = 0;
    asks->first = now;
  }
  ++asks->asks;
}

void AskFailed(CastAsks* asks, double now) { asks->again = now + kCastRetry; }

void LookForGone(GoneWatch* watch, const std::vector<int>& missing) {
  std::vector<int> looks;
  looks.reserve(missing.size());
  for (const int item : missing) {
    int count = 1;
    for (size_t i = 0; i < watch->items.size(); ++i) {
      if (watch->items[i] == item) count = watch->looks[i] + 1;
    }
    looks.push_back(count);
  }
  watch->items = missing;
  watch->looks = std::move(looks);
}

bool Gone(const GoneWatch& watch, int item) {
  for (size_t i = 0; i < watch.items.size(); ++i) {
    if (watch.items[i] == item) return watch.looks[i] >= kGoneLooks;
  }
  return false;
}

bool LevelStands(LevelWatch* watch, uint64_t own, double now, bool* again) {
  *again = false;
  if (own == 0) {
    watch->own = 0;
    return false;
  }
  if (own != watch->own) {
    watch->own = own;
    watch->since = now;
    *again = true;
    return false;
  }
  return now - watch->since >= kLevelSettle;
}

uint64_t PairServer(uint64_t client, const float client_position[3], const std::vector<MadePair>& made,
                    const std::map<uint64_t, uint64_t>& pairs, const std::vector<ServerAt>& servers, float reach) {
  const auto there = [&](uint64_t server) {
    return std::any_of(servers.begin(), servers.end(), [&](const ServerAt& at) { return at.id == server; });
  };
  const auto made_server = [&](uint64_t server) {
    return std::any_of(made.begin(), made.end(), [&](const MadePair& pair) { return pair.server == server; });
  };
  for (const MadePair& pair : made) {
    if (pair.client == client) return there(pair.server) ? pair.server : 0;
  }
  const auto paired = pairs.find(client);
  if (paired != pairs.end() && there(paired->second) && !made_server(paired->second)) return paired->second;
  uint64_t best = 0;
  float best_distance = reach;
  for (const ServerAt& at : servers) {
    if (made_server(at.id)) continue;
    const bool taken = std::any_of(pairs.begin(), pairs.end(), [&](const auto& pair) {
      return pair.second == at.id && pair.first != client;
    });
    if (taken) continue;
    const float dx = at.position[0] - client_position[0], dy = at.position[1] - client_position[1],
                dz = at.position[2] - client_position[2];
    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (distance < best_distance) {
      best_distance = distance;
      best = at.id;
    }
  }
  return best;
}

Carry CarryTravel(const TravelStep& step) {
  if (step.moved > kGlideReach || step.off > kGlideReach || step.below_floor > 0.15f) return Carry::Jump;
  if (step.moved > kGlideMoved || step.turned > kGlideTurned) return Carry::Glide;
  if (step.off > kTravelOff || step.turned_off > kTravelTurnedOff || step.height_off > kTravelOff) return Carry::Glide;
  return Carry::Nothing;
}

bool SlotNearEnough(const float slot[3], const float he[3], bool writing) {
  const double dx = static_cast<double>(slot[0]) - he[0];
  const double dy = static_cast<double>(slot[1]) - he[1];
  const double dz = static_cast<double>(slot[2]) - he[2];
  const double apart = std::sqrt(dx * dx + dy * dy + dz * dz);
  if (!std::isfinite(apart)) return false;
  return apart <= (writing ? kSlotReachWriting : kSlotNear);
}

bool ActorPosedWithin(const float wanted[3], float wanted_heading, bool faced, const float actual[3],
                      float actual_heading, float metres, float radians) {
  if (!std::isfinite(wanted[0]) || !std::isfinite(wanted[2]) || !std::isfinite(actual[0]) || !std::isfinite(actual[2])) {
    return false;
  }
  const double dx = static_cast<double>(actual[0]) - wanted[0];
  const double dz = static_cast<double>(actual[2]) - wanted[2];
  if (dx * dx + dz * dz > static_cast<double>(metres) * metres) return false;
  if (!faced) return true;
  if (!std::isfinite(wanted_heading) || !std::isfinite(actual_heading)) return false;
  constexpr double kTwoPi = 6.28318530717958647692;
  const double diff = std::fabs(std::remainder(static_cast<double>(actual_heading) - wanted_heading, kTwoPi));
  return diff <= static_cast<double>(radians);
}

}  // namespace bf6d
