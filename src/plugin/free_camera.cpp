#include "plugin/free_camera.h"

#include <windows.h>

#include <atomic>
#include <mutex>
#include <thread>

#include "plugin/fly.h"
#include "plugin/log.h"
#include "plugin/safe_point.h"
#include "plugin/vtable_probe.h"
#include "xhook/core/memory.hpp"
#include "xhook/core/types.hpp"

namespace bf6d::free_camera {
namespace {

// Campaign build 1.0.387.51411. The executable is linked without ASLR, so these are the
// addresses at run time. See docs/2026-12-06-feasibility.md and the notes on the free camera.
constexpr uintptr_t kRoot = 0x14986C4F8;              // -> object with the GameView at +0xB0
constexpr uintptr_t kGameViewOffset = 0xB0;
constexpr uintptr_t kGameViewTable = 0x1485B6628;
constexpr uintptr_t kModeOffset = 0x08;               // u32: 2 game camera, 1 free camera
constexpr uintptr_t kFreeCameraOffset = 0xC8;
constexpr uintptr_t kFreeCameraTable = 0x14885EB20;
constexpr uintptr_t kTransformOffset = 0x180;
constexpr uintptr_t kFovOffset = 0xAC;                // float, degrees: the free camera's field of view
constexpr uintptr_t kGameViewFovOffset = 0x18;        // float, degrees: the game view's own
constexpr uintptr_t kPlacedOffset = 0xD8;             // u8 per mode: the free camera has been placed
constexpr uintptr_t kSetMode = 0x143652D90;           // GameView::setMode(this, mode)
constexpr uint32_t kSafeSlot = 28;                    // a GameView slot the game calls every frame
constexpr uint32_t kModeGame = 2;
constexpr uint32_t kModeFree = 1;
constexpr uint32_t kCallTimeoutMs = 3000;

std::mutex g_mutex;                 // Enter and Leave, one at a time
bool g_supported = false;
std::atomic<bool> g_on{false};
std::thread g_watcher;
HANDLE g_stop = nullptr;

struct Objects {
  uintptr_t game_view = 0;
  uintptr_t camera = 0;
  uint32_t mode = 0;
};

// An object is what it should be when it carries its class's table, or one of our copies.
bool IsA(uintptr_t object, uintptr_t table) {
  uintptr_t current = 0;
  if (!object || !xhook::memory::ReadValue(object, &current)) return false;
  return current == table || vtable_probe::Has(object);
}

bool Resolve(Objects* out, std::string* error) {
  uintptr_t root = 0;
  if (!xhook::memory::ReadValue(kRoot, &root) || !root ||
      !xhook::memory::ReadValue(root + kGameViewOffset, &out->game_view) || !IsA(out->game_view, kGameViewTable)) {
    *error = "no game view: not in a level";
    return false;
  }
  if (!xhook::memory::ReadValue(out->game_view + kFreeCameraOffset, &out->camera) ||
      !IsA(out->camera, kFreeCameraTable)) {
    *error = "the game view has no free camera";
    return false;
  }
  if (!xhook::memory::ReadValue(out->game_view + kModeOffset, &out->mode)) {
    *error = "cannot read the game view";
    return false;
  }
  return true;
}

// Runs GameView::setMode on a game thread and checks that it took.
bool SetMode(const Objects& objects, uint32_t mode, std::string* error) {
  if (!vtable_probe::Has(objects.game_view)) {
    uint32_t watched = 0;
    if (!vtable_probe::Add(objects.game_view, 0, error, &watched)) return false;
  }
  const uint64_t args[4] = {objects.game_view, mode, 0, 0};
  uint64_t value = 0;
  uint32_t fault = 0;
  uint32_t thread = 0;
  switch (vtable_probe::Call(objects.game_view, kSafeSlot, kSetMode, args, kCallTimeoutMs, &value, &fault, &thread)) {
    case safe_point::CallStatus::Done:
      break;
    case safe_point::CallStatus::NoProbe:
      *error = "no table probe on the game view";
      return false;
    case safe_point::CallStatus::TimedOut:
      *error = "the game did not pass the switch point within 3 s (paused or loading?); nothing was changed";
      return false;
    case safe_point::CallStatus::Faulted:
      *error = "the camera switch faulted with exception " + xhook::HexAddress(fault);
      return false;
  }
  uint32_t now = 0;
  if (!xhook::memory::ReadValue(objects.game_view + kModeOffset, &now) || now != mode) {
    *error = "the game view did not change mode";
    return false;
  }
  return true;
}

bool InFront() {
  const HWND front = GetForegroundWindow();
  if (!front) return false;
  DWORD pid = 0;
  GetWindowThreadProcessId(front, &pid);
  return pid == GetCurrentProcessId();
}

void Watch() {
  bool was_down = false;
  while (WaitForSingleObject(g_stop, 30) == WAIT_TIMEOUT) {
    // A flight that ended by itself (the camera went away with its level) ends the mode.
    if (g_on.load() && !fly::Get().flying) g_on.store(false);
    const bool down = InFront() && (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
    if (down && !was_down) {
      std::string error;
      const bool entering = !g_on.load();
      const bool done = entering ? Enter(&error) : Leave(&error);
      log::Line("F8: free camera %s%s%s", entering ? "on" : "off", done ? "" : " failed: ", done ? "" : error.c_str());
    }
    was_down = down;
  }
}

}  // namespace

void Init(bool supported_build) {
  g_supported = supported_build;
  if (!supported_build) return;
  g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (g_stop) g_watcher = std::thread(Watch);
}

void Shutdown() {
  if (g_watcher.joinable()) {
    SetEvent(g_stop);
    g_watcher.join();
  }
  if (g_on.load()) {
    std::string error;
    if (!Leave(&error)) log::Line("leaving the free camera on unload failed: %s", error.c_str());
  }
  fly::Stop();
}

bool Enter(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_supported) {
    *error = "the free camera needs the supported game build";
    return false;
  }
  Objects objects;
  if (!Resolve(&objects, error)) return false;
  if (objects.mode != kModeFree) {
    // Start from what the player is looking at, with the game's lens: the engine places the
    // free camera at the current view only while this flag is clear, and after the first
    // time it would come back wherever it was left.
    const uint8_t not_placed = 0;
    xhook::memory::WriteSafe(objects.game_view + kPlacedOffset + kModeFree, &not_placed, sizeof(not_placed));
    float fov = 0;
    if (xhook::memory::ReadValue(objects.game_view + kGameViewFovOffset, &fov) && fov >= 5.0f && fov <= 150.0f) {
      xhook::memory::WriteSafe(objects.camera + kFovOffset, &fov, sizeof(fov));
    }
    if (!SetMode(objects, kModeFree, error)) return false;
  }
  fly::Stop();
  if (!fly::Start(objects.camera + kTransformOffset, objects.camera + kFovOffset, error)) {
    // Do not leave the view parked with nothing to move it.
    std::string ignored;
    SetMode(objects, kModeGame, &ignored);
    return false;
  }
  g_on.store(true);
  log::Line("free camera on: game view %s, camera %s", xhook::HexAddress(objects.game_view).c_str(),
            xhook::HexAddress(objects.camera).c_str());
  return true;
}

bool Leave(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_supported) {
    *error = "the free camera needs the supported game build";
    return false;
  }
  fly::Stop();
  g_on.store(false);
  Objects objects;
  if (!Resolve(&objects, error)) return false;
  if (objects.mode != kModeGame && !SetMode(objects, kModeGame, error)) return false;
  log::Line("free camera off");
  return true;
}

State Get() {
  State state;
  state.supported = g_supported;
  state.on = g_on.load();
  if (g_supported) {
    Objects objects;
    std::string ignored;
    if (Resolve(&objects, &ignored)) {
      state.game_view = objects.game_view;
      state.camera = objects.camera;
      state.mode = objects.mode;
    }
  }
  return state;
}

}  // namespace bf6d::free_camera
