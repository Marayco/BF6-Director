#pragma once

// The game's "Force" settings keep -1 while the game does not force them, and the level's own
// value applies. What the editor shows for what the game holds, and what it writes for what the
// editor was given (plugin/director.cpp writes the bytes).

#include <cstdint>

namespace bf6d {

// A forced value of one or more floats, all given the same value. Below 0 is not forced, and is
// shown as `unset`. With `inverse` above 0 the editor's value is `inverse` over the game's: a size
// for the game's scale of a texture, so that the larger the number, the larger the grain; 0 is not
// forced then either. False for a value that cannot be read (not a number, infinite).
bool ShownForcedVec(float game, float unset, float inverse, float* shown);

// What the game is given for the editor's `shown`. False when nothing is to be forced and the
// game's own value goes back instead: below 0, or with `inverse` 0 or below.
bool WrittenForcedVec(float shown, float inverse, float* game);

// A forced switch, an int: -1 is not forced, 0 and 1 are forced off and on. Not forced shows as
// on: forced on looked like the level's own where it was measured (film grain's moving and soft
// grain, 2026-12-07).
float ShownForcedSwitch(int32_t game);

// 1 for a switch shown on (above one half), else 0.
int32_t WrittenForcedSwitch(float shown);

}  // namespace bf6d
