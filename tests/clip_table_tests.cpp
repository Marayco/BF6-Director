#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "check.h"
#include "core/clip_table.h"

using namespace bf6d;

namespace {

// A key as the engine makes it: partition << 48 | class id << 32 | the low 16 bits of a counter << 16 |
// (counter >> 16) & 0x7FFF.
uint64_t Key(uint16_t partition, uint16_t class_id, uint32_t counter) {
  return (uint64_t{partition} << 48) | (uint64_t{class_id} << 32) | (uint64_t{counter & 0xFFFF} << 16) |
         ((counter >> 16) & 0x7FFF);
}

void TestAKeySaysItsClassAndPartition() {
  const uint64_t key = Key(0x12, 0x0BAD, 0x00030004);
  CHECK(AssetClassId(key) == 0x0BAD);
  CHECK(AssetPartition(key) == 0x12);
}

void TestOnlyEntriesOfTheClassAreKept() {
  // {key, asset} pairs, as the table holds them.
  const std::vector<uint64_t> words = {
      Key(1, 0x0100, 1), 0x200000000,   // below the class
      Key(1, 0x0120, 2), 0x200000010,   // first of the class
      Key(1, 0x0121, 3), 0x200000020,   // last of the class
      Key(1, 0x0122, 4), 0x200000030,   // after it
      Key(2, 0x0120, 5), 0x200000040,   // the class, another partition
  };
  const std::vector<AssetEntry> kept = EntriesOfClass(words.data(), words.size() / 2, 0x0120, 0x0121);
  CHECK(kept.size() == 3);
  CHECK(kept.size() == 3 && kept[0].asset == 0x200000010 && kept[1].asset == 0x200000020 && kept[2].asset == 0x200000040);
  CHECK(kept.size() == 3 && AssetPartition(kept[2].key) == 2);
}

void TestAnAssetThatIsNoPointerIsLeftOut() {
  const std::vector<uint64_t> words = {
      Key(1, 0x0120, 1), 0,                    // none
      Key(1, 0x0120, 2), 0x1000,               // below the first 64 KB
      Key(1, 0x0120, 3), 0x200000013,          // not 8-aligned
      Key(1, 0x0120, 4), 0x0000800000000000,   // above user space
      Key(1, 0x0120, 5), 0x200000018,          // a pointer
  };
  const std::vector<AssetEntry> kept = EntriesOfClass(words.data(), words.size() / 2, 0x0120, 0x0120);
  CHECK(kept.size() == 1 && kept[0].asset == 0x200000018);
}

void TestNoClassRangeKeepsNothing() {
  const std::vector<uint64_t> words = {Key(1, 0x0120, 1), 0x200000010};
  CHECK(EntriesOfClass(words.data(), 1, 0, 0).empty());           // the class's ids were not read
  CHECK(EntriesOfClass(words.data(), 1, 0x0121, 0x0120).empty()); // last before first
  CHECK(EntriesOfClass(nullptr, 4, 0x0120, 0x0121).empty());
}

// The table is sorted by key: a clip's key is looked for by halving, not by walking it all.
void TestAKeyIsFoundInTheSortedTable() {
  std::vector<AssetEntry> table;
  for (uint32_t i = 0; i < 1000; ++i) table.push_back({Key(1, 0x0120, i * 3), uint64_t{0x300000000} + i * 8});
  size_t reads = 0;
  const EntryReader read = [&](size_t index, AssetEntry* out) {
    ++reads;
    if (index >= table.size()) return false;
    *out = table[index];
    return true;
  };
  CHECK(AssetOfKey(table.size(), read, Key(1, 0x0120, 300)) == 0x300000000 + 100 * 8);
  CHECK(reads <= 12);
  CHECK(AssetOfKey(table.size(), read, Key(1, 0x0120, 0)) == 0x300000000);
  CHECK(AssetOfKey(table.size(), read, Key(1, 0x0120, 999 * 3)) == 0x300000000 + 999 * 8);
  CHECK(AssetOfKey(table.size(), read, Key(1, 0x0120, 301)) == 0);   // between two keys
  CHECK(AssetOfKey(table.size(), read, Key(0, 0x0120, 1)) == 0);     // before the first
  CHECK(AssetOfKey(table.size(), read, Key(9, 0x0120, 1)) == 0);     // after the last
  CHECK(AssetOfKey(0, read, Key(1, 0x0120, 300)) == 0);
}

void TestATableThatCannotBeReadFindsNothing() {
  const EntryReader broken = [](size_t, AssetEntry*) { return false; };
  CHECK(AssetOfKey(100, broken, Key(1, 0x0120, 3)) == 0);
}

// The engine's own length of a clip: round(animation +0x34 / clip +0x50), in 60ths of a second
// (decompiled, 0x143CE3260).
void TestAClipsLengthIsItsAnimationsOverItsTimeScale() {
  CHECK(ClipSixtieths(188.0f, 1.0f) == 188);
  CHECK(ClipSixtieths(90.4f, 1.0f) == 90);
  CHECK(ClipSixtieths(90.6f, 1.0f) == 91);
  CHECK(ClipSixtieths(100.0f, 0.5f) == 200);
  CHECK(ClipSixtieths(100.0f, 2.0f) == 50);
}

void TestALengthThatCannotBeIsNotKnown() {
  CHECK(ClipSixtieths(0.0f, 1.0f) == 0);
  CHECK(ClipSixtieths(-5.0f, 1.0f) == 0);
  CHECK(ClipSixtieths(100.0f, 0.0f) == 0);
  CHECK(ClipSixtieths(100.0f, -1.0f) == 0);
  CHECK(ClipSixtieths(NAN, 1.0f) == 0);
  CHECK(ClipSixtieths(100.0f, INFINITY) == 0);
  CHECK(ClipSixtieths(1.0e9f, 1.0f) == 0);   // longer than an hour: a misread
}

void TestTheCodecIsNamedByItsClass() {
  CHECK(CodecOfClass(0x149218990) == ClipCodec::Dct);
  CHECK(CodecOfClass(0x149219940) == ClipCodec::Vbr);
  CHECK(CodecOfClass(0x149219840) == ClipCodec::Raw);
  CHECK(CodecOfClass(0x149218200) == ClipCodec::Eclipse);
  CHECK(CodecOfClass(0x149214D70) == ClipCodec::Stream);
  CHECK(CodecOfClass(0x149220DA0) == ClipCodec::Curve);
  CHECK(CodecOfClass(0x14921E110) == ClipCodec::Frame);
  CHECK(CodecOfClass(0x140000000) == ClipCodec::Unknown);
  CHECK(std::string(CodecName(ClipCodec::Dct)) == "dct");
  CHECK(std::string(CodecName(ClipCodec::Unknown)) == "unknown");
}

}  // namespace

int main() {
  TestAKeySaysItsClassAndPartition();
  TestOnlyEntriesOfTheClassAreKept();
  TestAnAssetThatIsNoPointerIsLeftOut();
  TestNoClassRangeKeepsNothing();
  TestAKeyIsFoundInTheSortedTable();
  TestATableThatCannotBeReadFindsNothing();
  TestAClipsLengthIsItsAnimationsOverItsTimeScale();
  TestALengthThatCannotBeIsNotKnown();
  TestTheCodecIsNamedByItsClass();
  return test::Finish("clip_table_tests");
}
