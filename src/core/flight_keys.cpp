#include "core/flight_keys.h"

#include <string_view>

#include "core/director_keys.h"

namespace bf6d {
namespace {

void Copy(const Keymap& keys, std::string_view id, int out[2]) {
  for (int slot = 0; slot < 2; ++slot) out[slot] = keys.Get(id, slot).key;
}

bool AnyDown(const bool down[256], const int keys[2]) {
  for (int slot = 0; slot < 2; ++slot) {
    const int key = keys[slot];
    if (key > 0 && key < 256 && down[key]) return true;
  }
  return false;
}

float Axis(const bool down[256], const int plus[2], const int minus[2]) {
  return (AnyDown(down, plus) ? 1.0f : 0.0f) - (AnyDown(down, minus) ? 1.0f : 0.0f);
}

}  // namespace

FlightHeldKeys HeldKeysOf(const Keymap& keys) {
  FlightHeldKeys held;
  Copy(keys, "fly-forward", held.forward);
  Copy(keys, "fly-back", held.back);
  Copy(keys, "fly-left", held.left);
  Copy(keys, "fly-right", held.right);
  Copy(keys, "fly-up", held.up);
  Copy(keys, "fly-down", held.down);
  Copy(keys, "roll-left", held.roll_left);
  Copy(keys, "roll-right", held.roll_right);
  Copy(keys, "fly-fast", held.fast);
  Copy(keys, "fly-slow", held.slow);
  return held;
}

void ReadHeldKeys(const FlightHeldKeys& keys, const bool down[256], FlyInput* input) {
  input->forward = Axis(down, keys.forward, keys.back);
  input->right = Axis(down, keys.right, keys.left);
  input->up = Axis(down, keys.up, keys.down);
  input->roll = Axis(down, keys.roll_right, keys.roll_left);
  input->speed_scale = (AnyDown(down, keys.fast) ? 4.0f : 1.0f) * (AnyDown(down, keys.slow) ? 0.25f : 1.0f);
}

FlightPress FlightPressOf(const Keymap& keys, const Chord& pressed, bool flying, bool editor) {
  const KeyBinding* binding = BindingForPress(keys, pressed, flying, editor);
  if (!binding) {
    // The flight's speed answers over the editor too, as MGSV Director's minus and plus do whenever
    // its free camera is on (regression, 2026-12-08: they counted only while the right button flew
    // the camera). A key of the editor's own comes first (BindingForPress above).
    binding = BindingForPress(keys, pressed, true, editor);
    if (!binding || (binding->id != "speed-up" && binding->id != "speed-down")) return FlightPress::None;
  }
  if (binding->id == "level") return FlightPress::Level;
  if (binding->id == "speed-up") return FlightPress::Faster;
  if (binding->id == "speed-down") return FlightPress::Slower;
  return FlightPress::None;
}

}  // namespace bf6d
