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

// The pause key (N): the world and the film stop together and go together.
struct PauseStep {
  bool world_frozen = false;   // what the world is to be
  bool film_held = false;      // a playing film waits where it is
  bool film_starts = false;    // a film that was not playing plays from where it stands
};

// What the key does now. While anything moves (the world runs, or a film plays through a frozen
// world) everything stops: the world freezes and a playing film is held. While nothing moves
// everything goes: the world runs, a held film goes on, and a film that was not playing starts
// from where it stands, unless it stands on its last frame (`film_at_end`), where there is
// nothing left to play.
PauseStep PauseOrUnpause(bool world_frozen, bool film_playing, bool film_held, bool film_at_end);

}  // namespace bf6d
