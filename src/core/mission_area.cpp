#include "core/mission_area.h"

#include <algorithm>
#include <cmath>

namespace bf6d {
namespace {

// No level is wider than this; a corner further out is not a corner.
constexpr float kLevelSize = 1.0e5f;
// Nearer the fence than this a point is on it: there is no room to measure a factor by.
constexpr float kOnTheFence = 0.05f;
// A fence is not made wider than this many times its size: past it the corners lose their decimals.
constexpr float kMostTimes = 5000.0f;

float DistanceToSide(FencePoint a, FencePoint b, float x, float z) {
  const float sx = b.x - a.x, sz = b.z - a.z;
  const float length2 = sx * sx + sz * sz;
  float t = length2 > 0 ? ((x - a.x) * sx + (z - a.z) * sz) / length2 : 0;
  t = std::clamp(t, 0.0f, 1.0f);
  const float dx = x - (a.x + t * sx), dz = z - (a.z + t * sz);
  return std::sqrt(dx * dx + dz * dz);
}

}  // namespace

bool IsFence(const std::vector<FencePoint>& fence) {
  if (fence.size() < 3 || fence.size() > kMostFenceCorners) return false;
  float low_x = fence[0].x, high_x = fence[0].x, low_z = fence[0].z, high_z = fence[0].z;
  for (const FencePoint& p : fence) {
    if (!std::isfinite(p.x) || !std::isfinite(p.z) || std::fabs(p.x) > kLevelSize || std::fabs(p.z) > kLevelSize) return false;
    low_x = std::min(low_x, p.x);
    high_x = std::max(high_x, p.x);
    low_z = std::min(low_z, p.z);
    high_z = std::max(high_z, p.z);
  }
  // A fence has ground inside it: corners in one spot, or along one line of the grid, fence nothing.
  return high_x - low_x > kOnTheFence && high_z - low_z > kOnTheFence;
}

bool InsideFence(const std::vector<FencePoint>& fence, float x, float z) {
  if (fence.size() < 3) return false;
  // A ray towards +x: inside when it crosses the fence an odd number of times.
  bool inside = false;
  for (size_t i = 0, j = fence.size() - 1; i < fence.size(); j = i++) {
    const FencePoint& a = fence[i];
    const FencePoint& b = fence[j];
    if ((a.z > z) == (b.z > z)) continue;
    if (x < a.x + (z - a.z) * (b.x - a.x) / (b.z - a.z)) inside = !inside;
  }
  return inside;
}

float FenceClearance(const std::vector<FencePoint>& fence, float x, float z) {
  if (fence.empty()) return 0;
  float nearest = DistanceToSide(fence.back(), fence.front(), x, z);
  for (size_t i = 0; i + 1 < fence.size(); ++i) nearest = std::min(nearest, DistanceToSide(fence[i], fence[i + 1], x, z));
  return nearest;
}

bool FenceMiddle(const std::vector<FencePoint>& fence, FencePoint person, FencePoint* middle) {
  if (!IsFence(fence)) return false;
  double x = 0, z = 0;
  for (const FencePoint& p : fence) {
    x += p.x;
    z += p.z;
  }
  const FencePoint mean{static_cast<float>(x / static_cast<double>(fence.size())),
                        static_cast<float>(z / static_cast<double>(fence.size()))};
  const auto roomy = [&](FencePoint p) { return InsideFence(fence, p.x, p.z) && FenceClearance(fence, p.x, p.z) > kOnTheFence; };
  if (roomy(mean)) {
    *middle = mean;
    return true;
  }
  if (std::isfinite(person.x) && std::isfinite(person.z) && roomy(person)) {
    *middle = person;
    return true;
  }
  return false;
}

bool WidenFence(const std::vector<FencePoint>& fence, FencePoint about, float reach, std::vector<FencePoint>* wide) {
  if (!IsFence(fence) || !std::isfinite(reach) || reach <= 0) return false;
  if (!std::isfinite(about.x) || !std::isfinite(about.z) || !InsideFence(fence, about.x, about.z)) return false;
  // Every place nearer the point than the nearest side is inside, whatever the fence's shape; made
  // `times` as large about the point, that room is `times` as wide.
  const float room = FenceClearance(fence, about.x, about.z);
  if (room <= kOnTheFence) return false;
  const float times = std::clamp(reach / room, 1.0f, kMostTimes);
  std::vector<FencePoint> out;
  out.reserve(fence.size());
  for (const FencePoint& p : fence) out.push_back({about.x + (p.x - about.x) * times, about.z + (p.z - about.z) * times});
  *wide = std::move(out);
  return true;
}

bool MayPutFenceBack(const std::vector<FencePoint>& own, FencePoint person, float room) {
  if (!IsFence(own) || !std::isfinite(person.x) || !std::isfinite(person.z) || !std::isfinite(room) || room < 0) return false;
  return InsideFence(own, person.x, person.z) && FenceClearance(own, person.x, person.z) >= room;
}

bool HoldsReach(const std::vector<FencePoint>& fence, FencePoint person, float reach) {
  if (!IsFence(fence) || !std::isfinite(person.x) || !std::isfinite(person.z) || !std::isfinite(reach) || reach <= 0) return false;
  return InsideFence(fence, person.x, person.z) && FenceClearance(fence, person.x, person.z) >= reach;
}

}  // namespace bf6d
