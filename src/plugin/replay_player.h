#pragma once

// A take, played back onto the world that is running.
//
// The tap (plugin/replay_tap.h) keeps a take of the game's state streams. The player puts the
// take's moments back: at the end of each of the game's ticks it gives every object of the
// transform stream the state the take holds for it at the playhead, through the stream's own
// reader, the way the game's replay player would. The objects are the live ones: nothing is made a
// second time.
//
// How it gets its turn: the state stream manager's end-of-tick call (table slot 31) is pointed
// at a function of the plugin through a table probe; the function does its work while the
// tick's frame is still open and hands the call on unchanged. No code is patched.
//
// Two ways a state gets onto an object, both off until asked for:
//  - in place: an object the game itself wrote in this tick has a fresh state, and that state
//    takes the take's transform where it lies. Nothing of the game's is called.
//  - the reader: an object at rest is handed to the stream's reader, which makes it a new state.
//    ONLY for objects the game never writes itself. One that the game writes too ends the game:
//    in the same tick (crash 4) and also when the game writes it a tick later, which it does for
//    anything it moves (crash 5: soldiers' and vehicles' transforms, rewritten by the game the
//    tick after they were handed over). An object that changes in a take is one the game writes,
//    so the reader is not a way to play a take; it is kept for objects set by hand.
// Every address read is read guarded, every id is looked up in the recorder's own map first, and
// each record is checked to be the live view's object of that id.
//
// What it plays so far: where things are (stream 3). Not yet: poses, objects that the take makes
// or ends, the camera. A take is only good in the run of the game it was recorded in.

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
  bool in_place = false;       // fresh states take the take's transform where they lie
  bool reader = false;         // objects at rest go through the game's reader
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
  uint64_t fed = 0;            // states handed to the reader
  uint64_t feeds = 0;          // calls of the reader
  uint64_t odd_returns = 0;    // the reader gave back another address than the end of its commands
  uint64_t written = 0;        // states the game wrote in the tick, overwritten in place
  uint32_t touched = 0;        // objects whose own transform is kept for the stop
  // The last tick.
  uint32_t wanted = 0;         // objects the take has a plain transform for at the playhead
  uint32_t not_there = 0;      // not alive at that moment of the take
  uint32_t other = 0;          // a state of a kind that is not played
  uint32_t gone = 0;           // no longer in the game (or not this view's object)
  uint32_t orphans = 0;        // their parent is no longer in the game
  uint32_t game_wrote = 0;     // written by the game in this tick, whatever kind their state is
  uint32_t last_fed = 0;
  uint32_t last_written = 0;
  uint32_t waiting = 0;        // due, left for the next tick (the most a tick hands over)
  uint32_t resting = 0;        // due, but at rest: the game wrote no state for them to take
  uint32_t frame_version = 0;
  double ms_last = 0;
  double ms_worst = 0;
};

void Init(bool supported_build);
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
// The two ways a state gets onto an object (above). Both start off.
void SetInPlace(bool on);
void SetReader(bool on);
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
