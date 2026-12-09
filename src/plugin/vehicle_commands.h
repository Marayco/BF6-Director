#pragma once

// The vehicles' commands of the pipe (commands.cpp passes them on):
//   vehicle kinds [words]                    the game's kinds of vehicle (core/vehicle_kinds.h), those the words
//                                            name first when given
//   vehicle state                            the keeper (plugin/vehicles.h): what it holds, its counts
//   film vehicle list                        the film's vehicles and how the keeper has them
//   film vehicle add <kind> x y z [deg]      a vehicle of that kind with its middle over the ground at x y z
//   film vehicle add <kind> here [metres] [deg]   on the ground that far ahead of the camera (12 m), side on
//   film vehicle move <item> x y z [deg]
//   film vehicle turn <item> <deg>
//   film vehicle version <item> <kind>      another version (or kind): the game makes it in its place
//   film vehicle show <item> on|off
//   film vehicle remove <item>
// <kind> is a path, a key (0x...), or words of its title and version apart at ':' ("abrams:team").

#include <string>
#include <vector>

namespace bf6d::vehicle_commands {

std::string Vehicle(const std::vector<std::string>& t);
std::string Film(const std::vector<std::string>& t);

}  // namespace bf6d::vehicle_commands
