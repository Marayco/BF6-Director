#include "core/sandbox.h"

#include <algorithm>
#include <cmath>

namespace bf6d {

bool FenceScanDue(size_t areas_known, double since_asked, int asked_in_vain) {
  if (areas_known > 0) return false;
  if (since_asked < 0) return true;
  double wait = kFenceScanEvery;
  for (int i = 0; i < std::clamp(asked_in_vain, 0, 16) && wait < kFenceScanSlowest; ++i) wait *= 2;
  return since_asked >= std::min(wait, kFenceScanSlowest);
}

bool OwnSoldierScanDue(double since_asked) { return since_asked < 0 || since_asked >= kOwnScanEvery; }

namespace {

bool ReadsAsHealth(float health, float whole) {
  if (!std::isfinite(health) || !std::isfinite(whole)) return false;
  if (whole < 1.0f || whole > 10000.0f) return false;
  return health > 0.0f && health <= kHealthReserve * 2;
}

}  // namespace

float HealthToGive(float health, float whole) {
  if (!ReadsAsHealth(health, whole) || health >= kHealthReserve) return -1.0f;
  return kHealthReserve;
}

float HealthToLeave(float health, float whole) {
  if (!ReadsAsHealth(health, whole) || health <= whole) return -1.0f;
  return whole;
}

}  // namespace bf6d