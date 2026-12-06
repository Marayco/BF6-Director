#pragma once

// The game's settings groups, found by name in the running game.
//
// The game registers each group ("SimulationTime", "PostProcess", "UI") with one manager,
// in a map from name to the group's instance. Fields sit at fixed offsets in an instance
// (see build/live/settings-level-full.txt for one level's).

#include <cstdint>

namespace bf6d::settings {

// The instance of a settings group in the supported build, or 0. The map is read without
// the game's lock: every read is contained, and a group that is not found is simply not there.
uintptr_t Find(const char* name);

}  // namespace bf6d::settings
