#pragma once

// The game's replay recorder, listened to: every tick it records, copied into a take of the
// director's own (core/replay_take.h).
//
// A take starts when the tap goes on (or is cleared): its first tick brings, as the take's base,
// a copy of the recorder's own table of everything alive, so that base and ticks together say
// the whole state at any of its moments. Turning the tap on again starts a new take.
//
// With its recorder switched on (tools/live/replay_gate.py, before the game starts), the game
// gathers the records of a tick and ends the tick in a job, rplyStateStreamSerializeEnd, which
// packs them into the recorder's ring and frees them. The job's function is kept in a job
// description inside the state stream manager, a static object. The tap puts a function of the
// plugin's there (one aligned 8-byte exchange, after checking that it holds the game's own) and
// the game's own back when it stops; no code is patched. The plugin's function copies the tick's
// records and hands the call on unchanged.
//
// Reading only: nothing of the recorder is written, and what cannot be read whole is left out
// and counted. The addresses are those of build 1.0.387.51411; the tap is refused in any other.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/replay_take.h"

namespace bf6d::replay_tap {

struct State {
  bool supported = false;      // the build the addresses are known for
  bool on = false;
  bool recorder = false;       // the game's recorder is there (it was switched on at start-up)
  double seconds = 0;          // since it went on
  uint64_t seen = 0;           // ticks that came by
  uint64_t kept = 0;           // of those, copied into the take
  uint64_t refused[6] = {};    // not copied, by replay_take::Copy
  uint64_t no_memory = 0;      // not copied: no memory for it
  // The take.
  size_t ticks = 0;
  size_t bytes = 0;
  size_t budget = 0;
  uint64_t dropped = 0;        // ticks let go for the budget
  double first_time = 0;
  double last_time = 0;
  // What was alive just before the take's first tick, from the recorder's own table.
  bool base = false;
  size_t base_objects = 0;
  size_t base_bytes = 0;
  double base_ms = 0;          // what copying it cost the game's thread
  uint64_t base_refused[6] = {};
  // The base with every tick since applied: what is alive now.
  size_t now_objects = 0;
  size_t now_bytes = 0;
  uint64_t orphans = 0;        // ends of an id the base and the ticks never made: 0 when they fit
  uint64_t blobless = 0;       // objects first heard of without a blob (some streams make theirs so)
  uint64_t made = 0;
  uint64_t ended = 0;
  // The newest tick.
  uint32_t number = 0;
  uint32_t records = 0;
  uint32_t tick_bytes = 0;
  uint32_t torn = 0;
  uint64_t torn_ever = 0;      // records the recorder had no room for, of all ticks seen
  // What a copy costs the game's thread, milliseconds.
  double copy_last = 0;
  double copy_mean = 0;
  double copy_worst = 0;
};

void Init(bool supported_build);
// Puts the plugin's function into the job description. Refused when it does not hold the game's.
bool Start(std::string* error);
// Puts the game's own back and waits for a job still on its way into the plugin's function.
// False when one may still be: the plugin must then stay mapped.
bool Stop();
State Get();

// The take. The budget is bytes of memory; the oldest ticks go when it is full.
void Clear();
void SetBudget(size_t bytes);
// What the newest tick repeats of the one before. False with fewer than two ticks.
bool Repeats(replay_take::Repeat* out);
// What each id takes of the newest tick, the largest first.
std::vector<replay_take::Share> Shares();
// Hands the take to `use`, held still for as long as it runs. Only while the tap is off (a tick
// must not wait for the reader) and only a take with a tick in it.
bool WithTake(void (*use)(const replay_take::Take& take, void* context), void* context, std::string* error);
// The take as a file (core/replay_take.h). Only while the tap is off: writing takes seconds.
bool Save(const std::wstring& path, uint64_t* bytes, std::string* error);

}  // namespace bf6d::replay_tap
