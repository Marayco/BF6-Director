#pragma once

// Record mode's recorder: while a take runs, the view the game shows is sampled on every frame
// it presents (core/take.h TakeRecorder), with the moment it was presented. Starting and ending
// the take, and what the game and the editor do meanwhile, is plugin/free_camera.h's.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/take.h"
#include "core/walk_plan.h"

namespace bf6d::record {

// A new take, empty.
void Begin();
// One frame the game presents: its view is sampled, while a take runs. On the presenting
// thread; it waits for nothing but the recorder's own lock.
void Frame();
// Ends the take and gives its samples; nothing more is sampled.
std::vector<TakeSample> End();
// The person's soldier as he went in the take last ended (End): where he stood and the way he faced,
// sampled with each frame. Given once: a second call is empty.
std::vector<BodySample> TakeBody();

struct State {
  bool on = false;
  double elapsed = 0;      // since the take began, by the clock: what the timer shows
  double seconds = 0;      // from the first view sampled to the latest
  size_t samples = 0;      // kept so far (a repeat of the view before is not kept)
  uint64_t frames = 0;     // frames presented during the take
  uint64_t missed = 0;     // of those, frames whose view could not be read
  size_t body = 0;         // samples of the person's soldier so far
};
State Get();

}  // namespace bf6d::record
