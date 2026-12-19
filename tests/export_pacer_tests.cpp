#include "core/export_pacer.h"

#include <algorithm>
#include <cmath>

#include "check.h"

using namespace bf6d;

namespace {

// Runs `frames` frames each taking `take(i)` wall seconds; returns the worst gap, in video frames,
// between where the world is when a frame is placed and where that frame wants it.
template <typename Take>
double WorstGap(int frames, double planned, Take take) {
  const double per = 1.0 / 60.0;
  ExportPacer pacer(per, planned);
  double now = 0, world = 0, scale = 0, worst = 0;
  for (int i = 0; i < frames; ++i) {
    if (i > 0) {
      const double dt = take(i - 1);
      world += scale * dt;
      now += dt;
    }
    if (i >= 15) worst = std::max(worst, std::fabs(world - i * per) / per);
    scale = pacer.Next(i, now);
  }
  return worst;
}

// The user's video of 2026-12-18: drawn at 2x, 0.27 s a frame where the plan said 0.12. Slowed for
// the plan, the world ran 2.2 times too fast.
void FollowsFramesSlowerThanPlanned() {
  CHECK(WorstGap(554, 0.12, [](int) { return 0.27; }) < 0.05);
}

void FollowsFramesFasterThanPlanned() {
  CHECK(WorstGap(300, 0.27, [](int) { return 0.12; }) < 0.05);
}

// Frames that do not take the same time each, and a slow stretch. (A single hitch cannot be foreseen:\r\n// the world runs on through it and the frames after it make it good.)
void FollowsUnevenFrames() {
  const double worst = WorstGap(600, 0.12, [](int i) {
    if (i % 3 == 1) return i > 300 ? 0.3 : 0.17;
    return i > 300 ? 0.25 : 0.14;
  });
  CHECK(worst < 1.5);   // the step into the slow stretch costs about one frame, once
}

void NeverStopsOrRaces() {
  ExportPacer pacer(1.0 / 60.0, 0.12);
  const double nominal = (1.0 / 60.0) / 0.12;
  CHECK(pacer.Next(0, 0.0) > 0);
  const double after_hitch = pacer.Next(1, 5.0);   // a frame took five seconds
  CHECK(after_hitch >= 0.05 * nominal - 1e-12);
  CHECK(after_hitch <= 4.0 * nominal + 1e-12);
}

}  // namespace

int main() {
  FollowsFramesSlowerThanPlanned();
  FollowsFramesFasterThanPlanned();
  FollowsUnevenFrames();
  NeverStopsOrRaces();
  return test::Finish("export_pacer_tests");
}
