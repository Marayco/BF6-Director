#pragma once

// A film kept across a swap of the plugin in the same game (a new build loaded, the old one let
// go): the plugin that goes writes the film it holds in Documents\BF6 Director (not among the
// films: it is no film of the person's), named after the game's process, and the one that comes
// opens it if it is fresh. Nothing here touches a file; plugin/director.cpp does.

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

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

// Which soldier of the game each actor had: the film names none for one of the level's own soldiers
// (Item::kit empty), and the game keeps its soldiers across a swap, so the next plugin gives them back.
struct CarriedLease {
  int item = 0;
  uint64_t soldier = 0;
  // For a soldier the director made (0 and empty for one of the level's): his server half, the spawner
  // that built him, and the kind and kit he was made of, so that the next plugin knows him as its own
  // and the one that goes leaves him standing (regression, 2026-12-08: it took them away as it left).
  uint64_t server = 0;
  uint64_t spawner = 0;
  uint64_t kind = 0;
  std::string kit;
  bool Made() const { return server != 0 && spawner != 0; }
};

// The file: "written <seconds>", then "leases <item>=0x<soldier> ..." when there are any, then a line
// "made <item> 0x<server> 0x<spawner> 0x<kind> <kit>" for each soldier the director made, then the
// film's own text.
std::string CarryText(int64_t written, const std::vector<CarriedLease>& leases, std::string_view film_text);
// False when `text` is no such file. A lease that cannot be read is passed over.
bool ReadCarryText(std::string_view text, int64_t* written, std::vector<CarriedLease>* leases, std::string_view* film_text);

// Whether a kept film found now becomes the film. Always when the film in hand is empty; and when the
// film in hand is one kept earlier (`taken` its written time, 0 when none was) that nobody has changed
// since, a film kept as late or later replaces it (regression, 2026-12-08: two swaps close together, the
// new copy opened the file the swap before had left, then passed over the one written as the old copy
// left).
bool TakeCarry(bool film_empty, int64_t taken, bool untouched, int64_t written);

// Gives each lease by `give` (true: the actor has his soldier now) and returns those it could not
// give, to be tried again: right after a swap the new copy may not see the level's soldiers yet
// (regression, 2026-12-08: "0 of 1 actors with their soldiers" a second after a swap, the soldier
// there all along).
std::vector<CarriedLease> GiveLeases(const std::vector<CarriedLease>& leases, const std::function<bool(const CarriedLease&)>& give);

}  // namespace bf6d
