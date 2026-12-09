#include "core/vehicle_keeper.h"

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

}  // namespace

int main() {
  AVehicleMadeAgainStartsItsFightAfresh();
  ARemovalsNoteGoesWhenTheFilmWishesItAgain();
  ARemovalsEndIsItsCallsEnd();
  AStuckVehicleNotTakenAwayCleanlySaysSo();
  return test::Finish("vehicle_keeper_tests");
}
