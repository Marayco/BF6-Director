#pragma once

// A take of the scene: what the game drew, recorded and given back.
//
// Every tick the game sets the transform and the parts of each soldier and vehicle through two calls
// of its transform stream (found with the census, plugin/replay_census.h; proven by moving one
// helicopter inside its own call). While a take is recorded both calls pass through the plugin, which
// keeps what they were given (core/write_take.h) and lets them go on unchanged. While a take is
// shown they pass through the plugin again, and an object the take knows is given what it was given
// in the tick that is shown instead of what the game has for it now: the game draws the recorded
// moment. Everything else passes as it came, and the moment the take is no longer shown the game's
// next write is its own again. Nothing is written from outside the game's own calls, so the two
// never write one object in one tick.
//
// A take holds objects by their handles, so it is good for as long as those objects live: in the
// run of the game it was recorded in, and until the level's soldiers and vehicles are made anew.
//
// The take, the census and the recorder's player all stand on the same calls: one at a time.

#include <cstddef>
#include <cstdint>
#include <string>

#include "core/write_take.h"

namespace bf6d::scene_take {

struct State {
  bool supported = false;
  bool recording = false;
  bool showing = false;        // a take is given back to the game's calls
  bool playing = false;        // and its moment moves
  bool have = false;           // there is a finished take
  bool at_end = false;
  write_take::Counts counts;   // of the take that is recorded or held
  double seconds = 0;          // the take's length on the wall's clock
  double tick_seconds = 0;
  double playhead = 0;         // ticks
  double rate = 1;
  uint64_t game_ticks = 0;     // ticks of the game since recording or showing began
  uint64_t given_sets = 0;     // transforms of the game's own that went on as the take's
  uint64_t given_parts = 0;    // parts calls that did
  uint64_t other_parts = 0;    // parts calls the take had other numbers of parts for: left the game's
  uint64_t unreadable = 0;     // calls whose data could not be read: passed as they came
  uint64_t view_left = 0;      // transforms of the view's own that stayed the game's
  bool view_take = false;      // the view's transforms are shown from the take as well
  bool resting = false;        // shown, but nothing of it given now (the film is outside its place)
  double shown_seconds = 0;    // when in the recording the tick under the playhead began
  std::string ended_by;        // why the last recording ended: "asked", "full", "time"
};

void Init(bool supported_build);
// Starts a new take; the one before is let go. `budget` bytes of memory at most, `most_seconds` of
// recording at most (0: until End or the budget is used up).
bool Record(size_t budget, double most_seconds, std::string* error);
// Ends the recording. The take stays to be shown.
bool End(std::string* error);
// Shows the take from its playhead on, at `rate` takes a second of the wall (below 0: backwards).
bool Play(double rate, std::string* error);
// Shows the moment under the playhead and holds it.
bool Pause(std::string* error);
// Shows the moment `tick`. Holds unless it was playing.
bool Seek(double tick, std::string* error);
// Shows the moment that was `seconds` into the recording, by the recording's own clock, and holds
// it. For the film, whose time does not go by the game's ticks.
bool ShowAt(double seconds, std::string* error);
// Shown, but nothing of the take is given for now: every call passes as it came, at no cost of taking
// the calls back and again. ShowAt, Seek, Play and Pause end it; so does Stop.
void Rest();
// Whether a shown take gives the view its recorded transforms too (the camera goes where it was in
// the recording) or leaves the view the game's: the director's camera. Left, unless said.
void ViewToo(bool take);
// The game's calls are its own again; the take stays.
bool Stop(std::string* error);
// Lets the take go. Refused while it is recorded or shown.
bool Drop(std::string* error);
// Recording, showing or kept (KeepCalls): the calls pass through the plugin.
bool On();
// Keeps the calls passing through the plugin while no take is recorded or shown, for the vehicles'
// pins (plugin/drawn_pins.h), which are given their rows in the same call; or lets them go again
// (they stay while a take is recorded or shown). False with why when they cannot be had (the census
// or the recorder's player stands on them).
bool KeepCalls(bool wanted, std::string* error);
// Which take it is: another number with every take that is begun or let go. Whoever keeps a place for
// a take (the film) knows by it that the take is still the one.
uint64_t Generation();
State Get();
// Stop, for the plugin's end; Free once no call can still be inside the plugin.
void Shutdown();
void Free();

}  // namespace bf6d::scene_take
