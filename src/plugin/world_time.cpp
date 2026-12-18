#include "plugin/world_time.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

#include "core/fast_write.h"
#include "core/time_control.h"
#include "core/vehicle_keeper.h"
#include "plugin/log.h"
#include "plugin/settings.h"
#include "kinhook/core/memory.hpp"
#include "kinhook/core/types.hpp"

namespace bf6d::world_time {
namespace {

constexpr char kGroup[] = "SimulationTime";
constexpr uintptr_t kTimeScaleOffset = 0x20;          // float in the group's instance
constexpr char kEmitterGroup[] = "EmitterSystem";
constexpr uintptr_t kEmitterTimeScaleOffset = 0x6C;   // float: particle/explosion simulation speed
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
bool g_needs_motion = false;
float g_timescale = 1.0f;    // SetTimescale: the film's playback speed
bool g_effect_window = false;
bool g_cleaning = false;
float SimulationScale(float world) {
  // Cleanup is an absolute simulation rate. A user's 4x world must not
  // turn the fast phase into 64x or swallow the ordinary-speed finish.
  if (g_cleaning && world > 0) return g_timescale;
  return std::min(kSaneLimit, MotionWorldScale(world, g_effect_window ? 1.0f : g_timescale, g_needs_motion));
}
bool g_emitter_held = false; // the plugin has changed EmitterSystem.TimeScale
uintptr_t g_emitter_address = 0;
float g_game_emitter = 1.0f; // host's EmitterSystem.TimeScale before our first write
float g_emitter_factor = 1.0f; // active multiplier applied to EmitterSystem.TimeScale
bool g_timeline_freeze = false;   // paused on a vehicle explosion or settled flight: holds sim + emitters at 0
bool g_pass_freeze = false;       // multi-pass export capturing companion matte on the same instant
bool g_effects_only = false;
// Where the time scale was found last, and when, for Get. It is read there again until a read
// fails or kLookAgain has gone by. Writes look it up afresh (Locate): an address kept from
// before may belong to a level that has gone.
uintptr_t g_kept = 0;
std::chrono::steady_clock::time_point g_kept_at{};
uintptr_t g_emitter_kept = 0;
std::chrono::steady_clock::time_point g_emitter_kept_at{};

// A frozen world's breath (Breathe): the scale it runs at meanwhile, and until when.
constexpr float kBreath = 0.005f;
constexpr float kPass = 0.1f;        // the scale at which a frozen world lets some of its time pass (Pass)
float g_breath_scale = kBreath;      // what a breath runs at now: kPass while Pass waits
bool g_breathing = false;
std::chrono::steady_clock::time_point g_breath_until{};
std::thread g_breather;
std::condition_variable g_breath_wake;
bool g_breather_stop = false;

bool ReadScale(uintptr_t address, float* out) {
  float value = 0;
  if (!address || !kinhook::memory::ReadValue(address, &value)) return false;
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

uintptr_t LocateEmitter() {
  if (!g_supported) return 0;
  float value = 0;
  const auto now = std::chrono::steady_clock::now();
  if (g_emitter_kept && now - g_emitter_kept_at < kLookAgain && ReadScale(g_emitter_kept, &value)) {
    return g_emitter_kept;
  }
  g_emitter_kept = 0;
  const uintptr_t instance = settings::Find(kEmitterGroup);
  if (!instance || !ReadScale(instance + kEmitterTimeScaleOffset, &value)) return 0;
  g_emitter_kept = instance + kEmitterTimeScaleOffset;
  g_emitter_kept_at = now;
  return g_emitter_kept;
}

bool EffectivelyFrozenLocked() { return IsFrozen(g_time) || g_timeline_freeze || g_pass_freeze; }

void WriteEmitterLocked(float scale) {
  if (scale <= 0.0f) g_emitter_factor = 0.0f;
  const uintptr_t address = LocateEmitter();
  if (!address) return;
  float now = 1.0f;
  if (!ReadScale(address, &now)) return;
  if (!g_emitter_held || g_emitter_address != address) {
    g_game_emitter = now;
    g_emitter_address = address;
    g_emitter_held = true;
  }
  if (now != scale) WriteFast(address, &scale, sizeof(scale));
}

void RestoreEmitterLocked() {
  g_emitter_factor = 1.0f;
  if (!g_emitter_held) return;
  g_emitter_held = false;
  if (LocateEmitter() == g_emitter_address) {
    WriteFast(g_emitter_address, &g_game_emitter, sizeof(g_game_emitter));
  }
}

void SyncEmitterLocked() {
  if (EffectivelyFrozenLocked() || g_effects_only) {
    g_emitter_factor = 0.0f;
    WriteEmitterLocked(0.0f);
    return;
  }
  // When MotionWorldScale floors SimulationTime.TimeScale above the requested rate
  // (e.g. 0.28 during 0.25x slow-mo or 60 fps video export), scale EmitterSystem.TimeScale
  // down proportionally so fireballs, smoke, and debris run at true 1:1 film time.
  if (g_held && !g_cleaning && !g_effect_window && g_needs_motion) {
    const float requested = g_time.scale * g_timescale;
    const float actual = SimulationScale(g_time.scale);
    const float factor = EmitterRateFactor(requested, actual);
    if (factor < 0.999f) {
      const uintptr_t address = LocateEmitter();
      float now = 1.0f;
      if (address && ReadScale(address, &now)) {
        if (!g_emitter_held || g_emitter_address != address) {
          g_game_emitter = now;
          g_emitter_address = address;
          g_emitter_held = true;
        }
        const float target = g_game_emitter * factor;
        if (std::fabs(now - target) > 1e-4f) WriteFast(address, &target, sizeof(target));
        g_emitter_factor = factor;
        return;
      }
    }
  }
  RestoreEmitterLocked();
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

void BreathLoop();

// Breathe with g_mutex held.
void BreatheLocked(int milliseconds) {
  if (g_breather_stop || g_pass_freeze || !g_held || !EffectivelyFrozenLocked() || Locate(nullptr) != g_address) return;
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(1, milliseconds));
  if (!g_breathing) {
    if (!WriteFast(g_address, &g_breath_scale, sizeof(g_breath_scale))) return;
    g_breathing = true;
    g_breath_until = until;
    if (!g_breather.joinable()) g_breather = std::thread(BreathLoop);
  } else {
    g_breath_until = std::max(g_breath_until, until);
  }
  // Keep emitters frozen during a breath so fireballs and smoke stay dead still while actors/vehicles pose.
  WriteEmitterLocked(0.0f);
  g_breath_wake.notify_all();
}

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
  const bool eff_frozen = IsFrozen(next) || g_timeline_freeze || g_pass_freeze;
  // A world frozen in the middle of a breath stays in it until the breath is over.
  if (!eff_frozen) g_breathing = false;
  const float written = g_breathing ? g_breath_scale : (eff_frozen ? 0.0f : SimulationScale(next.scale));
  if (now != written && !WriteFast(address, &written, sizeof(written))) {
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
  SyncEmitterLocked();
  // Get reads the scale where it was just written.
  g_kept = address;
  g_kept_at = std::chrono::steady_clock::now();
  // A world that has just frozen takes a breath first (core/time_control.h kFreezeSettleMs).
  if (const int settle = SettleOnFreezeMs(time, next)) BreatheLocked(settle);
  return true;
}

bool RestoreLocked(std::string* error) {
  g_breathing = false;
  g_timeline_freeze = false;
  g_pass_freeze = false;
  g_effects_only = false;
  RestoreEmitterLocked();
  if (!g_held) return true;
  g_held = false;
  g_time = TimeControl{};
  // A scale that is no longer where it was went away with its world: nothing to put back.
  if (Locate(nullptr) != g_address) return true;
  if (!WriteFast(g_address, &g_game, sizeof(g_game))) {
    *error = "the time scale cannot be written";
    return false;
  }
  log::Line("time: the host's own speed is back (%.2f)", g_game);
  return true;
}

// The breath is over: a world still frozen stands still again.
void EndBreath() {
  if (!g_breathing) return;
  g_breathing = false;
  const float still = 0.0f;
  if (g_held && EffectivelyFrozenLocked() && Locate(nullptr) == g_address) {
    WriteFast(g_address, &still, sizeof(still));
  }
}

void BreathLoop() {
  std::unique_lock<std::mutex> lock(g_mutex);
  while (!g_breather_stop) {
    if (!g_breathing) {
      g_breath_wake.wait(lock);
    } else if (std::chrono::steady_clock::now() < g_breath_until) {
      g_breath_wake.wait_until(lock, g_breath_until);
    } else {
      EndBreath();
    }
  }
  EndBreath();
}

}  // namespace

void Init(bool supported_build) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_supported = supported_build;
}

void Shutdown() {
  std::thread breather;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_breather_stop = true;
    breather = std::move(g_breather);
  }
  g_breath_wake.notify_all();
  if (breather.joinable()) breather.join();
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

bool SetTimescale(float timescale, bool needs_motion, std::string* error, bool effect_window, bool cleaning) {
  if (!std::isfinite(timescale) || timescale <= 0.0f) {
    *error = "the timescale is a number above 0";
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (timescale == g_timescale && needs_motion == g_needs_motion && effect_window == g_effect_window &&
        cleaning == g_cleaning) return true;
    g_cleaning = cleaning;
    g_effect_window = effect_window;
    g_needs_motion = needs_motion;
    g_timescale = timescale;
    // The host's own speed while nothing is held: back to 1 leaves it be.
    if (!g_held && timescale == 1.0f) return true;
  }
  // Written again with the new factor (a frozen world stays as it is).
  return Apply([](TimeControl time) { return time; }, error);
}

bool Restore(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return RestoreLocked(error);
}

void Breathe(int milliseconds) {
  std::lock_guard<std::mutex> lock(g_mutex);
  BreatheLocked(milliseconds);
}

bool Pass(float seconds, float pace) {
  if (!std::isfinite(seconds) || seconds <= 0) return false;
  if (!std::isfinite(pace) || pace <= 0) pace = kPass;
  pace = std::min(1.0f, std::max(kBreath, pace));
  const auto wait = std::chrono::milliseconds(static_cast<int>(std::min(5.0f, seconds / pace) * 1000.0f));
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_breather_stop || g_pass_freeze || !g_held || !EffectivelyFrozenLocked() || Locate(nullptr) != g_address) return false;
    if (!WriteFast(g_address, &pace, sizeof(pace))) return false;
    g_breath_scale = pace;
    g_breathing = true;
    g_breath_until = std::max(g_breath_until, std::chrono::steady_clock::now() + wait + std::chrono::milliseconds(100));
    if (!g_breather.joinable()) g_breather = std::thread(BreathLoop);
    WriteEmitterLocked(0.0f);
    g_breath_wake.notify_all();
  }
  std::this_thread::sleep_for(wait);
  std::lock_guard<std::mutex> lock(g_mutex);
  g_breath_scale = kBreath;
  // Still in the breath (the world was not let run meanwhile): back to its slow pace until it ends.
  if (g_breathing && g_held && EffectivelyFrozenLocked() && Locate(nullptr) == g_address) {
    WriteFast(g_address, &kBreath, sizeof(kBreath));
  }
  return true;
}

void Settle(int milliseconds) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_breathing) return;
  g_breath_until = std::min(g_breath_until, std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(0, milliseconds)));
  g_breath_wake.notify_all();
}

void SetTimelineFreeze(bool on, bool effects_only) {
  std::lock_guard<std::mutex> lock(g_mutex);
  const bool changed = g_effects_only != effects_only;
  g_effects_only = effects_only;
  if (g_timeline_freeze == on) {
    if (!on && changed) SyncEmitterLocked();
    if (on) {
      WriteEmitterLocked(0.0f);
      float cur = 0.0f;
      if (!g_breathing && g_held && Kept(&cur) == g_address && cur != 0.0f) {
        const float still = 0.0f;
        WriteFast(g_address, &still, sizeof(still));
      }
    }
    return;
  }
  g_timeline_freeze = on;
  if (on) {
    const uintptr_t address = Locate(nullptr);
    if (address) {
      float now = 1.0f;
      if (ReadScale(address, &now)) {
        if (!g_held || g_address != address) {
          g_time = FromHost(now);
          g_game = now;
          g_address = address;
          g_held = true;
          g_kept = address;
          g_kept_at = std::chrono::steady_clock::now();
        }
        if (!g_breathing) {
          const float still = 0.0f;
          WriteFast(address, &still, sizeof(still));
        }
      }
    }
    WriteEmitterLocked(0.0f);
    log::Line("time: timeline freeze on");
  } else {
    if (!IsFrozen(g_time) && !g_pass_freeze) {
      g_breathing = false;
      if (g_held && Locate(nullptr) == g_address) {
        const float written = SimulationScale(g_time.scale);
        WriteFast(g_address, &written, sizeof(written));
      }
      SyncEmitterLocked();
    }
    log::Line("time: timeline freeze off");
  }
}

void SetPassFreeze(bool on) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_pass_freeze == on) return;
  g_pass_freeze = on;
  if (on) {
    g_breathing = false;
    const uintptr_t address = Locate(nullptr);
    if (address) {
      float now = 1.0f;
      if (ReadScale(address, &now)) {
        if (!g_held || g_address != address) {
          g_time = FromHost(now);
          g_game = now;
          g_address = address;
          g_held = true;
          g_kept = address;
          g_kept_at = std::chrono::steady_clock::now();
        }
        const float still = 0.0f;
        if (now != still) WriteFast(address, &still, sizeof(still));
      }
    }
    WriteEmitterLocked(0.0f);
  } else if (!IsFrozen(g_time) && !g_timeline_freeze) {
    g_breathing = false;
    if (g_held && Locate(nullptr) == g_address) {
      const float written = SimulationScale(g_time.scale);
      WriteFast(g_address, &written, sizeof(written));
    }
    SyncEmitterLocked();
  }
}

void InvalidateCaches() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_kept = 0;
  g_kept_at = {};
  g_emitter_kept = 0;
  g_emitter_kept_at = {};
  g_address = 0;
  g_held = false;
  g_emitter_address = 0;
  g_emitter_held = false;
  g_emitter_factor = 1.0f;
  g_timeline_freeze = false;
  g_pass_freeze = false;
  g_effects_only = false;
  g_breathing = false;
}

bool TimelineFrozen() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_timeline_freeze;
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
  state.breathing = g_breathing;
  state.timeline_frozen = g_timeline_freeze || g_pass_freeze;
  state.effects_only = g_effects_only;
  state.timescale = g_timescale;
  state.effect_window = held && g_effect_window;
  state.emitter_factor = g_emitter_factor;
  return state;
}

}  // namespace bf6d::world_time
