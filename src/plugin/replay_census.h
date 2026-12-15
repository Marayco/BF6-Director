#pragma once

// A census of the game's own writes to its transform stream.
//
// The game moves what it draws through five calls of the transform stream (plugin/replay_player.h
// says where they are): set the transform, set the parts, set the parent, set a value, and ask for
// the transform in the world. The recorder keeps only some of what passes there, and nothing of who
// called. While the census is on, each of the five passes through the plugin, which notes the
// object, what was given and where the call came from (core/write_census.h), and lets the call go
// on unchanged. Nothing of the game is written, with one exception that has to be asked for: Shift
// passes the game's own transform of one object on with its place moved, to see whether the picture
// follows what goes through that call. The game's next write after ShiftOff is its own again.
//
// It is how to find what the game writes for a thing that moves in the picture: start it, let the
// thing move, and ask which objects are near where it is.
//
// The census and the player both stand on the setter, so only one of them at a time.

#include <cstdint>
#include <string>

#include "core/write_census.h"

namespace bf6d::replay_census {

struct State {
  bool supported = false;
  bool on = false;
  bool counted = false;        // there is something to ask about
  double seconds = 0;          // how long it counted (so far, while on)
  uint64_t unreadable = 0;     // calls whose data could not be read: counted without it
  int64_t shift_handle = -1;   // the object whose transforms are passed on moved, or -1
  uint64_t shifted = 0;        // writes of the game's own that were
  write_census::Totals totals;
};

void Init(bool supported_build);
// Forgets what was counted and counts from now. Refused while the player shows a take.
bool Start(std::string* error);
// Gives the stream its own calls back. What was counted stays to be asked about.
bool Stop(std::string* error);
bool On();
// While on: every transform the game sets for `handle` goes on with `by` added to its place.
bool Shift(uint32_t handle, const float by[3], std::string* error);
void ShiftOff();
State Get();
// What was counted, or null before the first Start. It lives until Free.
const write_census::Census* Counted();
// Stop, for the plugin's end; Free once no call can still be inside the plugin.
void Shutdown();
void Free();

}  // namespace bf6d::replay_census
