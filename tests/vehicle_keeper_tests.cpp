#include "core/vehicle_keeper.h"

#include <cmath>
#include <string>

#include "check.h"
#include "core/vehicle_kinds.h"

using namespace bf6d;

namespace {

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

int main() {
  TheClockRunsOnBetweenTicksButNotFar();
  AMoverSettlesAMomentAfterItsPoseStops();
  AFlightOnItsDriveIsHeldWhileTheFilmStands();
  AVehicleIsPosedWithinItsLimits();
  AVehicleMadeAgainStartsItsFightAfresh();
  ARemovalsNoteGoesWhenTheFilmWishesItAgain();
  ARemovalsEndIsItsCallsEnd();
  AStuckVehicleNotTakenAwayCleanlySaysSo();
  return test::Finish("vehicle_keeper_tests");
}
