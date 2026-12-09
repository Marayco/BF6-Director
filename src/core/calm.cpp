#include "core/calm.h"

namespace bf6d {

bool CalmClearsNow(const Calm& calm, size_t level_soldiers, bool busy, double now) {
  if (!calm.on || busy || level_soldiers == 0) return false;
  if (now - calm.asked_at < kCalmEverySeconds) return false;
  return !calm.known || level_soldiers > calm.left;
}

void CalmAsked(Calm* calm, double now) { calm->asked_at = now; }

void CalmCleared(Calm* calm, size_t left) {
  calm->known = true;
  calm->left = left;
}

void CalmSwitch(Calm* calm, bool on) {
  *calm = Calm{};
  calm->on = on;
}

}  // namespace bf6d
