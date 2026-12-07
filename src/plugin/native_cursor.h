#pragma once

// The system's own cursor over the editor, in the place of the pointer Dear ImGui draws into
// the frame.
//
// The game hides the cursor over its window (read in its code, 2026-12-06): it answers
// WM_SETCURSOR without showing one, and its mouse device (SetVisible, 0x143956330) either
// drives the display count below zero or gives the cursor a blank shape. The shape and the
// count that show over a window belong to the input queue of the thread that owns it, and the
// editor is drawn on the game's render threads, so nothing done where it is drawn can show a
// cursor. While the editor is up, therefore:
// - the game's window is subclassed (plugin/game_window.h puts the subclass on and takes it
//   off), and on the window's own thread WM_SETCURSOR over the client area is answered with
//   the shape the editor wants, the display count raised as far as it takes to show it;
// - the editor says after each frame which shape it wants (Want); a change is posted to the
//   window's thread, never sent, so the drawing thread never waits on it;
// - the game's own ShowCursor and SetCursor calls on the window's thread (through its import
//   table) change a count and a shape of the plugin's instead of the real ones, so the game
//   cannot hide the cursor again, and a loop of its that waits for the count to rise
//   (0x143956352, without a bound) still ends. When the editor goes, the real count and shape
//   are put back to what the game last asked for, and its calls go through again.
// The editor draws its own pointer whenever the system's is not seen to show the shape it
// asked for (Showing).

#include <cstdint>
#include <string>

namespace bf6d::native_cursor {

// For plugin/game_window.h, on its thread. Take puts the subclass on `window` (an HWND) and
// has the window's thread begin; Give has it end, then takes the subclass off, but only while
// the window's procedure is still the plugin's (someone who subclassed the window since calls
// on into it). Each waits at most half a second for the window's thread; what is not done then
// is done at a later call. True when done.
bool Take(uintptr_t window);
bool Give();
// The window is gone, and the subclass with it.
void Forget();

// For the editor, on the drawing thread, after each frame: the shape it wants, an
// ImGuiMouseCursor value (ImGuiMouseCursor_None for none). Never waits.
void Want(int shape);
// The system's cursor shows the shape the editor asked for (none, when it asked for none): the
// editor need not draw its own. Read with GetCursorInfo, so true only while it really does.
bool Showing();

struct State {
  bool hooks = false;             // the game's ShowCursor and SetCursor go through the plugin
  bool installed = false;         // the plugin's subclass is on the game's window
  bool on_top = false;            // ... and is the window's procedure (no one subclassed it since)
  bool active = false;            // begun: the system's cursor shows the editor's shapes
  uintptr_t window = 0;
  uintptr_t procedure = 0;        // the plugin's window procedure
  uintptr_t previous = 0;         // the one it calls on to: the game's
  uint32_t window_thread = 0;     // the thread that began, the window's own
  int virtual_count = 0;          // while active: the display count the game is told it has
  bool game_wished = false;       // while active: the game asked for a shape of its own
  uintptr_t game_wish = 0;        // ... this one, put back when it ends
  uintptr_t found = 0;            // the shape the window's thread had when it began
  int wanted = 0;                 // the shape the editor wants, an ImGuiMouseCursor value
  std::string wanted_name;
  uintptr_t applied = 0;          // the cursor the plugin set last (0: none, or none yet)
  uint64_t begins = 0;
  uint64_t ends = 0;
  uint64_t applies = 0;           // times the editor's shape was set on the window's thread
  uint64_t posts = 0;             // changes of the wanted shape posted to that thread
  uint64_t timeouts = 0;          // times that thread did not answer Take or Give in time
  uint64_t shows = 0;             // the game's ShowCursor calls
  uint64_t shows_kept = 0;        // ... counted on the plugin's count instead of the real one
  uint64_t sets = 0;              // the game's SetCursor calls
  uint64_t sets_kept = 0;         // ... kept as its wish instead of carried out
  uint32_t show_thread = 0;       // the thread of the last ShowCursor call
  uint32_t set_thread = 0;        // and of the last SetCursor call
  std::string problem;            // the last thing that went wrong, if anything
};
State Get();

// Ends on the window's thread, then takes the hooks out (each only while its import slot still
// leads to the plugin) and the subclass (only while it is still the window's procedure), and
// waits for calls inside them to leave. False when something could not come out cleanly: the
// plugin must then stay mapped. Nothing goes in again after it.
bool Shutdown();

}  // namespace bf6d::native_cursor
