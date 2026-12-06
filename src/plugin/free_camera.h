#pragma once

// The free camera of the supported game build: the engine's own FreeCamera, switched on
// through the GameView, flown by the plugin's fly camera while the game gets no input.
//
// F8 toggles it while the game's window is in front. It starts from what the player is
// looking at; the keys are the fly camera's (plugin/fly.h). Everything here is specific to
// campaign build 1.0.387.51411 and is refused anywhere else.

#include <cstdint>
#include <string>

namespace bf6d::free_camera {

struct State {
  bool supported = false;
  bool on = false;
  uintptr_t game_view = 0;
  uintptr_t camera = 0;
  uint32_t mode = 0;        // the GameView's: 2 game camera, 1 free camera
};

// Call once after the plugin has identified its host. Starts watching for F8 in the
// supported build.
void Init(bool supported_build);
// Leaves the free camera if it is on, and stops watching. Call before probes are removed.
void Shutdown();

bool Enter(std::string* error);
bool Leave(std::string* error);
State Get();

}  // namespace bf6d::free_camera
