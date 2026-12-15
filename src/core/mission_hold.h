#pragma once

// The mission held: the campaign's script kept from going on while the director works.
//
// The script (cinematics, objectives, waves, what a trigger starts) is one beat flow that the game
// runs from one place, and only while one bit of its director's flags is set (plugin/mission_flow.h
// has the addresses). With the bit cleared nothing of the mission starts or goes on; the map, its
// soldiers and what the director makes are untouched. What was measured live 2026-12-15, and what
// the rule here is made of:
//
//   - A flow that never started leaves the level half set up: soldiers made afterwards stand frozen
//     where they were made. So a flow is only ever held once it has started.
//   - A flow held while the game still loaded a piece of the level took the game down seven seconds
//     later. So nothing is held while anything loads, a held flow is let run the moment something
//     does, and it is held again only once the level has been quiet for kHoldQuiet seconds.
//   - Held after the level stood, the game ran on: actors made, the person's soldier put down at
//     twelve places up to 240 m off.
//   - A level left with its flow held took the game down as the next level started, twice, at the
//     same place as the crash above. So a held flow is let run the moment the game has taken a
//     request to load (the server's "unloading" and "load pending" bytes), about a second before
//     the level goes; and `bf6d map` sets the bit itself just before it asks.

#include <cstdint>

namespace bf6d {

// The bit of the beat director's flags byte with which the game runs the flow.
inline constexpr uint8_t kFlowRuns = 0x08;

// Seconds a level must have loaded nothing before its flow is held.
inline constexpr double kHoldQuiet = 3.0;

// One look at the game.
struct FlowSample {
  double now = 0;          // seconds, from any start
  uint64_t director = 0;   // the beat director, 0 while there is none
  uint8_t flags = 0;       // its flags byte
  bool started = false;    // it has a root flow
  uint32_t loading = 0;    // pieces of the level the game is loading now
  bool leaving = false;    // the game has taken a request to load: this level is on its way out
};

enum class FlowAct { None, Hold, LetRun };

// Says from looks at the game when to clear the bit and when to set it again.
class MissionHold {
 public:
  // Whether the person wants the mission held.
  void Wish(bool hold) { wish_ = hold; }
  bool wish() const { return wish_; }

  // What to do now. The act is taken as done; one that was not is asked for again at the next look,
  // since each look goes by the flags it finds.
  FlowAct Feed(const FlowSample& sample);

  // The director whose flow this holds or held, 0 for none.
  uint64_t ours() const { return ours_; }

  // Whether the plugin, leaving, sets the bit again: for a flow it holds, so the game is left as it
  // was found. Not when it leaves for another map (`unload map`): the level is on its way out, and a
  // mission let run for the few seconds until the game is asked can fail (Night Raid's "Spotted",
  // 2026-12-15), after which the game takes no request to load.
  bool LetsRunAtLeave(const FlowSample& sample, bool for_a_map) const;

 private:
  bool wish_ = false;
  uint64_t seen_ = 0;        // the director of the last look
  uint64_t ours_ = 0;
  double quiet_since_ = -1;  // when this director's level was first seen to load nothing; < 0: it loads
};

// The flags byte with the flow held, and with it running.
constexpr uint8_t FlagsHeld(uint8_t flags) { return static_cast<uint8_t>(flags & ~kFlowRuns); }
constexpr uint8_t FlagsRunning(uint8_t flags) { return static_cast<uint8_t>(flags | kFlowRuns); }

}  // namespace bf6d
