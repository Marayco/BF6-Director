#pragma once

// Film grain's colour (the Look page, Film grain's window; user, 2026-12-07: "film grain should
// have a saturation slider"). The game's grain is one grey pattern, which its colour scale
// (PostProcess ForceFilmGrainColorScale, three floats) scales channel by channel. Measured on the
// running game the same day, with the world frozen so that only the grain moved between two
// frames: at (10, 10, 10) the grain moved red, green and blue together (correlation 0.86 to 0.89,
// the rest the noise of an 8-bit copy of the frame); at (10, 0, 0) only red moved. So the grain
// can be given a colour, from grey (the game's own) to one hue at full strength, but it cannot be
// grains of many colours, as the dyes of colour film give.
//
// The colour is a hue and a saturation. Each channel is scaled by 1 - saturation x (1 - its share
// of the hue at full strength), so the strongest channel carries the whole amount and the grain is
// never stronger than its amount says.

namespace bf6d {

// The hue the grain's colour starts from: a warm orange.
constexpr float kGrainHueDefault = 30.0f;

// The least saturation the grain is given. Below it GrainScales writes grey, so that what is
// written reads back as what was given; ReadGrainScales reads anything under half of it as grey,
// clear of the rounding of the floats on the way.
constexpr float kGrainLeastSaturation = 1e-3f;

// The three scales for an amount (the strongest channel's), a saturation (0 grey to 1 the hue at
// full strength, brought into that range) and a hue in degrees (any; taken round the circle).
void GrainScales(float amount, float saturation, float hue, float scales[3]);

// What three scales say. False, and nothing set, when they do not force the grain (the strongest
// is below 0, as the game keeps them while it does not) or one is not a number. Otherwise *amount
// is the strongest and *saturation 0 to 1; *hue, 0 to 360, is set only when the grain has a colour
// to read it from: left as it was for grey grain and for none.
bool ReadGrainScales(const float scales[3], float* amount, float* saturation, float* hue);

}  // namespace bf6d
