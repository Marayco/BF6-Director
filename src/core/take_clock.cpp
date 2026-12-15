#include "core/take_clock.h"

#include <algorithm>
#include <cmath>

namespace bf6d {

TickClock::TickClock(uint32_t most) : at_(most) {}

TickClock::TickClock(const TickClock& other) : at_(other.at_), count_(other.ticks()) {}

TickClock& TickClock::operator=(const TickClock& other) {
  if (this != &other) {
    at_ = other.at_;
    count_.store(other.ticks(), std::memory_order_release);
  }
  return *this;
}

void TickClock::Reset() { count_.store(0, std::memory_order_release); }

bool TickClock::Mark(uint32_t tick, double seconds) {
  const uint32_t count = count_.load(std::memory_order_relaxed);
  if (tick != count || tick >= at_.size() || !std::isfinite(seconds)) return false;
  if (count > 0 && seconds < at_[count - 1]) return false;
  at_[tick] = seconds;
  // The moment is written before the count says it is there: a reader never sees a tick without one.
  count_.store(count + 1, std::memory_order_release);
  return true;
}

uint32_t TickClock::TickAt(double seconds) const {
  const uint32_t count = ticks();
  if (count == 0 || !(seconds > at_[0])) return 0;   // also for a moment that is no number
  // The first tick that began after the moment; the one before it was being made then.
  const auto begin = at_.begin();
  const auto after = std::upper_bound(begin, begin + count, seconds);
  return static_cast<uint32_t>(after - begin) - 1;
}

double TickClock::SecondsOf(uint32_t tick) const {
  const uint32_t count = ticks();
  if (count == 0) return 0;
  return at_[std::min(tick, count - 1)];
}

double TickClock::length() const {
  const uint32_t count = ticks();
  return count ? at_[count - 1] : 0;
}

bool SecondsIn(const SceneSpan& span, double time, double* seconds) {
  if (span.item == 0 || !(span.fps > 0) || !(span.seconds > 0) || !(span.lead >= 0) || !std::isfinite(time)) return false;
  const double into = (time - span.start) / span.fps + span.lead;
  // A little room at the end: the film's last frame of the take is the recording's last moment.
  if (time < span.start || into > span.seconds + 1e-9) return false;
  *seconds = std::min(into, span.seconds);
  return true;
}

double EndOf(const SceneSpan& span) {
  if (span.item == 0 || !(span.fps > 0) || !(span.seconds > span.lead) || !(span.lead >= 0)) return 0;
  return span.start + (span.seconds - span.lead) * span.fps;
}

}  // namespace bf6d
