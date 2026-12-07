#include "core/forced_value.h"

#include <cmath>

namespace bf6d {

bool ShownForcedVec(float game, float unset, float inverse, float* shown) {
  if (!std::isfinite(game)) return false;
  if (inverse > 0) {
    *shown = game > 0 ? inverse / game : unset;
    return true;
  }
  *shown = game < 0 ? unset : game;
  return true;
}

bool WrittenForcedVec(float shown, float inverse, float* game) {
  if (!std::isfinite(shown) || shown < 0) return false;
  if (inverse > 0) {
    if (shown <= 0) return false;
    *game = inverse / shown;
    return true;
  }
  *game = shown;
  return true;
}

float ShownForcedSwitch(int32_t game) { return game == 0 ? 0.0f : 1.0f; }

int32_t WrittenForcedSwitch(float shown) { return shown > 0.5f ? 1 : 0; }

}  // namespace bf6d
