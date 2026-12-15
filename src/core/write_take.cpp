#include "core/write_take.h"

#include <algorithm>
#include <cstring>
#include <new>

namespace bf6d::write_take {
namespace {

constexpr size_t kAlign = 16;
constexpr size_t kSmallestChunk = 64 * 1024;
constexpr size_t kLargestChunk = 1024 * 1024;
constexpr uint32_t kMostParts = 1024;   // 49 KB: fits the smallest chunk. The game's largest body has 291.

size_t Rounded(size_t size) { return (size + kAlign - 1) & ~(kAlign - 1); }

}  // namespace

Take::Take(uint32_t handles, size_t budget) : handles_(handles), budget_(budget) {
  chunk_size_ = std::min(kLargestChunk, std::max(kSmallestChunk, budget / 4));
  chunk_used_ = chunk_size_;   // no chunk yet
}

Take::~Take() {
  for (uint8_t* chunk : chunks_) ::operator delete(chunk, std::align_val_t{kAlign});
}

// Under the mutex. Null when the budget does not allow another chunk.
uint8_t* Take::Room(size_t size) {
  size = Rounded(size);
  if (size > chunk_size_) return nullptr;
  if (chunk_used_ + size > chunk_size_) {
    if ((chunks_.size() + 1) * chunk_size_ > budget_) return nullptr;
    uint8_t* chunk = static_cast<uint8_t*>(::operator new(chunk_size_, std::align_val_t{kAlign}, std::nothrow));
    if (!chunk) return nullptr;
    chunks_.push_back(chunk);
    chunk_used_ = 0;
  }
  uint8_t* room = chunks_.back() + chunk_used_;
  chunk_used_ += size;
  counts_.bytes += size;
  return room;
}

// Under the mutex.
void Take::Keep(std::vector<Entry>* entries, uint32_t tick, uint32_t count, const void* data, size_t size) {
  if (!entries->empty()) {
    const Entry& last = entries->back();
    if (tick < last.tick) {
      ++counts_.odd;
      return;
    }
    if (last.count == count && std::memcmp(last.data, data, size) == 0) {
      ++counts_.repeats;
      counts_.ticks = std::max(counts_.ticks, tick + 1);
      return;
    }
  }
  uint8_t* room = Room(size);
  if (!room) {
    full_.store(true, std::memory_order_release);
    counts_.full = true;
    ++counts_.refused;
    return;
  }
  std::memcpy(room, data, size);
  Entry entry;
  entry.tick = tick;
  entry.count = count;
  entry.data = room;
  entries->push_back(entry);
  ++counts_.kept;
  counts_.ticks = std::max(counts_.ticks, tick + 1);
}

void Take::Set(uint32_t tick, uint32_t handle, const void* rows) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (sealed_.load(std::memory_order_relaxed) || full_.load(std::memory_order_relaxed)) {
    ++counts_.refused;
    return;
  }
  if (!rows || handle >= handles_) {
    ++counts_.odd;
    return;
  }
  ++counts_.sets;
  Keep(&tracks_[handle].sets, tick, 0, rows, kRowsSize);
}

void Take::Parts(uint32_t tick, uint32_t handle, uint32_t count, const void* parts) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (sealed_.load(std::memory_order_relaxed) || full_.load(std::memory_order_relaxed)) {
    ++counts_.refused;
    return;
  }
  if (!parts || !count || count > kMostParts || handle >= handles_) {
    ++counts_.odd;
    return;
  }
  ++counts_.parts;
  Keep(&tracks_[handle].parts, tick, count, parts, static_cast<size_t>(count) * kPartSize);
}

void Take::Seal() {
  std::lock_guard<std::mutex> lock(mutex_);
  // An object that was only ever refused has nothing: it is not one of the take's.
  for (auto it = tracks_.begin(); it != tracks_.end();) {
    if (it->second.sets.empty() && it->second.parts.empty()) {
      it = tracks_.erase(it);
    } else {
      ++it;
    }
  }
  counts_.sealed = true;
  sealed_.store(true, std::memory_order_release);
}

const Take::Entry* Take::At(const std::vector<Entry>& entries, uint32_t tick) {
  // The last entry of a tick at or before the one asked for.
  auto after = std::upper_bound(entries.begin(), entries.end(), tick,
                                [](uint32_t value, const Entry& entry) { return value < entry.tick; });
  if (after == entries.begin()) return nullptr;
  return &*(after - 1);
}

const Take::Track* Take::TrackOf(uint32_t handle) const {
  if (!sealed_.load(std::memory_order_acquire)) return nullptr;
  const auto found = tracks_.find(handle);
  return found == tracks_.end() ? nullptr : &found->second;
}

const uint8_t* Take::SetAt(uint32_t handle, uint32_t tick) const {
  const Track* track = TrackOf(handle);
  const Entry* entry = track ? At(track->sets, tick) : nullptr;
  return entry ? entry->data : nullptr;
}

const uint8_t* Take::PartsAt(uint32_t handle, uint32_t tick, uint32_t* count) const {
  const Track* track = TrackOf(handle);
  const Entry* entry = track ? At(track->parts, tick) : nullptr;
  *count = entry ? entry->count : 0;
  return entry ? entry->data : nullptr;
}

uint32_t Take::PartsOf(uint32_t handle) const {
  const Track* track = TrackOf(handle);
  return track && !track->parts.empty() ? track->parts.front().count : 0;
}

bool Take::full() const { return full_.load(std::memory_order_acquire); }

uint32_t Take::ticks() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return counts_.ticks;
}

Counts Take::counts() const {
  std::lock_guard<std::mutex> lock(mutex_);
  Counts counts = counts_;
  counts.objects = 0;
  for (const auto& track : tracks_) {
    if (!track.second.sets.empty() || !track.second.parts.empty()) ++counts.objects;
  }
  return counts;
}

}  // namespace bf6d::write_take
