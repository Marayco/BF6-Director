#pragma once

// The lights' commands of the pipe (commands.cpp passes them on):
//   light list [metres] [most]          the level's lights, nearest the camera first, and the time the walk took
//   light read <entity>                 one of them, read now
//   light set <entity> on|off [soft]    switches one now, outside the film (soft: a lamp fades as the level's do)
//   light state                         the keeper (plugin/lights.h): what it holds, its counts
//   film light list                     the film's lights, their keys, and how the keeper has them
//   film light add <entity>             one of the level's lights taken into the film
//   film light key <item> on|off [frame]  keyed at the frame (the playhead without one)
//   film light use <item> on|off        whether the film switches it, or leaves it to the level
//   film light remove <item>

#include <string>
#include <vector>

namespace bf6d::light_commands {

std::string Light(const std::vector<std::string>& t);
std::string Film(const std::vector<std::string>& t);

}  // namespace bf6d::light_commands
