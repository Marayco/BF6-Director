#include <cstdint>
#include <cstring>
#include <vector>

#include "check.h"
#include "core/pointer_census.h"

using namespace bf6d;

namespace {

// Memory as the census sees it: a buffer and the address it was read from.
struct Memory {
  uint64_t address;
  std::vector<uint8_t> bytes;

  void Put(size_t offset, uint64_t value) { std::memcpy(&bytes[offset], &value, 8); }
};

const PointerCensus::Entry* Find(const std::vector<PointerCensus::Entry>& entries, uint64_t value) {
  for (const auto& entry : entries) {
    if (entry.value == value) return &entry;
  }
  return nullptr;
}

void TestCountsPointersIntoTheRange() {
  // Range 0x1000..0x2000: think of it as a module's read-only data, where vtables live.
  PointerCensus census(0x1000, 0x2000, [](uint64_t) { return true; });
  Memory memory{0x500000, std::vector<uint8_t>(64)};
  memory.Put(0, 0x1100);     // an object of class A
  memory.Put(8, 0x9999);     // not a pointer into the range
  memory.Put(16, 0x1100);    // another A
  memory.Put(24, 0x1200);    // a B
  memory.Put(32, 0x0FFF);    // just below the range
  memory.Put(40, 0x2000);    // the end is exclusive
  memory.Put(48, 0x1000);    // the start is inclusive
  census.Feed(memory.address, memory.bytes.data(), memory.bytes.size());

  const auto entries = census.Entries(100);
  CHECK(entries.size() == 3);
  CHECK(census.distinct() == 3);
  const auto* a = Find(entries, 0x1100);
  CHECK(a && a->count == 2);
  CHECK(a && a->samples.size() == 2 && a->samples[0] == 0x500000 && a->samples[1] == 0x500010);
  const auto* b = Find(entries, 0x1200);
  CHECK(b && b->count == 1 && b->samples.size() == 1 && b->samples[0] == 0x500018);
  CHECK(Find(entries, 0x1000) != nullptr);
  CHECK(Find(entries, 0x2000) == nullptr);
  CHECK(Find(entries, 0x0FFF) == nullptr);
}

void TestMostCommonFirstAndLimit() {
  PointerCensus census(0x1000, 0x2000, [](uint64_t) { return true; });
  Memory memory{0x700000, std::vector<uint8_t>(8 * 9)};
  const uint64_t values[9] = {0x1300, 0x1100, 0x1100, 0x1200, 0x1100, 0x1200, 0x1100, 0x1200, 0x1400};
  for (size_t i = 0; i < 9; ++i) memory.Put(i * 8, values[i]);
  census.Feed(memory.address, memory.bytes.data(), memory.bytes.size());

  const auto all = census.Entries(100);
  CHECK(all.size() == 4);
  CHECK(all[0].value == 0x1100 && all[0].count == 4);
  CHECK(all[1].value == 0x1200 && all[1].count == 3);
  // Equal counts come out by address, so two runs over the same memory agree.
  CHECK(all[2].value == 0x1300 && all[3].value == 0x1400);
  const auto top = census.Entries(2);
  CHECK(top.size() == 2 && top[0].value == 0x1100 && top[1].value == 0x1200);
}

void TestSamplesAreCapped() {
  PointerCensus census(0x1000, 0x2000, [](uint64_t) { return true; }, 3);
  Memory memory{0x900000, std::vector<uint8_t>(8 * 10)};
  for (size_t i = 0; i < 10; ++i) memory.Put(i * 8, 0x1500);
  census.Feed(memory.address, memory.bytes.data(), memory.bytes.size());
  const auto entries = census.Entries(10);
  CHECK(entries.size() == 1 && entries[0].count == 10);
  CHECK(entries[0].samples.size() == 3 && entries[0].samples[2] == 0x900010);
}

void TestOnlyAlignedSlotsCount() {
  // Objects are 8-byte aligned, so a value that only appears at an odd address is noise.
  PointerCensus census(0x1000, 0x2000, [](uint64_t) { return true; });
  Memory memory{0x600003, std::vector<uint8_t>(40)};   // the buffer itself starts unaligned
  memory.Put(0, 0x1100);     // at 0x600003: skipped
  memory.Put(5, 0x1200);     // at 0x600008: counted
  memory.Put(13, 0x1300);    // at 0x600010: counted
  memory.Put(26, 0x1400);    // at 0x60001D: skipped
  census.Feed(memory.address, memory.bytes.data(), memory.bytes.size());
  const auto entries = census.Entries(10);
  CHECK(Find(entries, 0x1200) && Find(entries, 0x1200)->samples[0] == 0x600008);
  CHECK(Find(entries, 0x1300) && Find(entries, 0x1300)->samples[0] == 0x600010);
  CHECK(Find(entries, 0x1100) == nullptr);
  CHECK(Find(entries, 0x1400) == nullptr);
  // A pointer into the range that is itself not 8-byte aligned cannot be a vtable.
  PointerCensus odd(0x1000, 0x2000, [](uint64_t) { return true; });
  Memory other{0x600000, std::vector<uint8_t>(8)};
  other.Put(0, 0x1104);
  odd.Feed(other.address, other.bytes.data(), other.bytes.size());
  CHECK(odd.distinct() == 0);
}

void TestThePredicateDecidesOncePerValue() {
  // The predicate is how the caller says "this address really holds a vtable".
  int asked = 0;
  PointerCensus census(0x1000, 0x2000, [&asked](uint64_t value) {
    ++asked;
    return value != 0x1200;
  });
  Memory memory{0x800000, std::vector<uint8_t>(8 * 6)};
  const uint64_t values[6] = {0x1100, 0x1200, 0x1200, 0x1100, 0x1200, 0x1300};
  for (size_t i = 0; i < 6; ++i) memory.Put(i * 8, values[i]);
  census.Feed(memory.address, memory.bytes.data(), memory.bytes.size());
  const auto entries = census.Entries(10);
  CHECK(entries.size() == 2);
  CHECK(Find(entries, 0x1200) == nullptr);
  CHECK(Find(entries, 0x1100) && Find(entries, 0x1100)->count == 2);
  CHECK(asked == 3);         // once for each distinct value, however often it appears
}

void TestFeedsAddUp() {
  PointerCensus census(0x1000, 0x2000, [](uint64_t) { return true; });
  Memory first{0x400000, std::vector<uint8_t>(16)};
  first.Put(0, 0x1100);
  first.Put(8, 0x1100);
  Memory second{0xA00000, std::vector<uint8_t>(8)};
  second.Put(0, 0x1100);
  census.Feed(first.address, first.bytes.data(), first.bytes.size());
  census.Feed(second.address, second.bytes.data(), second.bytes.size());
  census.Feed(second.address, second.bytes.data(), 5);   // too short to hold a pointer
  const auto entries = census.Entries(10);
  CHECK(entries.size() == 1 && entries[0].count == 3);
  CHECK(entries[0].samples.size() == 3 && entries[0].samples[2] == 0xA00000);
}

void TestItsOwnBookkeepingIsNotCounted() {
  // The census runs inside the process it counts, so the memory it keeps its tallies in is
  // walked like any other. It must not hold the counted values in the clear, or every value
  // would be found once more in the census's own table.
  PointerCensus census(0x1000, 0x2000, [](uint64_t) { return true; });
  CHECK(census.Stored(0x1100) != 0x1100);
  CHECK(census.Stored(0x1100) < 0x1000 || census.Stored(0x1100) >= 0x2000);
  CHECK(census.Stored(census.Stored(0x1100)) == 0x1100);   // and it can be read back
}

}  // namespace

int main() {
  TestCountsPointersIntoTheRange();
  TestMostCommonFirstAndLimit();
  TestSamplesAreCapped();
  TestOnlyAlignedSlotsCount();
  TestThePredicateDecidesOncePerValue();
  TestFeedsAddUp();
  TestItsOwnBookkeepingIsNotCounted();
  return test::Finish("pointer_census_tests");
}
