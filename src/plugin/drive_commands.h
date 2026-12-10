#pragma once

// The commands of a film vehicle's drives (core/drive.h, core/drive_plan.h; commands.cpp and
// vehicle_commands.cpp pass them on):
//   film drive list <item>                                  its drives, timed, and how its kind goes
//   film drive add <item> <frame> <x> <y> <z> [...]         a drive from that frame through the points
//   film drive points <item> <n> <x> <y> <z> [...]          its way anew
//   film drive speed <item> <n> <m/s|0>                     0: its kind's own
//   film drive seconds <item> <n> <s>                       the speed that makes it last that long
//   film drive start <item> <n> <frame>
//   film drive curve <item> <n> <0 to 1>
//   film drive rolling <item> <n> start|end on|off          already at speed as it begins, still as it ends
//   film drive lift <item> <n> <metres>                     a flight's points higher (lower below 0)
//   film drive remove <item> <n>
//   film drive at <item> <frame>                            where the film's tracks have it then
//   film drive clashes                                      who holds short of whom, and actors in a way
//   film drive take <item> <frame> <file of [[seconds, x, y, z, heading], ...]>   a drive taken by hand
//   vehicle drive state                                     the ground read, the clock, each vehicle held
//   vehicle drive tilt on|off                               vehicles lean on their drives, or stay upright
//   vehicle drive glide on|off                              the 4 ms glide, or the keeper's passes alone
//   vehicle drive reread                                    every path's ground read again

#include <string>
#include <vector>

namespace bf6d::drive_commands {

std::string Film(const std::vector<std::string>& t);
std::string Vehicle(const std::vector<std::string>& t);

}  // namespace bf6d::drive_commands
