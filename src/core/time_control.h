#pragma once

// The world's clock as the director sees it: how fast it runs, and whether it is frozen.
//
// A frozen world is a scale of 0 that remembers the speed it had, so unfreezing goes back
// to the slow motion that was set and not to full speed.

namespace bf6d {

constexpr float kFastestTime = 4.0f;

struct TimeControl {
  float scale = 1.0f;    // what the world runs at; 0 is frozen
  float resume = 1.0f;   // what it goes back to when unfrozen
};

bool IsFrozen(const TimeControl& time);
TimeControl FreezeTime(TimeControl time);
TimeControl ResumeTime(TimeControl time);
TimeControl ToggleFreeze(TimeControl time);
// Sets the speed. 0 or less freezes; more than the fastest is the fastest; not a number is
// ignored.
TimeControl WithTimeScale(TimeControl time, float scale);
// The speed keys: `steps` presets faster (negative: slower) through 0.1, 0.25, 0.5, 1, 2, 4.
// On a frozen world they change the speed it resumes at.
TimeControl StepTimeScale(TimeControl time, int steps);

// A world that has just frozen breathes this long (plugin/world_time.h Breathe: a 200th of its
// speed, so 5 ms of its own time) before it stands still. Without it the soldiers the person sees
// lag the ones the game moves the first time anything moves after a freeze (measured live
// 2026-12-08: a drag of the playhead after N left the drawn half of an actor standing for 0.7 s or
// more, then jumped him 30 cm; once 0.55 to 0.75 s of breath had gone by, every later move reached
// him within 0.2 s, even after seconds of standing still). Why the game needs it is not known.
inline constexpr int kFreezeSettleMs = 1000;
// How long a change of the clock from `before` to `after` breathes: kFreezeSettleMs when it froze a
// world that ran, else 0.
int SettleOnFreezeMs(const TimeControl& before, const TimeControl& after);

// The pause key (N): the world and the film stop together and go together. The timeline's
// Play/Pause button is the same key while a film plays.
struct PauseStep {
  bool world_frozen = false;   // what the world is to be
  bool film_held = false;      // a playing film waits where it is
};

// What the key does now. While anything moves (the world runs, or a film plays through a frozen
// world) everything stops: the world freezes and a playing film is held. While nothing moves
// everything goes: the world runs and a held film goes on. A film that is not playing stays as it
// is: N never starts one, since a playing film carries the camera along its path.
PauseStep PauseOrUnpause(bool world_frozen, bool film_playing, bool film_held);

// What the timeline's Play/Pause button shows: Pause while the film moves, Play while it stands
// or waits held for the pause key.
bool PlayButtonShowsPause(bool film_playing, bool film_held);

}  // namespace bf6d
