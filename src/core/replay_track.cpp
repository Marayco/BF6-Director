#include "core/replay_track.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace bf6d::replay_track {
namespace {

constexpr size_t kMatrixBytes = kMatrixFloats * sizeof(float);

// The two sizes of a transform's payload that were seen, in the game, to carry the 4x3 at +31:
// with and without the twelve bytes that follow it.
bool PlainSize(size_t size) { return size == 83 || size == 95; }

template <typename T>
void Put(uint8_t* out, size_t at, T value) {
  std::memcpy(out + at, &value, sizeof(value));
}

size_t Align(size_t value, size_t to) { return (value + to - 1) / to * to; }

// The layout of a feed, the same for FeedSize and BuildFeed.
struct Layout {
  size_t tab8, tab7, streams, ids, meta, records, commands, payloads, size;
  explicit Layout(const Say* says, size_t count) {
    tab8 = kFeedContextQwords * 8;
    tab7 = tab8 + 24;
    streams = Align(tab7 + 24, 16);
    ids = streams + kFeedStreams * 8;
    meta = ids + count * 8;
    records = meta + count * 16;
    commands = records + count * 32;
    payloads = Align(commands + count * 4, 16);
    size = payloads;
    for (size_t i = 0; i < count; ++i) size += Align(says[i].size, 8);
    size = Align(size, 16);
  }
};

}  // namespace

bool Plain(const uint8_t* payload, size_t size) {
  if (!payload || !PlainSize(size)) return false;
  uint32_t first = 0;
  std::memcpy(&first, payload, sizeof(first));
  return first == 0;
}

bool TransformOf(const uint8_t* payload, size_t size, float out[kMatrixFloats]) {
  if (!Plain(payload, size)) return false;
  std::memcpy(out, payload + kMatrixAt, kMatrixBytes);
  return true;
}

bool PutTransform(uint8_t* payload, size_t size, const float in[kMatrixFloats]) {
  if (!Plain(payload, size)) return false;
  std::memcpy(payload + kMatrixAt, in, kMatrixBytes);
  return true;
}

void FromLinear(const uint8_t linear[kLinearSize], float out[kMatrixFloats]) {
  for (size_t row = 0; row < 4; ++row) std::memcpy(out + row * 3, linear + row * 16, 3 * sizeof(float));
}

void ToLinear(const float in[kMatrixFloats], uint8_t linear[kLinearSize]) {
  for (size_t row = 0; row < 4; ++row) std::memcpy(linear + row * 16, in + row * 3, 3 * sizeof(float));
}

void Track::Clear() {
  objects_.clear();
  states_.clear();
  bytes_.clear();
  ticks_ = 0;
  tick_seconds_ = 1.0 / 30.0;
}

void Track::Build(const replay_take::Take& take, uint32_t stream, bool still_too) {
  Clear();
  ticks_ = take.ticks();
  if (ticks_ >= 2) {
    const double span = take[ticks_ - 1].time - take[0].time;
    const double each = span / static_cast<double>(ticks_ - 1);
    if (each > 1e-4 && each < 1.0) tick_seconds_ = each;
  }

  // Each object's states in the order they were said, before they are laid out object by object.
  struct Said {
    int32_t tick;
    const uint8_t* payload;
    uint32_t size;
    bool gone;
  };
  std::unordered_map<uint64_t, std::vector<Said>> said;
  for (const auto& [id, object] : take.base().all()) {
    if (replay_take::StreamOf(id) != stream || object.payload.empty()) continue;
    said[id].push_back({kBeforeTheTake, object.payload.data(), static_cast<uint32_t>(object.payload.size()), false});
  }
  for (size_t t = 0; t < ticks_; ++t) {
    const replay_take::Tick& tick = take[t];
    for (const replay_take::Record& record : tick.records) {
      if (record.id == replay_take::kTickHeaderId || replay_take::StreamOf(record.id) != stream) continue;
      std::vector<Said>& states = said[record.id];
      if (record.ended) {
        if (!states.empty() && !states.back().gone) states.push_back({static_cast<int32_t>(t), nullptr, 0, true});
        continue;
      }
      if (record.payload_size == 0) continue;
      const uint8_t* payload = tick.bytes.data() + record.payload_at;
      // Said again as it was: nothing new.
      if (!states.empty() && !states.back().gone && states.back().size == record.payload_size &&
          std::memcmp(states.back().payload, payload, record.payload_size) == 0) {
        continue;
      }
      states.push_back({static_cast<int32_t>(t), payload, record.payload_size, false});
    }
  }

  std::vector<uint64_t> ids;
  ids.reserve(said.size());
  for (const auto& [id, states] : said) {
    const bool changed = states.size() > 1 || (states.size() == 1 && states[0].tick != kBeforeTheTake);
    if (changed || still_too) ids.push_back(id);
  }
  std::sort(ids.begin(), ids.end());
  for (uint64_t id : ids) {
    const std::vector<Said>& states = said[id];
    ObjectRow row;
    row.id = id;
    row.first = static_cast<uint32_t>(states_.size());
    row.count = static_cast<uint32_t>(states.size());
    for (const Said& state : states) {
      StateRow out;
      out.tick = state.tick;
      out.gone = state.gone;
      out.at = static_cast<uint32_t>(bytes_.size());
      out.size = state.size;
      if (state.size) bytes_.insert(bytes_.end(), state.payload, state.payload + state.size);
      states_.push_back(out);
    }
    objects_.push_back(row);
  }
}

int32_t Track::StateAt(size_t object, uint32_t tick) const {
  if (object >= objects_.size()) return -1;
  const ObjectRow& row = objects_[object];
  const StateRow* first = states_.data() + row.first;
  const StateRow* last = first + row.count;
  // The first state said after `tick`; the one before it holds.
  const StateRow* after = std::upper_bound(first, last, static_cast<int64_t>(tick),
                                           [](int64_t at, const StateRow& state) { return at < state.tick; });
  if (after == first) return -1;
  const StateRow* holds = after - 1;
  return holds->gone ? -1 : static_cast<int32_t>(holds - states_.data());
}

const uint8_t* Track::PayloadOf(int32_t state, uint32_t* size) const {
  if (state < 0 || static_cast<size_t>(state) >= states_.size() || states_[state].gone) return nullptr;
  *size = states_[state].size;
  return bytes_.data() + states_[state].at;
}

void Playhead::Reset(size_t ticks, double tick_seconds) {
  ticks_ = ticks;
  tick_seconds_ = tick_seconds > 0 ? tick_seconds : 1.0 / 30.0;
  at_ = 0;
  rate_ = 1;
  playing_ = false;
}

void Playhead::Seek(double tick) {
  const double last = ticks_ ? static_cast<double>(ticks_ - 1) : 0;
  at_ = !(tick > 0) ? 0 : tick > last ? last : tick;
}

bool Playhead::Advance(double seconds) {
  if (!playing_ || ticks_ == 0 || !(seconds > 0)) return false;
  const uint32_t before = tick();
  const double last = static_cast<double>(ticks_ - 1);
  at_ += seconds * rate_ / tick_seconds_;
  if (at_ >= last && rate_ >= 0) {
    at_ = last;
    playing_ = false;
  } else if (at_ <= 0 && rate_ < 0) {
    at_ = 0;
    playing_ = false;
  } else if (!(at_ >= 0 && at_ <= last)) {
    at_ = at_ > last ? last : 0;
  }
  return tick() != before;
}

uint32_t IdSpread(uint64_t key) {
  const uint64_t a = ~key + (key << 18);
  const uint64_t b = a ^ (a >> 31);
  const uint64_t c = b * 21;
  const uint64_t d = c ^ (c >> 11);
  const uint64_t e = d * 65;
  return static_cast<uint32_t>(e ^ (e >> 22));
}

RecordPlace RecordOf(uint32_t handle) {
  const uint64_t value = uint64_t{handle} + 16;
  uint32_t top = 4;
  while ((value >> (top + 1)) != 0) ++top;
  RecordPlace place;
  place.chunk = top - 4;
  place.index = static_cast<uint32_t>(value & ((uint64_t{1} << top) - 1));
  return place;
}

size_t FeedSize(const Say* says, size_t count) { return Layout(says, count).size; }

uint64_t BuildFeed(const Say* says, size_t count, const FeedMaps& maps, uint64_t address, uint8_t* out) {
  const Layout at(says, count);
  std::memset(out, 0, at.size);
  // The twelve qwords.
  Put<uint64_t>(out, 0 * 8, maps.compartment_map);
  Put<uint64_t>(out, 1 * 8, maps.id_map);
  Put<uint8_t>(out, 4 * 8, maps.view);
  Put<uint64_t>(out, 5 * 8, address + at.meta);
  Put<uint32_t>(out, 6 * 8, static_cast<uint32_t>(count));
  Put<uint64_t>(out, 7 * 8, address + at.tab7);
  Put<uint64_t>(out, 8 * 8, address + at.tab8);
  Put<uint64_t>(out, 9 * 8, address + at.commands);
  Put<uint32_t>(out, 10 * 8, static_cast<uint32_t>(count));
  Put<uint64_t>(out, 11 * 8, address + at.streams);
  // Both id tables: base 0 at +8, the ids at +16.
  Put<uint64_t>(out, at.tab8 + 16, address + at.ids);
  Put<uint64_t>(out, at.tab7 + 16, address + at.ids);
  for (size_t i = 0; i < kFeedStreams; ++i) Put<uint64_t>(out, at.streams + i * 8, maps.any_stream);
  size_t payload = at.payloads;
  for (size_t i = 0; i < count; ++i) {
    Put<uint64_t>(out, at.ids + i * 8, says[i].id);
    Put<uint64_t>(out, at.meta + i * 16 + 8, address + at.records + i * 32);   // the entry leads to the record
    Put<uint64_t>(out, at.records + i * 32 + 8, address + payload);           // +8 payload, +24 blob (none)
    Put<uint32_t>(out, at.commands + i * 4, static_cast<uint32_t>(i));        // kind 0, table 8: say
    if (says[i].size) std::memcpy(out + payload, says[i].payload, says[i].size);
    payload += Align(says[i].size, 8);
  }
  return address + at.commands + count * 4;
}

}  // namespace bf6d::replay_track
