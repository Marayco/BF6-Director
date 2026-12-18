#include "plugin/native_cursor.h"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <mutex>

#include "imgui.h"
#include "plugin/log.h"
#include "kinhook/core/types.hpp"
#include "kinhook/hooks/iat_hook.hpp"

namespace bf6d::native_cursor {
namespace {

using ShowFn = int(WINAPI*)(BOOL show);
using SetFn = HCURSOR(WINAPI*)(HCURSOR cursor);

constexpr UINT kAnswerMs = 500;          // the window's thread is waited for this long at most
constexpr ULONGLONG kAskAgainMs = 500;   // and asked again no sooner than this when it did not answer
constexpr DWORD kDrainMs = 3000;
constexpr DWORD kGraceMs = 50;
// The display count moves by one a ShowCursor call: no more calls than this in one go.
constexpr int kMostSteps = 256;

// Calls inside the window procedure or a detour of this file, so that Shutdown can wait for
// them to leave.
std::atomic<int> g_inside{0};
struct Inside {
  Inside() { g_inside.fetch_add(1, std::memory_order_acq_rel); }
  ~Inside() { g_inside.fetch_sub(1, std::memory_order_acq_rel); }
};

// The game's imports routed through the plugin.
enum Hook : int { kShowHook = 0, kSetHook, kHookCount };
constexpr const char* kHookFunctions[kHookCount] = {"ShowCursor", "SetCursor"};
constexpr const char* kHookNames[kHookCount] = {"the game's ShowCursor", "the game's SetCursor"};
kinhook::hooks::IatHook g_hook[kHookCount];
uintptr_t g_hook_detour[kHookCount] = {};

// What the keeper (Take, Give, Forget) and Shutdown change, one at a time. Never taken on the
// window's thread nor on a drawing thread: the keeper holds it while it waits on the window's
// thread.
std::mutex g_control;
bool g_tried = false;            // the hooks have been put in (once only)
bool g_subclassed = false;
bool g_closed = false;           // Shutdown has run: nothing goes in again
bool g_out = false;              // ... and everything came out
ULONGLONG g_ask_after = 0;       // the window's thread did not answer: not asked again before this

std::mutex g_text;               // g_problem
std::string g_problem;

// Read on any thread.
std::atomic<bool> g_hooks{false};          // at least one of the game's calls goes through the plugin
std::atomic<bool> g_installed{false};      // g_subclassed, for the drawing thread
std::atomic<HWND> g_window{nullptr};
std::atomic<LONG_PTR> g_previous{0};       // the window procedure the subclass calls on to
std::atomic<UINT> g_shape_message{0};      // posted when the editor's shape changes
std::atomic<UINT> g_sync_message{0};       // sent to begin or end, as g_begin says
std::atomic<bool> g_begin{false};          // the keeper's wish: begun (true) or ended
std::atomic<bool> g_active{false};         // begun, on the window's thread
std::atomic<DWORD> g_window_thread{0};
std::atomic<int> g_want{ImGuiMouseCursor_Arrow};
std::atomic<uintptr_t> g_applied{0};       // the cursor set last on the window's thread
std::atomic<bool> g_applied_none{false};   // ... and it was none (the editor wanted no cursor)
std::atomic<uint64_t> g_begins{0};
std::atomic<uint64_t> g_ends{0};
std::atomic<uint64_t> g_applies{0};
std::atomic<uint64_t> g_posts{0};
std::atomic<uint64_t> g_timeouts{0};
std::atomic<uint64_t> g_shows{0};
std::atomic<uint64_t> g_shows_kept{0};
std::atomic<uint64_t> g_sets{0};
std::atomic<uint64_t> g_sets_kept{0};
std::atomic<DWORD> g_show_thread{0};
std::atomic<DWORD> g_set_thread{0};

// While active, the display count and the shape as the game believes them to be. The window's
// thread and the game's calls take this briefly; the keeper takes it after g_control.
std::mutex g_game;
int g_count = 0;
HCURSOR g_found = nullptr;       // the shape the window's thread had when it began
bool g_wished = false;           // the game asked for a shape since
HCURSOR g_wish = nullptr;

std::string StatusText(const kinhook::Status& status) {
  return std::string(kinhook::StatusCodeName(status.code)) + (status.detail.empty() ? "" : " (" + status.detail + ")");
}

void Problem(const std::string& text) {
  {
    std::lock_guard<std::mutex> lock(g_text);
    if (g_problem == text) return;
    g_problem = text;
  }
  log::Line("cursor: %s", text.c_str());
}

const char* ShapeName(int shape) {
  switch (shape) {
    case ImGuiMouseCursor_None: return "none";
    case ImGuiMouseCursor_Arrow: return "arrow";
    case ImGuiMouseCursor_TextInput: return "text";
    case ImGuiMouseCursor_ResizeAll: return "move";
    case ImGuiMouseCursor_ResizeNS: return "resize-ns";
    case ImGuiMouseCursor_ResizeEW: return "resize-ew";
    case ImGuiMouseCursor_ResizeNESW: return "resize-nesw";
    case ImGuiMouseCursor_ResizeNWSE: return "resize-nwse";
    case ImGuiMouseCursor_Hand: return "hand";
    case ImGuiMouseCursor_NotAllowed: return "not-allowed";
    default: return "unknown";
  }
}

// The system's cursor for one of Dear ImGui's shapes, as its own Win32 backend maps them; null
// for none. The system's cursors are shared: the same handle every time.
HCURSOR CursorFor(int shape) {
  const wchar_t* id = IDC_ARROW;
  switch (shape) {
    case ImGuiMouseCursor_None: return nullptr;
    case ImGuiMouseCursor_TextInput: id = IDC_IBEAM; break;
    case ImGuiMouseCursor_ResizeAll: id = IDC_SIZEALL; break;
    case ImGuiMouseCursor_ResizeEW: id = IDC_SIZEWE; break;
    case ImGuiMouseCursor_ResizeNS: id = IDC_SIZENS; break;
    case ImGuiMouseCursor_ResizeNESW: id = IDC_SIZENESW; break;
    case ImGuiMouseCursor_ResizeNWSE: id = IDC_SIZENWSE; break;
    case ImGuiMouseCursor_Hand: id = IDC_HAND; break;
    case ImGuiMouseCursor_NotAllowed: id = IDC_NO; break;
    default: break;
  }
  return LoadCursorW(nullptr, id);
}

// --- on the window's thread ---------------------------------------------------------------------
// ShowCursor, SetCursor and GetCursor here are the plugin's own imports: the real ones.

// The cursor is over the client area of `hwnd`, with no other window in front of it there.
bool PointerOver(HWND hwnd) {
  POINT point{};
  if (!GetCursorPos(&point) || WindowFromPoint(point) != hwnd) return false;
  RECT client{};
  return ScreenToClient(hwnd, &point) && GetClientRect(hwnd, &client) && PtInRect(&client, point);
}

// The display count raised as far as it takes to show, and the editor's shape set.
void Apply() {
  int count = ShowCursor(TRUE);
  if (count > 0) count = ShowCursor(FALSE);   // it showed already: as it was
  for (int i = 0; i < kMostSteps && count < 0; ++i) count = ShowCursor(TRUE);
  const HCURSOR cursor = CursorFor(g_want.load(std::memory_order_acquire));
  SetCursor(cursor);
  g_applied.store(reinterpret_cast<uintptr_t>(cursor), std::memory_order_release);
  g_applied_none.store(cursor == nullptr, std::memory_order_release);
  g_applies.fetch_add(1, std::memory_order_relaxed);
}

// From here the game's own count and shape are kept apart from the real ones (OnShowCursor,
// OnSetCursor), and the cursor shows the editor's shape.
void Begin(HWND hwnd) {
  if (g_active.load(std::memory_order_acquire)) return;
  {
    std::lock_guard<std::mutex> lock(g_game);
    // The count as it is: one up, and straight down again.
    g_count = ShowCursor(TRUE) - 1;
    ShowCursor(FALSE);
    g_found = GetCursor();
    g_wished = false;
    g_wish = nullptr;
    g_window_thread.store(GetCurrentThreadId(), std::memory_order_release);
    g_active.store(true, std::memory_order_release);
  }
  g_begins.fetch_add(1, std::memory_order_relaxed);
  if (PointerOver(hwnd)) Apply();
}

// The real count back to the game's, and the shape it last asked for (or had when it began);
// the game's calls go through again.
void End() {
  if (!g_active.load(std::memory_order_acquire)) return;
  {
    std::lock_guard<std::mutex> lock(g_game);
    g_active.store(false, std::memory_order_release);
    int count = ShowCursor(FALSE);
    for (int i = 0; i < kMostSteps && count < g_count; ++i) count = ShowCursor(TRUE);
    for (int i = 0; i < kMostSteps && count > g_count; ++i) count = ShowCursor(FALSE);
    SetCursor(g_wished ? g_wish : g_found);
  }
  g_applied.store(0, std::memory_order_release);
  g_applied_none.store(false, std::memory_order_release);
  g_ends.fetch_add(1, std::memory_order_relaxed);
}

// The plugin's procedure, in front of the game's. Everything it does not answer goes on to the
// game's as it came.
LRESULT CALLBACK CursorProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  Inside inside;
  if (message == WM_SETCURSOR && g_active.load(std::memory_order_acquire) && reinterpret_cast<HWND>(wparam) == hwnd &&
      LOWORD(lparam) == HTCLIENT) {
    // The game's own answer would keep its cursor hidden.
    Apply();
    return TRUE;
  }
  const UINT shape_message = g_shape_message.load(std::memory_order_acquire);
  if (shape_message != 0 && message == shape_message) {
    // The editor wants another shape: shown at once when the cursor is over the picture, not
    // only at its next move.
    if (g_active.load(std::memory_order_acquire) && PointerOver(hwnd)) Apply();
    return 0;
  }
  const UINT sync_message = g_sync_message.load(std::memory_order_acquire);
  if (sync_message != 0 && message == sync_message) {
    // Begins or ends as the keeper last asked, however late the message comes.
    if (g_begin.load(std::memory_order_acquire)) {
      Begin(hwnd);
    } else {
      End();
    }
    return 1;
  }
  const LONG_PTR previous = g_previous.load(std::memory_order_acquire);
  if (!previous) return DefWindowProcW(hwnd, message, wparam, lparam);
  return CallWindowProcW(reinterpret_cast<WNDPROC>(previous), hwnd, message, wparam, lparam);
}

// --- the game's calls ---------------------------------------------------------------------------

// The game's ShowCursor. On the window's thread while active, a count of the plugin's that moves
// as the real one would; elsewhere, or otherwise, the real one.
int WINAPI OnShowCursor(BOOL show) {
  Inside inside;
  g_shows.fetch_add(1, std::memory_order_relaxed);
  g_show_thread.store(GetCurrentThreadId(), std::memory_order_relaxed);
  if (g_active.load(std::memory_order_acquire) &&
      GetCurrentThreadId() == g_window_thread.load(std::memory_order_acquire)) {
    std::lock_guard<std::mutex> lock(g_game);
    if (g_active.load(std::memory_order_acquire)) {
      g_count += show ? 1 : -1;
      g_shows_kept.fetch_add(1, std::memory_order_relaxed);
      return g_count;
    }
  }
  const ShowFn original = g_hook[kShowHook].Original<ShowFn>();
  return (original ? original : &::ShowCursor)(show);
}

// The game's SetCursor. On the window's thread while active, its wish is kept for when the
// editor goes, and it hears back its previous wish, as from the real call.
HCURSOR WINAPI OnSetCursor(HCURSOR cursor) {
  Inside inside;
  g_sets.fetch_add(1, std::memory_order_relaxed);
  g_set_thread.store(GetCurrentThreadId(), std::memory_order_relaxed);
  if (g_active.load(std::memory_order_acquire) &&
      GetCurrentThreadId() == g_window_thread.load(std::memory_order_acquire)) {
    std::lock_guard<std::mutex> lock(g_game);
    if (g_active.load(std::memory_order_acquire)) {
      const HCURSOR before = g_wished ? g_wish : g_found;
      g_wish = cursor;
      g_wished = true;
      g_sets_kept.fetch_add(1, std::memory_order_relaxed);
      return before;
    }
  }
  const SetFn original = g_hook[kSetHook].Original<SetFn>();
  return (original ? original : &::SetCursor)(cursor);
}

// --- the keeper's side, under g_control ---------------------------------------------------------

// The two messages for the window's thread, named after this copy of the plugin, so that the
// subclass of another copy, if one is still in the chain, never takes them.
bool RegisterMessagesLocked() {
  if (g_shape_message.load() != 0 && g_sync_message.load() != 0) return true;
  wchar_t name[96];
  swprintf_s(name, L"Bf6Director.Cursor.Shape.%p", static_cast<void*>(&g_inside));
  const UINT shape = RegisterWindowMessageW(name);
  swprintf_s(name, L"Bf6Director.Cursor.Sync.%p", static_cast<void*>(&g_inside));
  const UINT sync = RegisterWindowMessageW(name);
  if (shape == 0 || sync == 0) {
    Problem("Windows gives no message to reach the game's window with (" + std::to_string(GetLastError()) + ")");
    return false;
  }
  g_shape_message.store(shape, std::memory_order_release);
  g_sync_message.store(sync, std::memory_order_release);
  return true;
}

// Puts in what can go in; what cannot is noted and left out. Without them the game may hide the
// cursor again between two moves of the mouse, and the editor then draws its own pointer.
void InstallHooksLocked() {
  g_tried = true;
  const HMODULE game = GetModuleHandleW(nullptr);
  const uintptr_t detours[kHookCount] = {reinterpret_cast<uintptr_t>(&OnShowCursor),
                                         reinterpret_cast<uintptr_t>(&OnSetCursor)};
  for (int i = 0; i < kHookCount; ++i) {
    kinhook::hooks::IatHookConfig config;
    config.name = kHookNames[i];
    config.module_base = reinterpret_cast<uintptr_t>(game);
    config.import_dll = "USER32.dll";
    config.import_function = kHookFunctions[i];
    config.detour = detours[i];
    g_hook_detour[i] = detours[i];
    const kinhook::Status status = g_hook[i].Install(config);
    if (!status) {
      Problem(std::string("cannot route ") + kHookNames[i] + " through the plugin: " + StatusText(status));
      continue;
    }
    g_hooks.store(true);
    log::Line("cursor: %s goes through the plugin", kHookNames[i]);
  }
}

// True when the import slot holds what it held before the plugin again.
bool RemoveHookLocked(int index) {
  kinhook::hooks::IatHook& hook = g_hook[index];
  if (!hook.installed()) return true;
  // Someone who patched the slot after the plugin calls on into its detour: putting the old
  // value back would cut them out and leave them calling into this copy once it is gone. It
  // stays, and with it the plugin.
  uintptr_t now = 0;
  std::memcpy(&now, reinterpret_cast<const void*>(hook.slot_address()), sizeof(now));
  if (now != g_hook_detour[index]) {
    log::Line("cursor: %s was patched again by someone else: leaving the detour in", kHookNames[index]);
    return false;
  }
  const kinhook::Status status = hook.Remove();
  if (status) return true;
  log::Line("cursor: %s could not be given back: %s", kHookNames[index], StatusText(status).c_str());
  return false;
}

// The window is gone, and the subclass with it; what was begun on its thread ends with it.
void ForgetLocked() {
  g_subclassed = false;
  g_installed.store(false, std::memory_order_release);
  g_window.store(nullptr, std::memory_order_release);
  g_ask_after = 0;
  {
    std::lock_guard<std::mutex> lock(g_game);
    g_active.store(false, std::memory_order_release);
  }
  g_applied.store(0, std::memory_order_release);
  g_applied_none.store(false, std::memory_order_release);
}

// Puts the plugin's procedure in front of the window's own. What it calls on to is known before
// it goes in, so that no message comes to it without.
bool SubclassLocked(HWND hwnd) {
  const LONG_PTR ours = reinterpret_cast<LONG_PTR>(&CursorProc);
  const LONG_PTR own = GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
  if (own == 0) {
    const DWORD error = GetLastError();
    Problem("the game's window procedure cannot be read (" + std::to_string(error) + ")");
    return false;
  }
  g_window.store(hwnd, std::memory_order_release);
  if (own != ours) {
    g_previous.store(own, std::memory_order_release);
    SetLastError(0);
    const LONG_PTR before = SetWindowLongPtrW(hwnd, GWLP_WNDPROC, ours);
    if (before == 0 && GetLastError() != 0) {
      const DWORD error = GetLastError();
      Problem("the game's window cannot be subclassed (" + std::to_string(error) + ")");
      return false;
    }
    if (before != own && before != ours) g_previous.store(before, std::memory_order_release);
  }
  g_subclassed = true;
  g_installed.store(true, std::memory_order_release);
  log::Line("cursor: the plugin's procedure is in front of the game window's (0x%llX)",
            static_cast<unsigned long long>(static_cast<ULONG_PTR>(g_previous.load())));
  return true;
}

// Takes the plugin's procedure out, while it is still the window's: someone who subclassed the
// window since calls on into it, and taking it out would leave them calling into this copy once
// it is gone. Then it stays, and with it the plugin.
bool UnsubclassLocked() {
  const HWND hwnd = g_window.load(std::memory_order_acquire);
  if (!IsWindow(hwnd)) {
    ForgetLocked();
    return true;
  }
  if (GetWindowLongPtrW(hwnd, GWLP_WNDPROC) != reinterpret_cast<LONG_PTR>(&CursorProc)) {
    Problem("the game's window was subclassed again by someone else: the plugin's procedure stays in");
    return false;
  }
  SetLastError(0);
  if (SetWindowLongPtrW(hwnd, GWLP_WNDPROC, g_previous.load(std::memory_order_acquire)) == 0 && GetLastError() != 0) {
    const DWORD error = GetLastError();
    Problem("the game's window procedure cannot be put back (" + std::to_string(error) + ")");
    return false;
  }
  g_subclassed = false;
  g_installed.store(false, std::memory_order_release);
  log::Line("cursor: the game's window has its own procedure back");
  return true;
}

// Asks the window's thread to begin or end, as g_begin says, and waits a moment for it. A thread
// that does not answer in time may still get to the message later, and does the same then; it
// is asked again only after a while, unless `now`.
bool AskLocked(bool now) {
  const ULONGLONG tick = GetTickCount64();
  if (!now && tick < g_ask_after) return false;
  DWORD_PTR answer = 0;
  if (SendMessageTimeoutW(g_window.load(std::memory_order_acquire), g_sync_message.load(std::memory_order_acquire), 0,
                          0, SMTO_ABORTIFHUNG, kAnswerMs, &answer) != 0) {
    g_ask_after = 0;
    return true;
  }
  g_ask_after = tick + kAskAgainMs;
  g_timeouts.fetch_add(1, std::memory_order_relaxed);
  Problem("the game's window did not answer in time: asked again in a moment");
  return false;
}

}  // namespace

bool Take(uintptr_t window) {
  const HWND hwnd = reinterpret_cast<HWND>(window);
  std::lock_guard<std::mutex> lock(g_control);
  if (g_closed || !hwnd || !IsWindow(hwnd)) return false;
  // On another window than this one: that one is gone (the keeper calls Forget when it sees so).
  if (g_subclassed && g_window.load() != hwnd && !IsWindow(g_window.load())) ForgetLocked();
  if (g_subclassed && g_window.load() != hwnd) return false;
  g_begin.store(true, std::memory_order_release);
  if (!RegisterMessagesLocked()) return false;
  if (!g_tried) InstallHooksLocked();
  if (!g_subclassed && !SubclassLocked(hwnd)) return false;
  if (g_active.load(std::memory_order_acquire)) return true;
  if (!AskLocked(false) || !g_active.load(std::memory_order_acquire)) return false;
  int count = 0;
  uintptr_t found = 0;
  {
    std::lock_guard<std::mutex> game(g_game);
    count = g_count;
    found = reinterpret_cast<uintptr_t>(g_found);
  }
  log::Line("cursor: the system's cursor shows the editor's shapes (window thread %lu; the game's display count was %d, "
            "its shape 0x%llX)",
            g_window_thread.load(), count, static_cast<unsigned long long>(found));
  return true;
}

bool Give() {
  std::lock_guard<std::mutex> lock(g_control);
  g_begin.store(false, std::memory_order_release);
  if (!g_subclassed) return true;
  if (!IsWindow(g_window.load())) {
    ForgetLocked();
    return true;
  }
  if (g_active.load(std::memory_order_acquire)) {
    // End runs on the window's thread; until it has, the subclass stays in for it.
    if (!AskLocked(false) || g_active.load(std::memory_order_acquire)) return false;
    int count = 0;
    {
      std::lock_guard<std::mutex> game(g_game);
      count = g_count;
    }
    log::Line("cursor: the game has its own cursor back (its display count %d)", count);
  }
  return UnsubclassLocked();
}

void Forget() {
  std::lock_guard<std::mutex> lock(g_control);
  if (!g_subclassed) return;
  ForgetLocked();
  log::Line("cursor: the game's window went, and the plugin's procedure with it");
}

void Want(int shape) {
  if (g_want.exchange(shape, std::memory_order_acq_rel) == shape) return;
  if (!g_installed.load(std::memory_order_acquire)) return;
  const HWND hwnd = g_window.load(std::memory_order_acquire);
  const UINT message = g_shape_message.load(std::memory_order_acquire);
  // Posted: the drawing thread never waits on the window's.
  if (hwnd && message != 0 && PostMessageW(hwnd, message, 0, 0)) g_posts.fetch_add(1, std::memory_order_relaxed);
}

bool Showing() {
  if (!g_active.load(std::memory_order_acquire)) return false;
  CURSORINFO info{};
  info.cbSize = sizeof(info);
  if (!GetCursorInfo(&info)) return false;
  const uintptr_t applied = g_applied.load(std::memory_order_acquire);
  // None was wanted and set: shown as asked when the system shows no cursor.
  if (applied == 0) {
    return g_applied_none.load(std::memory_order_acquire) &&
           ((info.flags & CURSOR_SHOWING) == 0 || info.hCursor == nullptr);
  }
  return (info.flags & CURSOR_SHOWING) != 0 && reinterpret_cast<uintptr_t>(info.hCursor) == applied;
}

State Get() {
  State state;
  state.hooks = g_hooks.load();
  state.installed = g_installed.load();
  const HWND hwnd = g_window.load();
  state.window = reinterpret_cast<uintptr_t>(hwnd);
  const LONG_PTR ours = reinterpret_cast<LONG_PTR>(&CursorProc);
  state.procedure = static_cast<uintptr_t>(ours);
  state.previous = static_cast<uintptr_t>(g_previous.load());
  state.on_top = state.installed && hwnd && IsWindow(hwnd) && GetWindowLongPtrW(hwnd, GWLP_WNDPROC) == ours;
  state.active = g_active.load();
  state.window_thread = g_window_thread.load();
  {
    std::lock_guard<std::mutex> lock(g_game);
    state.virtual_count = g_count;
    state.game_wished = g_wished;
    state.game_wish = reinterpret_cast<uintptr_t>(g_wish);
    state.found = reinterpret_cast<uintptr_t>(g_found);
  }
  state.wanted = g_want.load();
  state.wanted_name = ShapeName(state.wanted);
  state.applied = g_applied.load();
  state.begins = g_begins.load();
  state.ends = g_ends.load();
  state.applies = g_applies.load();
  state.posts = g_posts.load();
  state.timeouts = g_timeouts.load();
  state.shows = g_shows.load();
  state.shows_kept = g_shows_kept.load();
  state.sets = g_sets.load();
  state.sets_kept = g_sets_kept.load();
  state.show_thread = g_show_thread.load();
  state.set_thread = g_set_thread.load();
  std::lock_guard<std::mutex> lock(g_text);
  state.problem = g_problem;
  return state;
}

bool Shutdown() {
  std::lock_guard<std::mutex> lock(g_control);
  g_closed = true;
  g_begin.store(false, std::memory_order_release);
  if (g_out) return true;
  // Nothing ever went in: Take puts the hooks in before the subclass.
  if (!g_tried && !g_subclassed) {
    g_out = true;
    return true;
  }
  if (g_subclassed && !IsWindow(g_window.load())) ForgetLocked();
  // End first, on the window's thread. Until it has run, the hooks and the subclass stay for it:
  // it puts the game's count and shape back from what they kept.
  if (g_active.load(std::memory_order_acquire) && (!AskLocked(true) || g_active.load(std::memory_order_acquire))) {
    log::Line("cursor: the game's window did not take its cursor back: the plugin stays in");
    return false;
  }
  bool clean = true;
  for (int i = 0; i < kHookCount; ++i) clean = RemoveHookLocked(i) && clean;
  if (g_subclassed) clean = UnsubclassLocked() && clean;
  // A call that was already inside finishes and leaves. One the game's window thread is in
  // while it runs a loop of its own keeps the plugin mapped.
  const ULONGLONG deadline = GetTickCount64() + kDrainMs;
  while (g_inside.load(std::memory_order_acquire) != 0 && GetTickCount64() < deadline) Sleep(5);
  if (g_inside.load(std::memory_order_acquire) != 0) {
    log::Line("cursor: a call is still inside the plugin");
    clean = false;
  }
  if (!clean) return false;
  // A call that took the way in just before it closed has had time to reach the counter.
  Sleep(kGraceMs);
  g_hooks.store(false);
  g_out = true;
  if (g_tried) log::Line("cursor: out, the game keeps its own cursor as before");
  return true;
}

}  // namespace bf6d::native_cursor
