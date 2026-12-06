#pragma once

// A census of pointers: how often each address inside one range is pointed at from the
// memory it is shown. Point the range at a module's read-only data and the result is the
// vtables in use, each with the number of objects that carry it and where a few of them are.
// That is "what is alive in this level", without knowing a single class up front.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

namespace bf6d {

class PointerCensus {
 public:
  struct Entry {
    uint64_t value = 0;                // the address pointed at
    uint64_t count = 0;                // how many aligned slots hold it
    std::vector<uint64_t> samples;     // the first few slots that hold it
  };

  static constexpr size_t kSampleLimit = 8;

  // Counts 8-byte aligned values in [low, high). `accept` is asked once for every distinct
  // value and decides whether it is counted at all (for a vtable: does its first slot point
  // at code?).
  PointerCensus(uint64_t low, uint64_t high, std::function<bool(uint64_t)> accept, size_t max_samples = 4);

  // `data` is `size` bytes of memory read from `address`. Only slots at 8-byte aligned
  // addresses are looked at.
  void Feed(uint64_t address, const uint8_t* data, size_t size);

  size_t distinct() const { return distinct_; }

  // The most pointed-at values first, ties by address; at most `limit` of them.
  std::vector<Entry> Entries(size_t limit) const;

  // The form a counted value is kept in. The census runs inside the process it counts, so
  // its own tables are walked too; a value kept in the clear would be found there and
  // counted once more. Applying it twice gives the value back.
  static uint64_t Stored(uint64_t value) { return value ^ 0xA5A5A5A5A5A5A5A5ull; }

 private:
  struct Tally {
    uint64_t count = 0;
    uint32_t sample_count = 0;
    bool rejected = false;
    uint64_t samples[kSampleLimit] = {};
  };

  uint64_t low_;
  uint64_t span_;
  std::function<bool(uint64_t)> accept_;
  size_t max_samples_;
  size_t distinct_ = 0;
  std::unordered_map<uint64_t, Tally> tallies_;   // keyed by Stored(value)
};

}  // namespace bf6d
