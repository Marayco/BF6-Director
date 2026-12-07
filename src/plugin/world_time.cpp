#include "plugin/world_time.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>

#include "core/time_control.h"
#include "plugin/log.h"
#include "plugin/settings.h"
#include "xhook/core/memory.hpp"
#include "xhook/core/types.hpp"

namespace bf6d::world_time {
namespace {

constexpr char kGroup[] = "SimulationTime";
constexpr uintptr_t kTimeScaleOffset = 0x20;          // float in the group's instance
constexpr float kSaneLimit = 100.0f;
// How long Get reads the time scale where it found it before it looks it up again: the editor
// asks on every frame, and a look-up is several guarded reads.
constexpr auto kLookAgain = std::chrono::seconds(1);

std::mutex g_mutex;
bool g_supported = false;
uintptr_t g_told = 0;        // where Use said the time scale is
bool g_held = false;         // the plugin has written the scale at g_address
uintptr_t g_address = 0;
float g_game = 1.0f;         // what was there before the plugin's first write
TimeControl g_time;
// Where the time scale was found last, and when, for Get. It is read there again until a read
// fails or kLookAgain has gone by. Writes look it up afresh (Locate): an address kept from
// before may belong to a level that has gone.
uintptr_t g_kept = 0;
std::chrono::steady_clock::time_point g_kept_at{};

bool ReadScale(uintptr_t address, float* out) {
  float value = 0;
  if (!address || !xhook::memory::ReadValue(address, &value)) return false;
  if (!std::isfinite(value) || value < 0.0f || value > kSaneLimit) return false;
  *out = value;
  return true;
}

// Where the time scale is now, or 0 with the reason (when `error` is not null).
uintptr_t Locate(std::string* error) {
  if (g_told) return g_told;
  if (!g_supported) {
    if (error) *error = "no time scale known here: say where it is with time use <address>";
    return 0;
  }
  const uintptr_t instance = settings::Find(kGroup);
  float value = 0;
  if (!instance || !ReadScale(instance + kTimeScaleOffset, &value)) {
    if (error) *error = "the game's time settings were not found";
    return 0;
  }
  return instance + kTimeScaleOffset;
}

// Where the time scale is, for reading it, and what is there now: where it was found last
// while that still reads as a time scale and is less than kLookAgain old, else looked up
// again. 0 when there is none.
uintptr_t Kept(float* value) {
  const auto now = std::chrono::steady_clock::now();
  if (g_kept && now - g_kept_at < kLookAgain && ReadScale(g_kept, value)) return g_kept;
  g_kept = 0;
  const uintptr_t address = Locate(nullptr);
  if (!address || !ReadScale(address, value)) return 0;
  g_kept = address;
  g_kept_at = now;
  return address;
}

// The control as the host's own value has it.
TimeControl FromHost(float value) { return WithTimeScale(TimeControl{}, value); }

template <typename Change>
bool Apply(Change change, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  const uintptr_t address = Locate(error);
  if (!address) return false;
  float now = 0;
  if (!ReadScale(address, &now)) {
    *error = "what is there is not a time scale";
    return false;
  }
  TimeControl time = g_time;
  float game = g_game;
  if (!g_held || g_address != address) {
    time = FromHost(now);
    game = now;
  }
  const TimeControl next = change(time);
  if (!xhook::memory::WriteSafe(address, &next.scale, sizeof(next.scale))) {
    *error = "the time scale cannot be written";
    return false;
  }
  if (!g_held || g_address != address || next.scale != g_time.scale) {
    if (IsFrozen(next)) {
      log::Line("time: frozen (resumes at %.2f)", next.resume);
    } else {
      log::Line("time: running at %.2f", next.scale);
    }
  }
  g_time = next;
  g_game = game;
  g_address = address;
  g_held = true;
  // Get reads the scale where it was just written.
  g_kept = address;
  g_kept_at = std::chrono::steady_clock::now();
  return true;
}

bool RestoreLocked(std::string* error) {
  if (!g_held) return true;
  g_held = false;
  g_time = TimeControl{};
  // A scale that is no longer where it was went away with its world: nothing to put back.
  if (Locate(nullptr) != g_address) return true;
  if (!xhook::memory::WriteSafe(g_address, &g_game, sizeof(g_game))) {
    *error = "the time scale cannot be written";
    return false;
  }
  log::Line("time: the host's own speed is back (%.2f)", g_game);
  return true;
}

}  // namespace

void Init(bool supported_build) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_supported = supported_build;
}

void Shutdown() {
  std::string error;
  if (!Restore(&error)) log::Line("time: could not put the host's speed back: %s", error.c_str());
}

bool Use(uintptr_t address, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  float value = 0;
  if (!ReadScale(address, &value)) {
    *error = "what is there is not a time scale (a float from 0 to 100)";
    return false;
  }
  if (!RestoreLocked(error)) return false;
  g_told = address;
  g_kept = 0;
  return true;
}

bool Freeze(std::string* error) { return Apply(FreezeTime, error); }
bool Resume(std::string* error) { return Apply(ResumeTime, error); }
bool Toggle(std::string* error) { return Apply(ToggleFreeze, error); }

bool SetScale(float scale, std::string* error) {
  if (!std::isfinite(scale)) {
    *error = "the scale is a number";
    return false;
  }
  return Apply([scale](TimeControl time) { return WithTimeScale(time, scale); }, error);
}

bool Step(int steps, std::string* error) {
  return Apply([steps](TimeControl time) { return StepTimeScale(time, steps); }, error);
}

bool Restore(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return RestoreLocked(error);
}

State Get() {
  std::lock_guard<std::mutex> lock(g_mutex);
  State state;
  const uintptr_t address = Kept(&state.value);
  if (!address) return state;
  state.found = true;
  state.address = address;
  const bool held = g_held && g_address == address;
  const TimeControl time = held ? g_time : FromHost(state.value);
  state.held = held;
  state.frozen = IsFrozen(time);
  state.scale = time.scale;
  state.resume = time.resume;
  state.game = held ? g_game : state.value;
  return state;
}

}  // namespace bf6d::world_time
