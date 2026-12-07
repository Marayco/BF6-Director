#pragma once

// Which soldiers the director draws, and which one + takes for an actor.
//
// The director's actors are soldiers of the level that the director took into the film (the
// outliner lists only them). The level's other soldiers are the pool + takes from; the person's
// own soldier is never an actor.

#include <cstdint>
#include <vector>

#include "core/film.h"

namespace bf6d {

// The director's switches over the soldiers.
struct Cast {
  bool level_hidden = false;   // the level's soldiers that are not actors are not drawn
  bool own_hidden = true;      // the person's own soldier is not drawn: the director's default
};

enum class Role { Own, Level, Actor };

// Whether a soldier is drawn. An actor is drawn unless it was hidden on its row
// (`actor_hidden`); the person's own soldier follows own_hidden, and the level's other soldiers
// follow level_hidden.
bool WantDrawn(const Cast& cast, Role role, bool actor_hidden);

// What the director writes for one soldier that it wants drawn or not (`want`) and that is
// drawn now or not (`drawn`): nothing, draw it, or stop drawing it. It draws again only a soldier
// it hid itself (`hid`): one the game keeps out of the picture for its own reasons stays so.
enum class CastWrite { None, Draw, Hide };
CastWrite CastFor(bool want, bool drawn, bool hid);

// A soldier + may take: one of the level's, not the person's own and not an actor already.
struct Candidate {
  uint64_t id = 0;
  float position[3] = {0, 0, 0};   // its feet
};

// The soldier + takes: the one nearest the middle of the picture seen through `view` (by the
// angle between the view's axis and the soldier's chest, 1.2 m above its feet), among those in
// front of the camera and inside its field of view (`view.fov` up and down, `aspect` times as
// wide); of two within a degree of each other, the nearer. 0 when none is in the picture.
uint64_t SoldierInTheMiddle(const CameraView& view, float aspect, const std::vector<Candidate>& soldiers);

}  // namespace bf6d
