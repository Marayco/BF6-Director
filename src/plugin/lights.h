#pragma once

// The level's lights: lamps (ClientLightFixtureEntity: a ceiling tube, a lantern, a work light;
// they may fade) and the lights the engine draws by themselves (spot, sphere, rectangle and tube)
// that no lamp owns. They are found by walking their classes' instance lists and switched through
// each one's own event handler, on a thread of the game's (the game view's slot 28, which the game
// calls every frame), as the level's scripts switch them.
//
// The keeper holds the film's lights as their keys say (core/light_track.h): the director hands it
// the film's wishes; its own thread finds each light, remembers the level's state the first time it
// holds one, switches it when it is not as asked, and gives it back to the level's state when the
// film lets go. Nothing here waits on the editor or the flight.

#include <cstdint>
#include <string>
#include <vector>

#include "core/film.h"
#include "core/light_track.h"

namespace bf6d::lights {

struct Light {
  uintptr_t entity = 0;
  LightKind kind = LightKind::Lamp;
  float position[3] = {0, 0, 0};
  bool on = false;
  bool fades = false;   // a lamp with a fade of its own: switched softly, it fades
};

void Init(bool supported_build);

// Every light of the level now, lamps first. Lights a lamp owns are its; they are not listed.
std::vector<Light> List();
// The light of `kind` nearest `position`, within kFindReach metres.
inline constexpr float kFindReach = 0.25f;
bool Find(LightKind kind, const float position[3], Light* out);
// The light that is `entity`, read now; false when it is no light of the level (any more).
bool Read(uintptr_t entity, Light* out);

// The film's wishes, from the director (cheap: kept for the keeper's thread, which acts within a
// frame or two). `playing`: a lamp switched for the film fades as the level's own switches do; else
// it switches at once. Returns a serial for WaitKept.
uint64_t Keep(std::vector<LightWish> wishes, bool playing);
// Waits up to `ms` for the keeper to have acted on the wishes of `serial` (and the game to have run
// the switches): a video's frame is read only then.
bool WaitKept(uint64_t serial, int ms);
// Every light the keeper holds back to the level's state at once, waiting up to `ms` for it.
bool GiveBackAll(int ms);

// Switches one light now, outside the film (`light set`, for tests). `instant`: a lamp's Force switch.
bool Switch(uintptr_t entity, bool on, bool instant, std::string* error);

// What the keeper holds, by the film's light items.
struct Held {
  int item = 0;
  LightKind kind = LightKind::Lamp;
  float position[3] = {0, 0, 0};
  uintptr_t entity = 0;      // 0: not found in the level
  bool on = false;           // as the game has it now
  int wanted = kLightAsTheLevelHasIt;
  bool held = false;
  bool own = true;           // the level's state, given back when the film lets go
  int fights = 0;            // the level switched it back and the film switched it again
  bool shared = false;       // another light item of the film has the same light: it is that one's
};
struct State {
  bool supported = false;
  bool running = false;      // the keeper's thread
  bool playing = false;
  uint64_t serial = 0;       // wishes handed over
  uint64_t kept = 0;         // wishes acted on
  uint64_t switches = 0;     // switches the game ran
  uint64_t give_backs = 0;
  uint64_t batches = 0;      // calls into the game
  uint64_t failed = 0;       // calls that did not run (timed out, faulted)
  uint64_t lost = 0;         // switches dropped: the light left the level between look and call
  std::string error;         // why the last call failed
  std::vector<Held> held;
};
State Get();

// Gives every held light back to the level's state and stops the keeper's thread. Before the table
// probes are taken out: the switches run where the game view's probe runs them.
void Shutdown();

}  // namespace bf6d::lights
