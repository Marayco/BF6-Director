#pragma once

// The game's settings groups are registered by name in one map. This is the map's hash, so
// a group ("SimulationTime", "Input") can be looked up in the running game.

#include <cstdint>

namespace bf6d {

// h = 5381; for each character: h = (h * 33) ^ lowercase(c).
uint32_t SettingsNameHash(const char* name);

}  // namespace bf6d
