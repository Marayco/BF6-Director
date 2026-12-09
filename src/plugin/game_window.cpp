#include "plugin/game_window.h"

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <mutex>

#include "plugin/fly.h"
#include "plugin/log.h"
#include "plugin/native_cursor.h"
#include "plugin/overlay.h"

namespace bf6d::game_window {
namespace {

static_assert(window_bits::kBorder == WS_BORDER && window_bits::kDlgFrame == WS_DLGFRAME &&
                  window_bits::kCaption == WS_CAPTION && window_bits::kSysMenu == WS_SYSMENU &&
                  window_bits::kThickFrame == WS_THICKFRAME && window_bits::kMinimizeBox == WS_MINIMIZEBOX &&
                  window_bits::kMaximizeBox == WS_MAXIMIZEBOX && window_bits::kPopup == WS_POPUP &&
                  window_bits::kMinimize == WS_MINIMIZE && window_bits::kVisible == WS_VISIBLE &&
                  window_bits::kClipSiblings == WS_CLIPSIBLINGS && window_bits::kClipChildren == WS_CLIPCHILDREN &&
                  window_bits::kMaximize == WS_MAXIMIZE,
              "core/window_frame.h has the style bits of windows.h");
static_assert(window_bits::kExDlgModalFrame == WS_EX_DLGMODALFRAME && window_bits::kExWindowEdge == WS_EX_WINDOWEDGE &&
                  window_bits::kExClientEdge == WS_EX_CLIENTEDGE && window_bits::kExStaticEdge == WS_EX_STATICEDGE,
              "core/window_frame.h has the extended style bits of windows.h");

// The game's one top-level window (read in the running campaign, 2026-12-06). The class name
// has the trade mark sign in it: "Battlefield" U+2122 " 6".
constexpr wchar_t kWindowClass[] = L"Battlefield\u2122 6";
constexpr DWORD kLookMs = 500;           // the window is looked at twice a second: the game may put its frame back
constexpr DWORD kFollowMs = 8;           // and the cursor followed this often while the bar is dragged
constexpr ULONGLONG kDragQuietMs = 300;  // a drag nobody has reported on for this long has ended
constexpr ULONGLONG kSearchMs = 1000;    // a window not found yet is looked for this often
constexpr DWORD kJoinMs = 3000;
constexpr UINT kPlace = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
// Resizing by a side or a corner. A new size reaches the game at most this often while the
// cursor moves, or as soon as it has rested this long; and once more where it is let go.
constexpr ULONGLONG kResizeEveryMs = 300;
constexpr ULONGLONG kResizeRestMs = 100;
// The game's frames stall while it takes a new size, and with them the editor's reports that
// the button is still held: a resize ends only after this long without one.
constexpr ULONGLONG kResizeQuietMs = 2000;
constexpr int kSmallestWidth = 960;    // the editor still fits, at its smallest scale
constexpr int kSmallestHeight = 540;

// Requests, from any thread.
std::atomic<bool> g_wanted{false};
std::atomic<bool> g_drawn{false};
std::atomic<bool> g_allowed{true};
std::atomic<bool> g_lent{false};      // record mode: the cursor is the game's
std::atomic<bool> g_grab{false};
std::atomic<bool> g_release{false};
std::atomic<ULONGLONG> g_drag_heard{0};
std::atomic<bool> g_minimise{false};
std::atomic<bool> g_close{false};
std::atomic<uint64_t> g_resize{0};   // width << 32 | height asked for; 0: nothing to do
std::atomic<int> g_grab_edges{0};    // BeginResize: the sides to drag (window_edge bits)
std::atomic<bool> g_full_screen{false};
std::atomic<bool> g_stop{false};
std::atomic<bool> g_found{false};
std::atomic<bool> g_running{false};
std::atomic<HWND> g_hwnd{nullptr};     // the game's window as the keeper last found it

// Where the cursor was when the bar or a side was pressed, read on the pressing thread at once:
// the keeper wakes a few milliseconds later, by when the cursor has moved on, and a window
// placed from there jumps by as much. x in the low half, y in the high; with what was seen
// then, as kPress bits.
std::atomic<uint64_t> g_press{0};
std::atomic<int> g_press_bits{0};
constexpr int kPressRead = 1;    // the cursor was read (in the window's pixels)
constexpr int kPressFront = 2;   // a window of the game was in front
constexpr int kPressRaw = 4;     // the flight's raw input had the left button down
constexpr int kPressAsync = 8;   // the system's key state had it down

// Windows 10's functions to compare a thread's DPI awareness with a window's, looked up by the
// keeper when it starts (Keeper), so that a pressing thread never has to ask the loader.
using PressThreadContextFn = void*(WINAPI*)();
using PressWindowContextFn = void*(WINAPI*)(HWND);
using PressEqualContextsFn = BOOL(WINAPI*)(void*, void*);
std::atomic<PressThreadContextFn> g_thread_context{nullptr};
std::atomic<PressWindowContextFn> g_window_context{nullptr};
std::atomic<PressEqualContextsFn> g_equal_contexts{nullptr};

// The calling thread reads the cursor in the window's pixels, as the keeper does (it takes the
// window's DPI awareness): a thread with an awareness of its own reads other numbers on a
// scaled screen. True too when Windows cannot say.
bool SamePixelsAsWindow(HWND hwnd) {
  const PressThreadContextFn thread_context = g_thread_context.load();
  const PressWindowContextFn window_context = g_window_context.load();
  const PressEqualContextsFn equal = g_equal_contexts.load();
  if (!hwnd || !thread_context || !window_context || !equal) return true;
  void* const theirs = window_context(hwnd);
  return !theirs || equal(thread_context(), theirs) != FALSE;
}

// The cursor and the left button, as they are at a press of the bar or a side.
void NotePress() {
  int bits = 0;
  POINT cursor{};
  if (SamePixelsAsWindow(g_hwnd.load()) && GetCursorPos(&cursor)) {
    const uint64_t low = static_cast<uint32_t>(cursor.x);
    const uint64_t high = static_cast<uint32_t>(cursor.y);
    g_press.store(low | (high << 32));
    bits |= kPressRead;
  }
  const HWND front = GetForegroundWindow();
  DWORD pid = 0;
  if (front) GetWindowThreadProcessId(front, &pid);
  if (front && pid == GetCurrentProcessId()) bits |= kPressFront;
  if (fly::ButtonDown(0)) bits |= kPressRaw;
  if ((fly::AsyncButtons() & 1u) != 0) bits |= kPressAsync;
  g_press_bits.store(bits);
}

PixelPoint Pressed() {
  const uint64_t packed = g_press.load();
  PixelPoint point;
  point.x = static_cast<int>(static_cast<int32_t>(static_cast<uint32_t>(packed)));
  point.y = static_cast<int>(static_cast<int32_t>(static_cast<uint32_t>(packed >> 32)));
  return point;
}

const char* YesNo(bool yes) { return yes ? "yes" : "no"; }

// Wakes the thread. Made once and never closed: a call from one of the game's threads may
// still be setting it while the plugin goes, and a closed handle's number can by then be
// another object's.
std::atomic<HANDLE> g_wake{nullptr};

std::mutex g_life;            // starting and stopping the thread
HANDLE g_thread = nullptr;
bool g_closed = false;        // Shutdown has run: nothing starts again

std::mutex g_state_mutex;     // the thread's last look at the window, for Get
State g_state;
ULONGLONG g_state_at = 0;

void Wake() {
  if (const HANDLE wake = g_wake.load()) SetEvent(wake);
}

PixelRect FromRect(const RECT& r) { return {r.left, r.top, r.right, r.bottom}; }
RECT ToRect(const PixelRect& r) { return {r.left, r.top, r.right, r.bottom}; }

bool Same(const PixelRect& a, const PixelRect& b) {
  return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

std::string RectText(const PixelRect& r) {
  char text[64];
  sprintf_s(text, "%dx%d at %d,%d", r.width(), r.height(), r.left, r.top);
  return text;
}

// Windows 10's functions for each window's own DPI, looked up rather than linked so that
// the plugin loads without them; it then uses the system's DPI.
struct Dpi {
  using WindowContextFn = void*(WINAPI*)(HWND);
  using SetThreadContextFn = void*(WINAPI*)(void*);
  using ForWindowFn = UINT(WINAPI*)(HWND);
  using AdjustFn = BOOL(WINAPI*)(RECT*, DWORD, BOOL, DWORD, UINT);
  WindowContextFn window_context = nullptr;
  SetThreadContextFn set_thread_context = nullptr;
  ForWindowFn for_window = nullptr;
  AdjustFn adjust = nullptr;
};

struct Search {
  DWORD pid = 0;
  HWND found = nullptr;
};

BOOL CALLBACK EachWindow(HWND hwnd, LPARAM param) {
  Search* search = reinterpret_cast<Search*>(param);
  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  if (pid != search->pid || !IsWindowVisible(hwnd)) return TRUE;
  wchar_t name[64] = {};
  if (GetClassNameW(hwnd, name, 64) == 0 || std::wcscmp(name, kWindowClass) != 0) return TRUE;
  search->found = hwnd;
  return FALSE;
}

// How a drag of the bar ended: the button was let go, the editor stopped saying it was held, or
// something else came first.
enum class DragEnd { LetGo, Quiet, Cut };

// Everything that touches the window, on the module's own thread only.
class Keeper {
 public:
  Keeper() {
    if (const HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
      const auto find = [user32](const char* name) { return GetProcAddress(user32, name); };
      dpi_.window_context = reinterpret_cast<Dpi::WindowContextFn>(find("GetWindowDpiAwarenessContext"));
      dpi_.set_thread_context = reinterpret_cast<Dpi::SetThreadContextFn>(find("SetThreadDpiAwarenessContext"));
      dpi_.for_window = reinterpret_cast<Dpi::ForWindowFn>(find("GetDpiForWindow"));
      dpi_.adjust = reinterpret_cast<Dpi::AdjustFn>(find("AdjustWindowRectExForDpi"));
      g_thread_context.store(reinterpret_cast<PressThreadContextFn>(find("GetThreadDpiAwarenessContext")));
      g_window_context.store(reinterpret_cast<PressWindowContextFn>(find("GetWindowDpiAwarenessContext")));
      g_equal_contexts.store(reinterpret_cast<PressEqualContextsFn>(find("AreDpiAwarenessContextsEqual")));
    }
  }

  DWORD Wait() const { return dragging_ || resizing_ ? kFollowMs : kLookMs; }

  void Step() {
    if (Locate()) {
      if (g_close.exchange(false)) CloseGame();
      if (g_minimise.exchange(false)) MinimiseWindow();
      FollowDrag();
      if (g_wanted.load() && g_drawn.load() && g_allowed.load()) {
        Take();
      } else if (taken_) {
        Give();
      }
      KeepCursor();
      // A new size or a click on full screen waits here until the game has caught up with the
      // size before (MaySize).
      if (g_resize.load() && MaySize()) {
        if (const uint64_t size = g_resize.exchange(0)) {
          ResizeClient(static_cast<int>(size >> 32), static_cast<int>(size & 0xFFFFFFFFu));
        }
      }
      if (g_full_screen.load() && MaySize() && g_full_screen.exchange(false)) ToggleFull();
    } else {
      // Nothing to do them to: they are not kept for a window found later.
      g_close.store(false);
      g_minimise.store(false);
      g_grab.store(false);
      g_grab_edges.store(0);
      g_resize.store(0);
      g_full_screen.store(false);
    }
    Publish();
  }

  // On the way out the game's cursor and frame go back.
  void Finish() {
    if (dragging_) StopDragging(DragEnd::Cut, "the plugin is going");
    dragging_ = false;
    resizing_ = false;
    if (Locate()) native_cursor::Give();
    if (taken_ && Locate()) Give();
    Publish();
  }

 private:
  bool Locate() {
    if (hwnd_ && IsWindow(hwnd_)) return true;
    if (hwnd_) {
      log::Line("window: the game's window is gone");
      hwnd_ = nullptr;
      g_hwnd.store(nullptr);
      taken_ = false;
      StopDragging(DragEnd::Cut, "the game's window went");
      resizing_ = false;
      g_found.store(false);
      native_cursor::Forget();
    }
    const ULONGLONG now = GetTickCount64();
    if (now < next_search_) return false;
    next_search_ = now + kSearchMs;
    Search search;
    search.pid = GetCurrentProcessId();
    EnumWindows(&EachWindow, reinterpret_cast<LPARAM>(&search));
    if (!search.found) return false;
    hwnd_ = search.found;
    g_hwnd.store(hwnd_);
    MatchDpi();
    g_found.store(true);
    PixelRect window;
    PixelRect client;
    if (Geometry(&window, &client)) {
      log::Line("window: found the game's window 0x%llX, style 0x%08X, client %s",
                static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(hwnd_)), ReadStyle().style,
                RectText(client).c_str());
    }
    return true;
  }

  // This thread takes the window's own DPI awareness, so that the cursor, the window's
  // rectangles and the frame Windows computes for it are all in the same pixels.
  void MatchDpi() {
    if (!dpi_.window_context || !dpi_.set_thread_context) return;
    if (void* context = dpi_.window_context(hwnd_)) dpi_.set_thread_context(context);
  }

  // Reading these sends nothing to the window's thread.
  bool Geometry(PixelRect* window, PixelRect* client) const {
    RECT outer{};
    RECT inner{};
    POINT origin{0, 0};
    if (!GetWindowRect(hwnd_, &outer) || !GetClientRect(hwnd_, &inner) || !ClientToScreen(hwnd_, &origin)) return false;
    *window = FromRect(outer);
    *client = {origin.x, origin.y, origin.x + inner.right, origin.y + inner.bottom};
    return true;
  }

  WindowStyle ReadStyle() const {
    return {static_cast<uint32_t>(GetWindowLongPtrW(hwnd_, GWL_STYLE)),
            static_cast<uint32_t>(GetWindowLongPtrW(hwnd_, GWL_EXSTYLE))};
  }

  // The frame Windows draws for a style, as insets around the client.
  FrameInsets FrameFor(WindowStyle style) const {
    RECT r{0, 0, 100, 100};
    const BOOL menu = GetMenu(hwnd_) != nullptr ? TRUE : FALSE;
    const UINT dpi = dpi_.for_window ? dpi_.for_window(hwnd_) : 0;
    const BOOL ok = dpi && dpi_.adjust ? dpi_.adjust(&r, style.style, menu, style.ex, dpi)
                                       : AdjustWindowRectEx(&r, style.style, menu, style.ex);
    if (!ok) return {};
    return {-r.left, -r.top, r.right - 100, r.bottom - 100};
  }

  void Problem(const char* format, ...) {
    char text[256];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    if (problem_ == text) return;
    problem_ = text;
    log::Line("window: %s", text);
  }

  bool SetLong(int index, uint32_t value) {
    SetLastError(0);
    if (SetWindowLongPtrW(hwnd_, index, static_cast<LONG_PTR>(static_cast<LONG>(value))) == 0) {
      const DWORD error = GetLastError();
      if (error != 0) {
        Problem("SetWindowLongPtr(%s, 0x%08X) failed (%lu)", index == GWL_STYLE ? "GWL_STYLE" : "GWL_EXSTYLE", value,
                error);
        return false;
      }
    }
    return true;
  }

  // Each of these waits until the window's thread has handled the style's messages.
  bool SetStyle(WindowStyle style) {
    if (ReadStyle().style != style.style && !SetLong(GWL_STYLE, style.style)) return false;
    // Read again: Windows adjusts the raised edge to the new style by itself.
    if (ReadStyle().ex != style.ex && !SetLong(GWL_EXSTYLE, style.ex)) return false;
    return true;
  }

  // Gives the window `style`, placed so that its client is at `client` inside a frame of
  // `insets`. A style takes effect on the window only with SWP_FRAMECHANGED, so the new
  // frame and the new place come in one step and the client never changes size on the way.
  // If the client comes out anywhere else after all, the window is put right once.
  bool Reframe(WindowStyle style, FrameInsets insets, PixelRect client) {
    if (!SetStyle(style)) return false;
    const PixelRect target = WindowAround(client, insets);
    if (!SetWindowPos(hwnd_, nullptr, target.left, target.top, target.width(), target.height(),
                      kPlace | SWP_FRAMECHANGED)) {
      Problem("SetWindowPos with the new frame failed (%lu)", GetLastError());
      return false;
    }
    PixelRect window;
    PixelRect now;
    if (!Geometry(&window, &now) || Same(now, client)) return true;
    ++corrections_;
    log::Line("window: the client came out %s instead of %s: put right", RectText(now).c_str(),
              RectText(client).c_str());
    const PixelRect fixed = CorrectedWindow(window, now, client);
    SetWindowPos(hwnd_, nullptr, fixed.left, fixed.top, fixed.width(), fixed.height(), kPlace);
    if (Geometry(&window, &now) && !Same(now, client)) {
      Problem("the client is %s and should be %s", RectText(now).c_str(), RectText(client).c_str());
    }
    return true;
  }

  void Take() {
    // A minimised window has no client on the screen to keep in place: it is done when it
    // comes back.
    if (IsIconic(hwnd_)) return;
    const WindowStyle now = ReadStyle();
    if (!HasFrame(now)) {
      if (!taken_ && !bare_noted_) {
        log::Line("window: no frame of the game's own (style 0x%08X): left as it is", now.style);
        bare_noted_ = true;
      }
      return;
    }
    if (IsZoomed(hwnd_)) {
      Problem("the game's window is maximised: it keeps its frame");
      return;
    }
    PixelRect window;
    PixelRect client;
    if (!Geometry(&window, &client) || client.width() <= 0 || client.height() <= 0) return;
    // The frame to put back is the one the window has now. When the game put its own frame
    // back since the last time, that one is taken instead.
    const bool again = taken_;
    game_ = now;
    insets_ = RestoreInsets(InsetsOf(window, client), FrameFor(now));
    client_at_take_ = client;
    taken_ = true;
    const WindowStyle bare = Borderless(now);
    if (!Reframe(bare, FrameFor(bare), client)) return;
    if (again) {
      ++retakes_;
    } else {
      ++takes_;
    }
    log::Line("window: frame taken off%s: style 0x%08X to 0x%08X, client %s (frame %d %d %d %d)",
              again ? " again, the game had put it back" : "", now.style, bare.style, RectText(client).c_str(),
              insets_.left, insets_.top, insets_.right, insets_.bottom);
  }

  void Give() {
    const WindowStyle now = ReadStyle();
    if (HasFrame(now)) {
      log::Line("window: the game had put a frame back itself (style 0x%08X): left as it is", now.style);
      taken_ = false;
      return;
    }
    const WindowStyle back = Restored(now, game_);
    bool done = false;
    if (IsIconic(hwnd_)) {
      done = GiveMinimised(back);
    } else if (IsZoomed(hwnd_)) {
      // Maximised (by the game: the plugin's style has no maximise box), it keeps its place.
      done = SetStyle(back) &&
             SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0, kPlace | SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
    } else {
      PixelRect window;
      PixelRect client;
      done = Geometry(&window, &client) && Reframe(back, insets_, client);
    }
    if (!done) return;   // tried again at the next look
    taken_ = false;
    ++gives_;
    log::Line("window: frame put back: style 0x%08X", back.style);
  }

  // A minimised window keeps the rectangle it comes back to in its placement. That one gets
  // the frame around it, so that the client comes back as large as it went.
  bool GiveMinimised(WindowStyle back) {
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    if (!GetWindowPlacement(hwnd_, &placement)) {
      Problem("GetWindowPlacement failed (%lu)", GetLastError());
      return false;
    }
    if (!SetStyle(back)) return false;
    placement.rcNormalPosition = ToRect(WindowAround(FromRect(placement.rcNormalPosition), insets_));
    placement.showCmd = SW_SHOWMINNOACTIVE;
    if (!SetWindowPlacement(hwnd_, &placement)) {
      Problem("SetWindowPlacement failed (%lu)", GetLastError());
      return false;
    }
    return true;
  }

  // While the editor is up and has drawn a frame, the system's cursor shows its shapes over the
  // picture (plugin/native_cursor.h); otherwise the game has its own cursor. Once it is so, a
  // call costs next to nothing; one the window's thread did not answer in time is tried again
  // at a later look.
  void KeepCursor() {
    if (g_wanted.load() && g_drawn.load() && !g_lent.load()) {
      native_cursor::Take(reinterpret_cast<uintptr_t>(hwnd_));
    } else {
      native_cursor::Give();
    }
  }

  void FollowDrag() {
    if (g_grab.exchange(false)) StartDragging();
    if (const int edges = g_grab_edges.exchange(0)) StartResizing(edges);
    if (resizing_) {
      FollowResize();
      return;
    }
    if (!dragging_) {
      g_release.store(false);
      return;
    }
    const bool let_go = g_release.exchange(false);
    // Read in this order, the time last heard is never after now.
    const ULONGLONG heard = g_drag_heard.load();
    const ULONGLONG now = GetTickCount64();
    const bool quiet = now > heard && now - heard > kDragQuietMs;
    if (IsIconic(hwnd_) || IsZoomed(hwnd_)) {
      StopDragging(DragEnd::Cut, IsIconic(hwnd_) ? "the window was minimised" : "the window was maximised");
      return;
    }
    FollowCursor();
    if (let_go) {
      StopDragging(DragEnd::LetGo, "let go");
    } else if (quiet) {
      StopDragging(DragEnd::Quiet, "the editor stopped saying the button was held");
    }
  }

  // Each refusal and each drag begun goes in the log, with what was seen of the left button at
  // the press: a drag that does not end when the button comes up is told apart by it.
  void StartDragging() {
    if (dragging_) StopDragging(DragEnd::Cut, "the bar was pressed again");
    const int bits = g_press_bits.load();
    const bool early = (bits & kPressRead) != 0;
    const char* refused = nullptr;
    PixelRect window;
    PixelRect client;
    PixelRect monitor;
    PixelRect work;
    POINT cursor{};
    RECT rect{};
    if (IsIconic(hwnd_)) {
      refused = "the window is minimised";
    } else if (IsZoomed(hwnd_)) {
      refused = "the window is maximised";
    } else if (resizing_) {
      refused = "a side or a corner is held";
    } else if (Geometry(&window, &client) && Screen(&monitor, &work) && FillsScreen(client, monitor, work)) {
      // A picture that fills its screen stays put, as a maximised window does.
      refused = "the picture fills its screen";
    } else if (!early && !GetCursorPos(&cursor)) {
      refused = "the cursor cannot be read";
    } else if (!GetWindowRect(hwnd_, &rect)) {
      refused = "the window's place cannot be read";
    }
    if (refused) {
      ++drags_refused_;
      drag_end_ = std::string("refused: ") + refused;
      log::Line("window: a drag of the bar was refused: %s", refused);
      return;
    }
    press_ = early ? Pressed() : PixelPoint{cursor.x, cursor.y};
    last_press_ = press_;
    window_at_press_ = {rect.left, rect.top};
    sent_ = window_at_press_;
    dragging_ = true;
    ++drags_;
    drag_end_.clear();
    log::Line("window: drag of the bar begun, pressed at %d,%d (read %s), window at %d,%d; game in front: %s; left "
              "button down: raw input %s, system %s",
              press_.x, press_.y, early ? "at the press" : "late, by the keeper", window_at_press_.x,
              window_at_press_.y, YesNo((bits & kPressFront) != 0), YesNo((bits & kPressRaw) != 0),
              YesNo((bits & kPressAsync) != 0));
  }

  void FollowCursor() {
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return;
    const PixelPoint at = DragPosition(window_at_press_, press_, {cursor.x, cursor.y});
    if (at.x == sent_.x && at.y == sent_.y) return;
    // Posted to the window's thread rather than sent: this thread does not wait on it either.
    if (SetWindowPos(hwnd_, nullptr, at.x, at.y, 0, 0, kPlace | SWP_NOSIZE | SWP_ASYNCWINDOWPOS)) {
      sent_ = at;
      ++moves_;
    }
  }

  // Every end goes in the log with its reason, whether the window moved or not.
  void StopDragging(DragEnd how, const char* why) {
    if (!dragging_) return;
    dragging_ = false;
    switch (how) {
      case DragEnd::LetGo:
        ++drags_let_go_;
        break;
      case DragEnd::Quiet:
        ++drags_quiet_;
        break;
      case DragEnd::Cut:
        ++drags_cut_;
        break;
    }
    drag_end_ = why;
    log::Line("window: drag of the bar ended (%s): window from %d,%d to %d,%d", why, window_at_press_.x,
              window_at_press_.y, sent_.x, sent_.y);
  }

  void StartResizing(int edges) {
    if (IsIconic(hwnd_) || IsZoomed(hwnd_)) return;
    StopDragging(DragEnd::Cut, "a side or a corner was taken");
    const bool early = (g_press_bits.load() & kPressRead) != 0;
    POINT cursor{};
    PixelRect window;
    PixelRect client;
    if ((!early && !GetCursorPos(&cursor)) || !Geometry(&window, &client)) return;
    // A picture that fills its screen keeps its size, as a maximised window does (EdgesAt): the
    // editor takes no hold of its sides then, and an older press that does is refused here.
    PixelRect monitor;
    PixelRect work;
    if (Screen(&monitor, &work) && FillsScreen(client, monitor, work)) {
      log::Line("window: a resize was refused: the picture fills its screen");
      return;
    }
    resize_press_ = early ? Pressed() : PixelPoint{cursor.x, cursor.y};
    last_press_ = resize_press_;
    resize_from_ = client;
    resize_insets_ = InsetsOf(window, client);
    resize_edges_ = edges;
    resize_sent_ = client;
    resize_sent_at_ = GetTickCount64();
    resize_cursor_ = resize_press_;
    resize_moved_at_ = resize_sent_at_;
    resize_to_ = {client.width(), client.height()};
    resizing_ = true;
  }

  // The client follows the cursor with the sides held. Posted to the window's thread like a
  // drag, so this thread does not wait on it; the game resizes its picture after each.
  void FollowResize() {
    const bool let_go = g_release.exchange(false);
    const ULONGLONG heard = g_drag_heard.load();
    const ULONGLONG now = GetTickCount64();
    const bool quiet = now > heard && now - heard > kResizeQuietMs;
    if (IsIconic(hwnd_) || IsZoomed(hwnd_)) {
      resizing_ = false;
      return;
    }
    POINT cursor{};
    if (GetCursorPos(&cursor) && (cursor.x != resize_cursor_.x || cursor.y != resize_cursor_.y)) {
      resize_cursor_ = {cursor.x, cursor.y};
      resize_moved_at_ = now;
    }
    const PixelRect wanted =
        DraggedClient(resize_from_, resize_edges_, resize_press_, resize_cursor_, kSmallestWidth, kSmallestHeight);
    resize_to_ = {wanted.width(), wanted.height()};
    const bool done = let_go || quiet;
    const bool due = now - resize_sent_at_ >= kResizeEveryMs || now - resize_moved_at_ >= kResizeRestMs;
    if (!Same(wanted, resize_sent_) && (done || due)) {
      const PixelRect target = WindowAround(wanted, resize_insets_);
      if (SetWindowPos(hwnd_, nullptr, target.left, target.top, target.width(), target.height(),
                       kPlace | SWP_ASYNCWINDOWPOS)) {
        resize_sent_ = wanted;
        resize_sent_at_ = now;
        ++resize_steps_;
      }
    }
    if (!done) return;
    resizing_ = false;
    if (!Same(resize_sent_, resize_from_)) {
      NoteSizeChange();
      if (taken_) client_at_take_ = resize_sent_;
      log::Line("window: picture resized by hand from %s to %s", RectText(resize_from_).c_str(),
                RectText(resize_sent_).c_str());
    }
  }

  // Fills the screen's work area, so the taskbar stays in view, or goes back to what it was
  // before (or 1280x720 around the middle, when it was never anything else here); see
  // core/window_frame.h, ToggledFullScreen.
  void ToggleFull() {
    if (IsIconic(hwnd_) || IsZoomed(hwnd_) || resizing_) return;
    StopDragging(DragEnd::Cut, "full screen");
    PixelRect window;
    PixelRect client;
    PixelRect monitor;
    PixelRect work;
    if (!Geometry(&window, &client) || !Screen(&monitor, &work)) return;
    const FrameInsets insets = InsetsOf(window, client);
    const FullScreenMove move = ToggledFullScreen(client, insets, monitor, work, restore_);
    const PixelRect target = WindowAround(move.client, insets);
    if (!SetWindowPos(hwnd_, nullptr, target.left, target.top, target.width(), target.height(), kPlace)) {
      Problem("SetWindowPos for full screen failed (%lu)", GetLastError());
      return;
    }
    // Only once the window has moved: a full screen that did not happen has nothing to go back to.
    if (move.entering) restore_ = client;
    PixelRect now;
    Geometry(&window, &now);
    if (taken_) client_at_take_ = now;
    NoteSizeChange();
    log::Line("window: %s, picture %s (work area %s)", move.entering ? "full screen" : "out of full screen",
              RectText(now).c_str(), RectText(work).c_str());
  }

  // Each size change the window is given, for MaySize.
  void NoteSizeChange() {
    ++resizes_;
    settle_ = {GetTickCount64(), overlay::Get().presents};
  }

  // Whether the editor may give the window another size now (core/window_frame.h, MaySizeAgain):
  // the game's picture is the client's size again and frames come.
  bool MaySize() {
    PixelRect window;
    PixelRect client;
    const overlay::State picture = overlay::Get();
    const bool caught_up = Geometry(&window, &client) && picture.width == static_cast<uint32_t>(client.width()) &&
                           picture.height == static_cast<uint32_t>(client.height());
    return MaySizeAgain(settle_, GetTickCount64(), caught_up, picture.presents);
  }

  void MinimiseWindow() {
    StopDragging(DragEnd::Cut, "minimised from the editor");
    ShowWindowAsync(hwnd_, SW_MINIMIZE);
    log::Line("window: minimised from the editor");
  }

  // The screen the window is on, whole and without the taskbar.
  bool Screen(PixelRect* monitor, PixelRect* work) const {
    const HMONITOR screen = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!screen || !GetMonitorInfoW(screen, &info)) return false;
    *monitor = FromRect(info.rcMonitor);
    *work = FromRect(info.rcWork);
    return true;
  }

  // Gives the client area a new size, and with it the game's picture. Waits until the window's
  // thread has handled the move, as Reframe does; the game resizes its swap chain on its own
  // thread afterwards.
  void ResizeClient(int width, int height) {
    asked_ = {width, height};
    if (IsIconic(hwnd_) || IsZoomed(hwnd_)) {
      Problem("the picture cannot be resized while the window is %s", IsIconic(hwnd_) ? "minimised" : "maximised");
      return;
    }
    StopDragging(DragEnd::Cut, "the picture was resized");
    PixelRect window;
    PixelRect client;
    PixelRect monitor;
    PixelRect work;
    if (!Geometry(&window, &client) || !Screen(&monitor, &work)) {
      Problem("the window's place cannot be read to resize it (%lu)", GetLastError());
      return;
    }
    const FrameInsets insets = InsetsOf(window, client);
    const PixelRect wanted = ResizedClient(client, insets, width, height, monitor, work);
    const PixelRect target = WindowAround(wanted, insets);
    if (!SetWindowPos(hwnd_, nullptr, target.left, target.top, target.width(), target.height(), kPlace)) {
      Problem("SetWindowPos to resize the picture failed (%lu)", GetLastError());
      return;
    }
    PixelRect now;
    if (Geometry(&window, &now) && !Same(now, wanted)) {
      ++corrections_;
      const PixelRect fixed = CorrectedWindow(window, now, wanted);
      SetWindowPos(hwnd_, nullptr, fixed.left, fixed.top, fixed.width(), fixed.height(), kPlace);
      Geometry(&window, &now);
    }
    if (taken_) client_at_take_ = now;
    NoteSizeChange();
    log::Line("window: picture resized from %s to %s", RectText(client).c_str(), RectText(now).c_str());
    if (!Same(now, wanted)) {
      Problem("the picture came out %s and should be %s", RectText(now).c_str(), RectText(wanted).c_str());
    }
  }

  void CloseGame() {
    if (PostMessageW(hwnd_, WM_CLOSE, 0, 0)) {
      log::Line("window: asked the game to close (WM_CLOSE)");
    } else {
      Problem("posting WM_CLOSE failed (%lu)", GetLastError());
    }
  }

  void Publish() {
    State state;
    state.found = hwnd_ != nullptr;
    state.window = reinterpret_cast<uintptr_t>(hwnd_);
    if (hwnd_) {
      state.window_thread = GetWindowThreadProcessId(hwnd_, nullptr);
      const WindowStyle now = ReadStyle();
      state.style = now.style;
      state.ex = now.ex;
      state.borderless = !HasFrame(now);
      state.minimised = IsIconic(hwnd_) != FALSE;
      state.maximised = IsZoomed(hwnd_) != FALSE;
      Geometry(&state.window_rect, &state.client);
      Screen(&state.monitor, &state.work);
      state.full_screen = state.client.width() > 0 && FillsScreen(state.client, state.monitor, state.work);
    }
    state.asked = asked_;
    state.resizes = resizes_;
    state.resizing = resizing_;
    state.resize_to = resizing_ ? resize_to_ : PixelSize{};
    state.taken = taken_;
    state.game_style = game_.style;
    state.game_ex = game_.ex;
    state.client_at_take = client_at_take_;
    state.insets = insets_;
    state.dragging = dragging_;
    state.press = last_press_;
    state.drags = drags_;
    state.drags_refused = drags_refused_;
    state.drags_let_go = drags_let_go_;
    state.drags_quiet = drags_quiet_;
    state.drags_cut = drags_cut_;
    state.drag_end = drag_end_;
    state.takes = takes_;
    state.retakes = retakes_;
    state.gives = gives_;
    state.moves = moves_;
    state.corrections = corrections_;
    state.problem = problem_;
    std::lock_guard<std::mutex> lock(g_state_mutex);
    g_state = state;
    g_state_at = GetTickCount64();
  }

  Dpi dpi_;
  HWND hwnd_ = nullptr;
  ULONGLONG next_search_ = 0;
  bool taken_ = false;           // the frame is off because of the plugin
  bool bare_noted_ = false;
  WindowStyle game_;             // the game's style, frame bits and all, to put back
  FrameInsets insets_;           // the game's frame around its client
  PixelRect client_at_take_;
  bool dragging_ = false;
  PixelPoint press_;             // the cursor when the bar was pressed
  PixelPoint window_at_press_;
  PixelPoint sent_;              // where the window was last sent
  PixelPoint last_press_;        // the cursor when the bar or a side was last pressed
  uint64_t drags_ = 0;
  uint64_t drags_refused_ = 0;
  uint64_t drags_let_go_ = 0;
  uint64_t drags_quiet_ = 0;
  uint64_t drags_cut_ = 0;
  std::string drag_end_;         // how the last drag ended, or why the last one was refused
  uint64_t takes_ = 0;
  uint64_t retakes_ = 0;
  uint64_t gives_ = 0;
  uint64_t moves_ = 0;
  uint64_t corrections_ = 0;
  PixelSize asked_;
  uint64_t resizes_ = 0;
  SizeSettle settle_;            // the last size change, for MaySize
  bool resizing_ = false;        // a side or a corner is held
  int resize_edges_ = 0;
  PixelPoint resize_press_;      // the cursor when it was pressed
  PixelPoint resize_cursor_;     // and the last time it moved
  ULONGLONG resize_moved_at_ = 0;
  PixelRect resize_from_;        // the client then
  FrameInsets resize_insets_;
  PixelRect resize_sent_;        // the client last sent
  ULONGLONG resize_sent_at_ = 0;
  PixelSize resize_to_;
  uint64_t resize_steps_ = 0;
  PixelRect restore_;            // the client before full screen
  std::string problem_;
};

DWORD WINAPI Run(LPVOID) {
  Keeper keeper;
  while (!g_stop.load()) {
    WaitForSingleObject(g_wake.load(), keeper.Wait());
    if (g_stop.load()) break;
    keeper.Step();
  }
  keeper.Finish();
  return 0;
}

void Start() {
  std::lock_guard<std::mutex> lock(g_life);
  if (g_thread || g_closed) return;
  if (!g_wake.load()) g_wake.store(CreateEventW(nullptr, FALSE, FALSE, nullptr));
  if (!g_wake.load()) {
    log::Line("window: no event to wake the window's keeper with (%lu)", GetLastError());
    return;
  }
  g_stop.store(false);
  g_thread = CreateThread(nullptr, 0, &Run, nullptr, 0, nullptr);
  if (!g_thread) {
    log::Line("window: the window's keeper did not start (%lu)", GetLastError());
    return;
  }
  g_running.store(true);
}

}  // namespace

void Want(bool borderless) {
  if (borderless) Start();
  g_wanted.store(borderless);
  // Gone, the editor has to draw a frame again before the window loses its frame again.
  if (!borderless) g_drawn.store(false);
  Wake();
}

void Drawn() {
  if (!g_drawn.exchange(true)) Wake();
}

void Allow(bool allowed) {
  g_allowed.store(allowed);
  Wake();
}

void LendCursor(bool lend) {
  g_lent.store(lend);
  Wake();
}

void BeginDrag() {
  NotePress();
  g_drag_heard.store(GetTickCount64());
  g_release.store(false);
  g_grab.store(true);
  Wake();
}

void Drag() {
  g_drag_heard.store(GetTickCount64());
  Wake();
}

void EndDrag() {
  g_release.store(true);
  Wake();
}

void Minimise() {
  g_minimise.store(true);
  Wake();
}

void Close() {
  g_close.store(true);
  Wake();
}

void Resize(int width, int height) {
  if (width <= 0 || height <= 0) return;
  Start();
  g_resize.store(static_cast<uint64_t>(static_cast<uint32_t>(width)) << 32 | static_cast<uint32_t>(height));
  Wake();
}

void BeginResize(int edges) {
  if (edges == 0) return;
  NotePress();
  g_drag_heard.store(GetTickCount64());
  g_release.store(false);
  g_grab_edges.store(edges);
  Wake();
}

void ToggleFullScreen() {
  Start();
  g_full_screen.store(true);
  Wake();
}

bool Found() { return g_found.load(); }

bool InFront() {
  const HWND front = GetForegroundWindow();
  DWORD pid = 0;
  if (front) GetWindowThreadProcessId(front, &pid);
  return front != nullptr && pid == GetCurrentProcessId();
}

State Get() {
  State state;
  {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    state = g_state;
    state.age_ms = g_state_at ? GetTickCount64() - g_state_at : 0;
  }
  state.running = g_running.load();
  state.wanted = g_wanted.load();
  state.drawn = g_drawn.load();
  state.allowed = g_allowed.load();
  return state;
}

bool Shutdown() {
  {
    std::lock_guard<std::mutex> lock(g_life);
    g_closed = true;
    if (g_thread) {
      g_stop.store(true);
      Wake();
      if (WaitForSingleObject(g_thread, kJoinMs) != WAIT_OBJECT_0) {
        // The cursor's hooks and subclass stay in too: the keeper may still be using them.
        log::Line("window: the keeper still waits on the game's window after %lu ms", kJoinMs);
        return false;
      }
      CloseHandle(g_thread);
      g_thread = nullptr;
      g_running.store(false);
      g_found.store(false);
    }
  }
  // The keeper gave the game its cursor back where it could; what is left comes out here. Not
  // under g_life: it may wait on the window's thread.
  return native_cursor::Shutdown();
}

}  // namespace bf6d::game_window
