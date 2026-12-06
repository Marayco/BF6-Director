#pragma once

// The director's keys: which key does what while the free camera is on. The flight keys
// (W A S D and the rest, see core/fly_camera.h) are not here; they are held, these are
// pressed.
//
// The keys are MGSV Director's: N pauses and unpauses, Left and Right change the speed of
// time, the middle mouse button places a camera-path key, L takes the last one away, F3
// plays the path, F4 stops it, F2 toggles the free camera, Tab brings up the editor and the
// pointer. F8 toggles the free camera too. F7 is this project's own: it switches whose eyes
// the game takes for the player's (plugin/free_camera.h).

namespace bf6d {

enum class DirectorAction {
  None = 0,
  ToggleFreeCamera,
  TogglePause,
  Slower,
  Faster,
  PlaceKey,
  RemoveKey,
  PlayPath,
  StopPath,
  ToggleEyes,
  ToggleEditor,
};

// What a press of this virtual key (as Windows numbers them) does.
DirectorAction DirectorActionForKey(int virtual_key);

// Every key that does something, for a caller that polls the keyboard.
inline constexpr int kDirectorKeys[] = {0x04, 0x09, 0x25, 0x27, 0x4C, 0x4E, 0x71, 0x72, 0x73, 0x76, 0x77};
inline constexpr int kDirectorKeyCount = static_cast<int>(sizeof(kDirectorKeys) / sizeof(kDirectorKeys[0]));

}  // namespace bf6d
