#include "core/vehicle_keeper.h"

#include <algorithm>
#include <cmath>

namespace bf6d {

double ClockFrame(const VehicleClock& clock, int64_t now_ns) {
  const int64_t since = std::clamp<int64_t>(now_ns - clock.wall_ns, 0, kClockReachNs);
  return clock.frame + clock.rate * static_cast<double>(since) / 1e9;
}

HoldWay HoldWayOf(bool has_track, double rate, int64_t ns_since_pose_change, bool flies) {
  if (!has_track) return HoldWay::Still;
  if (flies) return HoldWay::Moving;
  return rate != 0 || ns_since_pose_change < kSettlesAfterNs ? HoldWay::Moving : HoldWay::Still;
}

bool VehiclePosedWithin(const float wanted[3], const float wanted_turn[4], const float place[3], const float turn[4],
                        float metres, float radians) {
  double apart = 0;
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(wanted[i]) || !std::isfinite(place[i])) return false;
    const double d = static_cast<double>(place[i]) - wanted[i];
    apart += d * d;
  }
  if (apart > static_cast<double>(metres) * metres) return false;
  double a[4], b[4], la = 0, lb = 0;
  for (int i = 0; i < 4; ++i) {
    a[i] = wanted_turn[i];
    b[i] = turn[i];
    if (!std::isfinite(a[i]) || !std::isfinite(b[i])) return false;
    la += a[i] * a[i];
    lb += b[i] * b[i];
  }
  if (!(la > 1e-12) || !(lb > 1e-12)) return false;   // no rotation at all
  // The turn from one to the other, conj(a) b, and its angle: well measured however small (q and -q
  // alike, by the size of its scalar part).
  const double w = a[3] * b[3] + a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
  const double x = a[3] * b[0] - a[0] * b[3] - a[1] * b[2] + a[2] * b[1];
  const double y = a[3] * b[1] + a[0] * b[2] - a[1] * b[3] - a[2] * b[0];
  const double z = a[3] * b[2] - a[0] * b[1] + a[1] * b[0] - a[2] * b[3];
  const double angle = 2 * std::atan2(std::sqrt(x * x + y * y + z * z), std::fabs(w));
  return angle <= radians;
}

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
