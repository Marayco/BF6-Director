#pragma once

// The mission's area, made wide while the director is at work.
//
// A campaign level fences the person in: server entities of the class ServerCombatAreaTriggerEntity
// (table 0x1485D8948; 22 in the Prologue) each point at a shape ([entity+0xA0], table 0x14881F650)
// whose corners are an array of 16-byte points at [shape+0x20] (x at +0, z at +8, the corner count
// in the four bytes before the array). The person's soldier outside the fence he was in fails the
// mission after about 6 s ("You left the mission bounds"), and with the director's interface hidden
// that fail screen is a black picture.
//
// Measured live 2026-12-14 (pid 3196): `ServerGame.IsDesertingAllowed` set changes nothing; with the
// barracks' eight corners moved 30 times as far from their middle the person stood in that actor's
// place for 45 s and the mission went on. The game reads the corners every time: nothing had to be
// told that they changed.
//
// So: every fence the person's soldier stands in is made wide (core/mission_area.h WidenFence), once.
// At unload it is put back when its corners still read as the director left them AND the person
// stands inside the level's own fence: a take in first person may have ended out where the wide
// fence let them walk, and the level's fence closing behind them would fail the mission six seconds
// after the director has gone. A fence left wide stays so until the level or a checkpoint comes anew;
// the director loaded next finds it wide and leaves it as found (core HoldsReach).

#include <cstdint>
#include <string>
#include <vector>

namespace bf6d::mission_area {

// Called once at start-up: nothing is read or written in another build.
void Init(bool supported_build);

// What a scan of memory found holding the area entity's table (plugin/stage.cpp Scan). Each is
// checked before it is taken for an entity.
void Found(const std::vector<uintptr_t>& hits);

// Makes wide the fences the person stands in now. Cheap when there is nothing to do: a few guarded
// reads for each area. Called a few times a second while the director flies.
void Hold();

// Puts back every fence that still reads as it was left and that the person stands inside as the
// level made it; the others stay wide. At unload.
void Release();

struct State {
  bool supported = false;
  size_t areas = 0;      // entities known from the last scan that still read as one
  size_t wide = 0;       // fences held wide now, and those found wide (a director before this one)
  size_t found = 0;      // of them: found wide, so not this director's to put back
  size_t put_back = 0;   // fences given back so far
  size_t left = 0;       // fences not given back: their corners were no longer the director's
  size_t kept = 0;       // fences not given back: the person stood outside the level's own, so it stays wide
  float reach = 0;       // metres about a fence's middle that are inside it once wide
  std::string note;      // the last thing that went wrong, or empty
};
State Get();

}  // namespace bf6d::mission_area
