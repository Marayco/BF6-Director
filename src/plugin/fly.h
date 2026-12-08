#pragma once

// The fly camera's hands: takes the mouse and the keyboard for the plugin and steers a
// transform with them.
//
// While it flies, the host's own windows receive no raw mouse or keyboard input: the
// process's raw-input registration for both is pointed at a window of the plugin, and put
// back as the host last asked for it when flying stops. For a game that reads its input that
// way, this is what holds the player still while the camera moves. The host's own
// registrations of the mouse and the keyboard meanwhile are kept as its wish instead of
// carried out (plugin/game_input.h routes them here, KeepHostWish). The game's other ways in
// (DirectInput, the cursor, the key state) are closed by plugin/game_input.h.
//
// Keys, by default the same as in MGSV Director (the person can change them in Settings > Keys,
// plugin/keys.h; core/flight_keys.h reads them): the camera flies while the right mouse button
// is held, and the cursor stands still meanwhile (plugin/game_input.h, Lock). Then W A S D fly,
// Space or E rise, Ctrl or Q sink, Z and C roll, R levels the camera, Shift fast, Alt slow, the
// mouse looks, the wheel zooms, minus and plus change the flight speed. With the button up
// and the editor up (Hold), the mouse is the editor's (its pointer is the system cursor) and
// so is the wheel; with the editor down, the wheel and the speed keys still work. Input
// counts only while a window of this process is in front (core/fly_camera.h, RouteFlyInput).

#include <cstdint>
#include <mutex>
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
  uint32_t restored = 0;       // the host's wishes for its raw input, carried out when flying stops
  bool held = false;           // the editor is up: without the right button, the mouse is its
  bool steering = false;       // the right mouse button is held: the hands fly the camera
  uint32_t buttons = 0;        // the buttons down as the raw input reports them: 1 left, 2 right, 4 middle
  uint64_t retakes = 0;        // times the raw input had to be taken back from the host, over all flights
};

// Starts flying the 4x4 transform at `matrix` (engine layout, see core/fly_camera.h) from
// where it is now. `fov` is where the host keeps the view's field of view, a float in
// degrees, for the wheel to zoom; 0 when there is none.
bool Start(uintptr_t matrix, uintptr_t fov, std::string* error);
// Stops and gives the input back. Safe to call when not flying.
void Stop();
State Get();
void SetSpeed(float metres_per_second);
// How many times minus and plus have changed the speed, and the speed now: the editor says it.
uint32_t SpeedKeyed();
float Speed();
// The editor is up, or down again: while it is up and the right mouse button is not held,
// the mouse moves its pointer and the wheel is its own. A move by command and a path still
// take the camera. Ends with the flight.
void Hold(bool hold);
// The right mouse button is held over the game and the hands fly the camera.
bool Steering();
// A mouse button (0 left, 1 right, 2 middle) is down, as the flight's raw input reports it.
// False when not flying.
bool ButtonDown(int button);
// The mouse buttons down as the system's key state has them (1 left, 2 right, 4 middle), read
// through the plugin's own import, so never held back from it (plugin/game_input.h).
uint32_t AsyncButtons();

// For plugin/game_input.h, which routes the host's RegisterRawInputDevices calls here. Under
// RegistrationLock, HoldsInput says exactly whether the flight holds the raw mouse and
// keyboard, and nothing changes that until the lock is let go; while it does, KeepHostWish
// keeps what the host asked for one of them (usage 2 the mouse, 6 the keyboard; RIDEV_REMOVE
// in `flags` for none), to be carried out when the flight gives the input back. Neither waits
// for anything but the lock, whose holders never wait for a window's thread.
std::mutex& RegistrationLock();
bool HoldsInput();
void KeepHostWish(uint16_t usage, uint32_t flags, uintptr_t window);

// Whether the game's windows get legacy mouse messages (WM_MOUSEMOVE, button messages)
// while flying. On by default: without them a click on the game's window does not bring it
// to the front, nor drag, size or close it. The soldier does not turn or fire from them; the
// game's own reads of the mouse are held back (plugin/game_input.h).
// A flight under way registers its mouse again at once; true when it has. Otherwise the
// setting is for the next flight.
bool SetLegacy(bool legacy);
bool Legacy();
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

// The wheel turned while the editor has it, in notches, since the last call.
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
