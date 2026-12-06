#pragma once

// The fly camera's hands: takes the mouse and the keyboard for the plugin and steers a
// transform with them.
//
// While it flies, the host's own windows receive no raw mouse or keyboard input: the
// process's raw-input registration for both is pointed at a window of the plugin, and put
// back exactly as it was when flying stops. For a game that reads its input that way, this
// is what holds the player still while the camera moves.
//
// Keys, the same as in MGSV Director: W A S D fly, Space or E rise, Ctrl or Q sink, Z and C
// roll, R levels the camera, Shift fast, Alt slow, the mouse looks, the wheel zooms, minus
// and plus change the flight speed. Input counts only while a window of this process is in
// front.

#include <cstdint>
#include <string>

namespace bf6d::fly {

struct State {
  bool flying = false;
  bool input = false;          // the mouse and keyboard are with the plugin
  uintptr_t matrix = 0;
  float position[3] = {};
  float yaw = 0;
  float pitch = 0;
  float roll = 0;
  float fov = 0;               // degrees; 0 when the flight has no field of view to change
  float speed = 0;             // metres a second
  uint64_t mouse_events = 0;
  uint64_t key_events = 0;
  uint32_t restored = 0;       // registrations of the host that will be put back
};

// Starts flying the 4x4 transform at `matrix` (engine layout, see core/fly_camera.h) from
// where it is now. `fov` is where the host keeps the view's field of view, a float in
// degrees, for the wheel to zoom; 0 when there is none.
bool Start(uintptr_t matrix, uintptr_t fov, std::string* error);
// Stops and gives the input back. Safe to call when not flying.
void Stop();
State Get();
void SetSpeed(float metres_per_second);
// Zooms to this field of view. False when not flying, or flying without one.
bool SetFov(float degrees);

}  // namespace bf6d::fly
