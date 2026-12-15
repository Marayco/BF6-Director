#pragma once

// Sandbox: what keeps the campaign's mission from interrupting the director.
//
// Two things end a session without the person meaning to: leaving the mission's fence (the mission
// fails after six seconds; plugin/mission_area.h makes the fence wide, but only knows the level's
// fences from a scan of memory) and the death of the person's own soldier. The rules for both are
// here; plugin/sandbox.cpp reads the game and acts.

#include <cstddef>

namespace bf6d {

// Seconds between two scans of the level for its fences while none is known, doubled after each
// scan that found none (a menu or a loading screen has none) up to kFenceScanSlowest.
inline constexpr double kFenceScanEvery = 20.0;
inline constexpr double kFenceScanSlowest = 300.0;

// Whether to ask for a scan now: no fence is known, and the time since the last ask (`since_asked`,
// negative when never asked) has reached the wait that `asked_in_vain` earlier scans leave.
bool FenceScanDue(size_t areas_known, double since_asked, int asked_in_vain);

// Whether to ask the stage to read the level again because the person's soldier has no server half
// it knows (a death or a checkpoint gave him a new one): at most every kOwnScanEvery seconds.
inline constexpr double kOwnScanEvery = 60.0;
bool OwnSoldierScanDue(double since_asked);

// The health the person's soldier is kept at while the director works. The game takes a hit off
// whatever the health is and does not hold it to its full measure (live 2026-12-14: 5000 written
// stayed 5000; a 12 m fall took 75 off it, one of 35 m took 1002, where 100 would have been his
// death). So he is kept far above any hit, and a hit is made good at the next look.
inline constexpr float kHealthReserve = 1.0e6f;

// The health to write, or a negative number for none: the reserve when he is alive and below it.
// Never a dead one (the game's own death is running) or numbers that do not read as a health and
// its full measure.
float HealthToGive(float health, float whole);

// The health to leave him with when the director goes, or a negative number for none: his full
// measure when he holds more than that.
float HealthToLeave(float health, float whole);

}  // namespace bf6d