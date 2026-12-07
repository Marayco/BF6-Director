#include "core/window_frame.h"

#include <algorithm>

namespace bf6d {
namespace {

using namespace window_bits;

// What going without a frame takes off, and so what restoring puts back. Nothing else of
// the style is touched in either direction.
//
// The window does not become a popup (WS_POPUP). It was made an overlapped window, and an
// overlapped window without a caption, a border or a sizing border has no frame either:
// adding WS_POPUP would buy nothing for the frame, and would change what kind of window
// it is under the game. A game may also take a popup style for its own borderless full
// screen and size the window to the monitor, which here would resize the picture. So the
// change is kept to the frame, and restoring it is restoring a few bits.
//
// The minimise box and the window menu stay: they draw nothing without a caption, and they
// keep minimising from the taskbar button and Alt+Space (Move, Minimise, Close) working.
// The maximise box goes, so that neither the window menu nor a snap maximises the window.
constexpr uint32_t kTaken = kCaption | kThickFrame | kMaximizeBox;
constexpr uint32_t kTakenEx = kExDlgModalFrame | kExWindowEdge | kExClientEdge | kExStaticEdge;

// What draws around the client. The raised window edge is drawn only on a caption or a
// sizing border, so on its own it is not a frame.
constexpr uint32_t kFraming = kCaption | kThickFrame;
constexpr uint32_t kFramingEx = kExDlgModalFrame | kExClientEdge | kExStaticEdge;

}  // namespace

bool HasFrame(WindowStyle s) { return (s.style & kFraming) != 0 || (s.ex & kFramingEx) != 0; }

WindowStyle Borderless(WindowStyle s) { return {s.style & ~kTaken, s.ex & ~kTakenEx}; }

WindowStyle Restored(WindowStyle now, WindowStyle saved) {
  return {(now.style & ~kTaken) | (saved.style & kTaken), (now.ex & ~kTakenEx) | (saved.ex & kTakenEx)};
}

FrameInsets InsetsOf(PixelRect window, PixelRect client) {
  return {client.left - window.left, client.top - window.top, window.right - client.right,
          window.bottom - client.bottom};
}

PixelRect WindowAround(PixelRect client, FrameInsets insets) {
  return {client.left - insets.left, client.top - insets.top, client.right + insets.right,
          client.bottom + insets.bottom};
}

FrameInsets RestoreInsets(FrameInsets measured, FrameInsets computed) {
  const bool negative = measured.left < 0 || measured.top < 0 || measured.right < 0 || measured.bottom < 0;
  const bool none = measured.left == 0 && measured.top == 0 && measured.right == 0 && measured.bottom == 0;
  return negative || none ? computed : measured;
}

PixelRect CorrectedWindow(PixelRect window, PixelRect client_now, PixelRect client_wanted) {
  return {window.left + (client_wanted.left - client_now.left), window.top + (client_wanted.top - client_now.top),
          window.right + (client_wanted.right - client_now.right),
          window.bottom + (client_wanted.bottom - client_now.bottom)};
}

PixelPoint DragPosition(PixelPoint window_at_press, PixelPoint cursor_at_press, PixelPoint cursor_now) {
  return {window_at_press.x + (cursor_now.x - cursor_at_press.x),
          window_at_press.y + (cursor_now.y - cursor_at_press.y)};
}

std::vector<PixelSize> PictureSizes(PixelRect monitor) {
  static constexpr PixelSize kWide[] = {{1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3840, 2160}};
  std::vector<PixelSize> out;
  for (const PixelSize& size : kWide) {
    if (size.width <= monitor.width() && size.height <= monitor.height()) out.push_back(size);
  }
  return out;
}

namespace {

// `window` moved, keeping its size, by as little as it takes to lie inside `area`. It must fit.
PixelRect MovedInside(PixelRect window, PixelRect area) {
  int dx = 0;
  int dy = 0;
  if (window.left < area.left) dx = area.left - window.left;
  if (window.right > area.right) dx = area.right - window.right;
  if (window.top < area.top) dy = area.top - window.top;
  if (window.bottom > area.bottom) dy = area.bottom - window.bottom;
  return {window.left + dx, window.top + dy, window.right + dx, window.bottom + dy};
}

bool Fits(PixelRect window, PixelRect area) {
  return window.width() <= area.width() && window.height() <= area.height();
}

}  // namespace

PixelRect ResizedClient(PixelRect client, FrameInsets insets, int width, int height, PixelRect monitor, PixelRect work) {
  const int left = client.left + (client.width() - width) / 2;
  const int top = client.top + (client.height() - height) / 2;
  PixelRect window = WindowAround({left, top, left + width, top + height}, insets);
  if (Fits(window, work)) {
    window = MovedInside(window, work);
  } else if (Fits(window, monitor)) {
    window = MovedInside(window, monitor);
  } else {
    window = {monitor.left, monitor.top, monitor.left + window.width(), monitor.top + window.height()};
  }
  return {window.left + insets.left, window.top + insets.top, window.right - insets.right,
          window.bottom - insets.bottom};
}

namespace {

bool SameRect(PixelRect a, PixelRect b) {
  return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

}  // namespace

bool FillsScreen(PixelRect client, PixelRect monitor, PixelRect work) {
  return SameRect(client, work) || SameRect(client, monitor);
}

FullScreenMove ToggledFullScreen(PixelRect client, FrameInsets insets, PixelRect monitor, PixelRect work,
                                 PixelRect before) {
  if (FillsScreen(client, monitor, work)) {
    return {before.width() > 0 ? before : ResizedClient(client, insets, 1280, 720, monitor, work), false};
  }
  return {work, true};
}

bool MaySizeAgain(SizeSettle last, uint64_t now_ms, bool picture_is_client, uint64_t presents_now) {
  if (last.changed_at_ms == 0) return true;
  const uint64_t since = now_ms > last.changed_at_ms ? now_ms - last.changed_at_ms : 0;
  if (since >= kSettleMostMs) return true;
  if (since < kSettleLeastMs) return false;
  return picture_is_client && presents_now >= last.presents + kSettlePresents;
}

int EdgesAt(float x, float y, float width, float height, float band, float corner, bool fills_screen) {
  if (fills_screen) return 0;
  if (width <= 0 || height <= 0 || x < 0 || y < 0 || x >= width || y >= height) return 0;
  const bool in_left = x < band;
  const bool in_right = x >= width - band;
  const bool in_top = y < band;
  const bool in_bottom = y >= height - band;
  const bool near_left = x < corner;
  const bool near_right = x >= width - corner;
  const bool near_top = y < corner;
  const bool near_bottom = y >= height - corner;
  int edges = 0;
  if (in_left || ((in_top || in_bottom) && near_left)) edges |= window_edge::kLeft;
  if (in_right || ((in_top || in_bottom) && near_right)) edges |= window_edge::kRight;
  if (in_top || ((in_left || in_right) && near_top)) edges |= window_edge::kTop;
  if (in_bottom || ((in_left || in_right) && near_bottom)) edges |= window_edge::kBottom;
  return edges;
}

PixelRect DraggedClient(PixelRect client, int edges, PixelPoint press, PixelPoint cursor, int min_width, int min_height) {
  const int dx = cursor.x - press.x;
  const int dy = cursor.y - press.y;
  PixelRect out = client;
  if (edges & window_edge::kLeft) out.left = std::min(client.left + dx, client.right - min_width);
  if (edges & window_edge::kRight) out.right = std::max(client.right + dx, client.left + min_width);
  if (edges & window_edge::kTop) out.top = std::min(client.top + dy, client.bottom - min_height);
  if (edges & window_edge::kBottom) out.bottom = std::max(client.bottom + dy, client.top + min_height);
  return out;
}

}  // namespace bf6d
