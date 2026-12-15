#include "core/drawn_pose.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bf6d {
namespace {

void Floats(const uint8_t* rows, int row, float out[4]) { std::memcpy(out, rows + row * 16, sizeof(float) * 4); }

}  // namespace

void RowsOfPose(const DrawnPose& pose, const uint8_t* game_rows, uint8_t* out) {
  const float x = pose.turn[0], y = pose.turn[1], z = pose.turn[2], w = pose.turn[3];
  // The turn's axes in the world: where it takes (1,0,0), (0,1,0) and (0,0,1).
  const float axes[3][3] = {
      {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)},
      {2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)},
      {2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)},
  };
  std::memcpy(out, game_rows, kDrawnRowsSize);   // the fourth floats stay the game's
  for (int row = 0; row < 3; ++row) std::memcpy(out + row * 16, axes[row], sizeof(float) * 3);
  std::memcpy(out + 48, pose.position, sizeof(float) * 3);
}

float RowsTurnApart(const uint8_t* a, const uint8_t* b) {
  float worst = 0;
  for (int row = 0; row < 3; ++row) {
    float one[4], other[4];
    Floats(a, row, one);
    Floats(b, row, other);
    for (int i = 0; i < 3; ++i) worst = std::max(worst, std::fabs(one[i] - other[i]));
  }
  return worst;
}

float RowsPlaceApart(const uint8_t* a, const uint8_t* b) {
  float one[4], other[4];
  Floats(a, 3, one);
  Floats(b, 3, other);
  float sum = 0;
  for (int i = 0; i < 3; ++i) sum += (one[i] - other[i]) * (one[i] - other[i]);
  return std::sqrt(sum);
}

bool PinTable::Put(uint32_t handle, const DrawnPose& pose) {
  if (handle == kNoHandle) return false;
  Slot* slot = nullptr;
  for (Slot& one : slots_) {
    if (one.handle.load(std::memory_order_relaxed) == handle) {
      slot = &one;
      break;
    }
  }
  const bool fresh = slot == nullptr;
  if (fresh) {
    for (Slot& one : slots_) {
      if (one.handle.load(std::memory_order_relaxed) == kNoHandle) {
        slot = &one;
        break;
      }
    }
  }
  if (!slot) return false;
  uint32_t bits[7];
  std::memcpy(bits, pose.position, sizeof(float) * 3);
  std::memcpy(bits + 3, pose.turn, sizeof(float) * 4);
  slot->sequence.fetch_add(1, std::memory_order_acq_rel);   // odd: being written
  for (int i = 0; i < 7; ++i) slot->bits[i].store(bits[i], std::memory_order_relaxed);
  slot->sequence.fetch_add(1, std::memory_order_acq_rel);
  if (fresh) {
    slot->handle.store(handle, std::memory_order_release);
    count_.fetch_add(1, std::memory_order_acq_rel);
  }
  return true;
}

void PinTable::Keep(const std::vector<uint32_t>& handles) {
  for (Slot& one : slots_) {
    const uint32_t handle = one.handle.load(std::memory_order_relaxed);
    if (handle == kNoHandle || std::find(handles.begin(), handles.end(), handle) != handles.end()) continue;
    one.handle.store(kNoHandle, std::memory_order_release);
    count_.fetch_sub(1, std::memory_order_acq_rel);
  }
}

void PinTable::Drop(uint32_t handle) {
  if (handle == kNoHandle) return;
  for (Slot& one : slots_) {
    if (one.handle.load(std::memory_order_relaxed) != handle) continue;
    one.handle.store(kNoHandle, std::memory_order_release);
    count_.fetch_sub(1, std::memory_order_acq_rel);
    return;
  }
}

bool PinTable::Get(uint32_t handle, DrawnPose* out) const {
  if (handle == kNoHandle || count_.load(std::memory_order_acquire) == 0) return false;
  for (const Slot& one : slots_) {
    if (one.handle.load(std::memory_order_acquire) != handle) continue;
    for (int tries = 0; tries < 16; ++tries) {
      const uint32_t before = one.sequence.load(std::memory_order_acquire);
      if (before & 1) continue;
      uint32_t bits[7];
      for (int i = 0; i < 7; ++i) bits[i] = one.bits[i].load(std::memory_order_relaxed);
      if (one.sequence.load(std::memory_order_acquire) != before) continue;
      // The pin may have gone, and the slot to another, while it was read.
      if (one.handle.load(std::memory_order_acquire) != handle) return false;
      std::memcpy(out->position, bits, sizeof(float) * 3);
      std::memcpy(out->turn, bits + 3, sizeof(float) * 4);
      return true;
    }
    return false;
  }
  return false;
}

uint32_t PinChoice::Look(double made_at, double age, uint32_t named) {
  if (!(age >= kPinAfterMade)) {
    Forget();
    return handle;
  }
  if (made != made_at) {
    Forget();
    made = made_at;
  }
  handle = named != PinTable::kNoHandle && named == seen ? named : PinTable::kNoHandle;
  seen = named;
  return handle;
}

}  // namespace bf6d