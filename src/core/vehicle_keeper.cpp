#include "core/vehicle_keeper.h"

namespace bf6d {

void BeginVehicleFight(VehicleFight* fight, double lift_at) { *fight = VehicleFight{lift_at}; }

bool VehicleNoteOutlived(bool wished, bool stands) { return wished && stands; }

VehicleRemoval VehicleRemovalAfter(SpawnerCallEnd end) {
  switch (end) {
    case SpawnerCallEnd::kRan:
      return VehicleRemoval::kTakenAway;
    case SpawnerCallEnd::kFaulted:
      return VehicleRemoval::kFaulted;
    default:
      return VehicleRemoval::kTryAgain;
  }
}

bool VehicleRemovalOver(VehicleRemoval how) { return how != VehicleRemoval::kWaits && how != VehicleRemoval::kTryAgain; }

bool VehicleRemovalClean(VehicleRemoval how) {
  return how == VehicleRemoval::kTakenAway || how == VehicleRemoval::kGoneAlready;
}

std::string VehicleStuckNote(VehicleRemoval how, int off, const std::string& why) {
  const std::string thrown = "the game threw it " + std::to_string(off) + " m off its place again and again";
  if (VehicleRemovalClean(how)) return thrown + ". Taken away: move it, or Make it again, to try once more";
  return thrown + ", and it could not be taken away cleanly (" + why +
         "): it may still stand in the level. Move it, or Make it again, to try once more";
}

}  // namespace bf6d
