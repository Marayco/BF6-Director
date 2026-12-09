#pragma once

// What the vehicle keeper (plugin/vehicles.cpp) counts of each of the film's vehicles, and when what it
// says of one stops being true; apart from the game, so that it can be tried.

namespace bf6d {

// A vehicle's fight to stay where the film has it (vehicles.cpp Hold; core/vehicle_kinds.h
// VehiclePutPause, VehicleUnsettledAfter, VehicleStuck, VehicleAirborne).
struct VehicleFight {
  double lift_at = 0;         // made or set on the ground under its place in the air: lifted then (0: not settling)
  unsigned settles = 0;       // times it fell from its place in the air and was set on the ground again
  bool up = false;            // seen at its place in the air since it was last lifted: a fall from there is one
  unsigned unsettled = 0;     // puts in a row since it last stood where the film has it
  double placed_since = -1;   // when it last came to stand there; -1 while it is off
  double next_put = 0;
};
// A vehicle just made starts its fight afresh: nothing of the one before it (destroyed, or taken by the
// level) carries over. `lift_at` as VehicleFight's.
void BeginVehicleFight(VehicleFight* fight, double lift_at);

// Whether the note the keeper left of making a vehicle or taking it away no longer tells of anything:
// the film still wishes it (`wished`, the same kind and take) and it stands (`stands`). Notes of making
// one come only while it has none; those of a removal (it waits, it failed) while it stands, and one the
// film wishes again is not being taken away.
bool VehicleNoteOutlived(bool wished, bool stands);

}  // namespace bf6d
