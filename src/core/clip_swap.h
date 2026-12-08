#pragma once

// Any clip played on an actor through a cue of the level's: the actor plays a cue as before, its
// "host", and the clip chosen in the browser is written into the host's clip player part in place
// of the cue's own clip.
//
// The part (table 0x1488B9EE0) keeps the clip at +0x28 and the cue's clock at +0x70 (length),
// +0x74 (start) and +0x78 (loop) (core/performance.h CueClock). The engine reads +0x28 afresh on
// every evaluation and keeps nothing of the clip before (decompiled, 0x143CE3260, 0x143CE0AD0), and
// the client resolves the same state the server plays, so a swap shows at the next evaluation.
//
// The part is the level's, so what the level gave it is written down at the first swap and put back
// when no actor plays it any more. Around every change of the clip the clock is parked first: no
// loop, start 0, length 0 is the moment 0 of any clip, so the evaluator never sees a moment past the
// end of the clip it plays nor fmod(t, 0) (a NaN) while the clip and the clock change one by one.

#include <cstdint>
#include <map>
#include <vector>

#include "core/performance.h"

namespace bf6d {

// One write into a clip player part.
struct PartWrite {
  enum class Field { Loop, Offset, Length, Clip };
  Field field = Field::Loop;
  int64_t value = 0;     // the loop byte, an int of 60ths, or the clip's address
  uint64_t expect = 0;   // Clip: the clip that must be there (a compare-exchange); else unused
};

// The writes that park the clock, put `to` where `from` is, and set `clock`, in that order; the clock
// as stage.cpp WriteClock writes one (a clock that holds takes its loop off first, one that loops puts
// it on last, the length before the start). None for a clock of no length or a clip that is 0.
std::vector<PartWrite> SwapWrites(uint64_t from, uint64_t to, const CueClock& clock);

// What the stage has swapped, part by part: the level's own clip and clock of each, from the first
// swap, and the clip it plays now. Not thread-safe: the stage holds its clock lock around it.
class SwapLedger {
 public:
  struct Swap {
    uint64_t own_clip = 0;   // the level's
    CueClock own_clock;      // the level's
    uint64_t clip = 0;       // the one swapped in
    uint64_t key = 0;        // its key in the engine's table of assets (core/clip_table.h)
  };
  // The writes that make `part` play `clip` (its table key `key`) under `then`. `now_clip` is what
  // the part plays now and `level_clock` the level's own clock of it (used at its first swap). False,
  // with nothing to write, when the part plays neither its own clip nor the one swapped in (a level
  // made it anew, or another has changed it) or the writes would be none. Recorded only by Done.
  bool Plan(uint64_t part, uint64_t now_clip, const CueClock& level_clock, uint64_t clip, uint64_t key, const CueClock& then,
            std::vector<PartWrite>* writes);
  // The plan for `part` was carried out.
  void Done(uint64_t part);
  // The writes that give a swapped part its own clip and clock back. False when it was never swapped,
  // or plays another clip than the one swapped in.
  bool PlanPutBack(uint64_t part, uint64_t now_clip, std::vector<PartWrite>* writes) const;
  // The part is the level's again (put back, or made anew by a level that came since).
  void Forget(uint64_t part);
  const Swap* Find(uint64_t part) const;
  std::vector<uint64_t> Parts() const;

 private:
  std::map<uint64_t, Swap> swaps_;
  std::map<uint64_t, Swap> planned_;
};

// A host for an actor's clip: one of the level's cues his motion machine takes that has a single
// clip player part and stays in place.
struct HostChoice {
  bool usable = true;        // it can host a clip now
  bool mine = false;         // he is at it
  int others = 0;            // other soldiers of the film's at it: they would play the clip too
  bool level_plays = false;  // a soldier of the level plays it now: he would play the clip too
};
// The host he is at, while nobody else of the film's is at it; else the first that nobody plays; else
// the first only the level plays. Never one another of the film's is at, his own included: that one
// would play his clip too. -1 when there is none.
int ChooseHost(const std::vector<HostChoice>& hosts);

}  // namespace bf6d
