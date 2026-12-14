#include "core/replay_take.h"

#include <cstring>
#include <map>
#include <vector>

#include "check.h"

using namespace bf6d;
using namespace bf6d::replay_take;

namespace {

// The recorder's memory, as far as a test lays it out: blocks by address.
struct Memory {
  std::map<uint64_t, std::vector<uint8_t>> blocks;

  std::vector<uint8_t>& At(uint64_t address, size_t size) {
    std::vector<uint8_t>& block = blocks[address];
    block.resize(size);
    return block;
  }
  template <typename T>
  void Put(uint64_t block, size_t offset, T value) {
    std::memcpy(blocks[block].data() + offset, &value, sizeof(value));
  }
};

bool ReadMemory(void* context, uint64_t address, void* out, size_t size) {
  const Memory& memory = *static_cast<const Memory*>(context);
  auto it = memory.blocks.upper_bound(address);
  if (it == memory.blocks.begin()) return false;
  --it;
  const uint64_t offset = address - it->first;
  if (offset > it->second.size() || size > it->second.size() - offset) return false;
  std::memcpy(out, it->second.data() + offset, size);
  return true;
}

constexpr uint64_t kTickRecord = 0x10000;
constexpr uint64_t kArray = 0x20000;
constexpr uint64_t kPayloads = 0x30000;   // 0x100 apart
constexpr uint64_t kBlobs = 0x40000;      // 0x100 apart
constexpr uint64_t kNodes = 0x50000;      // 0x100 apart

void PutRecord(Memory* memory, uint64_t block, size_t offset, double time, uint64_t id, uint64_t payload,
               uint32_t payload_size, uint64_t blob, uint32_t blob_size, uint8_t flags) {
  memory->Put(block, offset + 0, time);
  memory->Put(block, offset + 8, id);
  memory->Put(block, offset + 16, payload);
  memory->Put(block, offset + 24, blob);
  memory->Put(block, offset + 32, payload_size);
  memory->Put(block, offset + 36, static_cast<uint32_t>(flags) | (blob_size << 8));
}

std::vector<uint8_t> Bytes(size_t size, uint8_t first) {
  std::vector<uint8_t> bytes(size);
  for (size_t i = 0; i < size; ++i) bytes[i] = static_cast<uint8_t>(first + i);
  return bytes;
}

// A tick record with `count` taken and `room` in the array, nothing in either yet.
Memory TickRecord(uint32_t count, uint32_t room) {
  Memory memory;
  memory.At(kTickRecord, 32);
  memory.Put<uint64_t>(kTickRecord, 0, 0);
  memory.Put<uint32_t>(kTickRecord, 8, count);
  memory.Put<uint32_t>(kTickRecord, 12, room);
  memory.Put<uint64_t>(kTickRecord, 16, kArray);
  memory.At(kArray, static_cast<size_t>(room) * 40);
  return memory;
}

// The tick's own record, as the recorder writes it first: five doubles and the tick's number.
void PutHeader(Memory* memory, double time, uint32_t number) {
  std::vector<uint8_t>& payload = memory->At(kPayloads, 48);
  const double times[5] = {time - 1, time, time + 1, time + 2, time + 3};
  std::memcpy(payload.data(), times, sizeof(times));
  std::memcpy(payload.data() + 40, &number, sizeof(number));
  PutRecord(memory, kArray, 0, time, kTickHeaderId, kPayloads, 48, 0, 0, 0);
}

void CopiesATicksRecords() {
  Memory memory = TickRecord(3, 512);
  PutHeader(&memory, 12.5, 777);
  memory.At(kPayloads + 0x100, 24) = Bytes(24, 10);
  PutRecord(&memory, kArray, 40, 12.5, 0x1111, kPayloads + 0x100, 24, 0, 0, 0);
  memory.At(kPayloads + 0x200, 7) = Bytes(7, 50);
  memory.At(kBlobs, 100) = Bytes(100, 90);
  PutRecord(&memory, kArray, 80, 12.5, 0x2222, kPayloads + 0x200, 7, kBlobs, 100, 16);

  Tick tick;
  CHECK(CopyTick(ReadMemory, &memory, kTickRecord, &tick) == Copy::Ok);
  CHECK(tick.records.size() == 3);
  CHECK(tick.has_header);
  CHECK(tick.time == 12.5);
  CHECK(tick.number == 777);
  CHECK(tick.times[0] == 11.5 && tick.times[4] == 15.5);
  CHECK(tick.torn == 0);
  if (tick.records.size() != 3) return;

  const Record& update = tick.records[1];
  CHECK(update.id == 0x1111 && update.time == 12.5);
  CHECK(update.payload_size == 24 && update.blob_size == 0 && update.flags == 0);
  CHECK(std::memcmp(tick.bytes.data() + update.payload_at, Bytes(24, 10).data(), 24) == 0);

  const Record& made = tick.records[2];
  CHECK(made.id == 0x2222);
  CHECK(made.payload_size == 7 && made.blob_size == 100 && made.flags == 16);
  CHECK(std::memcmp(tick.bytes.data() + made.payload_at, Bytes(7, 50).data(), 7) == 0);
  CHECK(std::memcmp(tick.bytes.data() + made.blob_at, Bytes(100, 90).data(), 100) == 0);
  CHECK(tick.bytes.size() == 48 + 24 + 7 + 100);
}

// Records that found no room in the array hang on the list, newest first, each node's address
// under a change counter: they come out after the array's, in the order they were taken.
void TakesTheOverflowInOrder() {
  Memory memory = TickRecord(5, 3);
  PutHeader(&memory, 1.0, 1);
  for (uint32_t i = 1; i < 3; ++i) {
    memory.At(kPayloads + 0x100 * i, 4) = Bytes(4, static_cast<uint8_t>(i));
    PutRecord(&memory, kArray, 40 * i, 1.0, 100 + i, kPayloads + 0x100 * i, 4, 0, 0, 0);
  }
  // The fourth record taken (id 103) went on the list first, the fifth (id 104) after it.
  for (uint32_t i = 3; i < 5; ++i) {
    memory.At(kPayloads + 0x100 * i, 4) = Bytes(4, static_cast<uint8_t>(i));
    memory.At(kNodes + 0x100 * i, 48);
    PutRecord(&memory, kNodes + 0x100 * i, 8, 1.0, 100 + i, kPayloads + 0x100 * i, 4, 0, 0, 0);
  }
  memory.Put<uint64_t>(kNodes + 0x300, 0, 0);
  memory.Put<uint64_t>(kNodes + 0x400, 0, kNodes + 0x300);
  memory.Put<uint64_t>(kTickRecord, 0, (uint64_t{2} << 48) | (kNodes + 0x400));

  Tick tick;
  CHECK(CopyTick(ReadMemory, &memory, kTickRecord, &tick) == Copy::Ok);
  CHECK(tick.records.size() == 5);
  if (tick.records.size() != 5) return;
  for (uint32_t i = 1; i < 5; ++i) {
    CHECK(tick.records[i].id == 100 + i);
    CHECK(tick.bytes[tick.records[i].payload_at] == i);
  }
}

void RefusesWhatItCannotTrust() {
  Tick tick;
  Memory none;
  CHECK(CopyTick(ReadMemory, &none, 0, &tick) == Copy::NoTick);
  CHECK(CopyTick(ReadMemory, &none, kTickRecord, &tick) == Copy::Unreadable);

  Memory many = TickRecord(kMostRecords + 1, 512);
  CHECK(CopyTick(ReadMemory, &many, kTickRecord, &tick) == Copy::TooManyRecords);

  // A payload that is not there: nothing of the tick is kept.
  Memory gone = TickRecord(2, 512);
  PutHeader(&gone, 1.0, 1);
  PutRecord(&gone, kArray, 40, 1.0, 5, 0x77770000, 64, 0, 0, 0);
  CHECK(CopyTick(ReadMemory, &gone, kTickRecord, &tick) == Copy::Unreadable);
  CHECK(tick.records.empty() && tick.bytes.empty());

  Memory large = TickRecord(2, 512);
  PutHeader(&large, 1.0, 1);
  PutRecord(&large, kArray, 40, 1.0, 5, kPayloads + 0x100, kMostTickBytes, 0, 0, 0);
  CHECK(CopyTick(ReadMemory, &large, kTickRecord, &tick) == Copy::TooLarge);

  // The list says fewer records than the count: the tick is not whole.
  Memory broken = TickRecord(4, 2);
  PutHeader(&broken, 1.0, 1);
  PutRecord(&broken, kArray, 40, 1.0, 5, 0, 0, 0, 0, 0);
  CHECK(CopyTick(ReadMemory, &broken, kTickRecord, &tick) == Copy::BrokenList);
}

// A record without a payload pointer is the object's end, whatever size it says. A blob's size
// without a blob is the recorder out of room: the record is kept and marked, the tick counts it.
void KnowsAnEndAndATornBlob() {
  Memory memory = TickRecord(4, 512);
  PutHeader(&memory, 1.0, 1);
  PutRecord(&memory, kArray, 40, 1.0, 5, 0, 0, 0, 0, 0);
  PutRecord(&memory, kArray, 80, 1.0, 7, 0, 64, 0, 0, 0);
  memory.At(kPayloads + 0x100, 8) = Bytes(8, 1);
  PutRecord(&memory, kArray, 120, 1.0, 6, kPayloads + 0x100, 8, 0, 32, 0);

  Tick tick;
  CHECK(CopyTick(ReadMemory, &memory, kTickRecord, &tick) == Copy::Ok);
  CHECK(tick.torn == 1);
  if (tick.records.size() != 4) return;
  CHECK(!tick.records[0].ended);
  CHECK(tick.records[1].ended && !tick.records[1].torn && tick.records[1].payload_size == 0);
  CHECK(tick.records[2].ended && tick.records[2].payload_size == 0);
  CHECK(tick.records[3].torn && !tick.records[3].ended);
  CHECK(tick.records[3].payload_size == 8 && tick.records[3].blob_size == 0);
}

// The recorder's table of everything alive, as its code reads it: ids in slots, an entry of
// samples and a blob to each, blobs kept outside the table found through their own map.
constexpr uint64_t kClip = 0x60000;
constexpr uint64_t kClipIds = 0x61000;
constexpr uint64_t kClipEntries = 0x62000;
constexpr uint64_t kSamples = 0x63000;     // 0x100 apart
constexpr uint64_t kOutside = 0x70000;     // the map of blobs kept outside
constexpr uint64_t kBuckets = 0x71000;
constexpr uint64_t kOutsideNodes = 0x72000;   // 0x100 apart

Memory Clip(uint32_t slots, double from) {
  Memory memory;
  memory.At(kClip, 120);
  memory.Put<double>(kClip, 40, from);
  memory.Put<uint32_t>(kClip, 72, slots);
  memory.Put<uint64_t>(kClip, 80, kClipIds);
  memory.Put<uint64_t>(kClip, 88, kClipEntries);
  memory.At(kClipIds, static_cast<size_t>(slots) * 8);
  memory.At(kClipEntries, static_cast<size_t>(slots) * 24);
  // The outside map: three buckets and the one past them, where every chain ends.
  memory.At(kOutside, 24);
  memory.Put<uint64_t>(kOutside, 8, kBuckets);
  memory.Put<uint32_t>(kOutside, 16, 3);
  memory.At(kBuckets, 4 * 8);
  memory.At(kOutsideNodes + 0xF00, 32);
  memory.Put<uint64_t>(kBuckets, 3 * 8, kOutsideNodes + 0xF00);
  return memory;
}

void PutEntry(Memory* memory, uint32_t slot, uint64_t id, uint64_t samples, uint16_t count, uint64_t blob,
              uint32_t blob_size, uint8_t flags) {
  memory->Put(kClipIds, static_cast<size_t>(slot) * 8, id);
  const size_t at = static_cast<size_t>(slot) * 24;
  memory->Put(kClipEntries, at + 0, samples);
  memory->Put(kClipEntries, at + 8, blob);
  memory->Put(kClipEntries, at + 16, blob_size | (static_cast<uint32_t>(flags) << 24));
  memory->Put(kClipEntries, at + 20, count);
  memory->Put<uint16_t>(kClipEntries, at + 22, 8);
}

void PutSample(Memory* memory, uint64_t samples, uint16_t index, float time, uint64_t payload, uint32_t size) {
  if (memory->blocks[samples].size() < (index + 1u) * 16) memory->blocks[samples].resize((index + 1u) * 16);
  memory->Put(samples, index * 16u + 0, time);
  memory->Put(samples, index * 16u + 4, size);
  memory->Put(samples, index * 16u + 8, payload);
}

void PutOutsideBlob(Memory* memory, uint32_t node, uint64_t id, uint64_t blob, uint64_t size, uint64_t next) {
  const uint64_t at = kOutsideNodes + 0x100ull * node;
  memory->At(at, 32);
  memory->Put(at, 0, id);
  memory->Put(at, 8, size);
  memory->Put(at, 16, blob);
  memory->Put(at, 24, next);
}

void CopiesWhatIsAlive() {
  Memory memory = Clip(8, 100.0);
  // Made in the table: its blob beside it, two samples, the newest counts.
  memory.At(kPayloads, 6) = Bytes(6, 1);
  memory.At(kPayloads + 0x100, 6) = Bytes(6, 40);
  memory.At(kBlobs, 20) = Bytes(20, 70);
  PutSample(&memory, kSamples, 0, 0.5f, kPayloads, 6);
  PutSample(&memory, kSamples, 1, 1.5f, kPayloads + 0x100, 6);
  PutEntry(&memory, 2, 0xAA, kSamples, 2, kBlobs, 20, 8);
  // Its blob is kept outside: found by id through the map, second in its bucket's chain.
  const uint64_t outside_id = 0x0B00000000000007;   // modulo 3 = bucket 1 (see below)
  memory.At(kPayloads + 0x200, 9) = Bytes(9, 3);
  memory.At(kBlobs + 0x100, 12) = Bytes(12, 200);
  PutSample(&memory, kSamples + 0x100, 0, 0.25f, kPayloads + 0x200, 9);
  PutEntry(&memory, 5, outside_id, kSamples + 0x100, 1, 0, 12, 16);
  const uint64_t bucket = outside_id % 3;
  PutOutsideBlob(&memory, 0, outside_id + 3, 0x12345, 99, kOutsideNodes + 0x100);
  PutOutsideBlob(&memory, 1, outside_id, kBlobs + 0x100, 12, kOutsideNodes + 0xF00);
  memory.Put<uint64_t>(kBuckets, bucket * 8, kOutsideNodes);
  // Ended in this stretch: not alive any more.
  PutSample(&memory, kSamples + 0x200, 0, 0.0f, kPayloads, 6);
  PutEntry(&memory, 6, 0xCC, kSamples + 0x200, 1, kBlobs, 20, 4);

  Live live;
  CHECK(CopyLive(ReadMemory, &memory, kClip, kOutside, &live) == Copy::Ok);
  CHECK(live.objects() == 2);
  const Object* made = live.Find(0xAA);
  CHECK(made && made->payload == Bytes(6, 40) && made->blob == Bytes(20, 70));
  CHECK(made && made->time == 101.5 && made->flags == 8);
  const Object* outside = live.Find(outside_id);
  CHECK(outside && outside->payload == Bytes(9, 3) && outside->blob == Bytes(12, 200) && outside->flags == 16);
  CHECK(live.Find(0xCC) == nullptr);
  CHECK(live.bytes() == 6 + 20 + 9 + 12);

  // An outside blob that the map does not hold: the object is kept without it.
  memory.Put<uint64_t>(kBuckets, bucket * 8, kOutsideNodes + 0xF00);
  CHECK(CopyLive(ReadMemory, &memory, kClip, kOutside, &live) == Copy::Ok);
  CHECK(live.Find(outside_id) && live.Find(outside_id)->blob.empty());

  // Not a table: nothing is kept.
  Memory none;
  CHECK(CopyLive(ReadMemory, &none, kClip, kOutside, &live) == Copy::Unreadable && live.objects() == 0);
  CHECK(CopyLive(ReadMemory, &none, 0, kOutside, &live) == Copy::NoTick);
  Memory huge = Clip(8, 0);
  huge.Put<uint32_t>(kClip, 72, kMostLiveSlots + 1);
  CHECK(CopyLive(ReadMemory, &huge, kClip, kOutside, &live) == Copy::TooManyRecords);
  Memory odd = Clip(8, 0);
  odd.Put<uint32_t>(kClip, 72, 6);   // not a power of two: not the table
  CHECK(CopyLive(ReadMemory, &odd, kClip, kOutside, &live) == Copy::BrokenList);
}

Tick TickOf(double time, size_t bytes) {
  Tick tick;
  tick.has_header = true;
  tick.time = time;
  tick.bytes.resize(bytes);
  return tick;
}

void KeepsWithinItsBudget() {
  const size_t one = TickOf(0, 1000).Size();
  Take take(one * 3);
  for (int i = 0; i < 5; ++i) take.Add(TickOf(i, 1000));
  CHECK(take.ticks() == 3);
  CHECK(take.dropped() == 2 && take.added() == 5);
  CHECK(take.bytes() == one * 3);
  CHECK(take[0].time == 2.0 && take[2].time == 4.0);

  // One larger than the whole budget stays alone: the newest is never dropped.
  take.Add(TickOf(5, 100000));
  CHECK(take.ticks() == 1 && take[0].time == 5.0);

  take.SetBudget(one * 10);
  for (int i = 6; i < 9; ++i) take.Add(TickOf(i, 1000));
  take.SetBudget(one * 2);
  CHECK(take.ticks() == 2 && take[0].time == 7.0);

  take.Clear();
  CHECK(take.ticks() == 0 && take.bytes() == 0);
}

void FindsTheTickThatHolds() {
  Take take(1u << 20);
  CHECK(take.At(1.0) == nullptr);
  CHECK(take.FromEnd(0) == nullptr);
  for (int i = 0; i < 4; ++i) take.Add(TickOf(10.0 + i, 8));
  CHECK(take.At(9.0) && take.At(9.0)->time == 10.0);
  CHECK(take.At(10.0)->time == 10.0);
  CHECK(take.At(11.9)->time == 11.0);
  CHECK(take.At(13.0)->time == 13.0);
  CHECK(take.At(99.0)->time == 13.0);
  CHECK(take.FromEnd(0)->time == 13.0);
  CHECK(take.FromEnd(3)->time == 10.0);
  CHECK(take.FromEnd(4) == nullptr);
}

void AddRecord(Tick* tick, uint64_t id, const std::vector<uint8_t>& payload, uint32_t blob_size = 0) {
  Record record;
  record.id = id;
  record.payload_at = static_cast<uint32_t>(tick->bytes.size());
  record.payload_size = static_cast<uint32_t>(payload.size());
  tick->bytes.insert(tick->bytes.end(), payload.begin(), payload.end());
  record.blob_at = static_cast<uint32_t>(tick->bytes.size());
  record.blob_size = blob_size;
  tick->bytes.resize(tick->bytes.size() + blob_size);
  tick->records.push_back(record);
}

void EndRecord(Tick* tick, uint64_t id) {
  AddRecord(tick, id, {});
  tick->records.back().ended = true;
}

void LiveFollowsTheTicks() {
  Live live;
  Object old;
  old.payload = Bytes(4, 1);
  old.blob = Bytes(8, 2);
  live.Put(10, std::move(old));
  CHECK(live.objects() == 1 && live.bytes() == 12);

  Tick tick;
  tick.has_header = true;
  AddRecord(&tick, kTickHeaderId, Bytes(48, 0));   // the tick itself: not an object
  AddRecord(&tick, 10, Bytes(6, 9));               // says something new, of another size
  AddRecord(&tick, 20, Bytes(5, 3), 7);            // made
  tick.records.back().time = 2.5;
  AddRecord(&tick, 30, Bytes(5, 3), 7);            // made and ended in the same tick
  EndRecord(&tick, 30);
  AddRecord(&tick, 40, Bytes(3, 0));               // nobody made it
  EndRecord(&tick, 50);                            // nor this
  live.Apply(tick);

  CHECK(live.objects() == 3);
  CHECK(live.Find(kTickHeaderId) == nullptr);
  CHECK(live.Find(10) && live.Find(10)->payload == Bytes(6, 9) && live.Find(10)->blob == Bytes(8, 2));
  CHECK(live.Find(20) && live.Find(20)->payload == Bytes(5, 3) && live.Find(20)->blob.size() == 7);
  CHECK(live.Find(20) && live.Find(20)->time == 2.5);
  CHECK(live.Find(30) == nullptr);
  // Kept as the recorder keeps it, without a way to make it; it counts, and so does the end of nothing.
  CHECK(live.Find(40) && live.Find(40)->payload == Bytes(3, 0) && live.Find(40)->blob.empty());
  CHECK(live.blobless() == 1 && live.orphans() == 1 && live.made() == 2 && live.ended() == 1);
  CHECK(live.bytes() == 6 + 8 + 5 + 7 + 3);

  // Made again under the same id: the new blob and payload replace the old.
  Tick again;
  AddRecord(&again, 20, Bytes(2, 0), 3);
  live.Apply(again);
  CHECK(live.objects() == 3 && live.Find(20)->payload.size() == 2 && live.Find(20)->blob.size() == 3);
  CHECK(live.bytes() == 6 + 8 + 2 + 3 + 3);
  live.Clear();
  CHECK(live.objects() == 0 && live.bytes() == 0);
}

// A tick that leaves the take for the budget is folded into the base: base and ticks together
// still say everything.
void FoldsWhatItDropsIntoTheBase() {
  Tick first = TickOf(1, 0);
  AddRecord(&first, 20, Bytes(5, 3), 7);
  Tick second = TickOf(2, 0);
  AddRecord(&second, 10, Bytes(4, 50));
  Tick third = TickOf(3, 0);
  EndRecord(&third, 20);

  Take take(first.Size() + second.Size() + third.Size());
  Live base;
  Object old;
  old.payload = Bytes(4, 1);
  old.blob = Bytes(8, 2);
  base.Put(10, std::move(old));
  CHECK(take.SetBase(std::move(base)));
  CHECK(take.has_base() && take.base().objects() == 1);
  take.Add(std::move(first));
  take.Add(std::move(second));
  take.Add(std::move(third));
  CHECK(take.ticks() == 3 && take.base().objects() == 1);

  // A base only goes into a take without ticks.
  CHECK(!take.SetBase(Live()));
  CHECK(take.base().objects() == 1);

  take.SetBudget(take[1].Size() + take[2].Size());
  CHECK(take.ticks() == 2 && take.dropped() == 1);
  CHECK(take.base().objects() == 2 && take.base().Find(20) && take.base().Find(10)->payload == Bytes(4, 1));
  take.SetBudget(take[1].Size());
  CHECK(take.ticks() == 1);
  CHECK(take.base().Find(10)->payload == Bytes(4, 50) && take.base().Find(20));

  // Without a base nothing is folded, and the take says it has none.
  Take bare(1);
  bare.Add(TickOf(1, 10));
  bare.Add(TickOf(2, 10));
  CHECK(!bare.has_base() && bare.ticks() == 1 && bare.base().objects() == 0);

  take.Clear();
  CHECK(!take.has_base() && take.base().objects() == 0 && take.ticks() == 0);
  CHECK(take.dropped() == 0 && take.added() == 0);
}

void MeasuresWhatATickRepeats() {
  Tick before, tick;
  AddRecord(&before, 1, Bytes(10, 0));
  AddRecord(&before, 2, Bytes(10, 0));
  AddRecord(&before, 2, Bytes(10, 100));   // the second record of id 2
  AddRecord(&before, 3, Bytes(4, 0));

  AddRecord(&tick, 2, Bytes(10, 0));       // same as id 2's first
  std::vector<uint8_t> changed = Bytes(10, 100);
  changed[3] = 0;
  changed[4] = 0;
  AddRecord(&tick, 2, changed);            // id 2's second, two bytes changed
  AddRecord(&tick, 3, Bytes(6, 0));        // another size: no partner
  AddRecord(&tick, 9, Bytes(5, 0), 20);    // new

  const Repeat r = Compare(before, tick);
  CHECK(r.records == 4 && r.made == 1);
  CHECK(r.payload_bytes == 31 && r.blob_bytes == 20);
  CHECK(r.matched == 2 && r.identical == 1);
  CHECK(r.matched_bytes == 20 && r.same_bytes == 18);
}

void SaysWhatEachIdTakes() {
  Tick tick;
  AddRecord(&tick, 7, Bytes(10, 0));
  AddRecord(&tick, 3, Bytes(50, 0), 8);
  AddRecord(&tick, 7, Bytes(30, 0));
  AddRecord(&tick, 5, Bytes(40, 0));

  const std::vector<Share> shares = Shares(tick);
  CHECK(shares.size() == 3);
  if (shares.size() != 3) return;
  // The most bytes first, payload and blob together; equal ones by id.
  CHECK(shares[0].id == 3 && shares[0].records == 1 && shares[0].made == 1);
  CHECK(shares[0].payload_bytes == 50 && shares[0].blob_bytes == 8);
  CHECK(shares[1].id == 5 && shares[1].payload_bytes == 40);
  CHECK(shares[2].id == 7 && shares[2].records == 2 && shares[2].payload_bytes == 40 && shares[2].made == 0);
  CHECK(Shares(Tick()).empty());
}

bool Append(void* context, const void* data, size_t size) {
  auto* out = static_cast<std::vector<uint8_t>*>(context);
  const auto* bytes = static_cast<const uint8_t*>(data);
  out->insert(out->end(), bytes, bytes + size);
  return true;
}

bool Refuse(void*, const void*, size_t) { return false; }

// Two ticks with every field in use. tests/take_read_tests.py reads the same take through the
// research reader (tools/research/live/take_read.py): change both together.
void FillSample(Take* out) {
  Take& take = *out;
  Live base;
  Object alive;
  alive.time = 1.25;
  alive.flags = 16;
  alive.payload = Bytes(4, 1);
  alive.blob = Bytes(6, 9);
  base.Put(5, std::move(alive));
  take.SetBase(std::move(base));
  Tick a = TickOf(3.5, 0);
  a.number = 41;
  a.times[2] = 7.25;
  AddRecord(&a, 11, Bytes(9, 1));
  AddRecord(&a, 12, Bytes(3, 7), 5);
  a.records[1].flags = 16;
  a.records[1].time = 3.5;
  Tick b = TickOf(4.5, 0);
  b.number = 42;
  AddRecord(&b, 11, Bytes(9, 2));
  b.records[0].torn = true;
  b.torn = 1;
  EndRecord(&b, 12);
  take.Add(std::move(a));
  take.Add(std::move(b));
}

void ComesBackFromAFile() {
  Take take(1u << 20);
  FillSample(&take);

  std::vector<uint8_t> file;
  CHECK(WriteTake(take, Append, &file));
  CHECK(!WriteTake(take, Refuse, nullptr));

  Take back(1u << 20);
  CHECK(ReadTake(file.data(), file.size(), &back));
  CHECK(back.ticks() == 2);
  if (back.ticks() != 2) return;
  CHECK(back[0].time == 3.5 && back[0].number == 41 && back[0].has_header && back[0].times[2] == 7.25);
  CHECK(back[0].records.size() == 2 && back[0].bytes == take[0].bytes);
  CHECK(back[0].records[1].id == 12 && back[0].records[1].flags == 16 && back[0].records[1].blob_size == 5);
  CHECK(back[0].records[1].time == 3.5);
  CHECK(back[1].number == 42 && back[1].torn == 1 && back[1].records[0].torn && !back[1].records[0].ended);
  CHECK(back[1].records.size() == 2 && back[1].records[1].ended && back[1].records[1].id == 12);
  CHECK(back.bytes() == take.bytes());
  CHECK(back.has_base() && back.base().objects() == 1);
  const Object* alive = back.base().Find(5);
  CHECK(alive && alive->time == 1.25 && alive->flags == 16);
  CHECK(alive && alive->payload == Bytes(4, 1) && alive->blob == Bytes(6, 9));

  // A take without a base comes back without one.
  Take bare(1u << 20);
  bare.Add(TickOf(1, 4));
  std::vector<uint8_t> bare_file;
  CHECK(WriteTake(bare, Append, &bare_file));
  Take bare_back(1u << 20);
  CHECK(ReadTake(bare_file.data(), bare_file.size(), &bare_back) && !bare_back.has_base() && bare_back.ticks() == 1);

  // Not a whole take: cut short, a wrong name, a record that points past its tick's bytes.
  Take none(1u << 20);
  CHECK(!ReadTake(file.data(), file.size() - 1, &none) && none.ticks() == 0);
  CHECK(!ReadTake(file.data(), 4, &none));
  std::vector<uint8_t> renamed = file;
  renamed[0] = 'X';
  CHECK(!ReadTake(renamed.data(), renamed.size(), &none));
  std::vector<uint8_t> past = file;
  const size_t base_object = 8 + 8 + 4 + 4 + 4 + 4 + 6;
  const size_t first_record = 8 + 4 + 4 + 4 + base_object + 8 + 4 + 4 + 40 + 4 + 4;
  const uint32_t far = 1u << 30;
  std::memcpy(past.data() + first_record + 16, &far, sizeof(far));   // payload_at
  CHECK(!ReadTake(past.data(), past.size(), &none) && none.ticks() == 0);
}

}  // namespace

// With "--write <path>": the sample take as a file, for the reader's own test.
int main(int argc, char** argv) {
  if (argc == 3 && std::strcmp(argv[1], "--write") == 0) {
    Take take(1u << 20);
    FillSample(&take);
    std::vector<uint8_t> file;
    if (!WriteTake(take, Append, &file)) return 2;
    FILE* out = nullptr;
    if (fopen_s(&out, argv[2], "wb") != 0 || !out) return 2;
    const bool whole = std::fwrite(file.data(), 1, file.size(), out) == file.size();
    std::fclose(out);
    return whole ? 0 : 2;
  }
  CopiesATicksRecords();
  TakesTheOverflowInOrder();
  RefusesWhatItCannotTrust();
  KnowsAnEndAndATornBlob();
  CopiesWhatIsAlive();
  LiveFollowsTheTicks();
  FoldsWhatItDropsIntoTheBase();
  KeepsWithinItsBudget();
  FindsTheTickThatHolds();
  MeasuresWhatATickRepeats();
  SaysWhatEachIdTakes();
  ComesBackFromAFile();
  return test::Finish("replay_take_tests");
}
