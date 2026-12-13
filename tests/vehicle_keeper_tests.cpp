#include "core/vehicle_keeper.h"

#include <cmath>
#include <string>

#include "check.h"
#include "core/vehicle_kinds.h"

using namespace bf6d;

namespace {

void ExportCorrectsPersistentFlightDrift() {
  ExportPositionCorrection trim;
  const float target[3] = {-1085, 229, 245};
  const float turn[4] = {0, 0, 0, 1};
  const float drift[3] = {0.303f, -0.18f, -0.135f};
  float actual[3] = {};
  trim.Begin(1, 0);
  for (int i = 0; i < 6; ++i) {
    for (int j = 0; j < 3; ++j) actual[j] = target[j] + trim.offset[j] + drift[j];
    trim.Observe(target, actual, i * 60'000'000ll);
    if (!i) CHECK(trim.offset[0] == 0);  // previous pose still in transit
  }
  CHECK(VehiclePosedWithin(target, turn, actual, turn));
  CHECK(trim.offset[0] < -0.25f && trim.offset[1] > 0.12f);
  const float last = trim.offset[0];
  trim.Begin(2, 500'000'000);
  trim.Observe(target, target, 501'000'000);
  CHECK(trim.offset[0] == last);
  float nowhere[3] = {};
  trim.Observe(target, nowhere, 600'000'000);
  CHECK(trim.offset[0] == last);
  nowhere[0] = NAN;
  trim.Observe(target, nowhere, 700'000'000);
  CHECK(trim.offset[0] == last);
  for (int i = 0; i < 20; ++i) {
    actual[0] = target[0] - 1;
    trim.Observe(target, actual, 800'000'000 + i * 60'000'000ll);
  }
  CHECK(trim.offset[0] <= 2.0f && trim.offset[0] > 0);
  trim = {};
  // Scene frame 375: the old clamp left about half a metre of error.
  trim.Begin(1, 0);
  for (int i = 1; i <= 9; ++i) {
    actual[0] = target[0] + trim.offset[0] - 1.44f;
    actual[1] = target[1] + trim.offset[1] - 0.62f;
    actual[2] = target[2] + trim.offset[2] - 0.84f;
    trim.Observe(target, actual, i * 50'000'000ll);
  }
  CHECK(VehiclePosedWithin(target, turn, actual, turn));
  const float held = trim.offset[0];
  actual[0] = target[0] - 2.1f;
  trim.Observe(target, actual, 600'000'000ll);
  CHECK(trim.offset[0] == held);
  trim = {};
  CHECK(trim.offset[0] == 0 && trim.next_sample == 0);
  // At 1x the wheeled vehicle ran 6 cm ahead. Correct its lead without
  // moving the wheels off the road or chasing airborne displacements.
  trim.Begin(3, 0);
  actual[0] = target[0] - 0.04f;
  actual[1] = target[1];
  actual[2] = target[2] + 0.046f;
  trim.Observe(target, actual, 60'000'000, false);
  CHECK(trim.offset[0] > 0.02f && trim.offset[2] < -0.02f);
  actual[1] += 0.1f;
  for (int i = 1; i <= 20; ++i) trim.Observe(target, actual, (i + 1) * 60'000'000ll, false);
  CHECK(trim.offset[1] == 0.0f);
  CHECK(std::hypot(trim.offset[0], trim.offset[2]) <= 0.151f);
}

void ExportCorrectionDefersWhileFrozenAndSelfHeals() {
  ExportPositionCorrection trim;
  const float target[3] = {-960.0f, 238.08f, 194.0f};
  float actual[3] = {-960.0f, 237.5f, 194.0f};
  trim.Begin(1, 0);
  // Deferring during a matte pass freeze keeps Observe from winding up on stale samples.
  trim.Defer(50'000'000ll);
  trim.Observe(target, actual, 100'000'000ll, true);
  CHECK(trim.offset[1] == 0.0f);
  // Once unfrozen past the defer window, normal correction resumes.
  trim.Observe(target, actual, 120'000'000ll, true);
  CHECK(trim.offset[1] > 0.2f);
  // Simulate a wedged offset pushing the aircraft > 2 m off target.
  trim.offset[1] = -2.0f;
  actual[1] = target[1] - 2.49f;
  // First 3 transient outliers preserve the held offset (ignore one-off glitches).
  for (int i = 0; i < 3; ++i) trim.Observe(target, actual, 200'000'000ll + i * 50'000'000ll, true);
  CHECK(trim.offset[1] == -2.0f);
  // Sustained overshoot (>= 4 samples) decays the stale offset back toward 0 so it never deadlocks.
  for (int i = 3; i < 10; ++i) trim.Observe(target, actual, 200'000'000ll + i * 50'000'000ll, true);
  CHECK(std::fabs(trim.offset[1]) < 0.05f);
}

// Found in review (2026-12-09), not seen live: a vehicle made again after the one before it was destroyed
// or taken by the level kept that one's count of puts: it would at once have been left where the game held
// it, or taken away as thrown off after three puts, and while it was too young to go the stuck rule wrote
// its line to the log on every pass. A new vehicle's fight starts from nothing.
void AVehicleMadeAgainStartsItsFightAfresh() {
  VehicleFight fight;
  // The one before lost its fight and fell from the air.
  fight.unsettled = kVehicleStuckPuts;
  fight.settles = 3;
  fight.up = true;
  fight.placed_since = 4.0;
  fight.next_put = 99.0;
  fight.lift_at = 0;
  BeginVehicleFight(&fight, 12.0);
  CHECK(fight.unsettled == 0);
  CHECK(!VehicleStuck(fight.unsettled));
  CHECK(fight.unsettled < kVehicleUnsettledPuts);   // so not left where the game holds it either
  CHECK(fight.settles == 0);
  CHECK(!fight.up);
  CHECK(fight.placed_since == -1);
  CHECK(fight.next_put == 0);
  CHECK(fight.lift_at == 12.0);
  BeginVehicleFight(&fight, 0);
  CHECK(fight.lift_at == 0);   // made where it stays: not settling
}

// Found in review (2026-12-09), not seen live: a vehicle hidden within 2 s of being made and shown again
// before its removal ran would have said "taken away in a moment" for ever, over every note of how it
// held: only a make cleared the note. The note goes once the film wishes the vehicle again and it stands.
void ARemovalsNoteGoesWhenTheFilmWishesItAgain() {
  CHECK(VehicleNoteOutlived(true, true));
  CHECK(!VehicleNoteOutlived(false, true));    // still to be taken away: the note tells of it
  CHECK(!VehicleNoteOutlived(true, false));    // none stands: a note of making it, or of the stuck rule
  CHECK(!VehicleNoteOutlived(false, false));
}

// How a removal ended, from how its call into the game did (core/vehicle_spawner.h RemoveOnLentSpawner).
void ARemovalsEndIsItsCallsEnd() {
  CHECK(VehicleRemovalAfter(SpawnerCallEnd::kRan) == VehicleRemoval::kTakenAway);
  CHECK(VehicleRemovalAfter(SpawnerCallEnd::kFaulted) == VehicleRemoval::kFaulted);
  CHECK(VehicleRemovalAfter(SpawnerCallEnd::kNotRun) == VehicleRemoval::kTryAgain);
  CHECK(VehicleRemovalAfter(SpawnerCallEnd::kRefused) == VehicleRemoval::kTryAgain);   // the spawner left the level
  // The keeper is done with one except while it may yet run: too young, or its call did not run.
  CHECK(VehicleRemovalOver(VehicleRemoval::kTakenAway));
  CHECK(VehicleRemovalOver(VehicleRemoval::kGoneAlready));
  CHECK(VehicleRemovalOver(VehicleRemoval::kNoSpawner));
  CHECK(VehicleRemovalOver(VehicleRemoval::kFaulted));   // never asked again after a fault
  CHECK(!VehicleRemovalOver(VehicleRemoval::kWaits));
  CHECK(!VehicleRemovalOver(VehicleRemoval::kTryAgain));
}

// Found in review (2026-12-09), not seen live: the removal answered "done" for a vehicle whose removal had
// faulted or found no spawner left, and the stuck rule then logged it "taken away" and wrote "Taken away"
// over the removal's own note of the fault: the vehicle could still have stood in the level while the
// editor said it was gone. Only a removal that ended cleanly is told as one.
void AStuckVehicleNotTakenAwayCleanlySaysSo() {
  CHECK(VehicleRemovalClean(VehicleRemoval::kTakenAway));
  CHECK(VehicleRemovalClean(VehicleRemoval::kGoneAlready));
  CHECK(!VehicleRemovalClean(VehicleRemoval::kFaulted));
  CHECK(!VehicleRemovalClean(VehicleRemoval::kNoSpawner));
  const std::string clean = VehicleStuckNote(VehicleRemoval::kTakenAway, 35, "");
  CHECK(clean.find("35 m") != std::string::npos);
  CHECK(clean.find("Taken away") != std::string::npos);
  CHECK(clean.find("cleanly") == std::string::npos);
  const std::string faulted =
      VehicleStuckNote(VehicleRemoval::kFaulted, 35, "the game's code faulted (0xC0000005) and was stopped");
  CHECK(faulted.find("35 m") != std::string::npos);
  CHECK(faulted.find("could not be taken away cleanly") != std::string::npos);
  CHECK(faulted.find("faulted (0xC0000005)") != std::string::npos);   // the removal's reason is kept
  CHECK(faulted.find("Taken away") == std::string::npos);
  const std::string none = VehicleStuckNote(VehicleRemoval::kNoSpawner, 35, "no vehicle spawner left to take it away");
  CHECK(none.find("could not be taken away cleanly") != std::string::npos);
  CHECK(none.find("no vehicle spawner left") != std::string::npos);
}

bool Near(double a, double b, double within = 1e-9) { return std::fabs(a - b) <= within; }

// The film's clock between two of the director's ticks: it runs on at its rate, a quarter of a second at
// most past the tick (a director that stops ticking leaves its movers at rest), never before it; a clock
// that stands stays where it is.
void TheClockRunsOnBetweenTicksButNotFar() {
  VehicleClock clock;
  clock.frame = 120;
  clock.rate = 60;
  clock.wall_ns = 1'000'000'000;
  CHECK(Near(ClockFrame(clock, clock.wall_ns), 120));
  CHECK(Near(ClockFrame(clock, clock.wall_ns + 100'000'000), 126));   // 0.1 s on: six frames
  CHECK(Near(ClockFrame(clock, clock.wall_ns + kClockReachNs), 135));
  CHECK(Near(ClockFrame(clock, clock.wall_ns + 5'000'000'000LL), 135));   // stopped ticking: held
  CHECK(Near(ClockFrame(clock, clock.wall_ns - 50'000'000), 120));        // a read from before the tick
  clock.rate = 15;   // a quarter speed
  CHECK(Near(ClockFrame(clock, clock.wall_ns + 200'000'000), 123));
  clock.rate = 0;    // stopped, paused, held, or a frame of an export
  CHECK(Near(ClockFrame(clock, clock.wall_ns + 200'000'000), 120));
  clock.rate = -60;  // never asked for, but a clock that runs back keeps to its reach the same way
  CHECK(Near(ClockFrame(clock, clock.wall_ns + 1'000'000'000), 105));
}

// A vehicle with a track is moved while the film runs and for a moment after its pose last changed (a
// scrub), then held as a still one: the flip is at kSettlesAfterNs. One without a track is always still.
void AMoverSettlesAMomentAfterItsPoseStops() {
  CHECK(HoldWayOf(true, 60, 0) == HoldWay::Moving);
  CHECK(HoldWayOf(true, 60, 10'000'000'000LL) == HoldWay::Moving);   // the film runs: whatever the pose did
  CHECK(HoldWayOf(true, 0, 299'000'000) == HoldWay::Moving);
  CHECK(HoldWayOf(true, 0, 301'000'000) == HoldWay::Still);
  CHECK(HoldWayOf(true, 0, kSettlesAfterNs) == HoldWay::Still);
  CHECK(HoldWayOf(false, 60, 0) == HoldWay::Still);
  CHECK(HoldWayOf(false, 0, 0) == HoldWay::Still);
}

// A flight on its drive is held every few milliseconds even while the film stands: the game lets a
// helicopter or jet that was moved sink once the writes stop (live 2026-12-10, pid 15996: a UH-60 flown
// along its drive and then left on its mark sank 1.2 m a second, was put back 23 times, thrown 17 m off
// and taken away; an F-16 made in the air did the same). Fails if a flight goes back to Still.
void AFlightOnItsDriveIsHeldWhileTheFilmStands() {
  CHECK(HoldWayOf(true, 0, 10'000'000'000LL, true) == HoldWay::Moving);
  CHECK(HoldWayOf(true, 0, kSettlesAfterNs, true) == HoldWay::Moving);
  CHECK(HoldWayOf(true, 60, 0, true) == HoldWay::Moving);
  CHECK(HoldWayOf(false, 0, 0, true) == HoldWay::Still);    // no track: it hovers on its mark as before
  CHECK(HoldWayOf(true, 0, kSettlesAfterNs, false) == HoldWay::Still);
  // During frame-by-frame video export, movers stay Moving even when a 2x frame takes longer than kSettlesAfterNs.
  CHECK(HoldWayOf(true, 0, 10'000'000'000LL, false, true) == HoldWay::Moving);
  CHECK(HoldWayOf(false, 0, 0, false, true) == HoldWay::Still);
}

// Wheel/track motion rate in film frames per simulation second: track_fps while playing (even in slow-mo,
// since world_time already scales simulation time) and while exporting frames, and 0 when stopped/scrubbed.
void MotionRateMatchesLiveSlowMoAndExport() {
  CHECK(Near(VehiclePathFrame(641, 589), 589));
  CHECK(Near(VehiclePathFrame(588.5, 589), 588.5));
  CHECK(Near(VehiclePathFrame(641, -1), 641));
  VehicleClock clock;
  clock.wall_ns = 1'000'000'000;
  clock.rate = 60.0;
  CHECK(Near(VehicleMotionRate(clock, 60, clock.wall_ns + 50'000'000), 60.0));
  clock.rate = 15.0;   // 0.25x slow-mo: simulation rate is still 60 film frames per sim-second
  CHECK(Near(VehicleMotionRate(clock, 60, clock.wall_ns + 50'000'000), 60.0));
  CHECK(Near(VehicleMotionRate(clock, 60, clock.wall_ns + kClockReachNs + 1), 0.0));   // director stopped ticking
  clock.rate = 0.0;
  CHECK(Near(VehicleMotionRate(clock, 60, clock.wall_ns), 0.0));
  clock.exporting = true;   // video export: rate is 0 (frame-stepped) but wheels still roll at sim rate
  CHECK(Near(VehicleMotionRate(clock, 60, clock.wall_ns + 5'000'000'000LL), 60.0));
  CHECK(Near(VehicleMotionRate(clock, 0, clock.wall_ns), 0.0));
  const float playing = MotionWorldScale(1, 0.25f, true);
  CHECK(Near(playing, kMotionWorldScale, 1e-6));
  CHECK(Near(60 * WheelRateFactor(0.25f, playing) * playing, 15, 1e-6));
  const float exporting = MotionWorldScale(0.24f, 0.25f, true);
  CHECK(Near(exporting, kMotionWorldScale, 1e-6));
  CHECK(Near(60 * WheelRateFactor(0.06f, exporting) * exporting, 3.6, 1e-6));
  CHECK(Near(MotionWorldScale(0.5f, 0.5f, true), kMotionWorldScale, 1e-6));
  CHECK(Near(MotionWorldScale(1, 0.26f, true), 0.26, 1e-6));
  CHECK(Near(MotionWorldScale(1, 0.50f, true), 0.50, 1e-6));
  CHECK(Near(MotionWorldScale(1, 0.23f, false), 0.23, 1e-6));
  CHECK(Near(MotionWorldScale(0, 0.25f, true), 0, 1e-6));
  CHECK(Near(WheelRateFactor(0.5f, 0.5f), 1));
  CHECK(Near(WheelRateFactor(0, 0), 1));
}

void ScrubbingDrivesSignedWheelRateAndStopsAtRest() {
  ScrubMotion scrub;
  // First sample establishes baseline: zero rate.
  CHECK(Near(VehicleScrubRate(&scrub, 100.0, 60, 1'000'000'000LL), 0.0));
  // Scrubbing forward 1 frame in 1/60 s -> +60 fps.
  const double fwd = VehicleScrubRate(&scrub, 101.0, 60, 1'000'000'000LL + 16'666'667LL);
  CHECK(fwd > 50.0 && fwd < 70.0);
  // Continuing forward at same pace stays smooth and positive.
  const double fwd2 = VehicleScrubRate(&scrub, 102.0, 60, 1'000'000'000LL + 33'333'334LL);
  CHECK(fwd2 > 50.0 && fwd2 < 70.0);
  // Scrubbing backwards immediately flips sign so wheels roll in reverse.
  const double rev = VehicleScrubRate(&scrub, 100.0, 60, 1'000'000'000LL + 50'000'000LL);
  CHECK(rev < -80.0);
  // Holding still past kScrubStopNs drops rate cleanly back to 0.
  CHECK(Near(VehicleScrubRate(&scrub, 100.0, 60, 1'000'000'000LL + 50'000'000LL + kScrubStopNs + 1), 0.0));
  ResetScrubMotion(&scrub);
  CHECK(!scrub.has && Near(scrub.rate, 0.0));
}

// A vehicle stands where it was put within 5 cm and half a degree, q and -q alike; a turn that is no
// rotation or a place that is no number never does.
void AVehicleIsPosedWithinItsLimits() {
  const float wanted[3] = {10, 2, -4};
  float turn[4];
  VehicleAttitude(1.0f, 0.2f, 0.1f, turn);
  CHECK(VehiclePosedWithin(wanted, turn, wanted, turn));
  const float near[3] = {10.03f, 2.03f, -4.0f};   // 4.2 cm off
  CHECK(VehiclePosedWithin(wanted, turn, near, turn));
  const float far[3] = {10.04f, 2.04f, -4.0f};    // 5.7 cm off
  CHECK(!VehiclePosedWithin(wanted, turn, far, turn));
  float slightly[4], more[4];
  VehicleAttitude(1.0f + 0.0075f, 0.2f, 0.1f, slightly);   // 0.43 degrees
  VehicleAttitude(1.0f + 0.0100f, 0.2f, 0.1f, more);       // 0.57 degrees
  CHECK(VehiclePosedWithin(wanted, turn, wanted, slightly));
  CHECK(!VehiclePosedWithin(wanted, turn, wanted, more));
  float banked[4];
  VehicleAttitude(1.0f, 0.2f, 0.1f + 0.0100f, banked);     // a tilt counts as a turn
  CHECK(!VehiclePosedWithin(wanted, turn, wanted, banked));
  const float minus[4] = {-turn[0], -turn[1], -turn[2], -turn[3]};
  CHECK(VehiclePosedWithin(wanted, turn, wanted, minus));
  const float nothing[4] = {0, 0, 0, 0};
  CHECK(!VehiclePosedWithin(wanted, turn, wanted, nothing));
  const float lost[3] = {std::nanf(""), 2, -4};
  CHECK(!VehiclePosedWithin(wanted, turn, lost, turn));
  CHECK(VehiclePosedWithin(wanted, turn, far, turn, 0.1f));   // its own limits
}

}  // namespace

void RemovingAFlightRespawnsCleanlyInsteadOfSlamming() {
  CHECK(ShouldRespawnOnTrackDrop(true, false, false));   // flight removed -> respawn on ground mark
  CHECK(ShouldRespawnOnTrackDrop(true, true, false));    // switched from flight to ground drive -> respawn
  CHECK(!ShouldRespawnOnTrackDrop(true, true, true));    // still flying -> keep gliding
  CHECK(!ShouldRespawnOnTrackDrop(false, false, false)); // ground drive removed -> keep on ground
  CHECK(!ShouldRespawnOnTrackDrop(false, true, false));
}

void GroundVehiclesCalmVelocityBeforeExplosion() {
  CHECK(!ShouldCalmVelocityForBlast(580.0, 589, false));
  CHECK(!ShouldCalmVelocityForBlast(582.9, 589, false));
  CHECK(ShouldCalmVelocityForBlast(583.0, 589, false));
  CHECK(ShouldCalmVelocityForBlast(589.0, 589, false));
  CHECK(ShouldCalmVelocityForBlast(650.0, 589, false));
  CHECK(!ShouldCalmVelocityForBlast(589.0, 589, true));   // airborne aircraft skip ground calm
  CHECK(!ShouldCalmVelocityForBlast(589.0, -1, false));   // no explode cue
  CHECK(!ShouldCalmVelocityForBlast(std::nan(""), 589, false));
}

int main() {
  ExportCorrectsPersistentFlightDrift();
  ExportCorrectionDefersWhileFrozenAndSelfHeals();
  VehicleClock idle;
  CHECK(FlightSeekScale(false, 0, 800'000'000) == 0);
  CHECK(FlightSeekScale(true, 0, 800'000'000) == 2);
  CHECK(FlightSeekScale(true, 450'000'000, 350'000'000) == 1);
  CHECK(FlightSeekScale(true, kSettlesAfterNs - 1, 0) == 1);
  CHECK(FlightSeekScale(true, kSettlesAfterNs, 1) == 1);
  CHECK(FlightSeekScale(true, kSettlesAfterNs, 0) == 0);
  CHECK(FlightSeekScale(true, 10'000'000'000, -1) == 0);
  CHECK(HoldFlightFrame(idle, true, false, true, kSettlesAfterNs));
  CHECK(!HoldFlightFrame(idle, true, false, true, kSettlesAfterNs - 1));
  CHECK(!HoldFlightFrame(idle, true, false, false, kSettlesAfterNs));
  CHECK(!HoldFlightFrame(idle, false, false, true, kSettlesAfterNs));
  CHECK(!HoldFlightFrame(idle, true, true, true, kSettlesAfterNs));
  idle.exporting = true;
  CHECK(!HoldFlightFrame(idle, true, false, true, kSettlesAfterNs));
  idle.exporting = false;
  idle.rate = 6;
  CHECK(!HoldFlightFrame(idle, true, false, true, kSettlesAfterNs));
  CHECK(std::fabs(EmitterRateFactor(0.14f, 0.28f) - 0.5f) < 1e-4f);
  CHECK(std::fabs(EmitterRateFactor(0.25f, 0.28f) - (0.25f / 0.28f)) < 1e-4f);
  CHECK(EmitterRateFactor(0.50f, 0.50f) == 1.0f);
  CHECK(EmitterRateFactor(1.00f, 0.50f) == 1.0f);
  CHECK(EmitterRateFactor(0.0f, 0.28f) == 1.0f);
  CHECK(EmitterRateFactor(0.0001f, 0.28f) == 0.01f);   // clamped floor
  RemovingAFlightRespawnsCleanlyInsteadOfSlamming();
  GroundVehiclesCalmVelocityBeforeExplosion();
  TheClockRunsOnBetweenTicksButNotFar();
  AMoverSettlesAMomentAfterItsPoseStops();
  AFlightOnItsDriveIsHeldWhileTheFilmStands();
  MotionRateMatchesLiveSlowMoAndExport();
  ScrubbingDrivesSignedWheelRateAndStopsAtRest();
  AVehicleIsPosedWithinItsLimits();
  AVehicleMadeAgainStartsItsFightAfresh();
  ARemovalsNoteGoesWhenTheFilmWishesItAgain();
  ARemovalsEndIsItsCallsEnd();
  AStuckVehicleNotTakenAwayCleanlySaysSo();
  return test::Finish("vehicle_keeper_tests");
}
