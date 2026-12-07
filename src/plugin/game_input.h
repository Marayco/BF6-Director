#pragma once

// What the game itself reads from the mouse and the keyboard, held back while the director
// is on.
//
// Besides the raw input the flight takes (plugin/fly.h), the game reads the mouse through
// other doors: with the raw input taken, moving the mouse over the editor still turned the
// soldier and a left click fired his weapon (user, 2026-12-06). While blocked:
// - the game's DirectInput reads of a mouse or a keyboard come back empty;
// - the game's GetAsyncKeyState and GetKeyState answer that no key and no button is down;
// - the game's GetCursorPos answers with the cursor standing still where it was when the
//   block began (or where the game last asked to put it);
// - the game's ClipCursor and SetCursorPos, and those of its DirectInput (which holds the
//   cursor for an exclusive mouse), are kept from the cursor, so it moves freely and can
//   leave the window. The game's last wish for the clip is put back when the block ends.
// While locked (the camera is being flown), the cursor is held where it is.
//
// And whether blocked or not, while the flight holds the raw input (plugin/fly.h,
// HoldsInput), the game's RegisterRawInputDevices calls for the mouse and the keyboard are
// kept by the flight as the game's wish, to be carried out when it gives the input back, and
// succeed without changing the registration; a gamepad's go through. The game registers its
// mouse again whenever its window is activated and after every click, and removes it when the
// window loses the focus. Carried out, either took the mouse from the flight, in the middle of
// the click that brings the game to the front too: the button's release then went to the
// game's window, the editor kept the button down, and the window stuck to the pointer (user,
// 2026-12-06: "when i first left click on the title bar it gets stuck").
//
// DirectInput's methods are reached through inline hooks on dinput8.dll; the rest through
// the import tables of the game's executable and of dinput8.dll.

#include <cstdint>
#include <string>

namespace bf6d::game_input {

struct State {
  bool supported = false;        // hooks may go in: the supported build
  bool installed = false;        // they went in (what could; see `problem`)
  bool blocked = false;
  bool locked = false;
  uint64_t mouse_reads = 0;      // DirectInput reads of a mouse, by the game
  uint64_t keyboard_reads = 0;
  uint64_t other_reads = 0;      // of any other device (a gamepad): never held back
  uint64_t emptied = 0;          // reads that came back empty because of the block
  uint64_t key_reads = 0;        // the game's GetAsyncKeyState and GetKeyState calls
  uint64_t key_reads_kept = 0;   // ... answered "up" because of the block
  uint64_t cursor_reads = 0;     // the game's GetCursorPos calls
  uint64_t cursor_reads_kept = 0;
  uint64_t clips = 0;            // ClipCursor calls by the game or its DirectInput
  uint64_t clips_kept = 0;       // ... kept from the cursor
  uint64_t moves = 0;            // SetCursorPos calls by the game or its DirectInput
  uint64_t moves_kept = 0;
  uint64_t registrations = 0;      // the game's RegisterRawInputDevices calls
  uint64_t registrations_kept = 0; // mouse and keyboard wishes in them kept by the flight
  std::string problem;           // what could not go in
};

// Call once after the plugin has identified its host. In the supported build the hooks go
// in the first time the game is blocked, not before: a copy of the plugin being swapped in
// then finds the previous copy's hooks gone (its free camera, which blocks, comes on only
// once the previous copy has left the game view).
void Init(bool supported_build);
// Ends the block and takes the hooks out. False when one could not come out cleanly: the
// plugin must then stay mapped. Call after the free camera has shut down and before the
// table probes come out, so that the next copy's hooks cannot go in while these are still in.
bool Shutdown();
// Holds the game's input back, or gives it back. Safe to call at any time, also after
// Shutdown.
void Block(bool on);
// Holds the cursor where it is (the camera is flown with the right button), or lets it go.
// Only while blocked, and only while a window of the game is in front.
void Lock(bool on);
State Get();

}  // namespace bf6d::game_input
