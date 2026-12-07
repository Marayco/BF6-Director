#pragma once

// Which soldiers the director draws, and which one + takes for an actor.
//
// The director's actors are soldiers of the level that the director took into the film (the
// outliner lists only them). The level's other soldiers are the pool + takes from; the person's
// own soldier is never an actor.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/film.h"

namespace bf6d {

// The director's switches over the soldiers.
struct Cast {
  bool level_hidden = true;    // the level's soldiers that are not actors are not drawn: the director's default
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

// The picture seen through `view` (`view.fov` up and down, `aspect` times as wide, its roll
// included) as the editor's monitor shows it: (u, v) from its top left corner, 0 to 1 across and
// down. Where a point of the world shows in it; false when the point is not in front of the camera.
bool PictureOf(const CameraView& view, float aspect, const float world[3], float* u, float* v);

// The point of the level plane `height` metres up that shows at (u, v) in the picture: where a
// click there puts an actor's feet. False when the line from the camera through (u, v) does not
// meet the plane in front of it, or meets it farther than `farthest` metres away (near the
// horizon a pixel spans kilometres).
bool GroundAt(const CameraView& view, float aspect, float u, float v, float height, float farthest, float out[3]);

// The floor an actor stands on is the first thing met going straight down from this far over his
// mark: high enough to find the floor when the mark lies a little under it or a step rises, low
// enough not to take a table or a truck bed over a crouching soldier for it (measured live
// 2026-12-07: of the Prologue's 35 soldiers, 32 stood within 4 mm of the floor the game's ray cast
// gave; one sat 1.3 m under something).
constexpr float kFloorReach = 0.6f;
constexpr float kFloorDepth = 60.0f;   // and this far under it

// The line of sight through (u, v) of the picture: from the camera's place (`origin`) along
// `direction`, a unit vector. The game's ray cast follows it to what the pointer is on.
void RayThrough(const CameraView& view, float aspect, float u, float v, float origin[3], float direction[3]);

// A circle lying level around `centre`, `radius` metres, as `count` points of the picture ((u, v)
// pairs in `uv`, 2 * count floats): the ring under an actor, as the camera sees it, roll and all.
// False when a point of it is not in front of the camera.
bool RingInPicture(const CameraView& view, float aspect, const float centre[3], float radius, int count, float* uv);

// The outline of a soldier standing at `feet`, flat towards the camera: where a new actor will be.
struct Figure {
  std::vector<float> body;      // (u, v) pairs, a closed outline from his feet to his shoulders
  float head[2] = {0, 0};       // the middle of his head
  float head_radius = 0;        // in picture heights
};
bool FigureInPicture(const CameraView& view, float aspect, const float feet[3], Figure* out);

// The soldier a click at (u, v) is on: of those whose figure (a soldier's width, from the feet to
// his height) covers the point in the picture, or comes within `reach` of it (a share of the
// picture's height), the nearest to the camera. 0 when the click is on none.
uint64_t SoldierAt(const CameraView& view, float aspect, float u, float v, const std::vector<Candidate>& soldiers,
                   float reach);

// Whether a cue of the level (a motion machine state, by its name) keeps its soldier where he
// stands. Those that warp him to a post of their own, or to the map's origin, do not.
bool CueStaysInPlace(std::string_view name);

// An actor's facing. A heading is in radians about the vertical axis, as actors::Actor::heading and
// the free camera count it: a soldier at heading h looks along (-sin h, 0, -cos h).
// The game keeps a soldier's facing as a turn about the vertical axis in his motion machine's
// stored transform (x, y, z, w); HeadingRotation gives that turn for a heading, and
// HeadingOfRotation reads one back (q and -q alike).
void HeadingRotation(float heading, float q[4]);
float HeadingOfRotation(const float q[4]);
// The heading that faces `to` from `from` (the heights are ignored).
float FacingToward(const float from[3], const float to[3]);
// How far apart two headings are, the short way round: 0 to pi.
float HeadingApart(float a, float b);

// A kept soldier the level keeps taking back: some levels hold a soldier in a looping state of
// their own that snaps him to a post and undoes his turns (measured live 2026-12-07, Soldier 21
// of the Prologue: back to his post 4.7 m away every 1.3 s). One in-place cue replaces that state.
struct Tug {
  std::vector<double> put_backs;   // seconds when the keeper put him back after he strayed
  int failed_turns = 0;            // turns the game undid, in a row
  double released_at = -1e9;       // seconds of the last release
};
// Three put-backs within 8 s, or two undone turns in a row; never twice within 20 s.
bool ShouldRelease(const Tug& tug, double now);
// The cues to try for a release, best first: flinches from the front, then other flinches, then
// the rest (a cue plays only on the kind of motion machine it was made for).
std::vector<size_t> ReleaseCues(const std::vector<std::string>& names);

// A soldier of the director's own is made by one of the level's spawners, run once more
// (plugin/stage.h Spawn). `kind` is what the spawner makes (the kit it gives its soldier);
// `ready` says it can take a request now.
struct SpawnerChoice {
  uint64_t id = 0;
  uint64_t kind = 0;
  bool ready = false;
};
// The spawner a new soldier comes from: `preferred` (the one used before) while it is ready; else
// the first ready one of the kind most of the level's spawners are (the ordinary soldier, not a
// squad mate with a part of his own); else any ready one. 0 when none is ready.
uint64_t DefaultSpawner(const std::vector<SpawnerChoice>& spawners, uint64_t preferred);
// The spawner a soldier of one `kind` comes from: `preferred` while it is ready and of that kind,
// else the first ready one of the kind. 0 when none is.
uint64_t SpawnerOfKind(const std::vector<SpawnerChoice>& spawners, uint64_t kind, uint64_t preferred);

// What a kind of soldier is called: the name of the kit its spawner gives him, without the
// engine's marks ("Game/.../PDAISC_Enemy_Assault_SP_Build_Random" is "Enemy Assault"). "Soldier"
// when the path names nothing.
std::string KitLabel(std::string_view path);

}  // namespace bf6d
