#pragma once

// The free camera of the supported game build: the engine's own FreeCamera, switched on
// through the GameView, flown by the plugin's fly camera while the game gets no input.
//
// F8 toggles it while the game's window is in front. It starts from what the player is
// looking at; the keys are the fly camera's (plugin/fly.h). Everything here is specific to
// campaign build 1.0.387.51411 and is refused anywhere else.

#include <cstdint>
#include <string>
#include <vector>

namespace bf6d::free_camera {

struct State {
  bool supported = false;
  bool on = false;
  uintptr_t game_view = 0;
  uintptr_t camera = 0;
  uint32_t mode = 0;        // the GameView's: 2 game camera, 1 free camera
  bool eyes_with_player = false;   // the game is being answered with the player's camera
};

// Call once after the plugin has identified its host. Starts watching for F8 in the
// supported build.
void Init(bool supported_build);
// Leaves the free camera if it is on, and stops watching. Call before probes are removed.
void Shutdown();

bool Enter(std::string* error);
bool Leave(std::string* error);
// Whose eyes the game takes for the player's while the free camera is on: the player's own
// (the default), or the free camera's, as the engine does by itself. With the camera's,
// characters that look at the player look at the camera.
void SetEyesWithPlayer(bool with_player);
// Which places in the game's code are answered with the player's camera (return addresses,
// as Askers lists them); every other place is answered with the free camera. The default is
// the places that ask where the player is. An empty list means every place.
void SetEyesOnlyFor(const std::vector<uintptr_t>& places);
// Back to the default list.
void SetEyesForPlayerAskers();

// Research: where in the game's code the active camera was asked for while the free camera
// was on, and how often.
struct Asker {
  uintptr_t place = 0;      // the address the answer went back to
  uint64_t asked = 0;
  bool player = false;      // answered with the player's camera
};
std::vector<Asker> Askers();
State Get();

}  // namespace bf6d::free_camera
