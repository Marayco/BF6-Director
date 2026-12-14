#include "core/replay_take.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <utility>

namespace bf6d::replay_take {
namespace {

constexpr uint64_t kAddressBits = 0xFFFFFFFFFFFFull;   // a list link's address; a counter above

#pragma pack(push, 1)
struct RawTick {
  uint64_t head;
  uint32_t count;
  uint32_t room;
  uint64_t array;
};
struct RawRecord {
  double time;
  uint64_t id;
  uint64_t payload;
  uint64_t blob;
  uint32_t payload_size;
  uint32_t flags;        // low byte the flags, the blob's size above
};
struct RawNode {
  uint64_t next;
  RawRecord record;
};
struct RawClip {
  uint8_t before[40];
  double from;
  uint8_t between[24];
  uint32_t slots;
  uint32_t pad;
  uint64_t ids;
  uint64_t entries;
};
struct RawEntry {
  uint64_t samples;
  uint64_t blob;
  uint32_t blob_size_and_flags;   // the size in 24 bits, the flags above
  uint16_t count;
  uint16_t room;
};
struct RawSample {
  float time;
  uint32_t size;
  uint64_t payload;
};
struct RawOutsideMap {
  uint64_t unused;
  uint64_t buckets;
  uint32_t count;
};
struct RawOutsideNode {
  uint64_t id;
  uint64_t size;
  uint64_t blob;
  uint64_t next;
};
struct FileHead {
  char name[8];
  uint32_t ticks;
  uint32_t has_base;
  uint32_t base_objects;
};
struct FileObject {
  uint64_t id;
  double time;
  uint32_t flags;
  uint32_t payload_size;
  uint32_t blob_size;
};
struct FileTick {
  double time;
  uint32_t number;
  uint32_t has_header;
  double times[5];
  uint32_t records;
  uint32_t bytes;
};
struct FileRecord {
  double time;
  uint64_t id;
  uint32_t payload_at;
  uint32_t payload_size;
  uint32_t blob_at;
  uint32_t blob_size;
  uint32_t flags;
  uint32_t marks;        // kTorn, kEnded
};
#pragma pack(pop)
static_assert(sizeof(RawTick) == 24 && sizeof(RawRecord) == 40 && sizeof(RawNode) == 48);
static_assert(sizeof(RawClip) == 96 && sizeof(RawEntry) == 24 && sizeof(RawSample) == 16);
static_assert(sizeof(RawOutsideMap) == 20 && sizeof(RawOutsideNode) == 32);
static_assert(sizeof(FileHead) == 20 && sizeof(FileObject) == 28);
static_assert(sizeof(FileTick) == 64 && sizeof(FileRecord) == 40);

constexpr char kFileName[8] = {'B', 'F', '6', 'T', 'A', 'K', 'E', '2'};
constexpr uint32_t kTorn = 1;
constexpr uint32_t kEnded = 2;
constexpr uint8_t kEntryEnded = 4;       // a clip entry's flag: the object ended in this stretch
constexpr uint32_t kLongestChain = 1u << 16;

// The blob the recorder keeps outside its table for `id`, if its map holds one.
bool OutsideBlob(ReadFn read, void* context, const RawOutsideMap& map, uint64_t id, RawOutsideNode* out) {
  if (!map.buckets || !map.count) return false;
  uint64_t end = 0, node = 0;
  if (!read(context, map.buckets + 8ull * map.count, &end, sizeof(end))) return false;
  if (!read(context, map.buckets + 8ull * (id % map.count), &node, sizeof(node))) return false;
  for (uint32_t step = 0; node && node != end && step < kLongestChain; ++step) {
    if (!read(context, node, out, sizeof(*out))) return false;
    if (out->id == id) return true;
    node = out->next;
  }
  return false;
}

}  // namespace

const char* Name(Copy result) {
  switch (result) {
    case Copy::Ok: return "ok";
    case Copy::NoTick: return "no tick";
    case Copy::Unreadable: return "unreadable";
    case Copy::TooManyRecords: return "too many records";
    case Copy::TooLarge: return "too large";
    case Copy::BrokenList: return "broken list";
  }
  return "?";
}

Copy CopyTick(ReadFn read, void* context, uint64_t tick_record, Tick* out) {
  *out = Tick();
  if (!tick_record) return Copy::NoTick;
  RawTick raw{};
  if (!read(context, tick_record, &raw, sizeof(raw))) return Copy::Unreadable;
  if (raw.count > kMostRecords) return Copy::TooManyRecords;

  std::vector<RawRecord> records(raw.count);
  const uint32_t in_array = std::min(raw.count, raw.room);
  if (in_array && !read(context, raw.array, records.data(), static_cast<size_t>(in_array) * sizeof(RawRecord))) {
    return Copy::Unreadable;
  }
  // The rest hang on the list, the last one taken first.
  uint64_t node = raw.head & kAddressBits;
  for (uint32_t i = raw.count; i > in_array; --i) {
    if (!node) return Copy::BrokenList;
    RawNode link{};
    if (!read(context, node, &link, sizeof(link))) return Copy::Unreadable;
    records[i - 1] = link.record;
    node = link.next & kAddressBits;
  }
  if (node) return Copy::BrokenList;

  uint64_t total = 0;
  for (const RawRecord& r : records) {
    if (r.payload) total += r.payload_size;
    if (r.blob) total += r.flags >> 8;
  }
  if (total > kMostTickBytes) return Copy::TooLarge;

  Tick tick;
  tick.records.resize(records.size());
  tick.bytes.resize(static_cast<size_t>(total));
  size_t at = 0;
  for (size_t i = 0; i < records.size(); ++i) {
    const RawRecord& r = records[i];
    Record& record = tick.records[i];
    record.time = r.time;
    record.id = r.id;
    record.flags = static_cast<uint8_t>(r.flags);
    const uint32_t blob_size = r.flags >> 8;
    record.payload_at = static_cast<uint32_t>(at);
    if (r.payload) {
      if (r.payload_size && !read(context, r.payload, tick.bytes.data() + at, r.payload_size)) return Copy::Unreadable;
      record.payload_size = r.payload_size;
      at += r.payload_size;
    } else {
      record.ended = true;
    }
    record.blob_at = static_cast<uint32_t>(at);
    if (r.blob) {
      if (blob_size && !read(context, r.blob, tick.bytes.data() + at, blob_size)) return Copy::Unreadable;
      record.blob_size = blob_size;
      at += blob_size;
    } else if (blob_size) {
      record.torn = true;
    }
    if (record.torn) ++tick.torn;
  }

  if (!tick.records.empty()) {
    const Record& first = tick.records[0];
    if (first.id == kTickHeaderId && first.payload_size == kTickHeaderSize) {
      tick.has_header = true;
      std::memcpy(tick.times, tick.bytes.data() + first.payload_at, sizeof(tick.times));
      std::memcpy(&tick.number, tick.bytes.data() + first.payload_at + sizeof(tick.times), sizeof(tick.number));
      tick.time = tick.times[1];
    }
  }
  *out = std::move(tick);
  return Copy::Ok;
}

void Live::Clear() { *this = Live(); }

void Live::Put(uint64_t id, Object&& object) {
  const auto found = objects_.find(id);
  if (found != objects_.end()) bytes_ -= found->second.payload.size() + found->second.blob.size();
  bytes_ += object.payload.size() + object.blob.size();
  objects_[id] = std::move(object);
}

const Object* Live::Find(uint64_t id) const {
  const auto found = objects_.find(id);
  return found == objects_.end() ? nullptr : &found->second;
}

void Live::Apply(const Tick& tick) {
  const uint8_t* bytes = tick.bytes.data();
  for (const Record& record : tick.records) {
    if (record.id == kTickHeaderId) continue;
    const auto found = objects_.find(record.id);
    if (record.ended) {
      if (found == objects_.end()) {
        ++orphans_;
        continue;
      }
      bytes_ -= found->second.payload.size() + found->second.blob.size();
      objects_.erase(found);
      ++ended_;
      continue;
    }
    const uint8_t* payload = bytes + record.payload_at;
    if (record.blob_size || found == objects_.end()) {
      // Made, or made again under its id. One nobody said how to make is kept all the same, as
      // the recorder keeps it.
      Object object;
      object.time = record.time;
      object.flags = record.flags;
      object.payload.assign(payload, payload + record.payload_size);
      object.blob.assign(bytes + record.blob_at, bytes + record.blob_at + record.blob_size);
      if (record.blob_size) ++made_; else ++blobless_;
      Put(record.id, std::move(object));
      continue;
    }
    Object& object = found->second;
    bytes_ -= object.payload.size();
    object.payload.assign(payload, payload + record.payload_size);
    bytes_ += object.payload.size();
    object.time = record.time;
  }
}

Copy CopyLive(ReadFn read, void* context, uint64_t clip, uint64_t outside_blobs, Live* out) {
  out->Clear();
  if (!clip) return Copy::NoTick;
  RawClip raw{};
  if (!read(context, clip, &raw, sizeof(raw))) return Copy::Unreadable;
  if (raw.slots > kMostLiveSlots) return Copy::TooManyRecords;
  if (raw.slots == 0 || (raw.slots & (raw.slots - 1)) != 0) return Copy::BrokenList;
  std::vector<uint64_t> ids(raw.slots);
  std::vector<RawEntry> entries(raw.slots);
  if (!read(context, raw.ids, ids.data(), ids.size() * sizeof(uint64_t)) ||
      !read(context, raw.entries, entries.data(), entries.size() * sizeof(RawEntry))) {
    return Copy::Unreadable;
  }
  RawOutsideMap map{};
  if (outside_blobs && !read(context, outside_blobs, &map, sizeof(map))) map = RawOutsideMap{};

  Live live;
  uint64_t total = 0;
  for (uint32_t slot = 0; slot < raw.slots; ++slot) {
    if (!ids[slot]) continue;
    const RawEntry& entry = entries[slot];
    const uint8_t flags = static_cast<uint8_t>(entry.blob_size_and_flags >> 24);
    if ((flags & kEntryEnded) || !entry.samples || !entry.count) continue;
    RawSample newest{};
    if (!read(context, entry.samples + 16ull * (entry.count - 1u), &newest, sizeof(newest))) return Copy::Unreadable;
    uint64_t blob = entry.blob;
    uint64_t blob_size = entry.blob_size_and_flags & 0xFFFFFF;
    if (!blob) {
      RawOutsideNode node{};
      if (OutsideBlob(read, context, map, ids[slot], &node) && node.blob) {
        blob = node.blob;
        if (!blob_size) blob_size = node.size;
      } else {
        blob_size = 0;
      }
    }
    const uint64_t payload_size = newest.payload ? newest.size : 0;
    total += payload_size + blob_size;
    if (total > kMostLiveBytes) return Copy::TooLarge;
    Object object;
    object.time = raw.from + static_cast<double>(newest.time);
    object.flags = flags;
    object.payload.resize(static_cast<size_t>(payload_size));
    if (payload_size && !read(context, newest.payload, object.payload.data(), object.payload.size())) return Copy::Unreadable;
    object.blob.resize(static_cast<size_t>(blob_size));
    if (blob_size && !read(context, blob, object.blob.data(), object.blob.size())) return Copy::Unreadable;
    live.Put(ids[slot], std::move(object));
  }
  *out = std::move(live);
  return Copy::Ok;
}

void Take::SetBudget(size_t budget_bytes) {
  budget_ = budget_bytes;
  Trim();
}

void Take::Add(Tick&& tick) {
  bytes_ += tick.Size();
  ticks_.push_back(std::move(tick));
  ++added_;
  Trim();
}

void Take::Clear() {
  ticks_.clear();
  bytes_ = 0;
  base_.Clear();
  has_base_ = false;
  dropped_ = 0;
  added_ = 0;
}

bool Take::SetBase(Live&& base) {
  if (!ticks_.empty()) return false;
  base_ = std::move(base);
  has_base_ = true;
  return true;
}

void Take::Trim() {
  while (ticks_.size() > 1 && bytes_ > budget_) {
    if (has_base_) base_.Apply(ticks_.front());
    bytes_ -= ticks_.front().Size();
    ticks_.pop_front();
    ++dropped_;
  }
}

const Tick* Take::At(double time) const {
  if (ticks_.empty()) return nullptr;
  auto later = std::upper_bound(ticks_.begin(), ticks_.end(), time,
                                [](double t, const Tick& tick) { return t < tick.time; });
  if (later == ticks_.begin()) return &ticks_.front();
  return &*(later - 1);
}

const Tick* Take::FromEnd(size_t back) const {
  if (back >= ticks_.size()) return nullptr;
  return &ticks_[ticks_.size() - 1 - back];
}

Repeat Compare(const Tick& before, const Tick& tick) {
  // The records of each id in the tick before, in their order.
  std::unordered_map<uint64_t, std::vector<uint32_t>> earlier;
  for (uint32_t i = 0; i < before.records.size(); ++i) earlier[before.records[i].id].push_back(i);
  std::unordered_map<uint64_t, uint32_t> seen;

  Repeat repeat;
  for (const Record& record : tick.records) {
    ++repeat.records;
    if (record.blob_size) ++repeat.made;
    repeat.payload_bytes += record.payload_size;
    repeat.blob_bytes += record.blob_size;
    const uint32_t place = seen[record.id]++;
    const auto found = earlier.find(record.id);
    if (found == earlier.end() || place >= found->second.size()) continue;
    const Record& partner = before.records[found->second[place]];
    if (partner.payload_size != record.payload_size) continue;
    ++repeat.matched;
    repeat.matched_bytes += record.payload_size;
    const uint8_t* a = before.bytes.data() + partner.payload_at;
    const uint8_t* b = tick.bytes.data() + record.payload_at;
    uint32_t same = 0;
    for (uint32_t i = 0; i < record.payload_size; ++i) same += a[i] == b[i];
    repeat.same_bytes += same;
    if (same == record.payload_size) ++repeat.identical;
  }
  return repeat;
}

std::vector<Share> Shares(const Tick& tick) {
  std::unordered_map<uint64_t, size_t> place;
  std::vector<Share> shares;
  for (const Record& record : tick.records) {
    const auto [found, fresh] = place.try_emplace(record.id, shares.size());
    if (fresh) {
      shares.emplace_back();
      shares.back().id = record.id;
    }
    Share& share = shares[found->second];
    ++share.records;
    if (record.blob_size) ++share.made;
    share.payload_bytes += record.payload_size;
    share.blob_bytes += record.blob_size;
  }
  std::sort(shares.begin(), shares.end(), [](const Share& a, const Share& b) {
    const uint64_t left = a.payload_bytes + a.blob_bytes, right = b.payload_bytes + b.blob_bytes;
    return left != right ? left > right : a.id < b.id;
  });
  return shares;
}

bool WriteTake(const Take& take, WriteFn write, void* context) {
  FileHead file{};
  std::memcpy(file.name, kFileName, sizeof(file.name));
  const uint32_t count = static_cast<uint32_t>(take.ticks());
  file.ticks = count;
  file.has_base = take.has_base() ? 1 : 0;
  file.base_objects = static_cast<uint32_t>(take.base().objects());
  if (!write(context, &file, sizeof(file))) return false;
  for (const auto& [id, object] : take.base().all()) {
    const FileObject head{id, object.time, object.flags, static_cast<uint32_t>(object.payload.size()),
                          static_cast<uint32_t>(object.blob.size())};
    if (!write(context, &head, sizeof(head))) return false;
    if (!object.payload.empty() && !write(context, object.payload.data(), object.payload.size())) return false;
    if (!object.blob.empty() && !write(context, object.blob.data(), object.blob.size())) return false;
  }
  std::vector<FileRecord> records;
  for (uint32_t i = 0; i < count; ++i) {
    const Tick& tick = take[i];
    FileTick head{};
    head.time = tick.time;
    head.number = tick.number;
    head.has_header = tick.has_header ? 1 : 0;
    std::memcpy(head.times, tick.times, sizeof(head.times));
    head.records = static_cast<uint32_t>(tick.records.size());
    head.bytes = static_cast<uint32_t>(tick.bytes.size());
    if (!write(context, &head, sizeof(head))) return false;
    records.resize(tick.records.size());
    for (size_t r = 0; r < records.size(); ++r) {
      const Record& from = tick.records[r];
      records[r] = FileRecord{from.time,    from.id,        from.payload_at, from.payload_size,
                              from.blob_at, from.blob_size, from.flags,
                              (from.torn ? kTorn : 0u) | (from.ended ? kEnded : 0u)};
    }
    if (!records.empty() && !write(context, records.data(), records.size() * sizeof(FileRecord))) return false;
    if (!tick.bytes.empty() && !write(context, tick.bytes.data(), tick.bytes.size())) return false;
  }
  return true;
}

bool ReadTake(const uint8_t* data, size_t size, Take* out) {
  out->Clear();
  size_t at = 0;
  const auto take = [&](void* to, size_t n) {
    if (n > size - at) return false;
    std::memcpy(to, data + at, n);
    at += n;
    return true;
  };
  FileHead file{};
  if (!take(&file, sizeof(file)) || std::memcmp(file.name, kFileName, sizeof(file.name)) != 0) return false;
  const uint32_t count = file.ticks;
  if (file.has_base) {
    Live base;
    for (uint32_t i = 0; i < file.base_objects; ++i) {
      FileObject head{};
      if (!take(&head, sizeof(head)) || head.payload_size > size - at || head.blob_size > size - at - head.payload_size) {
        return false;
      }
      Object object;
      object.time = head.time;
      object.flags = static_cast<uint8_t>(head.flags);
      object.payload.assign(data + at, data + at + head.payload_size);
      at += head.payload_size;
      object.blob.assign(data + at, data + at + head.blob_size);
      at += head.blob_size;
      base.Put(head.id, std::move(object));
    }
    out->SetBase(std::move(base));
  } else if (file.base_objects) {
    return false;
  }
  for (uint32_t i = 0; i < count; ++i) {
    FileTick head{};
    if (!take(&head, sizeof(head)) || head.records > kMostRecords || head.bytes > kMostTickBytes) {
      out->Clear();
      return false;
    }
    Tick tick;
    tick.time = head.time;
    tick.number = head.number;
    tick.has_header = head.has_header != 0;
    std::memcpy(tick.times, head.times, sizeof(tick.times));
    tick.records.resize(head.records);
    for (Record& record : tick.records) {
      FileRecord from{};
      const bool whole = take(&from, sizeof(from)) && from.payload_at <= head.bytes &&
                         from.payload_size <= head.bytes - from.payload_at && from.blob_at <= head.bytes &&
                         from.blob_size <= head.bytes - from.blob_at;
      if (!whole) {
        out->Clear();
        return false;
      }
      record.time = from.time;
      record.id = from.id;
      record.payload_at = from.payload_at;
      record.payload_size = from.payload_size;
      record.blob_at = from.blob_at;
      record.blob_size = from.blob_size;
      record.flags = static_cast<uint8_t>(from.flags);
      record.torn = (from.marks & kTorn) != 0;
      record.ended = (from.marks & kEnded) != 0;
      if (record.torn) ++tick.torn;
    }
    tick.bytes.resize(head.bytes);
    if (head.bytes && !take(tick.bytes.data(), head.bytes)) {
      out->Clear();
      return false;
    }
    out->Add(std::move(tick));
  }
  if (at != size) {
    out->Clear();
    return false;
  }
  return true;
}

}  // namespace bf6d::replay_take
