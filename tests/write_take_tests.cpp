#include "core/write_take.h"

#include <cstring>
#include <thread>
#include <vector>

#include "check.h"

using namespace bf6d;
using namespace bf6d::write_take;

namespace {

// A transform whose every byte says which one it is.
std::vector<uint8_t> Rows(uint8_t mark) { return std::vector<uint8_t>(kRowsSize, mark); }
std::vector<uint8_t> PartsOf(uint32_t count, uint8_t mark) { return std::vector<uint8_t>(count * kPartSize, mark); }

bool Is(const uint8_t* data, size_t size, uint8_t mark) {
  if (!data) return false;
  for (size_t i = 0; i < size; ++i) {
    if (data[i] != mark) return false;
  }
  return true;
}

void GivesBackWhatAnObjectHadInATick() {
  Take take(64, 1 << 20);
  take.Set(0, 5, Rows(1).data());
  take.Set(1, 5, Rows(2).data());
  take.Set(4, 5, Rows(3).data());
  take.Set(2, 9, Rows(7).data());
  // Nothing can be read while it still takes.
  CHECK(take.SetAt(5, 0) == nullptr);
  CHECK(!take.sealed());
  take.Seal();
  CHECK(take.sealed());
  CHECK(Is(take.SetAt(5, 0), kRowsSize, 1));
  CHECK(Is(take.SetAt(5, 1), kRowsSize, 2));
  // Between two writes an object has what it was last set to.
  CHECK(Is(take.SetAt(5, 2), kRowsSize, 2));
  CHECK(Is(take.SetAt(5, 3), kRowsSize, 2));
  CHECK(Is(take.SetAt(5, 4), kRowsSize, 3));
  // And after its last, that.
  CHECK(Is(take.SetAt(5, 400), kRowsSize, 3));
  // Before its first write an object is the game's own.
  CHECK(take.SetAt(9, 0) == nullptr);
  CHECK(take.SetAt(9, 1) == nullptr);
  CHECK(Is(take.SetAt(9, 2), kRowsSize, 7));
  // An object the take never heard of.
  CHECK(take.SetAt(6, 3) == nullptr);
  CHECK(take.SetAt(1000, 3) == nullptr);
  CHECK(take.ticks() == 5);
  const Counts counts = take.counts();
  CHECK(counts.objects == 2);
  CHECK(counts.sets == 4);
  CHECK(counts.kept == 4);
  CHECK(counts.repeats == 0);
  CHECK(counts.sealed && !counts.full);
}

void WhatRepeatsIsKeptOnce() {
  Take take(64, 1 << 20);
  for (uint32_t tick = 0; tick < 100; ++tick) take.Set(tick, 3, Rows(4).data());
  take.Set(100, 3, Rows(5).data());
  take.Set(101, 3, Rows(4).data());   // back to the first: new again, it differs from the one before
  const size_t bytes = take.counts().bytes;
  take.Seal();
  const Counts counts = take.counts();
  CHECK(counts.sets == 102);
  CHECK(counts.kept == 3);
  CHECK(counts.repeats == 99);
  CHECK(bytes < 3 * kRowsSize + 4096);
  CHECK(Is(take.SetAt(3, 0), kRowsSize, 4));
  CHECK(Is(take.SetAt(3, 57), kRowsSize, 4));
  CHECK(Is(take.SetAt(3, 99), kRowsSize, 4));
  CHECK(Is(take.SetAt(3, 100), kRowsSize, 5));
  CHECK(Is(take.SetAt(3, 101), kRowsSize, 4));
  CHECK(take.ticks() == 102);
}

void KeepsPartsWithTheirCount() {
  Take take(64, 1 << 20);
  take.Parts(0, 8, 29, PartsOf(29, 1).data());
  take.Parts(1, 8, 29, PartsOf(29, 1).data());   // a repeat
  take.Parts(2, 8, 29, PartsOf(29, 2).data());
  take.Parts(3, 8, 3, PartsOf(3, 3).data());     // fewer parts later
  take.Set(0, 8, Rows(9).data());
  take.Seal();
  uint32_t count = 0;
  CHECK(Is(take.PartsAt(8, 0, &count), 29 * kPartSize, 1) && count == 29);
  CHECK(Is(take.PartsAt(8, 1, &count), 29 * kPartSize, 1) && count == 29);
  CHECK(Is(take.PartsAt(8, 2, &count), 29 * kPartSize, 2) && count == 29);
  CHECK(Is(take.PartsAt(8, 3, &count), 3 * kPartSize, 3) && count == 3);
  CHECK(take.PartsOf(8) == 29);
  CHECK(take.PartsOf(9) == 0);
  // Parts and the transform do not stand in each other's way.
  CHECK(Is(take.SetAt(8, 3), kRowsSize, 9));
  count = 77;
  CHECK(take.PartsAt(9, 0, &count) == nullptr && count == 0);
  const Counts counts = take.counts();
  CHECK(counts.parts == 4);
  CHECK(counts.kept == 4);      // three sets of parts and one transform
  CHECK(counts.repeats == 1);
  CHECK(counts.objects == 1);
}

void WhatIsGivenBackIsAlignedAndStaysPut() {
  Take take(4096, 64 << 20);
  std::vector<const uint8_t*> seen;
  for (uint32_t handle = 0; handle < 2000; ++handle) {
    take.Set(0, handle, Rows(static_cast<uint8_t>(handle)).data());
    take.Parts(0, handle, 71, PartsOf(71, static_cast<uint8_t>(handle + 1)).data());
  }
  take.Seal();
  bool aligned = true, right = true;
  for (uint32_t handle = 0; handle < 2000; ++handle) {
    uint32_t count = 0;
    const uint8_t* rows = take.SetAt(handle, 0);
    const uint8_t* parts = take.PartsAt(handle, 0, &count);
    aligned = aligned && rows && parts && (reinterpret_cast<uintptr_t>(rows) % 16) == 0 &&
              (reinterpret_cast<uintptr_t>(parts) % 16) == 0;
    right = right && Is(rows, kRowsSize, static_cast<uint8_t>(handle)) &&
            Is(parts, 71 * kPartSize, static_cast<uint8_t>(handle + 1)) && count == 71;
  }
  CHECK(aligned);
  CHECK(right);   // 7 MB over many blocks of memory: nothing moved or ran into its neighbour
  CHECK(take.counts().bytes == 2000 * (kRowsSize + 71 * kPartSize));
}

void StopsTakingWhenItsBudgetIsUsedUp() {
  Take take(1024, 256 * 1024);
  uint32_t tick = 0;
  // Each tick something new for one object: 14 KB of parts.
  for (; tick < 200 && !take.full(); ++tick) take.Parts(tick, 1, 291, PartsOf(291, static_cast<uint8_t>(tick + 1)).data());
  CHECK(take.full());
  CHECK(tick > 5 && tick < 30);
  const uint32_t kept_ticks = take.ticks();
  take.Parts(tick, 1, 291, PartsOf(291, 250).data());
  take.Set(tick, 2, Rows(1).data());
  Counts counts = take.counts();
  CHECK(counts.full);
  CHECK(counts.refused >= 2);
  CHECK(counts.bytes <= 256 * 1024);
  CHECK(take.ticks() == kept_ticks);
  take.Seal();
  // What it took before is whole.
  uint32_t count = 0;
  bool whole = true;
  for (uint32_t t = 0; t + 1 < kept_ticks; ++t) {
    whole = whole && Is(take.PartsAt(1, t, &count), 291 * kPartSize, static_cast<uint8_t>(t + 1)) && count == 291;
  }
  CHECK(whole);
  CHECK(take.SetAt(2, tick) == nullptr);
}

void LeavesOutWhatItCannotKeep() {
  Take take(16, 1 << 20);
  take.Set(0, 16, Rows(1).data());             // no room for the handle
  take.Set(0, 0xFFFFFFFFu, Rows(1).data());
  take.Set(0, 3, nullptr);                     // no data
  take.Parts(0, 3, 0, PartsOf(1, 1).data());   // no parts
  take.Parts(0, 3, 5, nullptr);
  take.Parts(0, 3, 100000, PartsOf(1, 1).data());   // more parts than anything has
  take.Set(5, 4, Rows(2).data());
  take.Set(3, 4, Rows(3).data());              // a tick before the object's last
  take.Seal();
  take.Set(6, 4, Rows(4).data());              // after the seal
  const Counts counts = take.counts();
  CHECK(counts.odd == 7);
  CHECK(counts.refused == 1);
  CHECK(counts.objects == 1);
  CHECK(Is(take.SetAt(4, 5), kRowsSize, 2));
  CHECK(Is(take.SetAt(4, 9), kRowsSize, 2));
  CHECK(take.SetAt(3, 0) == nullptr);
  CHECK(take.ticks() == 6);
}

void ToldFromSeveralThreadsItLosesNothing() {
  Take take(64, 64 << 20);
  std::vector<std::thread> threads;
  for (uint32_t t = 0; t < 4; ++t) {
    threads.emplace_back([&take, t] {
      // Each thread has its own objects, as the game's jobs do.
      for (uint32_t tick = 0; tick < 300; ++tick) {
        for (uint32_t k = 0; k < 4; ++k) {
          const uint32_t handle = t * 4 + k;
          take.Set(tick, handle, Rows(static_cast<uint8_t>(tick + handle)).data());
          take.Parts(tick, handle, 20, PartsOf(20, static_cast<uint8_t>(tick + handle + 1)).data());
        }
      }
    });
  }
  for (std::thread& thread : threads) thread.join();
  take.Seal();
  const Counts counts = take.counts();
  CHECK(counts.sets == 4 * 300 * 4);
  CHECK(counts.parts == 4 * 300 * 4);
  CHECK(counts.kept == counts.sets + counts.parts);
  CHECK(counts.objects == 16);
  bool right = true;
  for (uint32_t handle = 0; handle < 16; ++handle) {
    for (uint32_t tick = 0; tick < 300; tick += 7) {
      uint32_t count = 0;
      right = right && Is(take.SetAt(handle, tick), kRowsSize, static_cast<uint8_t>(tick + handle)) &&
              Is(take.PartsAt(handle, tick, &count), 20 * kPartSize, static_cast<uint8_t>(tick + handle + 1)) && count == 20;
    }
  }
  CHECK(right);
  CHECK(take.ticks() == 300);
}

void AnEmptyTakeIsEmpty() {
  Take take(16, 1 << 20);
  CHECK(take.ticks() == 0);
  take.Seal();
  CHECK(take.ticks() == 0);
  CHECK(take.SetAt(0, 0) == nullptr);
  const Counts counts = take.counts();
  CHECK(counts.objects == 0 && counts.kept == 0 && !counts.full && counts.sealed);
}

}  // namespace

int main() {
  GivesBackWhatAnObjectHadInATick();
  WhatRepeatsIsKeptOnce();
  KeepsPartsWithTheirCount();
  WhatIsGivenBackIsAlignedAndStaysPut();
  StopsTakingWhenItsBudgetIsUsedUp();
  LeavesOutWhatItCannotKeep();
  ToldFromSeveralThreadsItLosesNothing();
  AnEmptyTakeIsEmpty();
  return test::Finish("write_take_tests");
}
