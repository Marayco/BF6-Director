#include "core/film_carry.h"

#include <string>

#include "check.h"

using namespace bf6d;

namespace {

// Regression (2026-12-08): every swap of a new build into the game emptied the person's film. The film
// is carried across a swap when there is anything in it, for that game only, and only while fresh.
void AFilmWithAnythingInItIsCarried() {
  Film film;
  film.shots.emplace_back();
  Item camera;
  camera.id = 1;
  camera.kind = ItemKind::Camera;
  film.shots[0].items.push_back(camera);
  CHECK(!FilmWorthCarrying(film));   // a camera without keys: nothing to keep
  film.shots[0].items[0].keys = {0};
  CHECK(FilmWorthCarrying(film));
  film.shots[0].items[0].keys.clear();
  Item actor;
  actor.id = 2;
  actor.kind = ItemKind::Actor;
  film.shots[0].items.push_back(actor);
  CHECK(FilmWorthCarrying(film));
  CHECK(!FilmWorthCarrying(Film{}));
}

void ItIsTheGamesOwnAndOnlyWhileFresh() {
  CHECK(CarriedFilmName(1234) == "carried-film-1234.json");
  CHECK(CarriedFilmName(1234) != CarriedFilmName(4321));
  CHECK(CarriedFilmName(1234).find(".bf6film") == std::string::npos);   // never among the person's films
  CHECK(CarryIsFresh(1000, 1000));
  CHECK(CarryIsFresh(1000, 1000 + kCarryFreshSeconds));
  CHECK(!CarryIsFresh(1000, 1001 + kCarryFreshSeconds));
  CHECK(!CarryIsFresh(1000, 999));   // written after now: a clock that went back
  CHECK(!CarryIsFresh(0, 10));
}

}  // namespace

int main() {
  AFilmWithAnythingInItIsCarried();
  ItIsTheGamesOwnAndOnlyWhileFresh();
  return test::Finish("film_carry_tests");
}
