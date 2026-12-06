#include "plugin/fly.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>
#include <vector>

#include "core/fly_camera.h"
#include "plugin/log.h"
#include "xhook/core/memory.hpp"
#include "xhook/core/types.hpp"

namespace bf6d::fly {
namespace {

constexpr USHORT kUsagePageGeneric = 1;
constexpr USHORT kUsageMouse = 2;
constexpr USHORT kUsageKeyboard = 6;
constexpr float kNoRequest = -1.0f;

std::mutex g_control;            // Start and Stop, one at a time
std::thread g_thread;
HANDLE g_stop = nullptr;
std::atomic<bool> g_flying{false};

std::mutex g_state_mutex;
State g_state;
std::atomic<float> g_speed{6.0f};
std::atomic<float> g_fov_request{kNoRequest};   // a field of view asked for by command
std::atomic<bool> g_has_fov{false};

// Owned by the flying thread.
struct Session {
  uintptr_t matrix = 0;
  uintptr_t fov_address = 0;           // 0: this flight cannot zoom
  float fov = 0;
  HWND window = nullptr;
  std::vector<RAWINPUTDEVICE> saved;   // the host's own mouse and keyboard registrations
  bool input = false;
  bool keys[256] = {};
  float mouse_x = 0;
  float mouse_y = 0;
  float wheel = 0;
  int speed_steps = 0;                 // presses of plus, less presses of minus
  uint64_t mouse_events = 0;
  uint64_t key_events = 0;
  FlyPose pose;
};

bool InFront() {
  const HWND front = GetForegroundWindow();
  if (!front) return false;
  DWORD pid = 0;
  GetWindowThreadProcessId(front, &pid);
  return pid == GetCurrentProcessId();
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_INPUT) {
    auto* session = reinterpret_cast<Session*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    RAWINPUT input{};
    UINT size = sizeof(input);
    if (session &&
        GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) !=
            static_cast<UINT>(-1)) {
      if (input.header.dwType == RIM_TYPEMOUSE) {
        const RAWMOUSE& mouse = input.data.mouse;
        if (!(mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
          session->mouse_x += static_cast<float>(mouse.lLastX);
          session->mouse_y += static_cast<float>(mouse.lLastY);
        }
        if (mouse.usButtonFlags & RI_MOUSE_WHEEL) {
          session->wheel += static_cast<float>(static_cast<SHORT>(mouse.usButtonData)) / static_cast<float>(WHEEL_DELTA);
        }
        ++session->mouse_events;
      } else if (input.header.dwType == RIM_TYPEKEYBOARD) {
        const RAWKEYBOARD& key = input.data.keyboard;
        if (key.VKey < 256) {
          const bool down = !(key.Flags & RI_KEY_BREAK);
          // A press, not the repeats of a key held down.
          if (down && !session->keys[key.VKey]) {
            if (key.VKey == VK_OEM_PLUS || key.VKey == VK_ADD) ++session->speed_steps;
            if (key.VKey == VK_OEM_MINUS || key.VKey == VK_SUBTRACT) --session->speed_steps;
          }
          session->keys[key.VKey] = down;
        }
        ++session->key_events;
      }
    }
    // Falls through: the system cleans up after a raw input message in DefWindowProc.
  }
  return DefWindowProcW(window, message, wparam, lparam);
}

// The process's raw mouse and keyboard registrations as they are now.
bool Registered(std::vector<RAWINPUTDEVICE>* out) {
  UINT count = 0;
  GetRegisteredRawInputDevices(nullptr, &count, sizeof(RAWINPUTDEVICE));
  std::vector<RAWINPUTDEVICE> all(count);
  if (count) {
    const UINT got = GetRegisteredRawInputDevices(all.data(), &count, sizeof(RAWINPUTDEVICE));
    if (got == static_cast<UINT>(-1)) return false;
    all.resize(got);
  }
  out->clear();
  for (const RAWINPUTDEVICE& device : all) {
    if (device.usUsagePage == kUsagePageGeneric && (device.usUsage == kUsageMouse || device.usUsage == kUsageKeyboard)) {
      out->push_back(device);
    }
  }
  return true;
}

// Points the process's raw mouse and keyboard at `session->window`, remembering where they
// pointed before. Called again while flying, it takes them back from a host that has
// registered itself anew (some do when their window is activated), and remembers that
// newer registration as the one to restore.
bool TakeInput(Session* session) {
  std::vector<RAWINPUTDEVICE> now;
  if (!Registered(&now)) return false;
  bool already = now.size() == 2;
  for (const RAWINPUTDEVICE& device : now) already = already && device.hwndTarget == session->window;
  if (already) return true;
  for (const RAWINPUTDEVICE& device : now) {
    if (device.hwndTarget == session->window) continue;
    bool replaced = false;
    for (RAWINPUTDEVICE& old : session->saved) {
      if (old.usUsage == device.usUsage) {
        old = device;
        replaced = true;
      }
    }
    if (!replaced) session->saved.push_back(device);
  }
  RAWINPUTDEVICE mine[2] = {};
  mine[0].usUsagePage = kUsagePageGeneric;
  mine[0].usUsage = kUsageMouse;
  mine[0].dwFlags = RIDEV_INPUTSINK;
  mine[0].hwndTarget = session->window;
  mine[1] = mine[0];
  mine[1].usUsage = kUsageKeyboard;
  if (!RegisterRawInputDevices(mine, 2, sizeof(RAWINPUTDEVICE))) return false;
  session->input = true;
  return true;
}

// Puts the registrations back the way TakeInput found them.
void ReturnInput(Session* session) {
  if (!session->input) return;
  RAWINPUTDEVICE remove[2] = {};
  remove[0].usUsagePage = kUsagePageGeneric;
  remove[0].usUsage = kUsageMouse;
  remove[0].dwFlags = RIDEV_REMOVE;
  remove[1] = remove[0];
  remove[1].usUsage = kUsageKeyboard;
  RegisterRawInputDevices(remove, 2, sizeof(RAWINPUTDEVICE));
  if (!session->saved.empty()) {
    if (!RegisterRawInputDevices(session->saved.data(), static_cast<UINT>(session->saved.size()), sizeof(RAWINPUTDEVICE))) {
      log::Line("fly: could not give the raw input back to the host (%lu)", GetLastError());
    }
  }
  session->input = false;
}

void Publish(const Session& session, bool flying) {
  std::lock_guard<std::mutex> lock(g_state_mutex);
  g_state.flying = flying;
  g_state.input = session.input;
  g_state.matrix = session.matrix;
  for (int i = 0; i < 3; ++i) g_state.position[i] = session.pose.position[i];
  g_state.yaw = session.pose.yaw;
  g_state.pitch = session.pose.pitch;
  g_state.roll = session.pose.roll;
  g_state.fov = session.fov;
  g_state.speed = g_speed.load();
  g_state.mouse_events = session.mouse_events;
  g_state.key_events = session.key_events;
  g_state.restored = static_cast<uint32_t>(session.saved.size());
}

// One step: turn what was pressed and moved since the last step into a new pose, and write
// it. False when the transform can no longer be written (its object is gone).
bool Step(Session* session, float seconds) {
  FlyInput input;
  float wheel = 0;
  if (InFront()) {
    const bool* k = session->keys;
    input.forward = (k['W'] ? 1.0f : 0.0f) - (k['S'] ? 1.0f : 0.0f);
    input.right = (k['D'] ? 1.0f : 0.0f) - (k['A'] ? 1.0f : 0.0f);
    input.up = (k[VK_SPACE] || k['E'] ? 1.0f : 0.0f) - (k[VK_CONTROL] || k['Q'] ? 1.0f : 0.0f);
    input.roll = (k['C'] ? 1.0f : 0.0f) - (k['Z'] ? 1.0f : 0.0f);
    input.level = k['R'];
    input.turn = session->mouse_x;
    input.look_up = -session->mouse_y;   // raw mouse y grows towards the user
    input.speed_scale = (k[VK_SHIFT] ? 4.0f : 1.0f) * (k[VK_MENU] ? 0.25f : 1.0f);
    if (session->speed_steps != 0) g_speed.store(StepFlySpeed(g_speed.load(), session->speed_steps));
    wheel = session->wheel;
  } else {
    // Not ours to read: forget held keys, so nothing is stuck when the window comes back.
    std::fill(std::begin(session->keys), std::end(session->keys), false);
  }
  session->mouse_x = 0;
  session->mouse_y = 0;
  session->wheel = 0;
  session->speed_steps = 0;

  // The field of view is the host's to keep: read it each step, so a change from anywhere
  // else is seen, and write it only when the wheel or a command changes it.
  if (session->fov_address) {
    float fov = session->fov;
    if (xhook::memory::ReadSafe(session->fov_address, &fov, sizeof(fov)) && std::isfinite(fov)) session->fov = fov;
    const float asked = g_fov_request.exchange(kNoRequest);
    float wanted = session->fov;
    if (asked != kNoRequest) wanted = StepFlyFov(asked, 0);
    if (wheel != 0) wanted = StepFlyFov(wanted, wheel);
    if (wanted != session->fov && xhook::memory::WriteSafe(session->fov_address, &wanted, sizeof(wanted))) {
      session->fov = wanted;
    }
  }

  FlyTuning tuning;
  tuning.speed = g_speed.load();
  if (session->fov_address) tuning.radians_per_count *= FlyLookScale(session->fov);
  session->pose = StepFly(session->pose, input, seconds, tuning);

  float matrix[16];
  if (!xhook::memory::ReadSafe(session->matrix, matrix, sizeof(matrix))) return false;
  WriteFlyMatrix(session->pose, matrix);
  return xhook::memory::WriteSafe(session->matrix, matrix, sizeof(matrix));
}

void Run(uintptr_t matrix_address, uintptr_t fov_address, HANDLE ready, bool* started, std::string* error) {
  Session session;
  session.matrix = matrix_address;
  session.fov_address = fov_address;
  float matrix[16];
  bool ok = xhook::memory::ReadSafe(matrix_address, matrix, sizeof(matrix));
  if (!ok) *error = "cannot read a transform there";
  for (int i = 0; ok && i < 16; ++i) {
    if (!std::isfinite(matrix[i])) {
      ok = false;
      *error = "what is there is not a transform";
    }
  }
  if (ok && fov_address) {
    ok = xhook::memory::ReadSafe(fov_address, &session.fov, sizeof(session.fov)) && std::isfinite(session.fov) &&
         session.fov >= 1.0f && session.fov <= 179.0f;
    if (!ok) *error = "what is at the second address is not a field of view in degrees";
  }

  wchar_t class_name[64];
  swprintf_s(class_name, L"Bf6dFly-%lu-%p", GetCurrentProcessId(), static_cast<void*>(&session));
  WNDCLASSW cls{};
  if (ok) {
    session.pose = ReadFlyMatrix(matrix);
    cls.lpfnWndProc = WindowProc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = class_name;
    if (!RegisterClassW(&cls)) {
      ok = false;
      *error = "cannot register a window class (" + std::to_string(GetLastError()) + ")";
    }
  }
  if (ok) {
    session.window = CreateWindowExW(0, class_name, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, cls.hInstance, nullptr);
    if (!session.window) {
      ok = false;
      *error = "cannot create the input window (" + std::to_string(GetLastError()) + ")";
      UnregisterClassW(class_name, cls.hInstance);
    }
  }
  if (ok) {
    SetWindowLongPtrW(session.window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&session));
    if (!TakeInput(&session)) {
      ok = false;
      *error = "cannot take the mouse and keyboard (" + std::to_string(GetLastError()) + ")";
      DestroyWindow(session.window);
      UnregisterClassW(class_name, cls.hInstance);
    }
  }
  *started = ok;
  if (ok) {
    g_fov_request.store(kNoRequest);
    g_has_fov.store(fov_address != 0);
    g_flying.store(true);
    Publish(session, true);
  }
  SetEvent(ready);   // `started` and `error` belong to the caller again from here
  if (!ok) return;

  log::Line("fly: flying the transform at %s from (%.2f, %.2f, %.2f), field of view %.1f; %u raw input "
            "registrations of the host set aside",
            xhook::HexAddress(matrix_address).c_str(), session.pose.position[0], session.pose.position[1],
            session.pose.position[2], session.fov, static_cast<unsigned>(session.saved.size()));
  LARGE_INTEGER frequency{}, last{};
  QueryPerformanceFrequency(&frequency);
  QueryPerformanceCounter(&last);
  bool lost = false;
  float since_check = 0;
  for (;;) {
    const DWORD woke = MsgWaitForMultipleObjects(1, &g_stop, FALSE, 4, QS_ALLINPUT);
    if (woke == WAIT_OBJECT_0) break;
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const float seconds =
        std::min(0.1f, static_cast<float>(now.QuadPart - last.QuadPart) / static_cast<float>(frequency.QuadPart));
    last = now;
    since_check += seconds;
    if (since_check > 0.5f) {
      since_check = 0;
      TakeInput(&session);
    }
    if (!Step(&session, seconds)) {
      lost = true;
      break;
    }
    Publish(session, true);
  }
  ReturnInput(&session);
  DestroyWindow(session.window);
  UnregisterClassW(class_name, cls.hInstance);
  g_flying.store(false);
  g_has_fov.store(false);
  Publish(session, false);
  log::Line(lost ? "fly: the transform went away; stopped and gave the input back"
                 : "fly: stopped and gave the input back");
}

}  // namespace

bool Start(uintptr_t matrix, uintptr_t fov, std::string* error) {
  std::lock_guard<std::mutex> lock(g_control);
  if (g_flying.load()) {
    *error = "already flying";
    return false;
  }
  if (g_thread.joinable()) g_thread.join();   // a flight that ended by itself
  if (!g_stop) g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  const HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!g_stop || !ready) {
    *error = "cannot create an event";
    if (ready) CloseHandle(ready);
    return false;
  }
  ResetEvent(g_stop);
  bool started = false;
  g_thread = std::thread(Run, matrix, fov, ready, &started, error);
  WaitForSingleObject(ready, INFINITE);
  CloseHandle(ready);
  if (!started) g_thread.join();
  return started;
}

void Stop() {
  std::lock_guard<std::mutex> lock(g_control);
  if (!g_thread.joinable()) return;
  SetEvent(g_stop);
  g_thread.join();
}

State Get() {
  std::lock_guard<std::mutex> lock(g_state_mutex);
  State state = g_state;
  state.flying = g_flying.load();
  state.speed = g_speed.load();
  return state;
}

void SetSpeed(float metres_per_second) {
  if (!std::isfinite(metres_per_second)) return;
  g_speed.store(StepFlySpeed(metres_per_second, 0));
}

bool SetFov(float degrees) {
  if (!std::isfinite(degrees) || !g_flying.load() || !g_has_fov.load()) return false;
  g_fov_request.store(StepFlyFov(degrees, 0));
  return true;
}

}  // namespace bf6d::fly
