#include "plugin/drawn_pins.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>

#include "plugin/log.h"
#include "plugin/scene_take.h"

namespace bf6d::drawn_pins {
namespace {

// Campaign build 1.0.387.51411: where a vehicle's own update returns to from setting the transform of
// what is drawn of it (the census, 2026-12-14: the four film vehicles' bodies and nothing else).
constexpr uintptr_t kVehicleSetFrom = 0x140D297E6;
constexpr float kSettledMetres = 0.05f;
// Farther than any scrub carries a vehicle: what the game has there is not the pinned vehicle (a wreck
// lifted out of sight before it is taken away, or a handle that went to another object).
constexpr float kFarMetres = 1500.0f;
constexpr auto kTryAgain = std::chrono::seconds(1);
constexpr auto kLetGoAfter = std::chrono::seconds(2);   // without a pin, before the calls are given back

using Clock = std::chrono::steady_clock;

PinTable g_table;
std::atomic<bool> g_supported{false};
std::atomic<bool> g_enabled{true};
std::atomic<bool> g_holding{false};
std::atomic<uint64_t> g_given{0};
std::atomic<uint64_t> g_far{0};
std::atomic<uint32_t> g_behind{0};     // float bits
std::atomic<uint32_t> g_turn_off{0};   // float bits

std::mutex g_mutex;                    // the writers (the keeper, a command), one at a time
Clock::time_point g_next_try{};
Clock::time_point g_empty_since{};
bool g_empty = true;
std::string g_note;

void Raise(std::atomic<uint32_t>* worst, float value) {
  uint32_t seen = worst->load(std::memory_order_relaxed);
  for (;;) {
    float was;
    std::memcpy(&was, &seen, sizeof(was));
    if (!(value > was)) return;
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    if (worst->compare_exchange_weak(seen, bits, std::memory_order_relaxed)) return;
  }
}

float Taken(std::atomic<uint32_t>* worst, bool reset) {
  const uint32_t bits = reset ? worst->exchange(0, std::memory_order_relaxed) : worst->load(std::memory_order_relaxed);
  float value;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

// Under g_mutex. The calls are asked for with the first pin, and again every second while refused.
void HoldCalls() {
  if (g_holding.load(std::memory_order_acquire)) return;
  const auto now = Clock::now();
  if (now < g_next_try) return;
  g_next_try = now + kTryAgain;
  std::string error;
  if (scene_take::KeepCalls(true, &error)) {
    g_holding.store(true, std::memory_order_release);
    g_note.clear();
    log::Line("drawn pins: the film's vehicles are drawn at the film's pose (the transform call passes through)");
  } else if (error != g_note) {
    g_note = error;
    log::Line("drawn pins: the transform call could not be kept: %s", error.c_str());
  }
}

void LetCallsGo() {
  if (!g_holding.load(std::memory_order_acquire)) return;
  std::string ignored;
  scene_take::KeepCalls(false, &ignored);
  g_holding.store(false, std::memory_order_release);
  log::Line("drawn pins: no vehicle is pinned; the transform call is let go");
}

// The game's rows, read where a fault is caught: the call then goes on as it came.
bool ReadGuarded(uint64_t address, uint8_t* out) {
  __try {
    std::memcpy(out, reinterpret_cast<const void*>(address), kDrawnRowsSize);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

bool Sound(const DrawnPose& pose) {
  float length = 0;
  for (float v : pose.turn) {
    if (!std::isfinite(v)) return false;
    length += v * v;
  }
  for (float v : pose.position) {
    if (!std::isfinite(v) || std::fabs(v) > 1.0e5f) return false;
  }
  return std::fabs(length - 1.0f) < 0.01f;
}

}  // namespace

void Init(bool supported_build) { g_supported.store(supported_build, std::memory_order_release); }

bool Enabled() { return g_supported.load(std::memory_order_acquire) && g_enabled.load(std::memory_order_acquire); }

void Enable(bool on) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_enabled.store(on, std::memory_order_release);
  if (on) {
    g_next_try = {};
    return;
  }
  g_table.Clear();
  g_empty = true;
  LetCallsGo();
}

void Put(uint32_t handle, const DrawnPose& pose) {
  if (!Enabled() || !Sound(pose)) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_enabled.load(std::memory_order_acquire)) return;
  if (!g_table.Put(handle, pose)) return;
  g_empty = false;
  HoldCalls();
}

void Keep(const std::vector<uint32_t>& handles) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_table.Keep(handles);
  if (g_table.count() > 0) {
    g_empty = false;
    return;
  }
  const auto now = Clock::now();
  if (!g_empty) {
    g_empty = true;
    g_empty_since = now;
  }
  if (now - g_empty_since >= kLetGoAfter) LetCallsGo();
}

void Drop(uint32_t handle) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_table.Drop(handle);
}

bool Any() { return g_table.count() > 0; }

bool Give(uintptr_t from, uint32_t handle, uint64_t game_rows_at, uint8_t* out) {
  if (from != kVehicleSetFrom) return false;
  DrawnPose pose;
  if (!g_table.Get(handle, &pose)) return false;
  alignas(16) uint8_t game_rows[kDrawnRowsSize];
  if (!ReadGuarded(game_rows_at, game_rows)) return false;
  RowsOfPose(pose, game_rows, out);
  const float apart = RowsPlaceApart(game_rows, out);
  if (!(apart < kFarMetres)) {
    g_far.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  g_given.fetch_add(1, std::memory_order_relaxed);
  Raise(&g_behind, apart);
  if (apart < kSettledMetres) Raise(&g_turn_off, RowsTurnApart(game_rows, out));
  return true;
}

State Get() {
  State state;
  state.supported = g_supported.load(std::memory_order_acquire);
  state.enabled = g_enabled.load(std::memory_order_acquire);
  state.holding = g_holding.load(std::memory_order_acquire);
  state.pins = g_table.count();
  state.given = g_given.load(std::memory_order_relaxed);
  state.refused = g_far.load(std::memory_order_relaxed);
  state.behind = Taken(&g_behind, true);
  state.turn_off = Taken(&g_turn_off, false);
  std::lock_guard<std::mutex> lock(g_mutex);
  state.note = g_note;
  return state;
}

void Shutdown() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_enabled.store(false, std::memory_order_release);
  g_table.Clear();
  g_empty = true;
  g_holding.store(false, std::memory_order_release);   // the scene take's own Shutdown gives the calls back
}

}  // namespace bf6d::drawn_pins