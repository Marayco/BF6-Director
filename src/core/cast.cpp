#include "core/cast.h"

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

bool ShouldRelease(const Tug& tug, double now) {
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

bool NewActorPlace(const CameraView& view, const std::vector<Candidate>& soldiers, float out[3]) {
  constexpr float kAhead = 4.0f;      // metres in front of the camera
  constexpr float kClosest = 1.5f;    // a spot looked at nearer or farther than these is not used
  constexpr float kFarthest = 30.0f;
  if (soldiers.empty()) return false;
  const auto ground_at = [&soldiers](float x, float z) {
    const Candidate* nearest = nullptr;
    float least = 0;
    for (const Candidate& one : soldiers) {
      const float dx = one.position[0] - x, dz = one.position[2] - z;
      const float d = dx * dx + dz * dz;
      if (!nearest || d < least) {
        nearest = &one;
        least = d;
      }
    }
    return nearest->position[1];
  };
  const float sy = std::sin(view.yaw), cy = std::cos(view.yaw);
  const float ahead[3] = {view.position[0] - sy * kAhead, 0, view.position[2] - cy * kAhead};
  out[0] = ahead[0];
  out[2] = ahead[2];
  out[1] = ground_at(ahead[0], ahead[2]);
  // Looking down at that ground: the spot in the middle of the picture, when it is near enough.
  const float sp = std::sin(view.pitch), cp = std::cos(view.pitch);
  const float drop = view.position[1] - out[1];
  if (sp < -0.001f && drop > 0.0f) {
    const float along = drop / -sp;         // metres along the view's axis to the ground
    const float flat = along * cp;          // and along the ground
    if (flat >= kClosest && flat <= kFarthest) {
      out[0] = view.position[0] - sy * flat;
      out[2] = view.position[2] - cy * flat;
      // The ground's height there, from the soldier nearest that spot; the spot keeps its place.
      out[1] = ground_at(out[0], out[2]);
    }
  }
  return true;
}
}  // namespace bf6d