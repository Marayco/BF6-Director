#pragma once

// Lights on the film's timeline. A light of the film is one of the level's lights, switched on and
// off at its keys. This says what the film asks of it at a time, and by which rules the host's
// keeper switches the level's light and gives it back. Nothing here touches the game
// (plugin/lights.cpp does).

#include <cstdint>
#include <string_view>
#include <vector>

#include "core/film.h"

namespace bf6d {

// What the film asks of a light where it asks nothing: the level has it as it will.
inline constexpr int kLightAsTheLevelHasIt = -1;

// 1 on, 0 off, as the light's last key at or before `frame` says; kLightAsTheLevelHasIt before its
// first key, for a light without keys, and for anything that is no light. A key whose switch was
// lost reads as on.
int LightAt(const Item& item, int frame);

// Names for files and commands ("lamp", "spot", "sphere", "panel", "tube") and titles for the editor.
const char* LightKindName(LightKind kind);
// False, and `*kind` as it was, for a name that is none of them.
bool LightKindFromName(std::string_view name, LightKind* kind);
const char* LightKindTitle(LightKind kind);

// The film switches a held light again, when the level has switched it back by itself, no more often
// than this.
inline constexpr double kLightFightSeconds = 0.25;

// The keeper's memory of one light.
struct LightHeld {
  bool held = false;                     // the film asks something of it, and it has not been given back
  bool own = true;                       // on when the film first held it: the level's, to give back
  int wanted = kLightAsTheLevelHasIt;    // what the film asked when it was last switched
  double sent_at = -1e9;                 // when it was last switched, seconds of the keeper's clock
  int fights = 0;                        // times the level switched it back and the film switched it again
};

enum class LightAct {
  None,      // nothing to do
  Switch,    // switch the light to `on`
  GiveBack,  // switch it to `on`, the level's own state, and let it go
};

struct LightStep {
  LightAct act = LightAct::None;
  bool on = false;
  // At once (the lamp's Force switch), or with the lamp's own fade. A film that stands or is scrubbed
  // switches at once, so a frame shows what the film says there; a playing one lets a lamp fade as the
  // level's own switches do. Lights without a fade switch at once either way.
  bool instant = true;
};

// One look of the keeper at one light: `wanted` is what the film asks now (LightAt), `on_now` what the
// light is in the game. The first ask remembers the level's state; a light that is not as asked is
// switched; one no longer asked goes back to the level's state at once and is let go.
LightStep StepLight(int wanted, bool on_now, bool playing, double now_s, LightHeld* held);

// What the keeper is given each time it looks: every light of the shot, in the shot's order, with what
// the film asks of it at `frame` (a hidden light asks nothing).
struct LightWish {
  int item = 0;
  LightKind kind = LightKind::Lamp;
  float position[3] = {0, 0, 0};
  int wanted = kLightAsTheLevelHasIt;
};
std::vector<LightWish> LightWishes(const Shot& shot, int frame);

}  // namespace bf6d
