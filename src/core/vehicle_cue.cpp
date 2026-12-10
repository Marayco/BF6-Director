#include "core/vehicle_cue.h"

#include <algorithm>
#include <cstring>

namespace bf6d {

const char* VehicleCueName(VehicleCueKind kind) {
  switch (kind) {
    case VehicleCueKind::Explode: return "explode";
  }
  return "explode";
}

bool VehicleCueFromName(const char* name, VehicleCueKind* out) {
  if (!name) return false;
  if (std::strcmp(name, "explode") == 0) {
    *out = VehicleCueKind::Explode;
    return true;
  }
  return false;
}

void SettleVehicleCues(std::vector<VehicleCue>* cues) {
  for (VehicleCue& cue : *cues) cue.frame = std::max(0, cue.frame);
  std::stable_sort(cues->begin(), cues->end(), [](const VehicleCue& a, const VehicleCue& b) { return a.frame < b.frame; });
  cues->erase(std::unique(cues->begin(), cues->end()), cues->end());
}

bool WreckedAt(const std::vector<VehicleCue>& cues, double frame) {
  for (const VehicleCue& cue : cues) {
    if (cue.kind == VehicleCueKind::Explode && static_cast<double>(cue.frame) <= frame) return true;
  }
  return false;
}

bool WreckWanted(const std::vector<VehicleCue>& cues, double frame, bool playing, bool was_wrecked, int64_t rested_ns) {
  const bool now = WreckedAt(cues, frame);
  if (now == was_wrecked) return was_wrecked;
  if (playing) return now;
  return rested_ns >= kCueRestNs ? now : was_wrecked;
}

}  // namespace bf6d
