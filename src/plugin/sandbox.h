#pragma once

// Sandbox: the mission does not interrupt the director (core/sandbox.h).
//
//   - The level is read for its fences until one is known, so the fence the person stands in is held
//     wide from the start (plugin/mission_area.h), with or without an actor in the film, and during a
//     take in first person as while flying.
//   - The person's own soldier cannot be killed by a hit: the float at +0x40 of the health component
//     at [server soldier + 0x100] (table 0x148613EF8) is his health, +0x44 its full measure. Live
//     2026-12-14: the game takes a hit off whatever stands there and does not hold it to the full
//     measure, so the director keeps it at core kHealthReserve and gives his full measure back when
//     it goes. (`LicenseeGame.IsGodMode`, +0x5C, changes nothing: a 12 m fall took 75 with it set.)
//
// Tick is called a few times a second while the director flies or records. Nothing is written in
// another build.

#include <cstdint>
#include <string>

namespace bf6d::sandbox {

void Init(bool supported_build);
void Tick();
// The health net, on by default. Off gives the person's soldier his full measure back.
void SetHealthNet(bool on);
// Gives the person's soldier his full measure back. At unload.
void Release();

struct State {
  bool supported = false;
  bool health_net = true;
  uint64_t scans = 0;        // readings of the level asked of the stage: for its fences, or for a lost soldier
  size_t areas = 0;          // fences known now
  uint64_t given = 0;        // times the reserve was written
  uint64_t hits = 0;         // of them: after a hit (he had held the reserve before)
  float taken = 0;           // health those hits took in all
  float health = -1;         // as last read; -1 before the first reading
  float whole = -1;
  uint64_t soldier = 0;      // the person's server soldier, as last found
  std::string note;          // why the soldier could not be read, or empty
};
State Get();

}  // namespace bf6d::sandbox