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
  bool held = false;           // the mouse and keys do not steer for now (the editor has them)
};

// Starts flying the 4x4 transform at `matrix` (engine layout, see core/fly_camera.h) from
// where it is now. `fov` is where the host keeps the view's field of view, a float in
// degrees, for the wheel to zoom; 0 when there is none.
bool Start(uintptr_t matrix, uintptr_t fov, std::string* error);
// Stops and gives the input back. Safe to call when not flying.
void Stop();
State Get();
void SetSpeed(float metres_per_second);
// Holds the camera where it is while the mouse and keys are used for something else, or
// lets it be steered again. A move by command and a path still take it. Ends with the flight.
void Hold(bool hold);
// Zooms to this field of view. False when not flying, or flying without one.
bool SetFov(float degrees);
// Puts the camera somewhere. `angles` is its heading, pitch and roll in radians, or null to
// keep the way it faces. Returns once the flight has taken it. False when not flying.
bool MoveTo(const float position[3], const float* angles, std::string* error);

// Puts the camera at a pose, and the lens at `fov` degrees (0 keeps it), on the next step,
// and returns at once. The mouse and keys do not steer on that step: a caller that places
// the camera every step (a timeline being played) flies it alone. Ignored when not flying.
void Place(const float position[3], const float angles[3], float fov);

// Called by the flight at the start of every step, on its own thread, with the seconds since
// the last one; null for none. It must not wait for anything that waits for the flight.
using Tick = void (*)(float seconds);
void SetTick(Tick tick);

// The wheel turned while the camera is held, in notches, since the last call: the hands are
// elsewhere (the editor) and the wheel is theirs.
float TakeWheel();

// The camera path (core/camera_path.h): keys placed at the view being flown, then flown
// through in one smooth move. While a path plays the mouse and keys do not steer; when it
// ends the camera stays on the last key. The keys outlive a flight.
struct PathState {
  uint32_t keys = 0;
  float seconds = 0;     // from one key to the next
  float duration = 0;    // of the whole path
  bool playing = false;
  bool paused = false;
  float time = 0;        // seconds into the flight along the path
};

// Places a key at the view as it is now. False when not flying.
bool PathAdd(std::string* error);
bool PathRemoveLast();
void PathClear();
void PathSetSeconds(float seconds);
// Plays from the first key. False when not flying, or with fewer than two keys.
bool PathPlay(std::string* error);
void PathStop();
// Holds a playing path where it is, or lets it go on.
void PathPause(bool paused);
PathState GetPath();

}  // namespace bf6d::fly
