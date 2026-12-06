#include "core/camera_path.h"

#include <algorithm>
#include <cmath>

namespace bf6d {
namespace {

constexpr float kShortestSegment = 0.1f;   // seconds
constexpr float kLongestLens = 5.0f;       // degrees
constexpr float kWidestLens = 150.0f;
constexpr float kTurn = 6.28318530718f;
constexpr float kSameTime = 0.0005f;       // seconds: two keys this close are one key

// One value of the four keys around a segment, with the times of all four.
struct Span {
  float a, b, c, d;
};

// The curve from b to c: it leaves b and arrives at c with the speed the neighbours give
// (from a to c, and from b to d, each over the time between them). `u` runs 0..1 from b to
// c, `t` holds the four times. With evenly spaced keys this is the Catmull-Rom curve.
float Curve(const Span& v, const Span& t, float u) {
  const float span = t.c - t.b;
  const float out_of_b = (v.c - v.a) / (t.c - t.a) * span;
  const float into_c = (v.d - v.b) / (t.d - t.b) * span;
  const float u2 = u * u, u3 = u2 * u;
  return (2.0f * u3 - 3.0f * u2 + 1.0f) * v.b + (u3 - 2.0f * u2 + u) * out_of_b + (-2.0f * u3 + 3.0f * u2) * v.c +
         (u3 - u2) * into_c;
}

// `angle` moved by whole turns to within half a turn of `near`.
float Beside(float angle, float near) { return near + std::remainder(angle - near, kTurn); }

}  // namespace

void CameraPath::Add(const FlyPose& pose, float fov) {
  PathKey key;
  key.time = keys_.empty() ? 0.0f : keys_.back().time + segment_seconds_;
  key.pose = pose;
  key.fov = fov;
  keys_.push_back(key);
}

void CameraPath::Set(float time, const FlyPose& pose, float fov) {
  if (!std::isfinite(time)) return;
  PathKey key;
  key.time = time;
  key.pose = pose;
  key.fov = fov;
  auto at = std::lower_bound(keys_.begin(), keys_.end(), time - kSameTime,
                             [](const PathKey& other, float value) { return other.time < value; });
  if (at != keys_.end() && std::fabs(at->time - time) <= kSameTime) {
    *at = key;
  } else {
    keys_.insert(at, key);
  }
}

bool CameraPath::RemoveLast() {
  if (keys_.empty()) return false;
  keys_.pop_back();
  return true;
}

void CameraPath::Clear() { keys_.clear(); }

float CameraPath::duration() const { return keys_.empty() ? 0.0f : keys_.back().time - keys_.front().time; }
float CameraPath::start() const { return keys_.empty() ? 0.0f : keys_.front().time; }
float CameraPath::end() const { return keys_.empty() ? 0.0f : keys_.back().time; }

void CameraPath::SetSegmentSeconds(float seconds) {
  if (!std::isfinite(seconds)) return;
  segment_seconds_ = std::max(kShortestSegment, seconds);
  for (size_t i = 0; i < keys_.size(); ++i) keys_[i].time = segment_seconds_ * static_cast<float>(i);
}

bool CameraPath::Sample(float time, FlyPose* pose, float* fov) const {
  if (keys_.empty()) return false;
  const int last = static_cast<int>(keys_.size()) - 1;
  if (last == 0 || !(time > keys_.front().time)) {
    *pose = keys_.front().pose;
    *fov = keys_.front().fov;
    return true;
  }
  if (time >= keys_.back().time) {
    *pose = keys_.back().pose;
    *fov = keys_.back().fov;
    return true;
  }
  // The segment `time` is in: from the last key at or before it to the next.
  const auto next = std::upper_bound(keys_.begin(), keys_.end(), time,
                                     [](float value, const PathKey& key) { return value < key.time; });
  const int segment = std::max(0, std::min(last - 1, static_cast<int>(next - keys_.begin()) - 1));

  // The four keys around the segment; at the ends of the path the end key stands in for
  // its missing neighbour, a segment's length away, which eases the flight in and out.
  const PathKey& a = keys_[std::max(0, segment - 1)];
  const PathKey& b = keys_[segment];
  const PathKey& c = keys_[segment + 1];
  const PathKey& d = keys_[std::min(last, segment + 2)];
  const float span = std::max(c.time - b.time, 1e-6f);
  Span t;
  t.b = b.time;
  t.c = b.time + span;
  t.a = segment > 0 ? std::min(a.time, t.b - 1e-6f) : t.b - span;
  t.d = segment + 2 <= last ? std::max(d.time, t.c + 1e-6f) : t.c + span;
  const float u = std::max(0.0f, std::min(1.0f, (time - b.time) / span));

  FlyPose out;
  for (int i = 0; i < 3; ++i) {
    out.position[i] = Curve({a.pose.position[i], b.pose.position[i], c.pose.position[i], d.pose.position[i]}, t, u);
  }
  // Angles: unwind the neighbours around the segment's start, so each turn is the short one.
  const float yaw_a = Beside(a.pose.yaw, b.pose.yaw), yaw_c = Beside(c.pose.yaw, b.pose.yaw);
  out.yaw = Curve({yaw_a, b.pose.yaw, yaw_c, Beside(d.pose.yaw, yaw_c)}, t, u);
  const float roll_a = Beside(a.pose.roll, b.pose.roll), roll_c = Beside(c.pose.roll, b.pose.roll);
  out.roll = Curve({roll_a, b.pose.roll, roll_c, Beside(d.pose.roll, roll_c)}, t, u);
  out.pitch = Curve({a.pose.pitch, b.pose.pitch, c.pose.pitch, d.pose.pitch}, t, u);
  *pose = out;
  // A curve through keys at the ends of the range swings past them: hold it inside.
  *fov = std::max(kLongestLens, std::min(kWidestLens, Curve({a.fov, b.fov, c.fov, d.fov}, t, u)));
  return true;
}

}  // namespace bf6d
