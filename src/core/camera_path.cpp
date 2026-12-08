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

// The segment from b to c: the times of the four keys around it, and whether b is left, and c
// come to, in a straight line (a linear key) rather than along the curve.
struct Leg {
  Span t;
  bool straight_out = false;
  bool straight_in = false;
};

// The curve from b to c: it leaves b and arrives at c with the speed the neighbours give
// (from a to c, and from b to d, each over the time between them), or straight for the other
// key where the leg says so. `u` runs 0..1 from b to c. With evenly spaced keys and no
// straight ends this is the Catmull-Rom curve.
float Curve(const Span& v, const Leg& leg, float u) {
  const Span& t = leg.t;
  const float span = t.c - t.b;
  const float out_of_b = leg.straight_out ? v.c - v.b : (v.c - v.a) / (t.c - t.a) * span;
  const float into_c = leg.straight_in ? v.c - v.b : (v.d - v.b) / (t.d - t.b) * span;
  const float u2 = u * u, u3 = u2 * u;
  return (2.0f * u3 - 3.0f * u2 + 1.0f) * v.b + (u3 - 2.0f * u2 + u) * out_of_b + (-2.0f * u3 + 3.0f * u2) * v.c +
         (u3 - u2) * into_c;
}

// How far along a segment the camera is, `u` of the way through its time. Between keys it
// passes at speed that is u itself. A key it rests on has it slow to nothing there: the same
// line through space, flown late out of that key or early into it, and at the other key the
// speed is what it would have been, so nothing jumps there. It never runs backwards.
float Eased(float u, bool rests_on_b, bool rests_on_c) {
  const float out_of_b = rests_on_b ? 0.0f : 1.0f;
  const float into_c = rests_on_c ? 0.0f : 1.0f;
  const float u2 = u * u, u3 = u2 * u;
  return (u3 - 2.0f * u2 + u) * out_of_b + (-2.0f * u3 + 3.0f * u2) + (u3 - u2) * into_c;
}

bool RestsBeforeLeaving(KeyEase ease) { return ease == KeyEase::Ease || ease == KeyEase::EaseOut; }
bool RestsOnArriving(KeyEase ease) {
  return ease == KeyEase::Ease || ease == KeyEase::EaseIn || ease == KeyEase::Hold;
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

void CameraPath::Set(float time, const FlyPose& pose, float fov, KeyEase ease) {
  if (!std::isfinite(time)) return;
  PathKey key;
  key.time = time;
  key.pose = pose;
  key.fov = fov;
  key.ease = ease;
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

  const PathKey& b = keys_[segment];
  const PathKey& c = keys_[segment + 1];
  // A held key keeps its view until the next key's time, and then the view is that key's: a cut.
  if (b.ease == KeyEase::Hold) {
    *pose = b.pose;
    *fov = b.fov;
    return true;
  }

  // The four keys around the segment. Where a flight begins or ends, the end key stands in for
  // its missing neighbour, a segment's length away, which eases the flight in and out: at the
  // ends of the path, at a held key (the flight ends there) and at the key after one (the view
  // was cut to, so a new flight begins).
  const bool flown_to_b = segment > 0 && keys_[segment - 1].ease != KeyEase::Hold;
  const bool flown_past_c = segment + 2 <= last && c.ease != KeyEase::Hold;
  const PathKey& a = flown_to_b ? keys_[segment - 1] : b;
  const PathKey& d = flown_past_c ? keys_[segment + 2] : c;
  const float span = std::max(c.time - b.time, 1e-6f);
  Leg leg;
  leg.t.b = b.time;
  leg.t.c = b.time + span;
  leg.t.a = flown_to_b ? std::min(a.time, leg.t.b - 1e-6f) : leg.t.b - span;
  leg.t.d = flown_past_c ? std::max(d.time, leg.t.c + 1e-6f) : leg.t.c + span;
  leg.straight_out = b.ease == KeyEase::Linear;
  leg.straight_in = c.ease == KeyEase::Linear;
  const float through = std::max(0.0f, std::min(1.0f, (time - b.time) / span));
  const float u = Eased(through, RestsBeforeLeaving(b.ease), RestsOnArriving(c.ease));

  FlyPose out;
  for (int i = 0; i < 3; ++i) {
    out.position[i] = Curve({a.pose.position[i], b.pose.position[i], c.pose.position[i], d.pose.position[i]}, leg, u);
  }
  // Angles: unwind the neighbours around the segment's start, so each turn is the short one.
  const float yaw_a = Beside(a.pose.yaw, b.pose.yaw), yaw_c = Beside(c.pose.yaw, b.pose.yaw);
  out.yaw = Curve({yaw_a, b.pose.yaw, yaw_c, Beside(d.pose.yaw, yaw_c)}, leg, u);
  const float roll_a = Beside(a.pose.roll, b.pose.roll), roll_c = Beside(c.pose.roll, b.pose.roll);
  out.roll = Curve({roll_a, b.pose.roll, roll_c, Beside(d.pose.roll, roll_c)}, leg, u);
  out.pitch = Curve({a.pose.pitch, b.pose.pitch, c.pose.pitch, d.pose.pitch}, leg, u);
  *pose = out;
  // A curve through keys at the ends of the range swings past them: hold it inside.
  *fov = std::max(kLongestLens, std::min(kWidestLens, Curve({a.fov, b.fov, c.fov, d.fov}, leg, u)));
  return true;
}

}  // namespace bf6d
