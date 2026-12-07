#pragma once

// The free camera of the supported game build: the engine's own FreeCamera, switched on
// through the GameView, flown by the plugin's fly camera while the game gets no input (the
// flight takes the raw input, plugin/game_input.h holds back the rest and frees the cursor).
//
// It comes on by itself once there is a level, and its key (F8 or F2 unless the person chose
// others in Settings > Keys, plugin/keys.h) starts it while the game's window is in front. A
// watcher here reads the director's keys (core/director_keys.h). It starts from what the player
// is looking at; the keys held to fly are the fly camera's (plugin/fly.h). Everything here is
// specific to campaign build 1.0.387.51411 and is refused anywhere else.

#include <cstdint>
#include <string>
#include <vector>

#include "core/fly_camera.h"

namespace bf6d::free_camera {

struct State {
  bool supported = false;
  bool on = false;
  uintptr_t game_view = 0;
  uintptr_t camera = 0;
  uint32_t mode = 0;        // the GameView's: 2 game camera, 1 free camera
  bool eyes_with_player = false;   // the game is being answered with the player's camera
  bool recording = false;          // record mode: a take in first person
};

// Call once after the plugin has identified its host. In the supported build, starts
// watching the director keys and turns the free camera on by itself whenever the game is in
// a level.
void Init(bool supported_build);
// Leaves the free camera if it is on, and stops watching. Call before probes are removed.
void Shutdown();

bool Enter(std::string* error);
bool Leave(std::string* error);
// Whether the free camera comes on by itself (the default). `freecam off` turns it off.
void SetAuto(bool on);
// Whose eyes the game takes for the player's while the free camera is on: the free
// camera's, as the engine does by itself (the default), or the player's own. With the
// camera's, characters that look at the player look at the camera; with the player's, the
// game's picture stays on the player (measured 2026-12-06), so it is for experiments only.
void SetEyesWithPlayer(bool with_player);
// Which places in the game's code are answered with the player's camera (return addresses,
// as Askers lists them); every other place is answered with the free camera. The default is
// the places that ask where the player is. An empty list means every place.
void SetEyesOnlyFor(const std::vector<uintptr_t>& places);
// Back to the default list.
void SetEyesForPlayerAskers();

// Record mode (plugin/record.h). From the free camera: the game gets the player, the mouse and
// the keys back, in first person, the world runs at its own speed and the person's soldier is
// drawn; the editor gives way to a timer at the top right, and the view is recorded. Ending it
// (StopRecording, or the free camera's key or the record key) goes back into the free camera,
// where the take is the film's newest camera, its keys on the timeline. A request from the
// editor is carried out by the watcher here, never inside the drawing.
bool StartRecording(std::string* error);
bool StopRecording(std::string* error);
bool Recording();
// What the player sees through now: the view's active camera, when it is the player's, its pose
// and field of view. False while it is not (the free camera is on, or there is no level).
bool PlayerView(FlyPose* pose, float* fov);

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
