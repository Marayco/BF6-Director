// Night on the World page: the sun switched off (WorldRender.OutdoorLightEnable) and the picture
// taken down by an exposure shift. Measured on the game's frames (2026-12-08, outdoors in the
// Prologue): the sun off alone leaves the whole level in shade with the game's metering brightening
// it again; with the exposure 1.5 EV lower it reads as a moonlit night. The sky stays drawn.
#pragma once

namespace bf6d {

inline constexpr float kNightShift = -1.5f;   // EV, added to the person's own exposure shift
inline constexpr float kLeastShift = -3.0f;   // the Look page's exposure shift goes no lower

// What the director remembers of a night it made.
struct Night {
  bool on = false;
  float shift_before = 0;   // the exposure shift the person had before the night
};

// What the sun and the exposure shift are to be.
struct LightWrites {
  bool sun = true;
  float shift = 0;
};

// The night comes: the sun goes and the exposure shift is lowered from what it is now, or from what
// it was before the night if the director's night is still remembered (the sun brought back by hand
// in between), so that a second night is not twice as dark.
LightWrites NightComes(Night* night, float shift_now);

// The day comes: the sun, and the exposure shift as it was before the night. Without a night
// before it, the shift stays as it is.
LightWrites DayComes(Night* night, float shift_now);

// Whether the World page shows it as night: the director's night, with the sun still off.
bool IsNight(bool sun_on, const Night& night);

}  // namespace bf6d
