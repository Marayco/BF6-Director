#pragma once

// When a take of the scene was made, and where it lies on the film.
//
// A take of the scene (core/write_take.h) is kept by the game's ticks, and the game's ticks do not
// come evenly: about thirty a second, fewer under load, none through a hitch. The film's playhead
// moves in the film's own time. TickClock keeps the moment each tick began, on the recording's own
// clock, so that a moment of the film finds the tick that was being made then. SceneSpan says where
// on the film's timeline the recording lies.

#include <atomic>
#include <cstdint>
#include <vector>

namespace bf6d {

class TickClock {
 public:
  // Room for `most` ticks; more are not taken.
  explicit TickClock(uint32_t most);
  TickClock(const TickClock& other);
  TickClock& operator=(const TickClock& other);

  void Reset();
  // The tick `tick` began `seconds` into the recording. Ticks are told in order from 0, by one
  // thread at a time; one that is out of order, goes back in time or has no room is left out.
  bool Mark(uint32_t tick, double seconds);

  uint32_t ticks() const { return count_.load(std::memory_order_acquire); }
  // The tick that was being made at `seconds`: the last that began at or before it. The first
  // before the recording, the last after it, 0 for an empty clock.
  uint32_t TickAt(double seconds) const;
  // When a tick began; past the end, when the last one did.
  double SecondsOf(uint32_t tick) const;
  // When the last tick began.
  double length() const;

 private:
  std::vector<double> at_;
  std::atomic<uint32_t> count_{0};
};

// A take of the scene on the film's timeline.
struct SceneSpan {
  int item = 0;         // the film's item the take came with: the camera's take, or the actor
  int start = 0;        // the film's frame the take's place begins at
  double fps = 0;       // the film's frames a second
  double lead = 0;      // seconds of the recording that came before that frame
  double seconds = 0;   // the recording's whole length
};

// The recording's own seconds under the film's `time` (in frames). False outside the take's place,
// `seconds` then left as it was.
bool SecondsIn(const SceneSpan& span, double time, double* seconds);
// The film's frame the take's place ends at; 0 for none.
double EndOf(const SceneSpan& span);

}  // namespace bf6d
