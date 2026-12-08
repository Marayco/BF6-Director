#include "core/time_control.h"

#include <cmath>

namespace bf6d {
namespace {

constexpr float kPresets[] = {0.1f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f};
constexpr int kPresetCount = static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));

// One preset faster or slower than `scale`, which need not be a preset itself.
float NextPreset(float scale, bool faster) {
  if (faster) {
    for (int i = 0; i < kPresetCount; ++i) {
      if (kPresets[i] > scale + 0.001f) return kPresets[i];
    }
    return kPresets[kPresetCount - 1];
  }
  for (int i = kPresetCount - 1; i >= 0; --i) {
    if (kPresets[i] < scale - 0.001f) return kPresets[i];
  }
  return kPresets[0];
}

}  // namespace

bool IsFrozen(const TimeControl& time) { return time.scale <= 0.0f; }

TimeControl FreezeTime(TimeControl time) {
  if (!IsFrozen(time)) time.resume = time.scale;
  time.scale = 0.0f;
  return time;
}

TimeControl ResumeTime(TimeControl time) {
  if (IsFrozen(time)) time.scale = time.resume > 0.0f ? time.resume : 1.0f;
  return time;
}

TimeControl ToggleFreeze(TimeControl time) { return IsFrozen(time) ? ResumeTime(time) : FreezeTime(time); }

TimeControl WithTimeScale(TimeControl time, float scale) {
  if (!std::isfinite(scale)) return time;
  if (scale <= 0.0f) return FreezeTime(time);
  time.scale = scale > kFastestTime ? kFastestTime : scale;
  time.resume = time.scale;
  return time;
}

TimeControl StepTimeScale(TimeControl time, int steps) {
  float scale = IsFrozen(time) ? time.resume : time.scale;
  for (int i = 0; i < (steps < 0 ? -steps : steps); ++i) scale = NextPreset(scale, steps > 0);
  time.resume = scale;
  if (!IsFrozen(time)) time.scale = scale;
  return time;
}

PauseStep PauseOrUnpause(bool world_frozen, bool film_playing, bool film_held) {
  PauseStep step;
  const bool moving = !world_frozen || (film_playing && !film_held);
  if (moving) {
    step.world_frozen = true;
    step.film_held = film_playing;
  }
  return step;
}

bool PlayButtonShowsPause(bool film_playing, bool film_held) { return film_playing && !film_held; }

int SettleOnFreezeMs(const TimeControl& before, const TimeControl& after) {
  return !IsFrozen(before) && IsFrozen(after) ? kFreezeSettleMs : 0;
}

}  // namespace bf6d
