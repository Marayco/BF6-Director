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

// A film with anything in it: a key, a clip, a walk, a drive, an actor or a vehicle. An empty one is not
// carried.
bool FilmWorthCarrying(const Film& film);

// The file's name for the game's process `pid` ("carried-film-1234.json"): another game, or the stand-in
// the tests run, never opens this one's. `map` is the map's own part of the name (core/map_load.h
// MapFileSuffix, "-tankassault"; empty for the Prologue): a film is carried within one map only.
std::string CarriedFilmName(uint32_t pid, std::string_view map = {});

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

// A swap loads the new plugin before the old one leaves, and the old one writes its film only as it
// leaves: with `load` and `unload` as two steps, that is often a minute or more later. The plugin that
// came looks for a film kept for it twice a second for as long as it lives (a look is one check that a
// file is there), and the actors of a film it took wait for the soldiers they had for
// kLeaseWaitSeconds from the take, in that film only. Regression, 2026-12-09 (the rm24 -> rm25 swap
// that left no actors and no walk): both were counted from the plugin's own start, two minutes and
// 15 s, so a film written later was never opened, and one written after 15 s lost its soldiers at once.
inline constexpr double kCarryLookSeconds = 0.5;
inline constexpr double kLeaseWaitSeconds = 15.0;
class CarryWatch {
 public:
  void Came(double now) { looked_ = now; }
  // Whether to look now; true counts as a look.
  bool Look(double now);
  // A kept film was opened at `now` as the document `serial`.
  void Taken(double now, uint64_t serial) {
    taken_at_ = now;
    serial_ = serial;
    taken_ = true;
  }
  // Whether the carried actors still wait for their soldiers in the document `serial`: not in another
  // film opened since (its actors may have the same numbers).
  bool LeasesWait(double now, uint64_t serial) const {
    return taken_ && serial == serial_ && now - taken_at_ <= kLeaseWaitSeconds;
  }

 private:
  double looked_ = 0, taken_at_ = 0;
  uint64_t serial_ = 0;
  bool taken_ = false;
};

// A film kept on disk while one works, for after a crash (regression, 2026-12-08: the game crashed and
// the person's film was lost; it lived only in the plugin). The game's plugin writes it a moment after
// each change, in Documents\BF6 Director (not among the films); the plugin that comes into the next
// game opens it when the game that wrote it is gone. A swap is the carry's (above), not this.
inline constexpr std::string_view kKeptFilmName = "kept-film.json";
// Each map keeps its own: the name with the map's part in it ("kept-film-tankassault.json"; the
// Prologue's, with an empty part, is kKeptFilmName).
std::string KeptFilmName(std::string_view map);
// The game a film is kept as when its director leaves for another map (`unload map`): nobody's, so
// the director that comes into that map again opens it, in the very game that wrote it too. (A swap
// within a map is the carry's; there the kept film stays this game's and is not opened.)
inline constexpr uint32_t kKeptByNobody = 0;
// A day: a game that crashed in the evening and is started the next morning brings the film back.
inline constexpr int64_t kKeptFreshSeconds = 24 * 60 * 60;
// Seconds between a change and its writing: a drag that changes the film every frame is written
// every few seconds, and a crash loses at most that.
inline constexpr double kKeepEverySeconds = 2.0;

// "written <seconds>", "game <pid>", then the film's own text.
std::string KeptText(int64_t written, uint32_t game, std::string_view film_text);
// False when `text` is no such file.
bool ReadKeptText(std::string_view text, int64_t* written, uint32_t* game, std::string_view* film_text);

struct KeptFilmFound {
  bool film_empty = false;       // the film in hand has nothing in it (and no swap carried one)
  uint32_t writer = 0;           // the game that wrote the kept film
  uint32_t self = 0;             // this game
  bool writer_running = false;   // that game still runs
  int64_t written = 0, now = 0;
  bool worth = false;            // the kept film has anything in it
};
// Whether the kept film becomes the film.
bool OpenKeptFilm(const KeptFilmFound& found);

// Whether the film is written now: it changed since it was last written (or since this plugin came,
// so a plugin just come in does not write its empty film over the kept one), and the last write was
// at least kKeepEverySeconds ago.
bool KeepFilmNow(bool changed, double seconds_since_write);

}  // namespace bf6d
