#pragma once

// A take of writes.
//
// What the game draws of a soldier or a vehicle it sets anew in every tick, through two calls of its
// transform stream: the transform of the object (four rows of 16 bytes) and its parts (48 bytes
// each: the bones of a body, the rotor of a helicopter). The game's own recorder keeps the first
// only for some objects and the second not at all. A take of writes keeps both as they pass, by the
// object's handle and the tick they were made in, so that the same calls can later be given what
// they were given then (plugin/scene_take.h), and the game draws again what it drew.
//
// Recording is told from the game's threads, several at once. What repeats is kept once: an object
// that is set to what it already had costs nothing. The take stops taking when its budget of memory
// is used up and says so; what it holds stays whole. Once sealed it no longer changes, and can be
// read from any thread without waiting.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace bf6d::write_take {

constexpr size_t kRowsSize = 64;   // a transform as the setter takes it
constexpr size_t kPartSize = 48;   // one part

struct Counts {
  size_t objects = 0;       // handles with anything kept
  uint32_t ticks = 0;       // the last tick anything was kept of, plus one
  uint64_t sets = 0;        // transforms told
  uint64_t parts = 0;       // parts calls told
  uint64_t kept = 0;        // of both: kept as something new
  uint64_t repeats = 0;     // of both: the same as the object had, kept once
  uint64_t refused = 0;     // told after the budget was used up, or after the seal
  uint64_t odd = 0;         // no data, a handle out of range, a tick before the object's last
  size_t bytes = 0;         // memory in use
  bool full = false;        // the budget was used up
  bool sealed = false;
};

class Take {
 public:
  // Room for the handles 0 .. handles - 1, and at most `budget` bytes of memory.
  Take(uint32_t handles, size_t budget);
  ~Take();
  Take(const Take&) = delete;
  Take& operator=(const Take&) = delete;

  // What the game set in `tick`. Ticks count from 0 and never go back for an object.
  void Set(uint32_t tick, uint32_t handle, const void* rows);
  void Parts(uint32_t tick, uint32_t handle, uint32_t count, const void* parts);
  // No more is taken; from here on the take can be read.
  void Seal();

  // What an object had in `tick`: what it was last set to at or before it. Null before its first
  // write, for an object the take does not know, and before the seal. The memory stays where it is
  // for the take's life, 16-byte aligned.
  const uint8_t* SetAt(uint32_t handle, uint32_t tick) const;
  const uint8_t* PartsAt(uint32_t handle, uint32_t tick, uint32_t* count) const;
  // How many parts an object had when it was first given any; 0 for none.
  uint32_t PartsOf(uint32_t handle) const;

  bool full() const;
  bool sealed() const { return sealed_.load(std::memory_order_acquire); }
  uint32_t ticks() const;
  Counts counts() const;

 private:
  struct Entry {
    uint32_t tick;
    uint32_t count;        // parts; 0 for a transform
    const uint8_t* data;
  };
  struct Track {
    std::vector<Entry> sets;
    std::vector<Entry> parts;
  };

  uint8_t* Room(size_t size);
  void Keep(std::vector<Entry>* entries, uint32_t tick, uint32_t count, const void* data, size_t size);
  static const Entry* At(const std::vector<Entry>& entries, uint32_t tick);
  const Track* TrackOf(uint32_t handle) const;

  mutable std::mutex mutex_;                      // the recording; nothing after the seal
  uint32_t handles_ = 0;
  size_t budget_ = 0;
  std::unordered_map<uint32_t, Track> tracks_;
  std::vector<uint8_t*> chunks_;
  size_t chunk_used_ = 0;
  size_t chunk_size_ = 0;
  Counts counts_;
  std::atomic<bool> full_{false};
  std::atomic<bool> sealed_{false};
};

}  // namespace bf6d::write_take
