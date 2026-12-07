#pragma once

// The game's window without its Windows frame, so that the editor's own top bar can be its
// title bar.
//
// The game runs in a window with a caption and a sizing border around a client area the size
// of its picture. Taking the frame off must leave that client area exactly where it is and
// exactly as large: the game draws its picture as large as the client, so a client that
// changed size would change the picture, and that is only done when the person asks for it
// (ResizedClient, DraggedClient below). So the window is always placed from its client: the
// client's rectangle stays, and the frame (or none) goes around it.
//
// This is the arithmetic and the style bits only. The plugin reads and writes the window
// (plugin/game_window.h). Rectangles are in screen pixels with right and bottom exclusive,
// as Windows has them.

#include <cstdint>
#include <vector>

namespace bf6d {

// Window style bits, as windows.h defines them; the plugin checks them against it.
namespace window_bits {
constexpr uint32_t kBorder = 0x00800000;        // WS_BORDER: a thin line
constexpr uint32_t kDlgFrame = 0x00400000;      // WS_DLGFRAME
constexpr uint32_t kCaption = kBorder | kDlgFrame;   // WS_CAPTION: the title bar
constexpr uint32_t kSysMenu = 0x00080000;       // WS_SYSMENU: the window menu
constexpr uint32_t kThickFrame = 0x00040000;    // WS_THICKFRAME: the sizing border
constexpr uint32_t kMinimizeBox = 0x00020000;
constexpr uint32_t kMaximizeBox = 0x00010000;
constexpr uint32_t kPopup = 0x80000000;
constexpr uint32_t kMinimize = 0x20000000;      // the state bits: never changed here
constexpr uint32_t kVisible = 0x10000000;
constexpr uint32_t kClipSiblings = 0x04000000;
constexpr uint32_t kClipChildren = 0x02000000;
constexpr uint32_t kMaximize = 0x01000000;
constexpr uint32_t kExDlgModalFrame = 0x00000001;   // extended style: edges of a frame
constexpr uint32_t kExWindowEdge = 0x00000100;
constexpr uint32_t kExClientEdge = 0x00000200;
constexpr uint32_t kExStaticEdge = 0x00020000;
}  // namespace window_bits

struct WindowStyle {
  uint32_t style = 0;   // GWL_STYLE
  uint32_t ex = 0;      // GWL_EXSTYLE
};

// True when the style draws anything around the client: a caption, a border, a sizing border
// or an edge.
bool HasFrame(WindowStyle s);

// The style without a frame. The caption, the sizing border and the edges come off; so does
// the maximise box, so that Windows never sizes the picture by itself (the editor's own full
// screen does that instead, through ResizedClient). The minimise box and the
// window menu stay, and the window stays an overlapped window rather than becoming a popup
// (see window_frame.cpp). State bits (visible, minimised, maximised) are left as they are.
WindowStyle Borderless(WindowStyle s);

// The frame `saved` had, put back on the window as it is `now`: the bits Borderless takes
// off come from `saved`, every other bit from `now`.
WindowStyle Restored(WindowStyle now, WindowStyle saved);

struct PixelRect {
  int left = 0;
  int top = 0;
  int right = 0;
  int bottom = 0;
  constexpr int width() const { return right - left; }
  constexpr int height() const { return bottom - top; }
};

struct PixelPoint {
  int x = 0;
  int y = 0;
};

// How far a window's edges stand out from its client area, on each side.
struct FrameInsets {
  int left = 0;
  int top = 0;
  int right = 0;
  int bottom = 0;
};

FrameInsets InsetsOf(PixelRect window, PixelRect client);

// The window rectangle that puts the client area at `client`, with a frame of `insets`.
PixelRect WindowAround(PixelRect client, FrameInsets insets);

// The frame to put back around the client: the one measured on the window while the game's
// style was on it, unless that measurement cannot be a frame (nothing on any side, or less
// than nothing on one), in which case the one Windows computes for the style.
FrameInsets RestoreInsets(FrameInsets measured, FrameInsets computed);

// A window whose client came out at `client_now` instead of `client_wanted`: the window
// with each edge moved by its client edge's error.
PixelRect CorrectedWindow(PixelRect window, PixelRect client_now, PixelRect client_wanted);

// Where a window dragged by its title bar goes: where it was when the button went down,
// moved as far as the cursor has moved since.
PixelPoint DragPosition(PixelPoint window_at_press, PixelPoint cursor_at_press, PixelPoint cursor_now);

// --- the picture's size ------------------------------------------------------------------
//
// The game draws its picture as large as its window's client area, and follows when that
// changes size. So the picture's size is chosen by sizing the client, on purpose and never
// as a side effect of the frame coming off or going back.

struct PixelSize {
  int width = 0;
  int height = 0;
};

// The sizes the editor offers for the picture: the usual 16:9 ones (720p to 2160p) that fit
// on `monitor`, the screen the window is on, smallest first.
std::vector<PixelSize> PictureSizes(PixelRect monitor);

// Where the client goes when the picture becomes `width` x `height`: around the middle it had,
// moved only as far as it takes for the window (the client with `insets` around it) to stay on
// the screen's work area (`work`, without the taskbar); a window too large for that stays on
// the whole screen (`monitor`), covering the taskbar; one too large even for that starts at
// the screen's top left corner.
PixelRect ResizedClient(PixelRect client, FrameInsets insets, int width, int height, PixelRect monitor, PixelRect work);

// --- full screen ------------------------------------------------------------------------------
//
// Full screen as an app has it, not as a game does: the picture fills the screen's work area,
// and the taskbar stays in view (the person, 2026-12-07: "i want it to feel like an app so i
// want the task bar open").

// True when the client fills its screen: the work area (`work`), or the whole screen
// (`monitor`) as a game's own full screen covers it.
bool FillsScreen(PixelRect client, PixelRect monitor, PixelRect work);

// What the editor's full screen does to the client `client`, framed by `insets`, on the screen
// `monitor` whose work area is `work`. A client that fills its screen goes back to `before`, the
// client it had when it went to full screen, or to 1280x720 around its middle when there is none
// (`before` without width); any other client fills the work area.
struct FullScreenMove {
  PixelRect client;
  bool entering = false;   // to full screen (true), or back from it
};
FullScreenMove ToggledFullScreen(PixelRect client, FrameInsets insets, PixelRect monitor, PixelRect work,
                                 PixelRect before);

// When the window may take another size from the editor (full screen, `window size`). The game
// resizes its swap chain on its own after each change, and once (2026-12-07, two full-screen
// clicks 1.7 s apart) it hung for good inside the graphics driver doing so. So a change waits
// until the game has caught up with the one before: kSettleLeastMs have passed, the picture is
// the client's size and the game has presented kSettlePresents frames since; or, should it never
// catch up (minimised, say), until kSettleMostMs have passed.
constexpr uint64_t kSettleLeastMs = 1000;
constexpr uint64_t kSettleMostMs = 5000;
constexpr uint64_t kSettlePresents = 30;
struct SizeSettle {
  uint64_t changed_at_ms = 0;   // when the last change went out; 0 when there was none
  uint64_t presents = 0;        // the game's presents then
};
bool MaySizeAgain(SizeSettle last, uint64_t now_ms, bool picture_is_client, uint64_t presents_now);

// The sides of the window, as bits: a press on a side moves that side, on a corner both.
namespace window_edge {
constexpr int kLeft = 1;
constexpr int kTop = 2;
constexpr int kRight = 4;
constexpr int kBottom = 8;
}  // namespace window_edge

// The sides that a press at `x`, `y` (pixels from the client's top left) would take hold of,
// in a window `width` x `height`: each side has a band `band` pixels deep along it, and a
// corner reaches `corner` pixels along both of its sides. 0 inside the bands and outside the
// window, and anywhere in a window that `fills_screen` (FillsScreen): as a maximised window's,
// its sides stay put, and its top right corner is its close button's.
int EdgesAt(float x, float y, float width, float height, float band, float corner, bool fills_screen = false);

// The client of a window whose `edges` were taken hold of with the cursor at `press` and are
// dragged to `cursor`: those sides go as far as the cursor has, the others stay where they
// are. A side stops where the client would become smaller than `min_width` x `min_height`.
PixelRect DraggedClient(PixelRect client, int edges, PixelPoint press, PixelPoint cursor, int min_width, int min_height);

}  // namespace bf6d
