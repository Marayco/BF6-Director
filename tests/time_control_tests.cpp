#include <cmath>
#include <limits>

#include "check.h"
#include "core/game_settings.h"
#include "core/time_control.h"

using namespace bf6d;

namespace {

bool Near(float a, float b) { return std::fabs(a - b) <= 1e-5f; }

void TestTheWorldStartsRunning() {
  const TimeControl time;
  CHECK(!IsFrozen(time) && Near(time.scale, 1.0f));
}

void TestFreezingStopsTheWorldAndResumingPutsItBack() {
  TimeControl time = WithTimeScale(TimeControl{}, 0.5f);
  time = FreezeTime(time);
  CHECK(IsFrozen(time) && time.scale == 0.0f);
  time = ResumeTime(time);
  CHECK(!IsFrozen(time) && Near(time.scale, 0.5f));   // back to the slow motion it had
}

void TestFreezingTwiceRemembersTheSpeedNotTheStop() {
  TimeControl time = FreezeTime(FreezeTime(WithTimeScale(TimeControl{}, 0.25f)));
  CHECK(Near(ResumeTime(time).scale, 0.25f));
}

void TestResumingARunningWorldChangesNothing() {
  const TimeControl time = ResumeTime(WithTimeScale(TimeControl{}, 2.0f));
  CHECK(Near(time.scale, 2.0f));
}

void TestTheToggleAlternates() {
  TimeControl time;
  time = ToggleFreeze(time);
  CHECK(IsFrozen(time));
  time = ToggleFreeze(time);
  CHECK(!IsFrozen(time) && Near(time.scale, 1.0f));
}

void TestAScaleOfZeroIsAFreeze() {
  TimeControl time = WithTimeScale(WithTimeScale(TimeControl{}, 0.5f), 0.0f);
  CHECK(IsFrozen(time));
  CHECK(Near(ResumeTime(time).scale, 0.5f));
}

void TestTheScaleStaysInRange() {
  CHECK(Near(WithTimeScale(TimeControl{}, 99.0f).scale, kFastestTime));
  CHECK(IsFrozen(WithTimeScale(TimeControl{}, -3.0f)));
  const TimeControl before = WithTimeScale(TimeControl{}, 0.5f);
  const TimeControl after = WithTimeScale(before, std::numeric_limits<float>::quiet_NaN());
  CHECK(Near(after.scale, 0.5f));   // not a number: ignored
}

void TestSettingASpeedWhileFrozenUnfreezes() {
  const TimeControl time = WithTimeScale(FreezeTime(TimeControl{}), 0.25f);
  CHECK(!IsFrozen(time) && Near(time.scale, 0.25f));
}

void TestTheSpeedKeysWalkThePresets() {
  TimeControl time;
  time = StepTimeScale(time, -1);
  CHECK(Near(time.scale, 0.5f));
  time = StepTimeScale(time, -1);
  CHECK(Near(time.scale, 0.25f));
  time = StepTimeScale(time, -1);
  CHECK(Near(time.scale, 0.1f));
  time = StepTimeScale(time, -1);
  CHECK(Near(time.scale, 0.1f));      // the slowest preset
  time = StepTimeScale(time, 2);
  CHECK(Near(time.scale, 0.5f));
  time = StepTimeScale(time, 9);
  CHECK(Near(time.scale, 4.0f));      // the fastest
}

void TestASpeedBetweenPresetsStepsToTheNextOne() {
  CHECK(Near(StepTimeScale(WithTimeScale(TimeControl{}, 0.7f), 1).scale, 1.0f));
  CHECK(Near(StepTimeScale(WithTimeScale(TimeControl{}, 0.7f), -1).scale, 0.5f));
}

void TestTheSpeedKeysOnAFrozenWorldChangeWhatItResumesAt() {
  TimeControl time = FreezeTime(TimeControl{});
  time = StepTimeScale(time, -1);
  CHECK(IsFrozen(time));
  CHECK(Near(ResumeTime(time).scale, 0.5f));
}

// N: the world and the film stop together and go together.
void TestPauseStopsAndStartsTheWorldAndTheFilmTogether() {
  // Everything stands still: the world runs again and the film plays from where it is.
  PauseStep step = PauseOrUnpause(true, false, false, false);
  CHECK(!step.world_frozen && step.film_starts && !step.film_held);
  // Both going: both stop, the film held where it is.
  step = PauseOrUnpause(false, true, false, false);
  CHECK(step.world_frozen && step.film_held && !step.film_starts);
  // And on again from there: the held film goes on, it need not be started.
  step = PauseOrUnpause(true, true, true, false);
  CHECK(!step.world_frozen && !step.film_held && !step.film_starts);
  // The world running and the film stopped: the world freezes, and the film stays as it is.
  step = PauseOrUnpause(false, false, false, false);
  CHECK(step.world_frozen && !step.film_held && !step.film_starts);
  // A film on its last frame has nothing left to play: only the world goes on.
  step = PauseOrUnpause(true, false, false, true);
  CHECK(!step.world_frozen && !step.film_starts && !step.film_held);
  // A film playing through a frozen world is something moving: it is what stops.
  step = PauseOrUnpause(true, true, false, false);
  CHECK(step.world_frozen && step.film_held && !step.film_starts);
  // A held film on its last frame, the world frozen: the world goes on, the film is let go.
  step = PauseOrUnpause(true, true, true, true);
  CHECK(!step.world_frozen && !step.film_held && !step.film_starts);
}

void TestTheSettingsNameHashIsTheGames() {
  // Values from the running game's settings map (and tools/live/bf6live.py, which walks it).
  CHECK(SettingsNameHash("SimulationTime") == 0x1F808F83u);
  CHECK(SettingsNameHash("simulationtime") == 0x1F808F83u);   // names are compared without case
  CHECK(SettingsNameHash("Input") == 0x0AA85A73u);
  CHECK(SettingsNameHash("") == 0x1505u);
}

}  // namespace

int main() {
  TestTheWorldStartsRunning();
  TestFreezingStopsTheWorldAndResumingPutsItBack();
  TestFreezingTwiceRemembersTheSpeedNotTheStop();
  TestResumingARunningWorldChangesNothing();
  TestTheToggleAlternates();
  TestAScaleOfZeroIsAFreeze();
  TestTheScaleStaysInRange();
  TestSettingASpeedWhileFrozenUnfreezes();
  TestTheSpeedKeysWalkThePresets();
  TestASpeedBetweenPresetsStepsToTheNextOne();
  TestTheSpeedKeysOnAFrozenWorldChangeWhatItResumesAt();
  TestPauseStopsAndStartsTheWorldAndTheFilmTogether();
  TestTheSettingsNameHashIsTheGames();
  return test::Finish("time_control_tests");
}
