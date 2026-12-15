#pragma once

// The weapons' commands of the pipe (commands.cpp passes them on; plugin/weapons.h):
//   weapon list [all] [words]        the weapons the game has loaded: the plain ones, or with `all` every
//                                    build; those the words name when given
//   weapon state                     the keeper: wishes, what was handed over, the last thing that went wrong
//   weapon of <soldier>              what a soldier carries (his abilities; `weapon` marks the weapons)
//   weapon give <soldier> <words>    hands him a weapon: it takes the place of what he had of its kind
//   weapon take <soldier> <words>    takes one of his weapons from him
//   weapon pass <seconds>            a still world lets that much of its own time go by (up to 5 s): a weapon
//                                    handed over in a world that stands shows only once some has
// <soldier> is a client soldier's id (actor soldiers); <words> a path or words of the weapon's name
// ("m250", "hk433 m320he").

#include <string>
#include <vector>

namespace bf6d::weapon_commands {

std::string Weapon(const std::vector<std::string>& t);

}  // namespace bf6d::weapon_commands