#pragma once

// A take, played back onto the world that is running.
//
// The tap (plugin/replay_tap.h) keeps a take of the game's state streams. The player puts the
// take's moments back onto the live objects: each tick, every object of the transform stream gets
// the transform the take holds for it at the playhead. Nothing is made a second time.
//
// How a transform gets onto an object: through the stream's own setter, the function every writer
// of the game calls. It begins a write the way the game does, so an object the game wrote in the
// same tick is no trouble, and the picture follows. Two things were tried before and are gone:
//  - the stream's reader (what the game's replay player would call). It ends the game for any
//    object the game writes itself, in the same tick or a later one (crashes 4 and 5).
//  - writing the floats of a state where they lie. Safe, and the picture never hears of it.
//
// How it gets its turn, through table probes (no code is patched):
//  - the state stream manager's end-of-tick call (slot 31): the player sets every object whose
//    transform is not the take's;
//  - the setter itself (the stream's main interface, slot 7): a write of the game's own for an
//    object the take is showing carries the take's transform instead, so the two do not take
//    turns on something the game moves every tick.
// Every address read is read guarded, every id is looked up in the recorder's own map first, and
// each record is checked to be the live view's object of that id.
//
// What it plays so far: where things are (stream 3, plain transforms). Not yet: poses, the parts
// of an object made of several, objects that the take makes or ends, the camera. A take is only
// good in the run of the game it was recorded in.
#include <cstddef>
#include <cstdint>
#include <string>

namespace bf6d::replay_player {

struct State {
  bool supported = false;
  bool loaded = false;         // a track was built from the take
  bool installed = false;      // the end-of-tick call passes through the player
  bool playing = false;
  bool dry = false;            // looks and counts, writes nothing
  bool swap = true;            // the game's own writes of a shown object carry the take's transform
  bool at_end = false;
  bool failed = false;
  std::string failure;
  bool restored = true;        // false after a stop that could not put the world back
  // The track.
  size_t objects = 0;
  size_t states = 0;
  size_t ticks = 0;
  size_t bytes = 0;
  double tick_seconds = 0;
  double load_ms = 0;
  double playhead = 0;         // ticks
  double rate = 1;
  // Since it was installed.
  uint64_t game_ticks = 0;     // end-of-tick calls it worked in
  uint64_t no_frame = 0;       // calls without an open frame: nothing was done
  uint64_t busy = 0;           // calls that found the player being changed: nothing was done
  uint64_t set = 0;            // transforms the player set at the end of a tick
  uint64_t swapped = 0;        // writes of the game's own that carried the take's transform
  uint32_t touched = 0;        // objects whose own transform is kept for the stop
  // The last tick.
  uint32_t wanted = 0;         // objects the take has a plain transform for at the playhead
  uint32_t not_there = 0;      // not alive at that moment of the take
  uint32_t other = 0;          // a state of a kind that is not played
  uint32_t gone = 0;           // no longer in the game (or not this view's object)
  uint32_t game_wrote = 0;     // of the wanted: have a state made in this tick
  uint32_t differ = 0;         // of the wanted: did not hold the take's transform when the tick ended
  uint32_t last_set = 0;       // of those: set by the player
  uint32_t waiting = 0;        // of those: left for the next tick (the most a tick sets)
  uint32_t frame_version = 0;
  double ms_last = 0;
  double ms_worst = 0;
};

void Init(bool supported_build);
// The object the game's own code sets transforms through, and its table of calls: for the census
// (plugin/replay_census.h). Refused while the player shows a take, and when the game's streams are
// not what is expected.
bool TransformCalls(uintptr_t* main, uintptr_t* table, std::string* error);
// Builds the track from the tap's take (tap off). With `still_too`, objects that never change in
// the take are kept too: for looking, not for playing. Refused while installed.
bool Load(bool still_too, std::string* error);
// Shows the take at its playhead and runs on from there at `rate` takes a second of the wall
// (below 0: backwards). Loads the take when none is loaded.
bool Play(double rate, std::string* error);
// Holds the moment that is shown. Installs like Play, so a loaded take is shown still.
bool Pause(std::string* error);
// Shows the moment `tick`. Holds unless it was playing.
bool Seek(double tick, std::string* error);
// Looks and counts without writing anything, or stops doing so.
void SetDry(bool dry);
// Whether the game's own writes of a shown object carry the take's transform (on at the start).
// Off, the game and the player take turns on what the game moves: for measuring.
void SetSwap(bool on);
// Gives every object it moved the transform it had before, and the manager its own call back.
// False when the world could not be put back (the game's ticks did not come by); the call is the
// game's own again in any case.
bool Stop(std::string* error);
// Lets the track go. Refused while installed.
bool Unload(std::string* error);
State Get();
// Stop, for the plugin's end.
void Shutdown();

}  // namespace bf6d::replay_player
