#pragma once

// The mission held (core/mission_hold.h): the campaign's script stopped while the director works.
//
// The script is one beat flow owned by the level's ServerBeatDirectorEntity ([0x1498564A0], table
// 0x148713248, its root flow at +0x60). The game's update pass calls slot 1 of the part at
// director+0x50 (0x14214E9D0) each tick; that returns at once unless bit 3 of the flags byte at
// director+0x28 is set, and with it set goes on into 0x1421490A0: the root flow is made when there
// is none, the beats whose conditions hold are started (0x14213D490) and the running ones updated
// (0x14213D200). The director's start sets the bit, its takedown clears it without asking for it.
// So the bit cleared is the mission stopped: measured live 2026-12-15, a running beat's update went
// from 30 calls a second to none, and back with the bit set.
//
// A thread of the plugin looks at the game 100 times a second (a handful of reads) and writes that
// one bit by the rule in core/mission_hold.h: never before the flow started, never while the game
// loads a piece of the level ([0x149FC8058] not 0), and set again the moment the server has taken a
// request to load (its bytes +0xD9 "unloading" and +0xF1 "load pending", server = [[0x149875B30]
// +0xC8]): a level left with its flow held took the game down as the next one started. Nothing is
// written in another build, and a bare copy of the plugin does not look at all.

#include <cstdint>
#include <string>

namespace bf6d::mission_flow {

// Starts the thread. `level`: this copy works with the level (the campaign build, not a bare copy).
void Init(bool level);
// Whether the person wants the mission held (Settings, `flow hold|release`).
void SetWish(bool hold);
// The plugin leaves because the game is about to load another map (`unload map`): a held mission
// stays held at Shutdown, so it cannot fail in the seconds until the game is asked. The tool sets
// the bit again just before it asks: a level must not go while its flow is held.
void LeaveForAMap();
// Stops the thread and lets a held mission run again. At unload.
void Shutdown();

struct State {
  bool supported = false;
  bool wish = false;
  uint64_t director = 0;     // as last seen, 0 for none
  bool started = false;      // it has a root flow
  bool held = false;         // its flow is not run now
  uint32_t loading = 0;      // pieces of the level the game was loading at the last look
  bool leaving = false;      // the game had taken a request to load at the last look
  uint64_t beats = 0;        // beats the game lists as running
  uint64_t holds = 0;        // times this copy stopped the flow
  uint64_t lets = 0;         // times it let a held flow run
  uint64_t looks = 0;
  std::string note;          // the last thing that went wrong, or empty
};
State Get();

}  // namespace bf6d::mission_flow
