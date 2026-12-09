#include "core/vehicle_keeper.h"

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

}  // namespace

int main() {
  AVehicleMadeAgainStartsItsFightAfresh();
  ARemovalsNoteGoesWhenTheFilmWishesItAgain();
  return test::Finish("vehicle_keeper_tests");
}
