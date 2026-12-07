#include "core/cast.h"

#include <cmath>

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

}  // namespace bf6d
