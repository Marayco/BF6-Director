#include "plugin/game_input.h"

#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>

#include <dinput.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "plugin/fly.h"
#include "plugin/log.h"
#include "kinhook/core/types.hpp"
#include "kinhook/hooks/hook_engine.hpp"
#include "kinhook/hooks/iat_hook.hpp"

#pragma comment(lib, "dxguid.lib")

namespace bf6d::game_input {
namespace {

using CreateFn = HRESULT(WINAPI*)(HINSTANCE instance, DWORD version, REFIID iid, void** out, IUnknown* outer);
using StateFn = HRESULT(STDMETHODCALLTYPE*)(void* device, DWORD size, void* data);
using DataFn = HRESULT(STDMETHODCALLTYPE*)(void* device, DWORD object_size, DIDEVICEOBJECTDATA* data, DWORD* count,
                                           DWORD flags);
using CapsFn = HRESULT(STDMETHODCALLTYPE*)(void* device, DIDEVCAPS* caps);
using ClipFn = BOOL(WINAPI*)(const RECT* rect);
using MoveFn = BOOL(WINAPI*)(int x, int y);
using WhereFn = BOOL(WINAPI*)(POINT* point);
using KeyFn = SHORT(WINAPI*)(int virtual_key);
using RegisterFn = BOOL(WINAPI*)(PCRAWINPUTDEVICE devices, UINT count, UINT size);

constexpr USHORT kUsagePageGeneric = 1;   // raw input: generic desktop controls
constexpr USHORT kUsageMouse = 2;
constexpr USHORT kUsageKeyboard = 6;

constexpr DWORD kDrainMs = 3000;
constexpr DWORD kGraceMs = 50;
constexpr int kCapsSlot = 3;    // IDirectInputDevice8::GetCapabilities
constexpr int kStateSlot = 9;   // IDirectInputDevice8::GetDeviceState
constexpr int kDataSlot = 10;   // IDirectInputDevice8::GetDeviceData
constexpr size_t kPatchCompared = 16;

// Calls inside any detour of this file, so that Shutdown can wait for them to leave.
std::atomic<int> g_inside{0};
struct Inside {
  Inside() { g_inside.fetch_add(1, std::memory_order_acq_rel); }
  ~Inside() { g_inside.fetch_sub(1, std::memory_order_acq_rel); }
};

// One of DirectInput's methods, patched at its entry.
struct Method {
  const char* name = "";
  uintptr_t target = 0;
  kinhook::hooks::InlineHook hook;
  uint8_t patch[kPatchCompared] = {};   // what the entry starts with while it leads to us
  size_t patch_size = 0;
};
// [0] the Unicode device's method, [1] the ANSI device's when that is another function.
Method g_state[2];
Method g_data[2];

// The imports patched: the game's own, then those of its DirectInput.
enum Import : int {
  kGameClip = 0,
  kGameMove,
  kGameWhere,
  kGameAsyncKey,
  kGameKey,
  kGameRegister,
  kInputClip,
  kInputMove,
  kImportCount
};
constexpr const char* kImportNames[kImportCount] = {
    "the game's ClipCursor",       "the game's SetCursorPos", "the game's GetCursorPos",
    "the game's GetAsyncKeyState", "the game's GetKeyState",  "the game's RegisterRawInputDevices",
    "DirectInput's ClipCursor",    "DirectInput's SetCursorPos"};
kinhook::hooks::IatHook g_import[kImportCount];
uintptr_t g_import_detour[kImportCount] = {};

std::mutex g_control;                 // Block, Shutdown and putting the hooks in, one at a time
std::atomic<bool> g_supported{false};
bool g_tried = false;                 // under g_control: the hooks have been put in (once only)
std::mutex g_text;                    // g_problem
std::string g_problem;

std::atomic<bool> g_installed{false};
std::atomic<bool> g_blocked{false};
std::atomic<bool> g_locked{false};
std::atomic<uint64_t> g_mouse_reads{0};
std::atomic<uint64_t> g_keyboard_reads{0};
std::atomic<uint64_t> g_other_reads{0};
std::atomic<uint64_t> g_emptied{0};
std::atomic<uint64_t> g_key_reads{0};
std::atomic<uint64_t> g_key_reads_kept{0};
std::atomic<uint64_t> g_cursor_reads{0};
std::atomic<uint64_t> g_cursor_reads_kept{0};
std::atomic<uint64_t> g_clips{0};
std::atomic<uint64_t> g_clips_kept{0};
std::atomic<uint64_t> g_moves{0};
std::atomic<uint64_t> g_moves_kept{0};
std::atomic<uint64_t> g_registrations{0};
std::atomic<uint64_t> g_registrations_kept{0};

// The plugin's own changes to the cursor's clip (block, unblock, lock), one at a time, and
// the spot the lock holds the cursor on. A game thread never waits for it: changing the clip
// may wait on a low-level mouse hook, whose thread may wait on a game thread inside
// DirectInput.
std::mutex g_cursor;
RECT g_lock_spot{};
// The game's own wish for the clip, put back when the block ends. Held only to copy it, never
// across a call. Taken after g_cursor when both are.
std::mutex g_wish;
bool g_game_clipped = false;
RECT g_game_clip{};
// Where the game is told the cursor is while blocked: x in the low half, y in the high.
std::atomic<uint64_t> g_still{0};

void StoreStill(int x, int y) {
  const uint64_t low = static_cast<uint32_t>(x);
  const uint64_t high = static_cast<uint32_t>(y);
  g_still.store(low | (high << 32), std::memory_order_release);
}

POINT Still() {
  const uint64_t packed = g_still.load(std::memory_order_acquire);
  POINT point;
  point.x = static_cast<LONG>(static_cast<int32_t>(static_cast<uint32_t>(packed)));
  point.y = static_cast<LONG>(static_cast<int32_t>(static_cast<uint32_t>(packed >> 32)));
  return point;
}

// One of the game's windows is in front. A clip on the cursor is then the game's; otherwise
// it belongs to whoever is in front, and is not touched.
bool GameInFront() {
  const HWND front = GetForegroundWindow();
  DWORD pid = 0;
  if (front) GetWindowThreadProcessId(front, &pid);
  return front && pid == GetCurrentProcessId();
}

// --- DirectInput ------------------------------------------------------------------------------

// What kind of device each of the game's devices is (DI8DEVTYPE_*): a game has a handful.
struct Known {
  std::atomic<uintptr_t> device{0};
  std::atomic<int> kind{-1};
};
Known g_known[16];

int KindOf(void* device) {
  const uintptr_t key = reinterpret_cast<uintptr_t>(device);
  for (Known& known : g_known) {
    if (known.device.load(std::memory_order_acquire) == key) {
      const int kind = known.kind.load(std::memory_order_acquire);
      if (kind >= 0) return kind;
      break;
    }
  }
  DIDEVCAPS caps{};
  caps.dwSize = sizeof(caps);
  const auto get = reinterpret_cast<CapsFn>((*reinterpret_cast<void***>(device))[kCapsSlot]);
  const int kind = SUCCEEDED(get(device, &caps)) ? static_cast<int>(GET_DIDEVICE_TYPE(caps.dwDevType)) : 0;
  for (Known& known : g_known) {
    uintptr_t empty = 0;
    if (known.device.load(std::memory_order_acquire) == key || known.device.compare_exchange_strong(empty, key)) {
      known.kind.store(kind, std::memory_order_release);
      break;
    }
  }
  return kind;
}

// Counts a read and says whether it is held back.
bool HoldBack(void* device) {
  const int kind = KindOf(device);
  if (kind == DI8DEVTYPE_MOUSE) {
    g_mouse_reads.fetch_add(1, std::memory_order_relaxed);
  } else if (kind == DI8DEVTYPE_KEYBOARD) {
    g_keyboard_reads.fetch_add(1, std::memory_order_relaxed);
  } else {
    g_other_reads.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  return g_blocked.load(std::memory_order_acquire);
}

// A call that arrives while its hook is being taken out: the method's own first bytes are
// back within moments (they are put back right after the hook stops taking calls), and the
// call goes in through them.
void WaitForOwnBytes(const Method& method) {
  if (method.patch_size == 0) return;
  const ULONGLONG deadline = GetTickCount64() + kDrainMs;
  while (std::memcmp(reinterpret_cast<const void*>(method.target), method.patch, method.patch_size) == 0 &&
         GetTickCount64() < deadline) {
    Sleep(1);
  }
}

template <int I>
HRESULT STDMETHODCALLTYPE OnGetDeviceState(void* device, DWORD size, void* data) {
  Inside inside;
  Method& method = g_state[I];
  const auto admitted = method.hook.Rundown().TryEnter();
  if (!admitted) {
    WaitForOwnBytes(method);
    return reinterpret_cast<StateFn>(method.target)(device, size, data);
  }
  const HRESULT result = method.hook.Original<StateFn>()(device, size, data);
  if (SUCCEEDED(result) && data && size && HoldBack(device)) {
    std::memset(data, 0, size);
    g_emptied.fetch_add(1, std::memory_order_relaxed);
  }
  return result;
}

template <int I>
HRESULT STDMETHODCALLTYPE OnGetDeviceData(void* device, DWORD object_size, DIDEVICEOBJECTDATA* data, DWORD* count,
                                          DWORD flags) {
  Inside inside;
  Method& method = g_data[I];
  const auto admitted = method.hook.Rundown().TryEnter();
  if (!admitted) {
    WaitForOwnBytes(method);
    return reinterpret_cast<DataFn>(method.target)(device, object_size, data, count, flags);
  }
  // The events are taken from the device either way, so none is left for later.
  const HRESULT result = method.hook.Original<DataFn>()(device, object_size, data, count, flags);
  if (SUCCEEDED(result) && data && count && HoldBack(device)) {
    *count = 0;
    g_emptied.fetch_add(1, std::memory_order_relaxed);
  }
  return result;
}

// --- the cursor and the keys --------------------------------------------------------------------

// Frees the cursor again for a block that began while the game was clipping it. On a game
// thread: it does not wait long for g_cursor, whose holder is changing the clip right now.
void KeepBlockFree() {
  std::unique_lock<std::mutex> lock(g_cursor, std::defer_lock);
  for (int i = 0; i < 64 && !lock.try_lock(); ++i) std::this_thread::yield();
  if (!lock.owns_lock() || !g_blocked.load(std::memory_order_acquire) || !GameInFront()) return;
  ClipCursor(g_locked.load() ? &g_lock_spot : nullptr);   // the plugin's own import: the real one
}

template <int I>
BOOL WINAPI OnClipCursor(const RECT* rect) {
  Inside inside;
  g_clips.fetch_add(1, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> lock(g_wish);
    g_game_clipped = rect != nullptr;
    if (rect) g_game_clip = *rect;
  }
  if (g_blocked.load(std::memory_order_acquire)) {
    g_clips_kept.fetch_add(1, std::memory_order_relaxed);
    return TRUE;
  }
  const BOOL done = g_import[I].Original<ClipFn>()(rect);
  // A block that began during the call: the clip just made is not to stay.
  if (rect && g_blocked.load(std::memory_order_acquire)) KeepBlockFree();
  return done;
}

template <int I>
BOOL WINAPI OnSetCursorPos(int x, int y) {
  Inside inside;
  g_moves.fetch_add(1, std::memory_order_relaxed);
  if (g_blocked.load(std::memory_order_acquire)) {
    // The game sees the cursor where it put it.
    if constexpr (I == kGameMove) StoreStill(x, y);
    g_moves_kept.fetch_add(1, std::memory_order_relaxed);
    return TRUE;
  }
  return g_import[I].Original<MoveFn>()(x, y);
}

BOOL WINAPI OnGetCursorPos(POINT* point) {
  Inside inside;
  g_cursor_reads.fetch_add(1, std::memory_order_relaxed);
  if (point && g_blocked.load(std::memory_order_acquire)) {
    *point = Still();
    g_cursor_reads_kept.fetch_add(1, std::memory_order_relaxed);
    return TRUE;
  }
  return g_import[kGameWhere].Original<WhereFn>()(point);
}

// GetAsyncKeyState and GetKeyState: no key and no mouse button is down while blocked.
template <int I>
SHORT WINAPI OnKeyState(int virtual_key) {
  Inside inside;
  g_key_reads.fetch_add(1, std::memory_order_relaxed);
  if (g_blocked.load(std::memory_order_acquire)) {
    g_key_reads_kept.fetch_add(1, std::memory_order_relaxed);
    return 0;
  }
  return g_import[I].Original<KeyFn>()(virtual_key);
}

// --- the raw input registrations ----------------------------------------------------------------

// While the flight holds the raw input, the game's wish for the mouse and the keyboard is kept
// by the flight, to be carried out when it gives the input back, and the call succeeds; any
// other device (a gamepad) is registered as asked. Whether the flight holds the input is asked
// under its lock, and the game's call is carried out under it, so the flight cannot take the
// input between the question and the call and then lose it to the call.
BOOL WINAPI OnRegisterRawInputDevices(PCRAWINPUTDEVICE devices, UINT count, UINT size) {
  Inside inside;
  g_registrations.fetch_add(1, std::memory_order_relaxed);
  // The original is known once the hook is in; the plugin's own import leads to the same place.
  const RegisterFn original = g_import[kGameRegister].Original<RegisterFn>();
  const RegisterFn pass = original ? original : &::RegisterRawInputDevices;
  if (!devices || count == 0 || size != sizeof(RAWINPUTDEVICE)) return pass(devices, count, size);
  std::lock_guard<std::mutex> lock(fly::RegistrationLock());
  if (!fly::HoldsInput()) return pass(devices, count, size);
  std::vector<RAWINPUTDEVICE> others;
  for (UINT i = 0; i < count; ++i) {
    const RAWINPUTDEVICE& device = devices[i];
    const bool held = device.usUsagePage == kUsagePageGeneric &&
                      (device.usUsage == kUsageMouse || device.usUsage == kUsageKeyboard);
    if (!held) {
      others.push_back(device);
      continue;
    }
    fly::KeepHostWish(static_cast<uint16_t>(device.usUsage), static_cast<uint32_t>(device.dwFlags),
                      reinterpret_cast<uintptr_t>(device.hwndTarget));
    g_registrations_kept.fetch_add(1, std::memory_order_relaxed);
  }
  if (others.empty()) return TRUE;
  return pass(others.data(), static_cast<UINT>(others.size()), size);
}

// --- putting the hooks in and taking them out ---------------------------------------------------

std::string StatusText(const kinhook::Status& status) {
  return std::string(kinhook::StatusCodeName(status.code)) + (status.detail.empty() ? "" : " (" + status.detail + ")");
}

void Note(std::string* problems, const std::string& text) {
  log::Line("game input: %s", text.c_str());
  if (!problems->empty()) *problems += "; ";
  *problems += text;
}

void InstallMethod(Method* method, const char* name, uintptr_t target, uintptr_t detour, std::string* problems) {
  method->name = name;
  method->target = target;
  kinhook::hooks::InlineHookConfig config;
  config.name = name;
  config.target = target;
  config.detour = detour;
  // Overlays and input tools patch DirectInput too. Ours goes in front of theirs and calls on.
  config.foreign_policy = kinhook::ForeignHookPolicy::ChainOver;
  const kinhook::Status status = method->hook.Install(config);
  if (!status) {
    Note(problems, std::string("cannot route ") + name + " through the plugin: " + StatusText(status));
    return;
  }
  const std::vector<uint8_t>& patched = method->hook.Receipt().patched_bytes;
  method->patch_size = std::min(patched.size(), kPatchCompared);
  std::memcpy(method->patch, patched.data(), method->patch_size);
  log::Line("game input: %s at 0x%llX goes through the plugin", name, static_cast<unsigned long long>(target));
}

void InstallImport(int index, HMODULE module, const char* function, uintptr_t detour, std::string* problems) {
  kinhook::hooks::IatHookConfig config;
  config.name = kImportNames[index];
  config.module_base = reinterpret_cast<uintptr_t>(module);
  config.import_dll = "USER32.dll";
  config.import_function = function;
  config.detour = detour;
  g_import_detour[index] = detour;
  const kinhook::Status status = g_import[index].Install(config);
  if (!status) {
    Note(problems, std::string("cannot route ") + kImportNames[index] + " through the plugin: " + StatusText(status));
    return;
  }
  log::Line("game input: %s goes through the plugin", kImportNames[index]);
}

// The two methods of a DirectInput device, read off a mouse of our own. `ansi` for the ANSI
// interface. The game's devices are the same class, so these are the game's methods too.
bool FindMethods(CreateFn create, bool ansi, uintptr_t* state, uintptr_t* data) {
  // The game's instance: DirectInput keeps it with the object, and keeps nothing of ours.
  const HINSTANCE instance = GetModuleHandleW(nullptr);
  bool ok = false;
  if (ansi) {
    IDirectInput8A* input = nullptr;
    IDirectInputDevice8A* device = nullptr;
    const HRESULT made = create(instance, DIRECTINPUT_VERSION, IID_IDirectInput8A, reinterpret_cast<void**>(&input),
                                nullptr);
    if (SUCCEEDED(made) && input && SUCCEEDED(input->CreateDevice(GUID_SysMouse, &device, nullptr)) && device) {
      void** table = *reinterpret_cast<void***>(device);
      *state = reinterpret_cast<uintptr_t>(table[kStateSlot]);
      *data = reinterpret_cast<uintptr_t>(table[kDataSlot]);
      ok = true;
    }
    if (device) device->Release();
    if (input) input->Release();
  } else {
    IDirectInput8W* input = nullptr;
    IDirectInputDevice8W* device = nullptr;
    const HRESULT made = create(instance, DIRECTINPUT_VERSION, IID_IDirectInput8W, reinterpret_cast<void**>(&input),
                                nullptr);
    if (SUCCEEDED(made) && input && SUCCEEDED(input->CreateDevice(GUID_SysMouse, &device, nullptr)) && device) {
      void** table = *reinterpret_cast<void***>(device);
      *state = reinterpret_cast<uintptr_t>(table[kStateSlot]);
      *data = reinterpret_cast<uintptr_t>(table[kDataSlot]);
      ok = true;
    }
    if (device) device->Release();
    if (input) input->Release();
  }
  return ok;
}

// Under g_control. Puts in what can go in; what cannot is noted and left out.
void InstallLocked() {
  g_tried = true;
  std::string problems;
  const HMODULE game = GetModuleHandleW(nullptr);
  const HMODULE dinput = GetModuleHandleW(L"dinput8.dll");
  const auto create = dinput ? reinterpret_cast<CreateFn>(GetProcAddress(dinput, "DirectInput8Create")) : nullptr;
  if (!create) {
    Note(&problems, "the game has no DirectInput loaded: its reads are not held back");
  } else {
    uintptr_t state[2] = {};
    uintptr_t data[2] = {};
    for (int i = 0; i < 2; ++i) {
      if (!FindMethods(create, i == 1, &state[i], &data[i])) {
        Note(&problems,
             std::string("DirectInput gives no ") + (i == 1 ? "ANSI" : "Unicode") + " mouse to read its methods off");
      }
    }
    // The ANSI device usually shares the Unicode one's functions: one hook each then.
    if (state[1] == state[0]) state[1] = 0;
    if (data[1] == data[0]) data[1] = 0;
    if (state[0]) {
      InstallMethod(&g_state[0], "IDirectInputDevice8W::GetDeviceState", state[0],
                    reinterpret_cast<uintptr_t>(&OnGetDeviceState<0>), &problems);
    }
    if (data[0]) {
      InstallMethod(&g_data[0], "IDirectInputDevice8W::GetDeviceData", data[0],
                    reinterpret_cast<uintptr_t>(&OnGetDeviceData<0>), &problems);
    }
    if (state[1]) {
      InstallMethod(&g_state[1], "IDirectInputDevice8A::GetDeviceState", state[1],
                    reinterpret_cast<uintptr_t>(&OnGetDeviceState<1>), &problems);
    }
    if (data[1]) {
      InstallMethod(&g_data[1], "IDirectInputDevice8A::GetDeviceData", data[1],
                    reinterpret_cast<uintptr_t>(&OnGetDeviceData<1>), &problems);
    }
  }
  InstallImport(kGameClip, game, "ClipCursor", reinterpret_cast<uintptr_t>(&OnClipCursor<kGameClip>), &problems);
  InstallImport(kGameMove, game, "SetCursorPos", reinterpret_cast<uintptr_t>(&OnSetCursorPos<kGameMove>), &problems);
  InstallImport(kGameWhere, game, "GetCursorPos", reinterpret_cast<uintptr_t>(&OnGetCursorPos), &problems);
  InstallImport(kGameAsyncKey, game, "GetAsyncKeyState", reinterpret_cast<uintptr_t>(&OnKeyState<kGameAsyncKey>),
                &problems);
  InstallImport(kGameKey, game, "GetKeyState", reinterpret_cast<uintptr_t>(&OnKeyState<kGameKey>), &problems);
  InstallImport(kGameRegister, game, "RegisterRawInputDevices",
                reinterpret_cast<uintptr_t>(&OnRegisterRawInputDevices), &problems);
  if (dinput) {
    InstallImport(kInputClip, dinput, "ClipCursor", reinterpret_cast<uintptr_t>(&OnClipCursor<kInputClip>), &problems);
    InstallImport(kInputMove, dinput, "SetCursorPos", reinterpret_cast<uintptr_t>(&OnSetCursorPos<kInputMove>),
                  &problems);
  }
  g_installed.store(true);
  std::lock_guard<std::mutex> lock(g_text);
  g_problem = problems;
}

// True when the hook is out and the method starts with its own bytes again.
bool RemoveMethod(Method* method) {
  if (!method->hook.installed()) return true;
  // Someone who patched the method after us calls on into our detour. Taking ours out would
  // take theirs out with it, so it stays, and with it the plugin.
  const kinhook::Status intact = method->hook.VerifyIntegrity();
  if (!intact) {
    log::Line("game input: %s was patched again by someone else (%s): leaving the detour in", method->name,
              StatusText(intact).c_str());
    return false;
  }
  const kinhook::Status status = method->hook.Remove(kDrainMs);
  if (status) return true;
  log::Line("game input: %s could not be given back cleanly: %s", method->name, StatusText(status).c_str());
  if (method->hook.installed()) method->hook.Rundown().Reset();   // still in: calls go through it as before
  return false;
}

// True when the import slot holds what it held before us again.
bool RemoveImport(int index) {
  kinhook::hooks::IatHook& hook = g_import[index];
  if (!hook.installed()) return true;
  // Someone who patched the slot after us calls on into our detour. Putting ours back would
  // cut them out and leave them calling into this copy once it is gone: it stays, and with it
  // the plugin.
  uintptr_t now = 0;
  std::memcpy(&now, reinterpret_cast<const void*>(hook.slot_address()), sizeof(now));
  if (now != g_import_detour[index]) {
    log::Line("game input: %s was patched again by someone else: leaving the detour in", kImportNames[index]);
    return false;
  }
  const kinhook::Status status = hook.Remove();
  if (status) return true;
  log::Line("game input: %s could not be given back: %s", kImportNames[index], StatusText(status).c_str());
  return false;
}

// Under g_control.
void BlockLocked(bool on) {
  if (on && g_supported.load() && !g_tried) InstallLocked();
  std::lock_guard<std::mutex> lock(g_cursor);
  if (g_blocked.load() == on) return;
  if (on) {
    POINT here{};
    if (GetCursorPos(&here)) StoreStill(here.x, here.y);   // the plugin's own import: the real one
    g_blocked.store(true, std::memory_order_release);
    if (GameInFront()) ClipCursor(nullptr);
    log::Line("game input: held back from the game; the cursor is free");
    return;
  }
  g_blocked.store(false, std::memory_order_release);
  const bool was_locked = g_locked.exchange(false);
  bool clipped = false;
  RECT clip{};
  {
    std::lock_guard<std::mutex> wish(g_wish);
    clipped = g_game_clipped;
    clip = g_game_clip;
  }
  if (GameInFront()) {
    ClipCursor(clipped ? &clip : nullptr);
  } else if (was_locked) {
    ClipCursor(nullptr);
  }
  log::Line("game input: the game has its input and its cursor back");
}

}  // namespace

void Init(bool supported_build) { g_supported.store(supported_build); }

bool Shutdown() {
  std::lock_guard<std::mutex> lock(g_control);
  BlockLocked(false);
  if (!g_installed.load()) return true;
  bool clean = true;
  for (int i = 0; i < kImportCount; ++i) clean = RemoveImport(i) && clean;
  for (Method& method : g_state) clean = RemoveMethod(&method) && clean;
  for (Method& method : g_data) clean = RemoveMethod(&method) && clean;
  // A call that was already inside a detour finishes and leaves.
  const ULONGLONG deadline = GetTickCount64() + kDrainMs;
  while (g_inside.load(std::memory_order_acquire) != 0 && GetTickCount64() < deadline) Sleep(5);
  if (g_inside.load(std::memory_order_acquire) != 0) {
    log::Line("game input: a call is still inside the plugin");
    clean = false;
  }
  if (!clean) return false;
  // A call that took the way in just before it closed has had time to reach the counter.
  Sleep(kGraceMs);
  g_installed.store(false);
  log::Line("game input: out, the game reads its input as before");
  return true;
}

void Block(bool on) {
  std::lock_guard<std::mutex> lock(g_control);
  BlockLocked(on);
}

void Lock(bool on) {
  // Called on every step of the flight: nothing to do is decided without the lock.
  if (on ? (g_locked.load() || !g_blocked.load(std::memory_order_acquire)) : !g_locked.load()) return;
  std::lock_guard<std::mutex> lock(g_cursor);
  if (!on) {
    if (g_locked.exchange(false)) ClipCursor(nullptr);
    return;
  }
  if (!g_blocked.load(std::memory_order_acquire) || g_locked.load() || !GameInFront()) return;
  POINT here{};
  if (!GetCursorPos(&here)) return;
  g_lock_spot = RECT{here.x, here.y, here.x + 1, here.y + 1};
  if (ClipCursor(&g_lock_spot)) g_locked.store(true);
}

State Get() {
  State state;
  state.supported = g_supported.load();
  state.installed = g_installed.load();
  state.blocked = g_blocked.load();
  state.locked = g_locked.load();
  state.mouse_reads = g_mouse_reads.load();
  state.keyboard_reads = g_keyboard_reads.load();
  state.other_reads = g_other_reads.load();
  state.emptied = g_emptied.load();
  state.key_reads = g_key_reads.load();
  state.key_reads_kept = g_key_reads_kept.load();
  state.cursor_reads = g_cursor_reads.load();
  state.cursor_reads_kept = g_cursor_reads_kept.load();
  state.clips = g_clips.load();
  state.clips_kept = g_clips_kept.load();
  state.moves = g_moves.load();
  state.moves_kept = g_moves_kept.load();
  state.registrations = g_registrations.load();
  state.registrations_kept = g_registrations_kept.load();
  std::lock_guard<std::mutex> lock(g_text);
  state.problem = g_problem;
  return state;
}

}  // namespace bf6d::game_input
