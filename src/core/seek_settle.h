#pragma once

namespace bf6d {

// A long jump can read back correctly once, then revert to the old mark
// for another simulation tick. Require a short continuous match only
// after a large miss. A new seek supersedes any previously pending one.
struct SeekSettle {
  double deadline = 0;
  double matched = -1;
  bool jumped = false;

  void Start(double now) {
    deadline = now + 2.5;
    matched = -1;
    jumped = false;
  }

  bool Waiting(double now, double distance) {
    if (now >= deadline) return false;
    if (distance > 0.12) {
      jumped |= distance > 0.5;
      matched = -1;
      return true;
    }
    if (jumped) {
      if (matched < 0) matched = now;
      if (now - matched < 0.050) return true;
    }
    deadline = 0;
    return false;
  }
};

}  // namespace bf6d
