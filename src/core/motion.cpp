#include "core/motion.h"

#include <cmath>

namespace bf6d {

float Approach(float value, float target, float dt, float seconds) {
  if (!(seconds > 0) || !std::isfinite(value) || !std::isfinite(dt) || !std::isfinite(seconds)) return target;
  if (dt <= 0) return value;
  // An exponential approach: e^-3 is about 5% of the way left after `seconds`. A frame of any
  // length takes the share of the way that frames adding up to it would.
  const float left = std::exp(-3.0f * dt / seconds);
  const float next = target + (value - target) * left;
  if (std::fabs(next - target) <= 0.001f * std::fmax(1.0f, std::fabs(target))) return target;
  return next;
}

float EaseOut(float t) {
  if (!(t > 0)) return 0;
  if (t >= 1) return 1;
  const float u = 1 - t;
  return 1 - u * u * u;
}

}  // namespace bf6d
