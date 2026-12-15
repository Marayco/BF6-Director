#pragma once

// Which of the campaign's maps the game is in now.
//
// The manager of the missions' sub-levels ([0x149875CA0]) holds the path of its current mission as
// a string at [+0x88] ("Game/GlacierSP/Levels/DSUB_SP_TankAssault/DSUB_SP_TankAssault"; empty with
// the campaign's root level up and no mission in it). Read live 2026-12-14. The director asks so
// that each map keeps its own film (core/map_load.h MapFileSuffix).

#include <string>

namespace bf6d::current_map {

// Called once at start-up: nothing is read in another build.
void Init(bool supported_build);

// The mission's number (core/map_load.h Missions), -1 when there is none or it cannot be read.
int Mission();

// The path as the game holds it, empty when it cannot be read: for `map` and the log.
std::string Path();

}  // namespace bf6d::current_map
