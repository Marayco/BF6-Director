#include "core/take.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "core/camera_path.h"
#include "core/camera_track.h"

namespace bf6d {

namespace {

constexpr float kTurn = 6.28318530718f;
constexpr int kMostRounds = 64;

// The same direction as `now`, the fewest turns from `previous`.
float Unwrapped(float previous, float now) { return previous + std::remainder(now - previous, kTurn); }

struct Framed {
  FlyPose pose;   // heading and roll unwrapped: they never jump a turn from one frame to the next
  float fov = 0;
};

Framed Mix(const Framed& a, const Framed& b, float t) {
  Framed out;
  for (int i = 0; i < 3; ++i) out.pose.position[i] = a.pose.position[i] + (b.pose.position[i] - a.pose.position[i]) * t;
  out.pose.yaw = a.pose.yaw + (b.pose.yaw - a.pose.yaw) * t;
  out.pose.pitch = a.pose.pitch + (b.pose.pitch - a.pose.pitch) * t;
  out.pose.roll = a.pose.roll + (b.pose.roll - a.pose.roll) * t;
  out.fov = a.fov + (b.fov - a.fov) * t;
  return out;
}

Framed FramedOf(const TakeSample& sample) {
  Framed out;
  out.pose = sample.pose;
  out.fov = sample.fov;
  return out;
}

// How far the film's camera, at `pose` and `fov`, strays from the take's frame, as a share of the
// tolerance: above 1 needs a key.
float Strays(const Framed& at, const FlyPose& pose, float fov, const TakeTolerance& tolerance) {
  float d2 = 0;
  for (int k = 0; k < 3; ++k) d2 += (at.pose.position[k] - pose.position[k]) * (at.pose.position[k] - pose.position[k]);
  float worst = std::sqrt(d2) / std::max(tolerance.metres, 1e-6f);
  const float radians = std::max(tolerance.radians, 1e-7f);
  worst = std::max(worst, std::fabs(std::remainder(at.pose.yaw - pose.yaw, kTurn)) / radians);
  worst = std::max(worst, std::fabs(at.pose.pitch - pose.pitch) / radians);
  worst = std::max(worst, std::fabs(std::remainder(at.pose.roll - pose.roll, kTurn)) / radians);
  worst = std::max(worst, std::fabs(at.fov - fov) / std::max(tolerance.degrees, 1e-6f));
  return worst;
}

}  // namespace

namespace {

bool SameView(const TakeSample& a, const TakeSample& b) {
  return a.pose.position[0] == b.pose.position[0] && a.pose.position[1] == b.pose.position[1] &&
         a.pose.position[2] == b.pose.position[2] && a.pose.yaw == b.pose.yaw && a.pose.pitch == b.pose.pitch &&
         a.pose.roll == b.pose.roll && a.fov == b.fov;
}

}  // namespace

void TakeRecorder::Add(const TakeSample& sample) {
  if (!std::isfinite(sample.seconds)) return;
  if (!samples_.empty()) {
    const double latest = has_repeat_ ? repeat_.seconds : samples_.back().seconds;
    if (!(sample.seconds > latest)) return;
    if (SameView(sample, samples_.back())) {
      repeat_ = sample;
      has_repeat_ = true;
      return;
    }
    // The camera moves again: a view it stayed on for a while was a hold, kept to its end.
    if (has_repeat_ && repeat_.seconds - samples_.back().seconds > kHeldSeconds) samples_.push_back(repeat_);
  }
  has_repeat_ = false;
  samples_.push_back(sample);
}

std::vector<TakeSample> TakeRecorder::Finish() {
  if (has_repeat_) samples_.push_back(repeat_);
  has_repeat_ = false;
  std::vector<TakeSample> out;
  out.swap(samples_);
  return out;
}

double TakeRecorder::seconds() const {
  if (samples_.empty()) return 0;
  return (has_repeat_ ? repeat_.seconds : samples_.back().seconds) - samples_.front().seconds;
}

std::vector<TakeKey> KeysOfTake(const std::vector<TakeSample>& samples, int fps, const TakeTolerance& tolerance) {
  fps = std::max(1, fps);
  // In time order, each heading and roll the fewest turns from the one before.
  std::vector<TakeSample> kept;
  kept.reserve(samples.size());
  for (const TakeSample& sample : samples) {
    if (!std::isfinite(sample.seconds) || (!kept.empty() && !(sample.seconds > kept.back().seconds))) continue;
    TakeSample next = sample;
    if (!kept.empty()) {
      next.pose.yaw = Unwrapped(kept.back().pose.yaw, sample.pose.yaw);
      next.pose.roll = Unwrapped(kept.back().pose.roll, sample.pose.roll);
    }
    kept.push_back(next);
  }
  if (kept.empty()) return {};

  // The take on the film's frames.
  const double start = kept.front().seconds;
  const int last = static_cast<int>(std::llround((kept.back().seconds - start) * fps));
  std::vector<Framed> frames(static_cast<size_t>(last) + 1);
  size_t k = 0;
  for (int f = 0; f <= last; ++f) {
    const double t = start + static_cast<double>(f) / fps;
    while (k + 1 < kept.size() && kept[k + 1].seconds < t) ++k;
    if (k + 1 >= kept.size() || t >= kept.back().seconds) {
      frames[static_cast<size_t>(f)] = FramedOf(kept.back());
      continue;
    }
    const double span = kept[k + 1].seconds - kept[k].seconds;
    const float u = static_cast<float>(std::clamp((t - kept[k].seconds) / span, 0.0, 1.0));
    frames[static_cast<size_t>(f)] = Mix(FramedOf(kept[k]), FramedOf(kept[k + 1]), u);
  }

  // Keys at both ends and one a `most_seconds` at least; then, round after round, in every
  // stretch between two keys where the film's own flight through them (core/camera_path.h)
  // strays from the take, a key where it strays the most, until it strays nowhere.
  const int most = std::max(1, static_cast<int>(std::lround(tolerance.most_seconds * fps)));
  std::vector<bool> keyed(frames.size(), false);
  const int pieces = (last + most - 1) / most;
  for (int p = 0; p <= pieces; ++p) keyed[static_cast<size_t>(std::min(last, static_cast<int>(std::lround(static_cast<double>(last) * p / std::max(1, pieces)))))] = true;
  for (int round = 0; round < kMostRounds; ++round) {
    CameraPath path;
    for (int f = 0; f <= last; ++f) {
      if (keyed[static_cast<size_t>(f)]) path.Set(static_cast<float>(f) / fps, frames[static_cast<size_t>(f)].pose, frames[static_cast<size_t>(f)].fov);
    }
    bool added = false;
    int worst_at = -1;
    float worst = 1.0f;
    for (int f = 0; f <= last; ++f) {
      if (keyed[static_cast<size_t>(f)]) {
        // A stretch ends: its worst frame becomes a key.
        if (worst_at >= 0) {
          keyed[static_cast<size_t>(worst_at)] = true;
          added = true;
        }
        worst_at = -1;
        worst = 1.0f;
        continue;
      }
      FlyPose pose;
      float fov = 0;
      path.Sample(static_cast<float>(f) / fps, &pose, &fov);
      const float strays = Strays(frames[static_cast<size_t>(f)], pose, fov, tolerance);
      if (strays > worst) {
        worst = strays;
        worst_at = f;
      }
    }
    if (!added) break;
  }

  std::vector<TakeKey> keys;
  for (int f = 0; f <= last; ++f) {
    if (!keyed[static_cast<size_t>(f)]) continue;
    TakeKey key;
    key.frame = f;
    key.pose = frames[static_cast<size_t>(f)].pose;
    key.pose.yaw = std::remainder(key.pose.yaw, kTurn);
    key.pose.roll = std::remainder(key.pose.roll, kTurn);
    key.fov = frames[static_cast<size_t>(f)].fov;
    keys.push_back(key);
  }
  return keys;
}

std::string TakeClock(double seconds) {
  const long long tenths = std::isfinite(seconds) && seconds > 0 ? static_cast<long long>(seconds * 10.0 + 1e-6) : 0;
  const long long whole = tenths / 10;
  char text[32];
  if (whole >= 3600) {
    std::snprintf(text, sizeof(text), "%lld:%02lld:%02lld.%lld", whole / 3600, whole / 60 % 60, whole % 60, tenths % 10);
  } else {
    std::snprintf(text, sizeof(text), "%02lld:%02lld.%lld", whole / 60, whole % 60, tenths % 10);
  }
  return text;
}

std::string NextTakeName(const Shot& shot) {
  constexpr char kPrefix[] = "Take ";
  constexpr size_t kPrefixLength = sizeof(kPrefix) - 1;
  long highest = 0;
  // The cameras' names, and the names of the actors' takes (core/walk.h Walk::take).
  std::vector<const std::string*> names;
  for (const Item& item : shot.items) {
    names.push_back(&item.name);
    for (const Walk& walk : item.walks) {
      if (!walk.take.empty()) names.push_back(&walk.name);
    }
  }
  for (const std::string* named : names) {
    const std::string& name = *named;
    if (name.size() <= kPrefixLength || name.size() > kPrefixLength + 6 || name.compare(0, kPrefixLength, kPrefix) != 0) continue;
    long n = 0;
    bool digits = true;
    for (size_t i = kPrefixLength; i < name.size(); ++i) {
      if (name[i] < '0' || name[i] > '9') {
        digits = false;
        break;
      }
      n = n * 10 + (name[i] - '0');
    }
    if (digits) highest = std::max(highest, n);
  }
  return kPrefix + std::to_string(highest + 1);
}

int AddTake(Document* doc, const std::string& name, const std::vector<TakeKey>& keys, double seconds) {
  if (keys.empty()) return 0;
  constexpr char kGesture[] = "record-take";
  doc->Stop();
  const int id = doc->AddItem(ItemKind::Camera, name, kGesture);
  Item* take = doc->EditItem(id, "Record take", kGesture);
  take->keys.clear();
  take->views.clear();
  for (const TakeKey& key : keys) {
    take->keys.push_back(key.frame);
    take->views.push_back(ViewOf(key.pose, key.fov));
  }
  char detail[48];
  std::snprintf(detail, sizeof(detail), "Recorded, %.1f s", seconds);
  take->detail = detail;
  const int last = keys.back().frame;
  if (last >= doc->shot().length) doc->EditShot("Record take", kGesture)->length = last + 1;
  doc->EndGesture();
  doc->SetPlayhead(0);
  return id;
}

}  // namespace bf6d
