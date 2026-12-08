#include "core/film_carry.h"

namespace bf6d {

bool FilmWorthCarrying(const Film& film) {
  for (const Shot& shot : film.shots) {
    for (const Item& item : shot.items) {
      if (!item.keys.empty() || !item.clips.empty() || !item.walks.empty() || item.kind == ItemKind::Actor) return true;
    }
  }
  return false;
}

std::string CarriedFilmName(uint32_t pid) { return "carried-film-" + std::to_string(pid) + ".json"; }

bool CarryIsFresh(int64_t written, int64_t now) { return written > 0 && now >= written && now - written <= kCarryFreshSeconds; }

}  // namespace bf6d
