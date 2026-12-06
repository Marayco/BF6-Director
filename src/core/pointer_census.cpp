#include "core/pointer_census.h"

#include <algorithm>
#include <cstring>

namespace bf6d {

PointerCensus::PointerCensus(uint64_t low, uint64_t high, std::function<bool(uint64_t)> accept, size_t max_samples)
    : low_(low),
      span_(high > low ? high - low : 0),
      accept_(std::move(accept)),
      max_samples_(std::min(max_samples, kSampleLimit)) {}

void PointerCensus::Feed(uint64_t address, const uint8_t* data, size_t size) {
  // Start at the first slot that lies on an 8-byte boundary of the address space.
  size_t offset = static_cast<size_t>((8 - (address & 7)) & 7);
  for (; offset + 8 <= size; offset += 8) {
    uint64_t value;
    std::memcpy(&value, data + offset, 8);
    if (value - low_ >= span_ || (value & 7) != 0) continue;
    Tally& tally = tallies_[Stored(value)];
    if (tally.count == 0 && !tally.rejected) {
      // First time this value is seen.
      if (!accept_(value)) {
        tally.rejected = true;
        continue;
      }
      ++distinct_;
    }
    if (tally.rejected) continue;
    ++tally.count;
    if (tally.sample_count < max_samples_) tally.samples[tally.sample_count++] = address + offset;
  }
}

std::vector<PointerCensus::Entry> PointerCensus::Entries(size_t limit) const {
  std::vector<std::pair<uint64_t, const Tally*>> order;
  order.reserve(distinct_);
  for (const auto& [stored, tally] : tallies_) {
    if (!tally.rejected && tally.count > 0) order.emplace_back(Stored(stored), &tally);
  }
  std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) {
    return a.second->count != b.second->count ? a.second->count > b.second->count : a.first < b.first;
  });
  if (order.size() > limit) order.resize(limit);
  std::vector<Entry> entries;
  entries.reserve(order.size());
  for (const auto& [value, tally] : order) {
    Entry entry;
    entry.value = value;
    entry.count = tally->count;
    entry.samples.assign(tally->samples, tally->samples + tally->sample_count);
    entries.push_back(std::move(entry));
  }
  return entries;
}

}  // namespace bf6d
