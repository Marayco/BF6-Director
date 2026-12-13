#include "core/look_track.h"

#include <algorithm>
#include <cmath>

namespace bf6d {
namespace {

struct ScalarKey {
  int frame = 0;
  float value = 0.0f;
  KeyEase ease = KeyEase::Smooth;
};

template <typename Key, typename ValueOf>
bool SampleScalar(const std::vector<Key>& keys, double frame, ValueOf value_of, float* out) {
  if (keys.empty() || !out) return false;
  if (keys.size() == 1 || frame <= keys.front().frame) {
    *out = value_of(keys.front());
    return true;
  }
  if (frame >= keys.back().frame) {
    *out = value_of(keys.back());
    return true;
  }
  // Find segment [i, i+1] bracketing `frame`.
  size_t i = 0;
  while (i + 1 < keys.size() && frame > keys[i + 1].frame) ++i;
  const Key& a = keys[i];
  const Key& b = keys[i + 1];
  const double span = static_cast<double>(b.frame - a.frame);
  if (span <= 0.0) {
    *out = value_of(a);
    return true;
  }
  const double va = value_of(a);
  const double vb = value_of(b);
  if (a.ease == KeyEase::Hold) {
    *out = static_cast<float>(va);
    return true;
  }
  const double u = std::clamp((frame - a.frame) / span, 0.0, 1.0);
  if (a.ease == KeyEase::Linear || b.ease == KeyEase::Linear) {
    *out = static_cast<float>(va + (vb - va) * u);
    return true;
  }
  const bool zero_out = a.ease == KeyEase::Ease || a.ease == KeyEase::EaseOut;
  const bool zero_in = b.ease == KeyEase::Ease || b.ease == KeyEase::EaseIn;
  // Fritsch-Carlson monotone cubic Hermite slopes: C1 smooth with zero overshoot.
  auto slope_at = [&](size_t idx) -> double {
    if (idx == 0) {
      const double dx = keys[1].frame - keys[0].frame;
      return dx > 0 ? (value_of(keys[1]) - value_of(keys[0])) / dx : 0.0;
    }
    if (idx + 1 >= keys.size()) {
      const double dx = keys[idx].frame - keys[idx - 1].frame;
      return dx > 0 ? (value_of(keys[idx]) - value_of(keys[idx - 1])) / dx : 0.0;
    }
    const double dx0 = keys[idx].frame - keys[idx - 1].frame;
    const double dx1 = keys[idx + 1].frame - keys[idx].frame;
    if (dx0 <= 0 || dx1 <= 0) return 0.0;
    const double d0 = (value_of(keys[idx]) - value_of(keys[idx - 1])) / dx0;
    const double d1 = (value_of(keys[idx + 1]) - value_of(keys[idx])) / dx1;
    if (d0 * d1 <= 0.0) return 0.0;  // local extremum: flat tangent prevents overshoot
    const double w0 = 2.0 * dx1 + dx0;
    const double w1 = dx1 + 2.0 * dx0;
    return (w0 + w1) / (w0 / d0 + w1 / d1);
  };
  const double m0 = zero_out ? 0.0 : slope_at(i) * span;
  const double m1 = zero_in ? 0.0 : slope_at(i + 1) * span;
  const double u2 = u * u;
  const double u3 = u2 * u;
  const double h00 = 2.0 * u3 - 3.0 * u2 + 1.0;
  const double h10 = u3 - 2.0 * u2 + u;
  const double h01 = -2.0 * u3 + 3.0 * u2;
  const double h11 = u3 - u2;
  *out = static_cast<float>(h00 * va + h10 * m0 + h01 * vb + h11 * m1);
  return true;
}

}  // namespace

const char* LookChannelName(LookChannel channel) {
  switch (channel) {
    case LookChannel::DofFocus: return "dof-focus";
    case LookChannel::DofBlur: return "dof-blur";
    case LookChannel::Exposure: return "exposure";
    case LookChannel::Fade: return "fade";
  }
  return "dof-focus";
}

bool LookChannelFromName(std::string_view name, LookChannel* out) {
  if (!out) return false;
  if (name == "dof-focus" || name == "focus") {
    *out = LookChannel::DofFocus;
    return true;
  }
  if (name == "dof-blur" || name == "blur") {
    *out = LookChannel::DofBlur;
    return true;
  }
  if (name == "exposure" || name == "exposure-shift") {
    *out = LookChannel::Exposure;
    return true;
  }
  if (name == "fade") {
    *out = LookChannel::Fade;
    return true;
  }
  return false;
}

float ClampLookValue(LookChannel channel, float value) {
  if (!std::isfinite(value)) value = 0.0f;
  switch (channel) {
    case LookChannel::DofFocus: return std::clamp(value, 0.1f, 500.0f);
    case LookChannel::DofBlur: return std::clamp(value, 0.0f, 2.0f);
    case LookChannel::Exposure: return std::clamp(value, -6.0f, 6.0f);
    case LookChannel::Fade: return std::clamp(value, 0.0f, 1.0f);
  }
  return value;
}

float ClampRampSpeed(float speed) {
  if (!std::isfinite(speed)) return 1.0f;
  return std::clamp(speed, kMinRampSpeed, kMaxRampSpeed);
}

void SetLookKey(std::vector<LookKey>* keys, int frame, float value, KeyEase ease) {
  if (!keys) return;
  frame = std::max(0, frame);
  for (LookKey& k : *keys) {
    if (k.frame == frame) {
      k.value = value;
      k.ease = ease;
      return;
    }
  }
  keys->push_back(LookKey{frame, value, ease});
  std::sort(keys->begin(), keys->end(), [](const LookKey& a, const LookKey& b) { return a.frame < b.frame; });
}

bool RemoveLookKey(std::vector<LookKey>* keys, int frame) {
  if (!keys) return false;
  const auto it = std::find_if(keys->begin(), keys->end(), [frame](const LookKey& k) { return k.frame == frame; });
  if (it == keys->end()) return false;
  keys->erase(it);
  return true;
}

void SetSpeedKey(std::vector<SpeedKey>* keys, int frame, float speed, KeyEase ease) {
  if (!keys) return;
  frame = std::max(0, frame);
  speed = ClampRampSpeed(speed);
  for (SpeedKey& k : *keys) {
    if (k.frame == frame) {
      k.speed = speed;
      k.ease = ease;
      return;
    }
  }
  keys->push_back(SpeedKey{frame, speed, ease});
  std::sort(keys->begin(), keys->end(), [](const SpeedKey& a, const SpeedKey& b) { return a.frame < b.frame; });
}

bool RemoveSpeedKey(std::vector<SpeedKey>* keys, int frame) {
  if (!keys) return false;
  const auto it = std::find_if(keys->begin(), keys->end(), [frame](const SpeedKey& k) { return k.frame == frame; });
  if (it == keys->end()) return false;
  keys->erase(it);
  return true;
}

bool SampleLookCurve(const std::vector<LookKey>& keys, double frame, float* out) {
  return SampleScalar(keys, frame, [](const LookKey& k) { return k.value; }, out);
}

float SampleSpeedRamp(const std::vector<SpeedKey>& keys, double frame) {
  float value = 1.0f;
  if (!SampleScalar(keys, frame, [](const SpeedKey& k) { return k.speed; }, &value)) return 1.0f;
  return ClampRampSpeed(value);
}

float AutoFocusDistance(const float camera_pos[3], const float actor_feet[3]) {
  if (!camera_pos || !actor_feet) return 5.0f;
  const double dx = static_cast<double>(actor_feet[0]) - camera_pos[0];
  const double dy = (static_cast<double>(actor_feet[1]) + 1.35) - camera_pos[1];
  const double dz = static_cast<double>(actor_feet[2]) - camera_pos[2];
  const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
  return ClampLookValue(LookChannel::DofFocus, static_cast<float>(dist));
}

std::vector<double> BuildRampedFrames(int first, int last, int film_fps, int out_fps, double base_speed,
                                      const std::vector<SpeedKey>& keys) {
  std::vector<double> frames;
  if (last <= first || film_fps <= 0 || out_fps <= 0 || !(base_speed > 0.0) || !std::isfinite(base_speed)) return frames;
  const double ratio = base_speed * static_cast<double>(film_fps) / static_cast<double>(out_fps);
  double f = static_cast<double>(first);
  frames.push_back(f);
  while (f < static_cast<double>(last) - 1e-6 && static_cast<int>(frames.size()) < kMaxRampedExportFrames) {
    const double s1 = SampleSpeedRamp(keys, f);
    const double step1 = ratio * s1;
    const double mid = std::min(static_cast<double>(last), f + 0.5 * step1);
    const double s2 = SampleSpeedRamp(keys, mid);
    const double step = std::max(1e-4, ratio * s2);
    f += step;
    if (f >= static_cast<double>(last) - 1e-6) {
      frames.push_back(static_cast<double>(last));
      break;
    }
    frames.push_back(f);
  }
  return frames;
}

}  // namespace bf6d
