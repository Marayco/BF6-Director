#pragma once

// Where the game draws a vehicle of the film's: the film's pose, handed to the game in its own call.
//
// The keeper places a vehicle's server copy, and the game draws its client copy, which follows the
// server's in the world's time. While the timeline is scrubbed, or stands with the world held, the
// drawn vehicle is metres behind the pose the film has for it (measured 2026-12-14: 8.2 m for a
// standing helicopter), and behind the box the editor draws around it. The game sets what it draws
// through its transform stream once a tick (plugin/scene_take.h); a pin gives that call the film's
// pose in the place of the client copy's, so the picture has the vehicle where the film puts it,
// tick for tick, whatever the client copy is doing.
//
// This part is the arithmetic and the table of pins, apart from the game: plugin/drawn_pins.h hands
// them to the game's call.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace bf6d {

// A transform as the stream takes it: four rows of 16 bytes (right, up, forward, place), three
// floats each and a fourth the game keeps for itself.
inline constexpr size_t kDrawnRowsSize = 64;

struct DrawnPose {
  float position[3] = {0, 0, 0};
  float turn[4] = {0, 0, 0, 1};   // x y z w, as the keeper holds a vehicle
};

// The rows for `pose`: the turn's three axes and the place, each row's fourth float as the game gave
// it in `game_rows`.
void RowsOfPose(const DrawnPose& pose, const uint8_t* game_rows, uint8_t* out);
// The largest difference between the nine floats of two transforms' axes (0 for the same turn).
float RowsTurnApart(const uint8_t* a, const uint8_t* b);
// Metres between two transforms' places.
float RowsPlaceApart(const uint8_t* a, const uint8_t* b);

// The pins: a pose for each drawn object (by its handle in the stream) that has one. One thread
// writes (the vehicles' keeper), the game's threads read in the middle of their calls and never
// wait: a pose is read whole or read again.
class PinTable {
 public:
  static constexpr int kMost = 64;
  static constexpr uint32_t kNoHandle = 0xFFFFFFFFu;

  // The pose of `handle` from now on. False when the table is full.
  bool Put(uint32_t handle, const DrawnPose& pose);
  // Every pin whose handle is not among these goes.
  void Keep(const std::vector<uint32_t>& handles);
  void Clear() { Keep({}); }
  // The pin of handle goes, if it has one.
  void Drop(uint32_t handle);
  // The pose pinned for `handle`. False when it has none.
  bool Get(uint32_t handle, DrawnPose* out) const;
  int count() const { return count_.load(std::memory_order_acquire); }

 private:
  struct Slot {
    std::atomic<uint32_t> handle{kNoHandle};
    std::atomic<uint32_t> sequence{0};     // odd while its pose is being written
    std::atomic<uint32_t> bits[7] = {};    // the pose's seven floats
  };
  Slot slots_[kMost];
  std::atomic<int> count_{0};
};

// Which drawn object a vehicle's pin goes on. A vehicle that is made anew gets another object, and for
// a moment its client copy may still name the one of the vehicle before it, whose handle the game
// gives to something else (found live 2026-12-14: pins stayed on two such handles for 1.7 s and the
// game stopped on a check of its own). So: never while the vehicle is young, never for another making
// of it, and only once two looks in a row name the same object.
inline constexpr double kPinAfterMade = 2.5;   // seconds since it was made

struct PinChoice {
  double made = 0;                          // the making (its time) the looks are of
  uint32_t seen = PinTable::kNoHandle;      // what the last look named
  uint32_t handle = PinTable::kNoHandle;    // what is pinned
  // One look: the vehicle made at `made_at` is `age` seconds old and its client copy names `named`
  // (kNoHandle: none). The handle to pin from now on, or kNoHandle.
  uint32_t Look(double made_at, double age, uint32_t named);
  void Forget() { *this = PinChoice{}; }
};

}  // namespace bf6d