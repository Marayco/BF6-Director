#include "plugin/fly.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>
#include <vector>

#include "core/camera_path.h"
#include "core/fast_write.h"
#include "core/fly_camera.h"
#include "core/flight_keys.h"
#include "core/keymap.h"
#include "plugin/director.h"
#include "plugin/game_input.h"
#include "plugin/keys.h"
#include "plugin/log.h"
#include "kinhook/core/memory.hpp"
#include "kinhook/core/types.hpp"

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
std::atomic<uint32_t> g_speed_keyed{0};   // changes of the speed by its keys
std::atomic<float> g_fov_request{kNoRequest};   // a field of view asked for by command
std::atomic<bool> g_has_fov{false};
std::atomic<bool> g_hold{false};                // the hands on the mouse and keys do not steer
std::atomic<uint64_t> g_steps{0};               // steps taken and published, over all flights

constexpr size_t kMostKeys = 4096;
constexpr float kLensWithoutOne = 55.0f;        // degrees, for a key placed on a flight that cannot zoom

std::mutex g_path_mutex;         // the path, its playback, and a move waiting to be taken
CameraPath g_path;
bool g_path_playing = false;
bool g_path_paused = false;
float g_path_time = 0;
bool g_move_pending = false;
bool g_move_angles = false;
FlyPose g_move;
bool g_place_pending = false;    // a Place for the next step
FlyPose g_place;
float g_place_fov = 0;
// The order the move and the place were asked in: a step takes them in that order.
unsigned long long g_asked = 0, g_move_asked = 0, g_place_asked = 0;

std::atomic<Tick> g_tick{nullptr};
std::atomic<float> g_held_wheel{0.0f};
std::atomic<bool> g_steering{false};
// The mouse buttons as the raw input reports them: left, right, middle. Read from the raw
// input rather than the system's key state, which legacy-free input may leave behind.
std::atomic<bool> g_button[3] = {};
// Whether the mouse is taken without legacy messages (`fly legacy off`). It is not by
// default: without them a click on the game's window does not bring it to the front (seen
// in the game, 2026-12-06: the editor stayed out of reach after clicking back into it), and
// the game reads the mouse through raw input and its polling calls, which are held back
// (plugin/game_input.h), not through the messages.
std::atomic<bool> g_no_legacy{false};
// Asks the flight to register its raw input again at once (the legacy switch changed), and
// how many such asks it has carried out.
std::atomic<uint64_t> g_retake_asked{0};
std::atomic<uint64_t> g_retake_done{0};

DWORD MouseFlags() { return RIDEV_INPUTSINK | (g_no_legacy.load() ? RIDEV_NOLEGACY : 0); }

// The raw input registrations, one change at a time: the flight taking the mouse and the
// keyboard and giving them back, and the host's own RegisterRawInputDevices calls, which
// plugin/game_input.h carries out or keeps under this lock. Its holders call nothing that
// waits for a window's thread, so a window's thread may wait for it.
std::mutex g_registration;
// Changed under g_registration: the flight's window is registered for the raw mouse and
// keyboard, from the moment it took them to the moment it begins to give them back.
std::atomic<bool> g_holds{false};
// Under g_registration: what the host last asked for its raw mouse ([0]) and keyboard ([1]),
// found registered when the flight took them or asked for since. Carried out when the flight
// gives them back, then forgotten.
struct HostWish {
  bool registered = false;
  RAWINPUTDEVICE device{};
};
HostWish g_host[2];
std::atomic<uint32_t> g_host_count{0};   // of g_host, those registered: for the state and the log
std::atomic<uint64_t> g_taken_back{0};   // times the flight had to take its raw input back from the host

int HostIndex(USHORT usage) { return usage == kUsageKeyboard ? 1 : 0; }

// Under g_registration.
void CountHost() {
  uint32_t count = 0;
  for (const HostWish& wish : g_host) count += wish.registered ? 1u : 0u;
  g_host_count.store(count);
}

// The host's wishes, in the log: copied under the lock, written outside it.
void LogHostWish() {
  HostWish copy[2];
  {
    std::lock_guard<std::mutex> lock(g_registration);
    for (int i = 0; i < 2; ++i) copy[i] = g_host[i];
  }
  for (const HostWish& wish : copy) {
    if (!wish.registered) continue;
    log::Line("fly: the host's own registration: usage %u, flags 0x%lX, window %s", wish.device.usUsage,
              wish.device.dwFlags, kinhook::HexAddress(reinterpret_cast<uintptr_t>(wish.device.hwndTarget)).c_str());
  }
}

void AddTo(std::atomic<float>& total, float amount) {
  float now = total.load();
  while (!total.compare_exchange_weak(now, now + amount)) {
  }
}

// Owned by the flying thread.
struct Session {
  uintptr_t matrix = 0;
  uintptr_t fov_address = 0;           // 0: this flight cannot zoom
  float fov = 0;
  HWND window = nullptr;
  bool input = false;                  // the raw mouse and keyboard were taken (the host's are in g_host)
  bool keys[256] = {};
  float mouse_x = 0;
  float mouse_y = 0;
  float wheel = 0;
  // Keys pressed since the last step, with the modifiers held at the time, in order: the step
  // asks the keymap what each one does (level, faster, slower).
  static constexpr int kMaxPresses = 16;
  Chord presses[kMaxPresses];
  int press_count = 0;
  // The person's keys (Settings > Keys, plugin/keys.h), taken again whenever they change.
  Keymap keymap;
  FlightHeldKeys held = HeldKeysOf(keymap);
  uint64_t keys_revision = 0;
  uint64_t mouse_events = 0;
  uint64_t key_events = 0;
  FlyPose pose;
};

// A key or a mouse button went down: noted as held, and as a press (not the repeats of a key held
// down) with the modifiers held at the time. Raw input names Shift, Ctrl and Alt by their generic
// codes, as the keymap keeps them.
void KeyDown(Session* session, int key) {
  if (key <= 0 || key > 255) return;
  if (!session->keys[key] && session->press_count < Session::kMaxPresses) {
    Chord& chord = session->presses[session->press_count++];
    chord.key = key;
    chord.ctrl = session->keys[VK_CONTROL];
    chord.shift = session->keys[VK_SHIFT];
    chord.alt = session->keys[VK_MENU];
  }
  session->keys[key] = true;
}

// The middle and side buttons are keys too, for the flight's keys bound to them (Settings > Keys).
struct ButtonKey {
  USHORT down;
  USHORT up;
  int key;
};
constexpr ButtonKey kButtonKeys[] = {
    {RI_MOUSE_MIDDLE_BUTTON_DOWN, RI_MOUSE_MIDDLE_BUTTON_UP, VK_MBUTTON},
    {RI_MOUSE_BUTTON_4_DOWN, RI_MOUSE_BUTTON_4_UP, VK_XBUTTON1},
    {RI_MOUSE_BUTTON_5_DOWN, RI_MOUSE_BUTTON_5_UP, VK_XBUTTON2},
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
        const USHORT b = mouse.usButtonFlags;
        if (b & RI_MOUSE_LEFT_BUTTON_DOWN) g_button[0].store(true);
        if (b & RI_MOUSE_LEFT_BUTTON_UP) g_button[0].store(false);
        if (b & RI_MOUSE_RIGHT_BUTTON_DOWN) g_button[1].store(true);
        if (b & RI_MOUSE_RIGHT_BUTTON_UP) g_button[1].store(false);
        if (b & RI_MOUSE_MIDDLE_BUTTON_DOWN) g_button[2].store(true);
        if (b & RI_MOUSE_MIDDLE_BUTTON_UP) g_button[2].store(false);
        for (const ButtonKey& button : kButtonKeys) {
          if (b & button.down) KeyDown(session, button.key);
          if (b & button.up) session->keys[button.key] = false;
        }
        if (mouse.usButtonFlags & RI_MOUSE_WHEEL) {
          session->wheel += static_cast<float>(static_cast<SHORT>(mouse.usButtonData)) / static_cast<float>(WHEEL_DELTA);
        }
        ++session->mouse_events;
      } else if (input.header.dwType == RIM_TYPEKEYBOARD) {
        const RAWKEYBOARD& key = input.data.keyboard;
        if (key.VKey < 256) {
          if (key.Flags & RI_KEY_BREAK) {
            session->keys[key.VKey] = false;
          } else {
            KeyDown(session, key.VKey);
          }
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

// Points the process's raw mouse and keyboard at `session->window`, keeping the host's
// registrations found there as its wish (g_host). Called again while flying (every half second,
// and when the legacy switch changes), it takes them back from a host that registered itself
// anew past plugin/game_input.h (before its hook went in, or by another way), and keeps that
// newer registration as the wish. A mouse taken back has its buttons forgotten: their releases
// may have gone to the host, and a button left down here holds the editor's drag.
bool TakeInput(Session* session) {
  bool ours[2] = {};    // registered to the flight's window: mouse, keyboard
  bool right[2] = {};   // ... and with the flags the flight wants now
  bool mouse_back = false;
  bool keyboard_back = false;
  bool done = false;
  DWORD error = 0;
  {
    std::lock_guard<std::mutex> lock(g_registration);
    std::vector<RAWINPUTDEVICE> now;
    if (!Registered(&now)) return false;
    // A flight starts with no wish of the host's: what it has is found now.
    if (!session->input) {
      for (HostWish& wish : g_host) wish = HostWish{};
    }
    for (const RAWINPUTDEVICE& device : now) {
      const int i = HostIndex(device.usUsage);
      if (device.hwndTarget == session->window) {
        const DWORD wanted = device.usUsage == kUsageMouse ? MouseFlags() : RIDEV_INPUTSINK;
        ours[i] = true;
        right[i] = device.dwFlags == wanted;
        continue;
      }
      g_host[i].registered = true;
      g_host[i].device = device;
    }
    CountHost();
    if (right[0] && right[1]) return true;
    mouse_back = session->input && !ours[0];
    keyboard_back = session->input && !ours[1];
    RAWINPUTDEVICE mine[2] = {};
    mine[0].usUsagePage = kUsagePageGeneric;
    mine[0].usUsage = kUsageMouse;
    mine[0].dwFlags = MouseFlags();
    mine[0].hwndTarget = session->window;
    mine[1] = mine[0];
    mine[1].usUsage = kUsageKeyboard;
    mine[1].dwFlags = RIDEV_INPUTSINK;
    done = RegisterRawInputDevices(mine, 2, sizeof(RAWINPUTDEVICE)) != FALSE;
    if (done) {
      session->input = true;
      g_holds.store(true, std::memory_order_release);
    } else {
      error = GetLastError();
    }
  }
  // On the flight's own thread, which also handles its raw input: no release lands in between.
  if (mouse_back) {
    for (std::atomic<bool>& button : g_button) button.store(false);
  }
  if (mouse_back || keyboard_back) {
    g_taken_back.fetch_add(1);
    log::Line("fly: the host had registered its raw %s anew; %s",
              mouse_back ? (keyboard_back ? "mouse and keyboard" : "mouse") : "keyboard",
              done ? (mouse_back ? "taken back, the mouse buttons forgotten" : "taken back") : "could not take it back");
  }
  if (!done) {
    SetLastError(error);   // for the caller's message
    return false;
  }
  return true;
}

// Gives the raw mouse and keyboard back: the flight's registrations come out, and the host's
// wishes (what it had when the flight took them, or asked for since) are carried out.
void ReturnInput(Session* session) {
  if (!session->input) return;
  bool failed[2] = {};
  DWORD errors[2] = {};
  {
    std::lock_guard<std::mutex> lock(g_registration);
    g_holds.store(false, std::memory_order_release);
    RAWINPUTDEVICE remove[2] = {};
    remove[0].usUsagePage = kUsagePageGeneric;
    remove[0].usUsage = kUsageMouse;
    remove[0].dwFlags = RIDEV_REMOVE;
    remove[1] = remove[0];
    remove[1].usUsage = kUsageKeyboard;
    RegisterRawInputDevices(remove, 2, sizeof(RAWINPUTDEVICE));
    // One at a time, so that a wish the system refuses does not keep the other from it.
    for (int i = 0; i < 2; ++i) {
      if (!g_host[i].registered) continue;
      if (!RegisterRawInputDevices(&g_host[i].device, 1, sizeof(RAWINPUTDEVICE))) {
        failed[i] = true;
        errors[i] = GetLastError();
      }
    }
    for (HostWish& wish : g_host) wish = HostWish{};
    CountHost();
  }
  session->input = false;
  for (int i = 0; i < 2; ++i) {
    if (failed[i]) {
      log::Line("fly: could not give the raw %s back to the host (%lu)", i == 0 ? "mouse" : "keyboard", errors[i]);
    }
  }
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
  g_state.restored = g_host_count.load();
}

// One step: turn what was pressed and moved since the last step into a new pose, and write
// it. False when the transform can no longer be written (its object is gone).
bool Step(Session* session, float seconds) {
  // A move asked for by command, or the camera path being played, decides this step's pose;
  // the hands on the mouse and keys do not steer while a path plays.
  bool on_path = false;
  float path_fov = 0;
  {
    std::lock_guard<std::mutex> lock(g_path_mutex);
    if (g_move_pending || g_place_pending) {
      // In the order they were asked: a scrub's place used to undo a `fly to` asked after it.
      FlyAsked asked;
      asked.move = g_move_pending;
      asked.move_angles = g_move_angles;
      asked.move_pose = g_move;
      asked.move_order = g_move_asked;
      asked.place = g_place_pending;
      asked.place_pose = g_place;
      asked.place_fov = g_place_fov;
      asked.place_order = g_place_asked;
      const FlyTaken taken = TakeAsked(session->pose, asked);
      session->pose = taken.pose;
      if (taken.placed) {
        path_fov = taken.fov;
        on_path = true;
      }
      g_move_pending = false;
      g_place_pending = false;
      g_path_playing = false;
    }
    if (g_path_playing) {
      if (!g_path_paused) g_path_time += seconds;
      FlyPose pose;
      on_path = g_path.Sample(g_path_time, &pose, &path_fov);
      if (on_path) session->pose = pose;
      // At the end the camera stays on the last key, and the hands have it again.
      if (!on_path || g_path_time >= g_path.duration()) g_path_playing = false;
    }
  }

  if (keys::Revision() != session->keys_revision) {
    session->keys_revision = keys::Revision();
    session->keymap = keys::Get().keys;
    session->held = HeldKeysOf(session->keymap);
  }
  FlyInput input;
  float wheel = 0;
  const bool front = InFront();
  const bool right = front && g_button[1].load();
  const bool editor = g_hold.load(std::memory_order_acquire);
  const FlyRoute route = RouteFlyInput(front, right, editor);
  g_steering.store(route.steer, std::memory_order_release);
  // While the camera is flown the cursor stands still, so the editor's pointer is where it
  // was when the button comes up. It is let go of the moment the game is not in front, so the
  // cursor is never held for another window.
  game_input::Lock(route.steer);
  if (route.steer) {
    ReadHeldKeys(session->held, session->keys, &input);
    input.turn = session->mouse_x;
    input.look_up = -session->mouse_y;   // raw mouse y grows towards the user
  }
  // The flight's own presses since the last step (level the camera, fly faster or slower),
  // where the keymap says they are the flight's. None while Settings > Keys waits for a key.
  int speed_steps = 0;
  if (front && !keys::Capturing()) {
    for (int i = 0; i < session->press_count; ++i) {
      switch (FlightPressOf(session->keymap, session->presses[i], route.steer, editor)) {
        case FlightPress::Level:
          input.level = true;
          break;
        case FlightPress::Faster:
          ++speed_steps;
          break;
        case FlightPress::Slower:
          --speed_steps;
          break;
        default:
          break;
      }
    }
  }
  session->press_count = 0;
  // Minus and plus change the speed whenever the flight is in front, over the editor too, as in
  // MGSV Director, but not while a field of the editor takes the keys (regression, 2026-12-08: they
  // counted only while the right button was held). The editor says the new speed (SpeedKeyed).
  if (speed_steps != 0 && !(editor && director::Typing())) {
    g_speed.store(StepFlySpeed(g_speed.load(), speed_steps));
    g_speed_keyed.fetch_add(1, std::memory_order_release);
  }
  if (route.lens) {
    wheel = session->wheel;
  } else if (front && session->wheel != 0) {
    AddTo(g_held_wheel, session->wheel);   // the editor's
  }
  // Away from the game, forget the keys held: their releases go elsewhere and nothing must be
  // stuck when it comes back. In front, the raw input keeps them right, so a key held before
  // the right button is pressed flies at once.
  if (!front) std::fill(std::begin(session->keys), std::end(session->keys), false);
  session->mouse_x = 0;
  session->mouse_y = 0;
  session->wheel = 0;

  // The field of view is the host's to keep: read it each step, so a change from anywhere
  // else is seen, and write it only when the wheel or a command changes it.
  if (session->fov_address) {
    float fov = session->fov;
    if (kinhook::memory::ReadSafe(session->fov_address, &fov, sizeof(fov)) && std::isfinite(fov)) session->fov = fov;
    const float asked = g_fov_request.exchange(kNoRequest);
    float wanted = session->fov;
    if (on_path) {
      // A field of view asked for after the place was (SetFov) is the newer word.
      if (path_fov > 0) {
        wanted = StepFlyFov(path_fov, 0);
      } else if (asked != kNoRequest) {
        wanted = StepFlyFov(asked, 0);
      }
    } else {
      if (asked != kNoRequest) wanted = StepFlyFov(asked, 0);
      if (wheel != 0) wanted = StepFlyFov(wanted, wheel);
    }
    if (wanted != session->fov && WriteFast(session->fov_address, &wanted, sizeof(wanted))) {
      session->fov = wanted;
    }
  }

  if (!on_path) {
    FlyTuning tuning;
    tuning.speed = g_speed.load();
    if (session->fov_address) tuning.radians_per_count *= FlyLookScale(session->fov);
    session->pose = StepFly(session->pose, input, seconds, tuning);
  }

  float matrix[16];
  if (!kinhook::memory::ReadSafe(session->matrix, matrix, sizeof(matrix))) return false;
  WriteFlyMatrix(session->pose, matrix);
  return WriteFast(session->matrix, matrix, sizeof(matrix));
}

void Run(uintptr_t matrix_address, uintptr_t fov_address, HANDLE ready, bool* started, std::string* error) {
  Session session;
  session.matrix = matrix_address;
  session.fov_address = fov_address;
  float matrix[16];
  bool ok = kinhook::memory::ReadSafe(matrix_address, matrix, sizeof(matrix));
  if (!ok) *error = "cannot read a transform there";
  for (int i = 0; ok && i < 16; ++i) {
    if (!std::isfinite(matrix[i])) {
      ok = false;
      *error = "what is there is not a transform";
    }
  }
  if (ok && fov_address) {
    ok = kinhook::memory::ReadSafe(fov_address, &session.fov, sizeof(session.fov)) && std::isfinite(session.fov) &&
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
            kinhook::HexAddress(matrix_address).c_str(), session.pose.position[0], session.pose.position[1],
            session.pose.position[2], session.fov, static_cast<unsigned>(g_host_count.load()));
  LogHostWish();
  LARGE_INTEGER frequency{}, last{};
  QueryPerformanceFrequency(&frequency);
  QueryPerformanceCounter(&last);
  bool lost = false;
  float since_check = 0;
  uint64_t retakes = g_retake_asked.load();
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
    const uint64_t asked = g_retake_asked.load();
    if (since_check > 0.5f || asked != retakes) {
      since_check = 0;
      TakeInput(&session);
      retakes = asked;
      g_retake_done.store(asked);
    }
    if (const Tick tick = g_tick.load(std::memory_order_acquire)) tick(seconds);
    if (!Step(&session, seconds)) {
      lost = true;
      break;
    }
    Publish(session, true);
    g_steps.fetch_add(1);
  }
  // The cursor first: whatever happens to the rest, it is never left held.
  game_input::Lock(false);
  ReturnInput(&session);
  DestroyWindow(session.window);
  UnregisterClassW(class_name, cls.hInstance);
  g_flying.store(false);
  g_has_fov.store(false);
  {
    // The keys stay for the next flight; a playback or a move belonged to this one.
    std::lock_guard<std::mutex> lock(g_path_mutex);
    g_path_playing = false;
    g_path_paused = false;
    g_move_pending = false;
    g_place_pending = false;
  }
  g_held_wheel.store(0.0f);
  g_steering.store(false);
  for (std::atomic<bool>& button : g_button) button.store(false);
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
  g_hold.store(false);                        // a new flight starts with the hands on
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
  state.held = g_hold.load();
  state.steering = g_steering.load();
  uint32_t buttons = 0;
  for (int i = 0; i < 3; ++i) {
    if (g_button[i].load()) buttons |= 1u << i;
  }
  state.buttons = buttons;
  state.retakes = g_taken_back.load();
  return state;
}

bool Steering() { return g_steering.load(std::memory_order_acquire); }

bool ButtonDown(int button) { return button >= 0 && button < 3 && g_flying.load() && g_button[button].load(); }

uint32_t AsyncButtons() {
  constexpr int kButtonVirtualKeys[3] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON};
  uint32_t buttons = 0;
  for (int i = 0; i < 3; ++i) {
    if (GetAsyncKeyState(kButtonVirtualKeys[i]) & 0x8000) buttons |= 1u << i;
  }
  return buttons;
}

std::mutex& RegistrationLock() { return g_registration; }

bool HoldsInput() { return g_holds.load(std::memory_order_acquire); }

void KeepHostWish(uint16_t usage, uint32_t flags, uintptr_t window) {
  if (usage != kUsageMouse && usage != kUsageKeyboard) return;
  HostWish& wish = g_host[HostIndex(usage)];
  if (flags & RIDEV_REMOVE) {
    wish = HostWish{};
  } else {
    wish.registered = true;
    wish.device.usUsagePage = kUsagePageGeneric;
    wish.device.usUsage = usage;
    wish.device.dwFlags = flags;
    wish.device.hwndTarget = reinterpret_cast<HWND>(window);
  }
  CountHost();
}

bool SetLegacy(bool legacy) {
  g_no_legacy.store(!legacy);
  if (!g_flying.load()) return false;
  // The flight registers its raw input again on its next step; wait for that.
  const uint64_t asked = g_retake_asked.fetch_add(1) + 1;
  for (int i = 0; i < 250 && g_flying.load() && g_retake_done.load() < asked; ++i) Sleep(2);
  return g_retake_done.load() >= asked;
}

bool Legacy() { return !g_no_legacy.load(); }

void Hold(bool hold) { g_hold.store(hold, std::memory_order_release); }

void SetSpeed(float metres_per_second) {
  if (!std::isfinite(metres_per_second)) return;
  g_speed.store(StepFlySpeed(metres_per_second, 0));
}

uint32_t SpeedKeyed() { return g_speed_keyed.load(std::memory_order_acquire); }

float Speed() { return g_speed.load(); }

bool SetFov(float degrees) {
  if (!std::isfinite(degrees) || !g_flying.load() || !g_has_fov.load()) return false;
  // The later word wins: a place still waiting for the flight's next step keeps its pose and
  // leaves the field of view to this (it used to take this request with it and drop it, which
  // lost a zoom asked for right after a key was set).
  std::lock_guard<std::mutex> lock(g_path_mutex);
  if (g_place_pending) g_place_fov = 0.0f;
  g_fov_request.store(StepFlyFov(degrees, 0));
  return true;
}

bool MoveTo(const float position[3], const float* angles, std::string* error) {
  if (!g_flying.load()) {
    *error = "not flying: there is no camera to move";
    return false;
  }
  uint64_t before = 0;
  {
    std::lock_guard<std::mutex> lock(g_path_mutex);
    for (int i = 0; i < 3; ++i) g_move.position[i] = position[i];
    g_move_angles = angles != nullptr;
    if (angles) {
      const float limit = FlyTuning().pitch_limit;
      g_move.yaw = angles[0];
      g_move.pitch = std::max(-limit, std::min(limit, angles[1]));
      g_move.roll = angles[2];
    }
    g_move_pending = true;
    g_move_asked = ++g_asked;
    before = g_steps.load();
  }
  // A step that was under way when the move was asked for may publish without it; the one
  // after has taken it.
  for (int i = 0; i < 250 && g_flying.load() && g_steps.load() < before + 2; ++i) Sleep(2);
  std::lock_guard<std::mutex> lock(g_path_mutex);
  if (g_move_pending || g_steps.load() < before + 2) {
    g_move_pending = false;
    *error = "the flight ended before it took the move";
    return false;
  }
  return true;
}

void Place(const float position[3], const float angles[3], float fov) {
  if (!g_flying.load()) return;
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(position[i]) || !std::isfinite(angles[i])) return;
  }
  std::lock_guard<std::mutex> lock(g_path_mutex);
  for (int i = 0; i < 3; ++i) g_place.position[i] = position[i];
  const float limit = FlyTuning().pitch_limit;
  g_place.yaw = angles[0];
  g_place.pitch = std::max(-limit, std::min(limit, angles[1]));
  g_place.roll = angles[2];
  g_place_fov = std::isfinite(fov) && fov > 0 ? fov : 0.0f;
  if (g_place_fov > 0) g_fov_request.store(kNoRequest);   // and a place's field of view over one asked before it
  g_place_pending = true;
  g_place_asked = ++g_asked;
}

void SetTick(Tick tick) { g_tick.store(tick, std::memory_order_release); }

float TakeWheel() { return g_held_wheel.exchange(0.0f); }

bool PathAdd(std::string* error) {
  if (!g_flying.load()) {
    *error = "not flying: a key is placed at the view being flown";
    return false;
  }
  FlyPose pose;
  float fov = 0;
  {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    for (int i = 0; i < 3; ++i) pose.position[i] = g_state.position[i];
    pose.yaw = g_state.yaw;
    pose.pitch = g_state.pitch;
    pose.roll = g_state.roll;
    fov = g_state.fov;
  }
  if (!(fov >= 1.0f)) fov = kLensWithoutOne;
  std::lock_guard<std::mutex> lock(g_path_mutex);
  if (g_path.size() >= kMostKeys) {
    *error = "the path is full";
    return false;
  }
  g_path.Add(pose, fov);
  return true;
}

bool PathRemoveLast() {
  std::lock_guard<std::mutex> lock(g_path_mutex);
  const bool removed = g_path.RemoveLast();
  if (g_path.size() < 2) g_path_playing = false;
  return removed;
}

void PathClear() {
  std::lock_guard<std::mutex> lock(g_path_mutex);
  g_path.Clear();
  g_path_playing = false;
}

void PathSetSeconds(float seconds) {
  std::lock_guard<std::mutex> lock(g_path_mutex);
  const float old = g_path.segment_seconds();
  g_path.SetSegmentSeconds(seconds);
  // A flight under way keeps its place on the path.
  g_path_time *= g_path.segment_seconds() / old;
}

bool PathPlay(std::string* error) {
  if (!g_flying.load()) {
    *error = "not flying: a path is played by the camera being flown";
    return false;
  }
  std::lock_guard<std::mutex> lock(g_path_mutex);
  if (g_path.size() < 2) {
    *error = "a path needs two keys";
    return false;
  }
  g_path_time = 0;
  g_path_paused = false;
  g_path_playing = true;
  return true;
}

void PathStop() {
  std::lock_guard<std::mutex> lock(g_path_mutex);
  g_path_playing = false;
  g_path_paused = false;
}

void PathPause(bool paused) {
  std::lock_guard<std::mutex> lock(g_path_mutex);
  if (g_path_playing) g_path_paused = paused;
}

PathState GetPath() {
  std::lock_guard<std::mutex> lock(g_path_mutex);
  PathState state;
  state.keys = static_cast<uint32_t>(g_path.size());
  state.seconds = g_path.segment_seconds();
  state.duration = g_path.duration();
  state.playing = g_path_playing;
  state.paused = g_path_playing && g_path_paused;
  state.time = g_path_time;
  return state;
}

}  // namespace bf6d::fly
