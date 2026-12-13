#pragma once

// Keyframeable Look (DoF focus/blur, exposure shift, fade) and Speed-Ramp (time-remap) curves
// on a shot's timeline. Pure core math: nothing here touches the game or the UI.

#include <cstdint>
#include <string_view>
#include <vector>

#include "core/key_ease.h"

namespace bf6d {

enum class LookChannel : uint8_t {
  DofFocus,  // metres (0.1..500)
  DofBlur,   // blur amount (0..2)
  Exposure,  // EV compensation shift (-6..6)
  Fade,      // black fade amount (0..1)
};
inline constexpr int kLookChannelCount = 4;

struct LookKey {
  int frame = 0;
  float value = 0.0f;
  KeyEase ease = KeyEase::Smooth;
};

struct SpeedKey {
  int frame = 0;
  float speed = 1.0f;  // multiplier on top of Document::speed() (0.05..4.0)
  KeyEase ease = KeyEase::Smooth;
};

inline constexpr float kMinRampSpeed = 0.05f;
inline constexpr float kMaxRampSpeed = 4.0f;
inline constexpr int kMaxRampedExportFrames = 100000;

const char* LookChannelName(LookChannel channel);
bool LookChannelFromName(std::string_view name, LookChannel* out);
float ClampLookValue(LookChannel channel, float value);
float ClampRampSpeed(float speed);

// Upserts a key at `frame` (sorted ascending, unique frames) or removes the key at `frame`.
void SetLookKey(std::vector<LookKey>* keys, int frame, float value, KeyEase ease = KeyEase::Smooth);
bool RemoveLookKey(std::vector<LookKey>* keys, int frame);
void SetSpeedKey(std::vector<SpeedKey>* keys, int frame, float speed, KeyEase ease = KeyEase::Smooth);
bool RemoveSpeedKey(std::vector<SpeedKey>* keys, int frame);

// Evaluates a scalar keyframe curve at `frame`. Uses monotone cubic Hermite (no overshoot) for
// Smooth, smoothstep/cubic shaping for Ease/EaseIn/EaseOut, linear for Linear, and step for Hold.
// Returns false when `keys` is empty.
bool SampleLookCurve(const std::vector<LookKey>& keys, double frame, float* out);
// Evaluates the timeline speed multiplier at `frame` (1.0 when `keys` is empty).
float SampleSpeedRamp(const std::vector<SpeedKey>& keys, double frame);

// Computes Euclidean DoF focus distance in metres from `camera_pos` to an actor standing at
// `actor_feet` (aimed at chest height +1.35 m), clamped to valid DoF focus range.
float AutoFocusDistance(const float camera_pos[3], const float actor_feet[3]);

// Integrates film-frame timestamps for every output video frame of an export that uses a speed
// ramp (`keys` non-empty). Returns an empty vector when inputs are degenerate (`last <= first`).
std::vector<double> BuildRampedFrames(int first, int last, int film_fps, int out_fps, double base_speed,
                                      const std::vector<SpeedKey>& keys);

}  // namespace bf6d
