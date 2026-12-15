#pragma once

// The film's vehicles drawn where the film puts them (core/drawn_pose.h).
//
// The vehicles' keeper says, for each vehicle on a drive, which object the game draws for it and the
// pose the film has for it now. While there is a pin, the game's call that sets a drawn object's
// transform passes through the plugin (the scene take's hook, plugin/scene_take.h, kept for the
// pins), and a pinned vehicle's own call goes on with the film's pose in the place of its client
// copy's. Nothing is written from outside the game's own calls. A take that is shown comes first: an
// object it holds is given the take's transform.
//
// Only a call that comes from the vehicles' own update is ever given a pin, so a handle that went to
// another object can move nothing but a vehicle.

#include <cstdint>
#include <string>
#include <vector>

#include "core/drawn_pose.h"

namespace bf6d::drawn_pins {

struct State {
  bool supported = false;
  bool enabled = true;       // off: nothing is pinned, and the calls are let go
  bool holding = false;      // the game's calls pass through the plugin for the pins
  int pins = 0;
  uint64_t given = 0;        // calls of the game's that went on with a pin's pose
  uint64_t refused = 0;         // calls left as they came: the game's own place was too far from the pin to be that vehicle's
  float behind = 0;          // metres: the farthest the game's own place was from its pin since the last State
  float turn_off = 0;        // of a vehicle the game had within 5 cm of its pin: the largest difference
                             // between the game's own axes and the pin's (how well the two agree on a turn)
  std::string note;          // why the calls could not be kept, or empty
};

void Init(bool supported_build);
// Off: every pin goes and none is taken until it is on again (for the census and the recorder's
// player, which stand on the same calls).
void Enable(bool on);
bool Enabled();
// The keeper's: the pose of the drawn object `handle` from now on, and the handles that stay pinned.
void Put(uint32_t handle, const DrawnPose& pose);
void Keep(const std::vector<uint32_t>& handles);
// One pin goes at once: its vehicle is being wrecked, taken away or made anew.
void Drop(uint32_t handle);
// The game's side, in the middle of its call (`from`: where the call returns to). Any: whether there
// is a pin at all. Give: true with the rows to pass on (64 bytes) when `handle` is pinned; the
// game's own rows are read at `game_rows_at`.
bool Any();
bool Give(uintptr_t from, uint32_t handle, uint64_t game_rows_at, uint8_t* out);
State Get();
void Shutdown();

}  // namespace bf6d::drawn_pins