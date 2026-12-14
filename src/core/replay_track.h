#pragma once

// What a take says about the objects of one state stream, ready to be played back, and the block
// of memory a stream's own reader is handed to put it on the objects again.
//
// A take (core/replay_take.h) is everything alive at its start and every record after. A track is
// the part of it one stream's objects need for playing: for each object that says something new
// during the take, its states in order, so that the state that holds at any tick is one lookup.
// An object that says the same thing again and again (a held world writes dozens every tick)
// keeps one state; one that never says anything new is left out, because nothing has to be done
// to it.
//
// The transform stream is the one played first: every object's place in the world. Its payload is
// read here only as far as playing needs it: a u32 0, the parent's replay id, flags, then from +31
// a 4x3 transform, three rows and the place, twelve floats.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/replay_take.h"

namespace bf6d::replay_track {

constexpr uint32_t kTransformStream = 3;      // id >> 55 of a transform, build 1.0.387.51411
constexpr size_t kMatrixAt = 31;              // in a transform's payload
constexpr size_t kMatrixFloats = 12;

// A transform payload of the plain kind: one that was seen to carry its 4x3 at kMatrixAt.
bool Plain(const uint8_t* payload, size_t size);
// The 4x3 of a plain transform payload. False for any other payload; `out` is then untouched.
bool TransformOf(const uint8_t* payload, size_t size, float out[kMatrixFloats]);
// Puts a 4x3 into a plain transform payload. False (and nothing written) for any other.
bool PutTransform(uint8_t* payload, size_t size, const float in[kMatrixFloats]);

// A game transform in memory is four rows of 16 bytes (three floats and a gap): three rows of the
// turn and the place. These go between that and a payload's twelve floats.
constexpr size_t kLinearSize = 64;
void FromLinear(const uint8_t linear[kLinearSize], float out[kMatrixFloats]);
// Writes the twelve floats only: the gaps keep what they held.
void ToLinear(const float in[kMatrixFloats], uint8_t linear[kLinearSize]);

constexpr int32_t kBeforeTheTake = -1;        // a state the object had when the take began

class Track {
 public:
  // The objects of `stream` that say something new in the take. With `still_too`, every object of
  // the stream that was alive at the start, changed or not.
  void Build(const replay_take::Take& take, uint32_t stream, bool still_too = false);
  void Clear();

  size_t objects() const { return objects_.size(); }
  size_t ticks() const { return ticks_; }                 // of the take it was built from
  size_t states() const { return states_.size(); }
  size_t bytes() const { return bytes_.size(); }
  double tick_seconds() const { return tick_seconds_; }   // between two ticks; 1/30 when the take's clock stood
  uint64_t id(size_t object) const { return objects_[object].id; }

  // The state object `object` has at `tick` (0 the take's first tick): the last it said at or
  // before it, or what it had when the take began. -1 when it was not there at that moment:
  // made later, or ended. The number names the state for PayloadOf and tells two states apart.
  int32_t StateAt(size_t object, uint32_t tick) const;
  const uint8_t* PayloadOf(int32_t state, uint32_t* size) const;

 private:
  struct StateRow {
    int32_t tick = 0;       // kBeforeTheTake, or the tick it was said in
    uint32_t at = 0;        // into bytes_
    uint32_t size = 0;
    bool gone = false;      // the object ended in this tick
  };
  struct ObjectRow {
    uint64_t id = 0;
    uint32_t first = 0;     // into states_
    uint32_t count = 0;
  };

  std::vector<ObjectRow> objects_;
  std::vector<StateRow> states_;
  std::vector<uint8_t> bytes_;
  size_t ticks_ = 0;
  double tick_seconds_ = 1.0 / 30.0;
};

// --- where a take is being played ---------------------------------------------------------------------

// The moment of a take that is shown, in ticks, moved by the clock on the wall. It stops at either
// end and says so; a rate below 0 plays backwards (every state is whole, so any moment can be shown
// after any other).
class Playhead {
 public:
  void Reset(size_t ticks, double tick_seconds);
  void Play(double rate) { rate_ = rate; playing_ = ticks_ > 0; }
  void Pause() { playing_ = false; }
  void Seek(double tick);
  // `seconds` of the wall's clock went by. True when the tick that is shown changed.
  bool Advance(double seconds);

  uint32_t tick() const { return static_cast<uint32_t>(at_); }
  double at() const { return at_; }
  double rate() const { return rate_; }
  bool playing() const { return playing_; }
  bool at_end() const { return ticks_ == 0 || at_ >= static_cast<double>(ticks_ - 1); }

 private:
  size_t ticks_ = 0;
  double tick_seconds_ = 1.0 / 30.0;
  double at_ = 0;
  double rate_ = 1;
  bool playing_ = false;
};

// --- finding a live object ----------------------------------------------------------------------------

// The game's map from a replay id to an object's handle is an open table of keys; this is where a
// key's search starts, before the table's mask (read from the game's own function, checked live
// against the map: tools/research/live/replay_inplace.py).
uint32_t IdSpread(uint64_t key);

// A stream keeps its objects' records in chunks that double in size: 16 in the first, 32 in the
// second. Where the record of a handle is.
struct RecordPlace {
  uint32_t chunk = 0;
  uint32_t index = 0;
};
RecordPlace RecordOf(uint32_t handle);

// --- what a stream's reader is handed ---------------------------------------------------------------

// One object and the state it is to take.
struct Say {
  uint64_t id = 0;
  const uint8_t* payload = nullptr;
  uint32_t size = 0;
};

// The maps of the game the reader looks ids up in, and the view the objects live in.
struct FeedMaps {
  uint64_t compartment_map = 0;   // qword 0
  uint64_t id_map = 0;            // qword 1: replay id -> handle + 2
  uint64_t any_stream = 0;        // every entry of the table of qword 11: only tested for null
  uint8_t view = 0;
};

constexpr size_t kFeedContextQwords = 12;
constexpr size_t kFeedStreams = 512;

// How many bytes BuildFeed writes for these.
size_t FeedSize(const Say* says, size_t count);
// Lays out, in `out` (FeedSize bytes, which will live at `address`), what a stream's Deserialize
// takes as its second argument, with one "say" command for each of `says`: the twelve qwords
// first, then the tables they point at and copies of the payloads. Returns the address the
// reader gives back when it has run every command: the end of the command list.
uint64_t BuildFeed(const Say* says, size_t count, const FeedMaps& maps, uint64_t address, uint8_t* out);

}  // namespace bf6d::replay_track
