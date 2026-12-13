#include "core/vehicle_engine.h"

#include <algorithm>
#include <cmath>

#include "core/vehicle_kinds.h"

namespace bf6d {

bool TurnsRotors(const std::string& path) {
  VehicleKind kind;
  if (!ParseVehicleKind(path, &kind)) return false;
  return MoverOf(kind) == VehicleMover::Air && kind.group != VehicleGroup::Jets;
}

float EngineRpmAfter(float now, float target, double seconds) {
  if (!std::isfinite(now) || now < 0) now = 0;
  if (!std::isfinite(target) || target < 0) target = 0;
  if (!(seconds > 0)) return now;
  if (now < target) {
    return std::min(target, now + static_cast<float>(kRotorRpm / kSpinUpSeconds * seconds));
  }
  return std::max(target, now - static_cast<float>(kRotorRpm / kSpinDownSeconds * seconds));
}

float GovernedRpm(float learned) {
  if (!std::isfinite(learned) || learned < 50.0f || learned > 5000.0f) return kRotorRpm;
  return learned;
}

bool SteadyRpm(float before, float now, double seconds) {
  return seconds >= 1.0 && std::isfinite(before) && std::isfinite(now) && std::fabs(now - before) <= 1.0f;
}

}  // namespace bf6d
