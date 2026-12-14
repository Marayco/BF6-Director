#pragma once

// A recording of the game's state streams, kept by the director itself. The game's replay recorder
// gathers, once a tick, one record for every change a state stream reports: the object's replay id,
// the tick's time, a payload the stream wrote and, when the object was made in that tick, a blob
// that says how to make it again. The recorder then packs the records into its own ring, which only
// its own (unfinished) player can read. A take is the same records copied out before that, tick by
// tick, into memory of the director's: what a player of the director's hands back to the streams
// later.
//
// Nothing here knows what a payload means. The layouts are the recorder's, build 1.0.387.51411:
//
//   tick record   +0  head of a list of records that found no room in the array: the node's
//                     address in the low 48 bits, a change counter above; a node is its next
//                     node's address (48 bits) and then one record at +8; newest first
//                 +8  u32 records taken (array and list together)
//                 +12 u32 room in the array
//                 +16 the array, 40 bytes a record
//   record        +0  f64 time   +8 u64 replay id   +16 payload   +24 creation blob or 0
//                 +32 u32 payload size   +36 u8 flags (16: the blob is kept outside the
//                     recorder's block), blob size in the 24 bits above
//
// The first record of a tick is the tick itself: id 1 and 48 bytes of payload, five doubles
// (the second is the tick's time) and the tick's number. A replay id is its stream's index from
// bit 55 up and the object's handle in that stream below. A record without a payload pointer is
// the object's end.
//
// Ticks alone do not make a recording: what was alive before the first of them was made in
// ticks nobody kept. The recorder holds that itself, in a table of everything alive (its "clip"),
// which is copied once as the take's base. A tick that leaves the take for the budget is folded
// into the base, so base and ticks together always say the whole state.
//
//   clip          +40 f64 the time its samples count from   +72 u32 slots (a power of two)
//                 +80 the ids, 8 bytes a slot, 0 empty   +88 the entries, 24 bytes a slot
//   entry         +0  its samples, 16 bytes each: f32 time, u32 payload size, payload
//                 +8  creation blob, or 0 when the blob is kept in the map of outside blobs
//                 +16 blob size in 24 bits, then u8 flags (4: ended, 16: blob outside)
//                 +20 u16 samples
//   outside blobs +8 buckets, +16 u32 how many (bucket: id modulo that); a node is id, size,
//                 blob, next; the bucket past the last is where every chain ends

#include <cstddef>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <vector>

namespace bf6d::replay_take {

// Reads the recorder's memory: false when `size` bytes at `address` cannot be read.
using ReadFn = bool (*)(void* context, uint64_t address, void* out, size_t size);
// Takes `size` bytes of a take written out: false stops the writing.
using WriteFn = bool (*)(void* context, const void* data, size_t size);

struct Record {
  double time = 0;
  uint64_t id = 0;
  uint32_t payload_at = 0;    // into Tick::bytes
  uint32_t payload_size = 0;
  uint32_t blob_at = 0;       // into Tick::bytes
  uint32_t blob_size = 0;     // 0: the object was not made in this tick
  uint8_t flags = 0;          // the recorder's own
  bool ended = false;         // no payload pointer: the object's end
  bool torn = false;          // a blob's size without a blob: the recorder had no room for it
};

struct Tick {
  bool has_header = false;    // its first record is the tick itself
  double time = 0;            // from the header
  uint32_t number = 0;        // from the header
  double times[5] = {};       // the header's five doubles
  uint32_t torn = 0;          // records whose blob the recorder had no room for
  std::vector<Record> records;
  std::vector<uint8_t> bytes;

  // What it holds of memory, about.
  size_t Size() const { return sizeof(Tick) + records.size() * sizeof(Record) + bytes.size(); }
};

constexpr uint32_t kMostRecords = 1u << 16;          // of one tick
constexpr uint32_t kMostTickBytes = 256u << 20;      // payloads and blobs of one tick
constexpr uint64_t kTickHeaderId = 1;
constexpr uint32_t kTickHeaderSize = 48;
constexpr uint32_t kMostLiveSlots = 1u << 22;        // of the recorder's table of what is alive
constexpr uint64_t kMostLiveBytes = 1ull << 30;
constexpr unsigned kStreamShift = 55;                // a replay id's stream index starts here

inline uint32_t StreamOf(uint64_t id) { return static_cast<uint32_t>(id >> kStreamShift); }

enum class Copy { Ok, NoTick, Unreadable, TooManyRecords, TooLarge, BrokenList };
const char* Name(Copy result);

// Copies the records of the tick record at `tick_record`, with their payloads and blobs, in the
// order the recorder took them. `out` is left empty unless the answer is Ok.
Copy CopyTick(ReadFn read, void* context, uint64_t tick_record, Tick* out);

// One thing alive: how it was made and what it last said.
struct Object {
  double time = 0;              // of what it last said
  uint8_t flags = 0;
  std::vector<uint8_t> payload;
  std::vector<uint8_t> blob;    // empty: made before anything was kept, and nothing says how
};

// Everything alive at one moment, by replay id.
class Live {
 public:
  void Clear();
  void Put(uint64_t id, Object&& object);
  // A tick's records in their order: one with a blob makes (or makes again), one that ends takes
  // away, any other is what the object says now. One that speaks of an id it does not hold is
  // kept without a blob, as the recorder keeps it. The tick's own record is left out.
  void Apply(const Tick& tick);

  size_t objects() const { return objects_.size(); }
  size_t bytes() const { return bytes_; }          // payloads and blobs
  const Object* Find(uint64_t id) const;
  const std::unordered_map<uint64_t, Object>& all() const { return objects_; }
  // Ends of an id it did not hold, ever: none when base and ticks fit together.
  uint64_t orphans() const { return orphans_; }
  // Objects first heard of without a blob, ever: some streams make theirs so. (An update of an
  // object the base missed would count here too: the records look the same.)
  uint64_t blobless() const { return blobless_; }
  uint64_t made() const { return made_; }
  uint64_t ended() const { return ended_; }

 private:
  std::unordered_map<uint64_t, Object> objects_;
  size_t bytes_ = 0;
  uint64_t orphans_ = 0;
  uint64_t blobless_ = 0;
  uint64_t made_ = 0;
  uint64_t ended_ = 0;
};

// Copies the recorder's table of everything alive: `clip` is the table, `outside_blobs` the map
// of blobs kept outside it. Each object comes with its newest sample; one that has ended is
// left out. `out` is left empty unless the answer is Ok.
Copy CopyLive(ReadFn read, void* context, uint64_t clip, uint64_t outside_blobs, Live* out);

// The ticks kept, oldest first, within a budget of bytes: the oldest go when a new one does not
// fit. The newest always stays, whatever its size. With a base, a tick that goes is folded into
// it first.
class Take {
 public:
  explicit Take(size_t budget_bytes) : budget_(budget_bytes) {}

  void SetBudget(size_t budget_bytes);
  void Add(Tick&& tick);
  void Clear();                       // the ticks and the base
  // What was alive just before the first tick. Only into a take without ticks.
  bool SetBase(Live&& base);
  bool has_base() const { return has_base_; }
  const Live& base() const { return base_; }

  size_t ticks() const { return ticks_.size(); }
  size_t bytes() const { return bytes_; }
  size_t budget() const { return budget_; }
  uint64_t dropped() const { return dropped_; }   // ticks let go for the budget, since it was last cleared
  uint64_t added() const { return added_; }

  // Oldest first.
  const Tick& operator[](size_t index) const { return ticks_[index]; }
  // The tick that holds at `time`: the last one at or before it, the first when all are later.
  // Null when there is none.
  const Tick* At(double time) const;
  // 0 the newest, 1 the one before. Null past the oldest.
  const Tick* FromEnd(size_t back) const;

 private:
  void Trim();

  std::deque<Tick> ticks_;
  Live base_;
  bool has_base_ = false;
  size_t bytes_ = 0;
  size_t budget_ = 0;
  uint64_t dropped_ = 0;
  uint64_t added_ = 0;
};

// How much of a tick says again what the tick before said: a record is matched with the record
// of the same id at the same place among that id's records.
struct Repeat {
  uint32_t records = 0;
  uint32_t made = 0;            // records with a creation blob
  uint32_t matched = 0;         // records with a partner of the same payload size
  uint32_t identical = 0;       // of those, payloads equal byte for byte
  uint64_t payload_bytes = 0;
  uint64_t blob_bytes = 0;
  uint64_t matched_bytes = 0;   // payload bytes of matched records
  uint64_t same_bytes = 0;      // of those, bytes equal to the partner's
};
Repeat Compare(const Tick& before, const Tick& tick);

// What one id takes of a tick.
struct Share {
  uint64_t id = 0;
  uint32_t records = 0;
  uint32_t made = 0;            // records with a creation blob
  uint64_t payload_bytes = 0;
  uint64_t blob_bytes = 0;
};
// Every id of the tick, the one with the most bytes first (equal ones by id).
std::vector<Share> Shares(const Tick& tick);

// A take as a file, for study outside the game and for a film that keeps its recording:
//   "BF6TAKE2", u32 ticks, u32 has_base, u32 base objects; then per base object: u64 id, f64 time,
//   u32 flags, u32 payload size, u32 blob size, the payload, the blob; then per tick: f64 time,
//   u32 number, u32 has_header, f64 x 5 times, u32 records, u32 bytes, the records (f64 time,
//   u64 id, u32 payload_at, u32 payload_size, u32 blob_at, u32 blob_size, u32 flags, u32 marks
//   (1 torn, 2 ended): 40 bytes each), the bytes.
bool WriteTake(const Take& take, WriteFn write, void* context);
// False when the data is not a whole take; `out` is then left empty.
bool ReadTake(const uint8_t* data, size_t size, Take* out);

}  // namespace bf6d::replay_take
