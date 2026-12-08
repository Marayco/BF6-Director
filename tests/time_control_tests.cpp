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

// N never starts a film that is not playing: a playing film carries the camera along its path, and
// the person pressed N to let the world run. (PauseStep has no way to start a film; the live loop
// test checks that `film pause` on a frozen world leaves a stopped film stopped.)
void TestPauseNeverStartsAFilmThatIsNotPlaying() {
  PauseStep step = PauseOrUnpause(true, false, false);
  CHECK(!step.world_frozen && !step.film_held);
}

// N: the world and the film stop together and go together.
void TestPauseStopsAndStartsTheWorldAndTheFilmTogether() {
  PauseStep step;
  // Both going: both stop, the film held where it is.
  step = PauseOrUnpause(false, true, false);
  CHECK(step.world_frozen && step.film_held);
  // And on again from there: the held film goes on.
  step = PauseOrUnpause(true, true, true);
  CHECK(!step.world_frozen && !step.film_held);
  // The world running and the film stopped: the world freezes, and the film stays as it is.
  step = PauseOrUnpause(false, false, false);
  CHECK(step.world_frozen && !step.film_held);
  // A film playing through a frozen world is something moving: it is what stops.
  step = PauseOrUnpause(true, true, false);
  CHECK(step.world_frozen && step.film_held);
}

// The Play/Pause button while a film plays is the pause key: Pause while it moves, Play while N
// holds it (pressing it then lets the world and the film go on together).
void TestThePlayButtonShowsPlayWhileTheFilmIsHeld() {
  CHECK(PlayButtonShowsPause(true, false));
  CHECK(!PlayButtonShowsPause(true, true));
  CHECK(!PlayButtonShowsPause(false, false));
}

// A world that has just frozen lets a breath of its time go by, so the soldiers the person sees
// catch up with the ones the game moves (measured live 2026-12-08: after a freeze the first drag of
// the playhead left the drawn half of an actor standing for 0.7 s or more and then jumped him 30 cm;
// one breath right after the freeze, and every drag after that followed within 0.2 s). Only the
// step from running to frozen takes it: a world frozen again, or let go, does not.
void TestAWorldThatHasJustFrozenSettlesWithABreath() {
  const TimeControl running{};
  const TimeControl frozen = FreezeTime(running);
  CHECK(SettleOnFreezeMs(running, frozen) == kFreezeSettleMs);
  CHECK(kFreezeSettleMs >= 800);   // 0.55 to 0.75 s of breath was what it took, live
  CHECK(SettleOnFreezeMs(frozen, frozen) == 0);
  CHECK(SettleOnFreezeMs(frozen, ResumeTime(frozen)) == 0);
  CHECK(SettleOnFreezeMs(running, WithTimeScale(running, 0.25f)) == 0);
  // Slow motion that freezes is a freeze too.
  const TimeControl slow = WithTimeScale(running, 0.25f);
  CHECK(SettleOnFreezeMs(slow, FreezeTime(slow)) == kFreezeSettleMs);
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
  TestPauseNeverStartsAFilmThatIsNotPlaying();
  TestPauseStopsAndStartsTheWorldAndTheFilmTogether();
  TestThePlayButtonShowsPlayWhileTheFilmIsHeld();
  TestAWorldThatHasJustFrozenSettlesWithABreath();
  TestTheSettingsNameHashIsTheGames();
  return test::Finish("time_control_tests");
}
