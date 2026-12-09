#pragma once

// The game's window, for the editor: while the editor is up the window goes without its
// Windows frame, and the editor's top bar is its title bar (it drags the window, and its
// buttons minimise it and close the game). And while the editor is up, the system's own cursor
// shows over the picture in the editor's shapes (plugin/native_cursor.h, which this module's
// thread puts on and takes off).
//
// Taking the frame off or putting it back changes only the frame: the client area, which is
// the game's picture, keeps its place on the screen and its size (core/window_frame.h). The
// picture changes size only when asked to (Resize, BeginResize, ToggleFullScreen). Windows'
// own maximise goes with the frame; the editor's full screen takes its place.
//
// The window belongs to the game's own thread. Changing its style, or placing it with a plain
// SetWindowPos, from any other thread sends messages to that thread and waits for them. The
// thread that draws the editor is the game's presenting thread, and if it waited so while the
// window's thread waited on a frame, the game would hang. So nothing here waits: each call
// leaves a request and wakes a thread of this module's own, the only one that changes the
// window. That thread may wait on the window's thread; nothing waits on it but Shutdown.
//
// Every function may be called from any thread and returns at once, except Shutdown.

#include <cstdint>
#include <string>

#include "core/window_frame.h"

namespace bf6d::game_window {

// The editor is up (true) or down (false). While it is up, and once one frame of it has been
// drawn (Drawn), the window has no frame. The first call with true starts the thread.
void Want(bool borderless);
// A frame of the editor was drawn: its top bar is there to hold the window by.
void Drawn();
// For commands: false keeps the game's frame on whatever the editor does. True by default.
void Allow(bool allowed);
// Record mode: the window keeps no frame of its own, but the cursor is the game's, as in play
// (plugin/native_cursor.h steps aside). False gives it back to the editor.
void LendCursor(bool lend);

// The top bar was pressed (BeginDrag), is held (Drag, every frame), was let go (EndDrag).
// The window follows the system cursor. A drag that hears nothing for a moment ends.
// BeginDrag and BeginResize read the cursor at once, on the calling thread: the window then
// moves by as much as the cursor has since the press, not since this module's thread woke.
void BeginDrag();
void Drag();
void EndDrag();

void Minimise();
// Asks the game to close, with WM_CLOSE.
void Close();

// Makes the game's picture `width` x `height` by sizing the window's client area, around the
// middle it has and kept on its screen (core/window_frame.h, ResizedClient). The game follows
// a new client size with a new size of its swap chain (measured: 1280x720 to 1600x900 and
// 1920x1080 and back), and the editor follows that.
void Resize(int width, int height);

// A side or a corner of the editor was pressed (core/window_frame.h, window_edge bits): the
// client's sides follow the cursor until EndDrag, as the window follows it after BeginDrag,
// and the picture with them. Each new size costs the game a fraction of a second (measured:
// ten sizes in two seconds held it to ten frames a second), so while the cursor moves a new
// size goes out at most every few hundred milliseconds, and once more where it is let go.
void BeginResize(int edges);
// The picture fills the work area of the screen the window is on, so that the taskbar stays in
// view as it does beside a maximised app, or goes back to where and as large as it was before
// (core/window_frame.h, ToggledFullScreen).
void ToggleFullScreen();

// The game's window has been found.
bool Found();
// One of the game's windows is the foreground window now (asked of the system, from any thread).
bool InFront();

struct State {
  bool running = false;          // the thread is up
  bool found = false;
  uintptr_t window = 0;
  uint32_t window_thread = 0;
  bool wanted = false;           // the editor is up
  bool drawn = false;            // and has drawn a frame since
  bool allowed = true;
  bool borderless = false;       // the window has no frame now
  bool taken = false;            // the plugin took the frame off and will put it back
  bool minimised = false;
  bool maximised = false;
  bool dragging = false;
  PixelPoint press;              // the cursor when the bar or a side was last pressed
  uint64_t drags = 0;            // drags of the bar begun
  uint64_t drags_refused = 0;    // ... not begun (drag_end says why)
  uint64_t drags_let_go = 0;     // ended by letting go of the button
  uint64_t drags_quiet = 0;      // ended because the editor stopped saying the button was held
  uint64_t drags_cut = 0;        // ended by something else: minimised, full screen, resized, a side taken
  std::string drag_end;          // how the last drag ended, or why the last one was refused
  uint32_t style = 0;            // GWL_STYLE now
  uint32_t ex = 0;               // GWL_EXSTYLE now
  uint32_t game_style = 0;       // the game's, put back when the frame goes back (with `taken`)
  uint32_t game_ex = 0;
  PixelRect window_rect;         // on the screen, now
  PixelRect client;              // the game's picture on the screen, now
  PixelRect client_at_take;      // where it was when the frame came off
  FrameInsets insets;            // the frame that goes back around the client
  PixelRect monitor;             // the screen the window is on
  PixelRect work;                // of it, the part without the taskbar
  PixelSize asked;               // the last size Resize asked for (0 x 0: none yet)
  uint64_t resizes = 0;          // sizes given to the client
  bool full_screen = false;      // the picture fills its screen: the work area, or all of it
  bool resizing = false;         // a side or a corner is being dragged
  PixelSize resize_to;           // while it is: the size the picture is being given
  uint64_t takes = 0;            // frames taken off
  uint64_t retakes = 0;          // ... again, after the game had put its own back
  uint64_t gives = 0;            // frames put back
  uint64_t moves = 0;            // positions sent while dragging
  uint64_t corrections = 0;      // times the client came out wrong and was put right
  uint64_t age_ms = 0;           // since the thread last looked at the window
  std::string problem;           // the last thing that went wrong, if anything
};
State Get();

// Puts the game's frame and its cursor back, then stops the thread, then takes the cursor's
// hooks and subclass out (plugin/native_cursor.h, Shutdown). False when the thread did not
// finish in time (the window's thread did not answer): its code is still running, so the
// plugin must stay mapped; and false when the cursor's hooks or subclass could not come out
// cleanly. Nothing starts again after it. May be called again.
bool Shutdown();

}  // namespace bf6d::game_window
