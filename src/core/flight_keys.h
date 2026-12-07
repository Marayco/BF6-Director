#pragma once

// The keys the flight reads, as the person set them (Settings > Keys, core/keymap.h): the
// ones held to fly, read at every step, and the presses the flight acts on itself (level the
// camera, fly faster, fly slower). The defaults are MGSV Director's: W A S D, Space and E up,
// Ctrl and Q down, Z and C roll, Shift four times faster, Alt four times slower, R levels,
// plus and minus change the speed.

#include "core/fly_camera.h"
#include "core/keymap.h"

namespace bf6d {

// The held keys by what they do, two each, as virtual-key codes; 0 is none. Plain numbers, so
// the flight can keep a copy and read it without locks or strings.
struct FlightHeldKeys {
  int forward[2] = {};
  int back[2] = {};
  int left[2] = {};
  int right[2] = {};
  int up[2] = {};
  int down[2] = {};
  int roll_left[2] = {};
  int roll_right[2] = {};
  int fast[2] = {};
  int slow[2] = {};
};

FlightHeldKeys HeldKeysOf(const Keymap& keys);

// What the keys held now ask of a step: the forward, right, up, roll and speed_scale of
// `input`; the mouse's part is left as it is. `down` is indexed by virtual-key code, with
// Shift, Ctrl and Alt as their generic codes (0x10 to 0x12).
void ReadHeldKeys(const FlightHeldKeys& keys, const bool down[256], FlyInput* input);

enum class FlightPress { None, Level, Faster, Slower };

// What a press does for the flight, by core/director_keys.h's BindingForPress: `flying`, the
// right mouse button flies the camera; `editor`, the editor is up.
FlightPress FlightPressOf(const Keymap& keys, const Chord& pressed, bool flying, bool editor);

}  // namespace bf6d
