#pragma once

// A census of the writes a state stream is given.
//
// The game sets an object of its transform stream through a handful of calls, each naming the
// object by a small number, its handle: the transform, the parts of an object made of several, the
// parent, a value, and one call that asks for the transform in the world. What a recorder keeps of
// that is not all of it, and nothing in a take says who made a call. The census is told of every
// such call as it passes (the plugin puts it on the calls, plugin/replay_census.h) and keeps, by
// handle, how often each came, the last place given or answered, and where the last call came from.
// Asked afterwards: which objects are near a point of the world, which are written most, who writes.
//
// It is told from the game's own threads, several at once, and asked from another: every field is
// read and written whole, a count may be one behind. It never waits.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bf6d::write_census {

enum class Call : uint32_t { Set, Parts, Parent, Value, World };
constexpr size_t kCalls = 5;

const char* Name(Call call);
bool CallNamed(const std::string& name, Call* call);

// What is known of one handle.
struct Row {
  uint32_t handle = 0;
  uint32_t calls[kCalls] = {};
  uint32_t parts = 0;            // how many parts the last Parts call gave
  uint32_t parent = 0;           // the last parent given
  bool has_set = false;          // `set` is a place a Set call gave
  bool has_world = false;        // `world` is a place a World call answered
  float set[3] = {};
  float world[3] = {};
  uint64_t caller[kCalls] = {};  // where the last call of each kind returns to
  float distance = 0;            // from the point asked about (Near only)
};

struct Totals {
  uint64_t calls[kCalls] = {};
  uint32_t handles[kCalls] = {};  // handles that had at least one call of the kind
  uint64_t outside = 0;           // calls for a handle the census has no room for
};

// The handles one place in the code writes.
struct Caller {
  uint64_t caller = 0;
  uint32_t handles = 0;
  uint64_t calls = 0;
};

class Census {
 public:
  // Room for the handles 0 .. handles - 1.
  explicit Census(uint32_t handles);
  ~Census();
  Census(const Census&) = delete;
  Census& operator=(const Census&) = delete;

  bool ok() const { return entries_ != nullptr; }
  uint32_t handles() const { return handles_; }
  void Clear();

  // The game's calls, as they pass.
  void Set(uint32_t handle, const float place[3], uint64_t caller);
  void Parts(uint32_t handle, uint32_t count, uint64_t caller);
  void Parent(uint32_t handle, uint32_t parent, uint64_t caller);
  void Value(uint32_t handle, uint64_t caller);
  void World(uint32_t handle, const float place[3], uint64_t caller);

  Totals totals() const;
  // False for a handle nothing was said about.
  bool Of(uint32_t handle, Row* row) const;
  // The handles whose last place, given or answered, is within `radius` of the point: nearest first.
  std::vector<Row> Near(const float point[3], float radius, size_t most) const;
  // The handles with the most calls of one kind: most first, the lower handle first among equals.
  std::vector<Row> Top(Call call, size_t most) const;
  // Who makes the calls of one kind, by the last caller of each handle: most handles first.
  std::vector<Caller> Callers(Call call, size_t most) const;

 private:
  struct Entry;
  bool Read(uint32_t handle, Row* row) const;
  Entry* entries_ = nullptr;
  uint32_t handles_ = 0;
  std::atomic<uint64_t> outside_{0};
};

}  // namespace bf6d::write_census
