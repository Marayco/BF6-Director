#pragma once

// A film kept across a swap of the plugin in the same game (a new build loaded, the old one let
// go): the plugin that goes writes the film it holds in Documents\BF6 Director (not among the
// films: it is no film of the person's), named after the game's process, and the one that comes
// opens it if it is fresh. Nothing here touches a file; plugin/director.cpp does.

#include <cstdint>
#include <string>

#include "core/film.h"

namespace bf6d {

// A film with anything in it: a key, a clip, a walk or an actor. An empty one is not carried.
bool FilmWorthCarrying(const Film& film);

// The file's name for the game's process `pid` ("carried-film-1234.json"): another game, or the stand-in
// the tests run, never opens this one's.
std::string CarriedFilmName(uint32_t pid);

// Seconds a carried film stays fresh: a swap takes a few; a film written when the game was left and
// found the next time it is started is not opened.
inline constexpr int64_t kCarryFreshSeconds = 15 * 60;
bool CarryIsFresh(int64_t written, int64_t now);

}  // namespace bf6d
