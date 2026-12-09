#pragma once

// The walking commands of the pipe (commands.cpp passes them on):
//   stage walk <soldier> walk|run <x> <y> <z> [<x> <y> <z> ...]   the game walks him there (walker.h)
//   stage walking <soldier>                                       what his path follower is at
//   stage halt <soldier>                                          the walk sent him ends
//   film walk list                                                the actors' walks, timed
//   film walk add <actor> <frame> walk|run|crouch <x> <y> <z> [...]       a walk of the film's (core/walk_plan.h)
//   film walk points <actor> <index> <x> <y> <z> [...]             its path anew
//   film walk gait <actor> <index> walk|run|crouch
//   film walk start <actor> <index> <frame>
//   film walk remove <actor> <index>
//   film walk at <actor> [frame]                                  where the plan has him

#include <string>
#include <vector>

namespace bf6d::walk_commands {

bool IsStageWalk(const std::string& verb);
std::string Stage(const std::vector<std::string>& t);
std::string Film(const std::vector<std::string>& t);

}  // namespace bf6d::walk_commands
