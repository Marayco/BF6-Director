// Calm stage (World > Level): the level's own soldiers taken away, and taken away again whenever the
// mission brings new ones (a beat that starts later can spawn a wave), so that nobody but the film's
// actors walks into a take. The soldiers the level holds on to after a clear (the squad's) are not
// asked for again and again: only a count above what the last clear left makes it ask.
#pragma once

#include <cstddef>

namespace bf6d {

inline constexpr double kCalmEverySeconds = 3.0;   // at most one request this often

struct Calm {
  bool on = false;
  bool known = false;      // a clear has finished since calm was switched on
  size_t left = 0;         // the level's soldiers that clear left (not the person's own, not actors)
  double asked_at = -1e9;  // when the last clear was asked for, in seconds
};

// Whether to ask the stage to take the level's soldiers away now. `level_soldiers` counts the
// soldiers of the level as `left` does.
bool CalmClearsNow(const Calm& calm, size_t level_soldiers, bool busy, double now);
void CalmAsked(Calm* calm, double now);
void CalmCleared(Calm* calm, size_t left);
// On or off. Either way what was known of the level is forgotten.
void CalmSwitch(Calm* calm, bool on);

}  // namespace bf6d
