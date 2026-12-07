#include "core/grain_tint.h"

#include <algorithm>
#include <cmath>

namespace bf6d {
namespace {

float Clamp01(float value) { return std::min(1.0f, std::max(0.0f, value)); }

// A hue at full strength: each channel 0 to 1, the strongest 1, the weakest 0.
void HueRgb(float hue, float rgb[3]) {
  float h = std::fmod(hue, 360.0f);
  if (h < 0) h += 360.0f;
  const float x = h / 60.0f;
  rgb[0] = Clamp01(std::fabs(x - 3.0f) - 1.0f);
  rgb[1] = Clamp01(2.0f - std::fabs(x - 2.0f));
  rgb[2] = Clamp01(2.0f - std::fabs(x - 4.0f));
}

// The hue of a colour whose channels are 0 to 1, in degrees 0 to 360.
float RgbHue(const float rgb[3]) {
  const float r = rgb[0];
  const float g = rgb[1];
  const float b = rgb[2];
  const float high = std::max({r, g, b});
  const float chroma = high - std::min({r, g, b});
  if (chroma <= 0) return 0;
  float sixths = 0;
  if (high == r) {
    sixths = std::fmod((g - b) / chroma, 6.0f);
  } else if (high == g) {
    sixths = (b - r) / chroma + 2.0f;
  } else {
    sixths = (r - g) / chroma + 4.0f;
  }
  float degrees = sixths * 60.0f;
  if (degrees < 0) degrees += 360.0f;
  return degrees >= 360.0f ? degrees - 360.0f : degrees;
}

}  // namespace

void GrainScales(float amount, float saturation, float hue, float scales[3]) {
  float s = Clamp01(std::isfinite(saturation) ? saturation : 0.0f);
  if (s < kGrainLeastSaturation) s = 0;   // too little to read back: grey
  float full[3] = {};
  HueRgb(std::isfinite(hue) ? hue : kGrainHueDefault, full);
  for (int k = 0; k < 3; ++k) scales[k] = amount * (1.0f - s * (1.0f - full[k]));
}

bool ReadGrainScales(const float scales[3], float* amount, float* saturation, float* hue) {
  for (int k = 0; k < 3; ++k) {
    if (!std::isfinite(scales[k])) return false;
  }
  const float most = std::max({scales[0], scales[1], scales[2]});
  if (most < 0) return false;
  *amount = most;
  *saturation = 0;
  if (most <= 0) return true;
  // Each channel's share of the amount, and how far the weakest is below it.
  float share[3] = {};
  for (int k = 0; k < 3; ++k) share[k] = Clamp01(scales[k] / most);
  const float s = 1.0f - std::min({share[0], share[1], share[2]});
  if (s < kGrainLeastSaturation * 0.5f) return true;   // grey: nothing written has less colour
  *saturation = s;
  // Undo the mix toward grey: the hue at full strength.
  float full[3] = {};
  for (int k = 0; k < 3; ++k) full[k] = Clamp01(1.0f - (1.0f - share[k]) / s);
  *hue = RgbHue(full);
  return true;
}

}  // namespace bf6d
