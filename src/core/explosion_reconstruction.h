#pragma once

#include "core/vehicle_cue.h"

#include <algorithm>

namespace bf6d {

// A removed wreck can still be burning when the user changes the target
// again. Remember the latest cue of each kind even if the original seek
// stayed after it. Only a completed drain retires the detached effects.
struct ExplosionCleanup {
  ExplosionTail tail;
  void Removed(int cue, bool airborne, bool discarded = false) {
    // A hidden track has no visible post-cue interval at any playhead.
    if (discarded) (airborne ? discard_air : discard_ground) = true;
    int& latest = airborne ? air : ground;
    latest = std::max(latest, cue);
    tail = {};
  }
  bool BeforeCue(double frame) const { return discard_ground || discard_air || frame < air || frame < ground; }
  bool Follow(double frame, double now, float scale, uint64_t presented = 0) {
    if (!BeforeCue(frame)) {
      tail = {};
      return false;
    }
    const bool needs_ground = discard_ground || frame < ground;
    if (tail.remaining <= 0 || (needs_ground && !draining_ground)) {
      draining_ground = needs_ground;
      first_present = 0;
      tail.Begin(now, !needs_ground);
      return true;
    }
    if (tail.Advance(now, scale)) {
      // The ground streak is drawn by the emitter, which caps the work
      // it does per present. On a slow client the world can finish first.
      // Reserve the last simulated second until the renderer catches up.
      // Leave room for the flight settle even if presents stop altogether.
      if (draining_ground && !first_present && scale > 4) first_present = presented;
      if (first_present && presented >= first_present &&
          presented - first_present < 150 && now < tail.deadline - 0.8)
        tail.remaining = std::max(tail.remaining, 1.0);
      return true;
    }
    discard_ground = discard_air = false;
    air = -1;
    if (draining_ground) ground = -1;
    return false;
  }

 private:
  int ground = -1;
  int air = -1;
  bool discard_ground = false, discard_air = false;
  bool draining_ground = false;
  uint64_t first_present = 0;
};

// A play request during a seek must finish reconstructing that exposure
// before it lets the film, camera and actors advance together.
struct ExplosionResume {
  bool NeedsCheck(bool sought) const { return !rolling || sought || waiting; }
  bool Hold(bool playing, bool sought, bool pending, double now) {
    if (!playing || !pending) waiting = false;
    else if (!rolling || sought) {
      waiting = true;
      deadline = now + 9.0;  // a failed vehicle must not lock playback
    }
    if (now >= deadline) waiting = false;
    rolling = playing;
    return waiting;
  }
  bool rolling = false;
  bool waiting = false;
  double deadline = 0;
};

}  // namespace bf6d
