#include "core/write_census.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <unordered_map>

namespace bf6d::write_census {
namespace {

constexpr std::memory_order kLoose = std::memory_order_relaxed;

uint32_t Bits(float value) {
  uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  return bits;
}

float Float(uint32_t bits) {
  float value = 0;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

size_t Index(Call call) { return static_cast<size_t>(call); }

const char* const kNames[kCalls] = {"set", "parts", "parent", "value", "world"};

}  // namespace

// Every field by itself: a reader may see the count of one call beside the place of the next, never
// half a number.
struct Census::Entry {
  std::atomic<uint32_t> calls[kCalls];
  std::atomic<uint32_t> parts;
  std::atomic<uint32_t> parent;
  std::atomic<uint32_t> set[3];
  std::atomic<uint32_t> world[3];
  std::atomic<uint64_t> caller[kCalls];
};

const char* Name(Call call) { return Index(call) < kCalls ? kNames[Index(call)] : ""; }

bool CallNamed(const std::string& name, Call* call) {
  for (size_t i = 0; i < kCalls; ++i) {
    if (name == kNames[i]) {
      *call = static_cast<Call>(i);
      return true;
    }
  }
  return false;
}

Census::Census(uint32_t handles) {
  entries_ = new (std::nothrow) Entry[handles];
  if (!entries_) return;
  handles_ = handles;
  Clear();
}

Census::~Census() { delete[] entries_; }

void Census::Clear() {
  for (uint32_t i = 0; i < handles_; ++i) {
    Entry& e = entries_[i];
    for (size_t c = 0; c < kCalls; ++c) {
      e.calls[c].store(0, kLoose);
      e.caller[c].store(0, kLoose);
    }
    e.parts.store(0, kLoose);
    e.parent.store(0, kLoose);
    for (int k = 0; k < 3; ++k) {
      e.set[k].store(0, kLoose);
      e.world[k].store(0, kLoose);
    }
  }
  outside_.store(0, kLoose);
}

void Census::Set(uint32_t handle, const float place[3], uint64_t caller) {
  if (handle >= handles_) {
    outside_.fetch_add(1, kLoose);
    return;
  }
  Entry& e = entries_[handle];
  for (int k = 0; k < 3; ++k) e.set[k].store(Bits(place[k]), kLoose);
  e.caller[Index(Call::Set)].store(caller, kLoose);
  e.calls[Index(Call::Set)].fetch_add(1, kLoose);
}

void Census::Parts(uint32_t handle, uint32_t count, uint64_t caller) {
  if (handle >= handles_) {
    outside_.fetch_add(1, kLoose);
    return;
  }
  Entry& e = entries_[handle];
  e.parts.store(count, kLoose);
  e.caller[Index(Call::Parts)].store(caller, kLoose);
  e.calls[Index(Call::Parts)].fetch_add(1, kLoose);
}

void Census::Parent(uint32_t handle, uint32_t parent, uint64_t caller) {
  if (handle >= handles_) {
    outside_.fetch_add(1, kLoose);
    return;
  }
  Entry& e = entries_[handle];
  e.parent.store(parent, kLoose);
  e.caller[Index(Call::Parent)].store(caller, kLoose);
  e.calls[Index(Call::Parent)].fetch_add(1, kLoose);
}

void Census::Value(uint32_t handle, uint64_t caller) {
  if (handle >= handles_) {
    outside_.fetch_add(1, kLoose);
    return;
  }
  Entry& e = entries_[handle];
  e.caller[Index(Call::Value)].store(caller, kLoose);
  e.calls[Index(Call::Value)].fetch_add(1, kLoose);
}

void Census::World(uint32_t handle, const float place[3], uint64_t caller) {
  if (handle >= handles_) {
    outside_.fetch_add(1, kLoose);
    return;
  }
  Entry& e = entries_[handle];
  for (int k = 0; k < 3; ++k) e.world[k].store(Bits(place[k]), kLoose);
  e.caller[Index(Call::World)].store(caller, kLoose);
  e.calls[Index(Call::World)].fetch_add(1, kLoose);
}

bool Census::Read(uint32_t handle, Row* row) const {
  const Entry& e = entries_[handle];
  bool any = false;
  *row = Row();
  row->handle = handle;
  for (size_t c = 0; c < kCalls; ++c) {
    row->calls[c] = e.calls[c].load(kLoose);
    row->caller[c] = e.caller[c].load(kLoose);
    any = any || row->calls[c] != 0;
  }
  if (!any) return false;
  row->parts = e.parts.load(kLoose);
  row->parent = e.parent.load(kLoose);
  row->has_set = row->calls[Index(Call::Set)] != 0;
  row->has_world = row->calls[Index(Call::World)] != 0;
  for (int k = 0; k < 3; ++k) {
    row->set[k] = Float(e.set[k].load(kLoose));
    row->world[k] = Float(e.world[k].load(kLoose));
  }
  return true;
}

bool Census::Of(uint32_t handle, Row* row) const {
  if (handle >= handles_) return false;
  return Read(handle, row);
}

Totals Census::totals() const {
  Totals totals;
  for (uint32_t i = 0; i < handles_; ++i) {
    const Entry& e = entries_[i];
    for (size_t c = 0; c < kCalls; ++c) {
      const uint32_t calls = e.calls[c].load(kLoose);
      if (!calls) continue;
      totals.calls[c] += calls;
      ++totals.handles[c];
    }
  }
  totals.outside = outside_.load(kLoose);
  return totals;
}

std::vector<Row> Census::Near(const float point[3], float radius, size_t most) const {
  std::vector<Row> rows;
  if (!most) return rows;
  const auto distance = [point](const float place[3]) {
    const float x = place[0] - point[0], y = place[1] - point[1], z = place[2] - point[2];
    return std::sqrt(x * x + y * y + z * z);
  };
  Row row;
  for (uint32_t i = 0; i < handles_; ++i) {
    if (!Read(i, &row) || (!row.has_set && !row.has_world)) continue;
    float nearest = 0;
    if (row.has_set && row.has_world) {
      nearest = std::min(distance(row.set), distance(row.world));
    } else {
      nearest = distance(row.has_set ? row.set : row.world);
    }
    if (!(nearest <= radius)) continue;   // a place that is not a number is nowhere
    row.distance = nearest;
    rows.push_back(row);
  }
  std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
    return a.distance != b.distance ? a.distance < b.distance : a.handle < b.handle;
  });
  if (rows.size() > most) rows.resize(most);
  return rows;
}

std::vector<Row> Census::Top(Call call, size_t most) const {
  std::vector<Row> rows;
  const size_t c = Index(call);
  if (!most || c >= kCalls) return rows;
  Row row;
  for (uint32_t i = 0; i < handles_; ++i) {
    if (!entries_[i].calls[c].load(kLoose)) continue;
    if (Read(i, &row) && row.calls[c]) rows.push_back(row);
  }
  std::sort(rows.begin(), rows.end(), [c](const Row& a, const Row& b) {
    return a.calls[c] != b.calls[c] ? a.calls[c] > b.calls[c] : a.handle < b.handle;
  });
  if (rows.size() > most) rows.resize(most);
  return rows;
}

std::vector<Caller> Census::Callers(Call call, size_t most) const {
  std::vector<Caller> callers;
  const size_t c = Index(call);
  if (!most || c >= kCalls) return callers;
  std::unordered_map<uint64_t, size_t> at;
  for (uint32_t i = 0; i < handles_; ++i) {
    const uint32_t calls = entries_[i].calls[c].load(kLoose);
    if (!calls) continue;
    const uint64_t caller = entries_[i].caller[c].load(kLoose);
    const auto found = at.find(caller);
    size_t index = 0;
    if (found == at.end()) {
      index = callers.size();
      at.emplace(caller, index);
      Caller one;
      one.caller = caller;
      callers.push_back(one);
    } else {
      index = found->second;
    }
    ++callers[index].handles;
    callers[index].calls += calls;
  }
  std::sort(callers.begin(), callers.end(), [](const Caller& a, const Caller& b) {
    if (a.handles != b.handles) return a.handles > b.handles;
    if (a.calls != b.calls) return a.calls > b.calls;
    return a.caller < b.caller;
  });
  if (callers.size() > most) callers.resize(most);
  return callers;
}

}  // namespace bf6d::write_census
