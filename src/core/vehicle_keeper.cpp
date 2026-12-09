#include "core/vehicle_keeper.h"

namespace bf6d {

void BeginVehicleFight(VehicleFight* fight, double lift_at) { *fight = VehicleFight{lift_at}; }

bool VehicleNoteOutlived(bool wished, bool stands) { return wished && stands; }

}  // namespace bf6d
