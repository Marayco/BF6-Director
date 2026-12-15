#include "plugin/replay_census.h"

#include <windows.h>

#include <intrin.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <new>

#include "plugin/log.h"
#include "plugin/replay_player.h"
#include "plugin/scene_take.h"
#include "plugin/vtable_probe.h"

namespace bf6d::replay_census {
namespace {

using write_census::Census;

// The transform stream's own calls, all (stream, handle + 2, data): see the research note of
// 2026-12-14, "The game's own setter".
struct Slot {
  uint32_t slot;
  uintptr_t function;
};
constexpr Slot kSet = {7, 0x1450E7FD0};       // data: four rows of 16 bytes, the place in the last
constexpr Slot kParts = {9, 0x1450E8120};     // data: a u32 count, the parts at +0x10
constexpr Slot kParent = {11, 0x1450E8250};   // data: the parent's handle + 2, as a u32
constexpr Slot kValue = {12, 0x1450E82A0};
constexpr Slot kWorld = {21, 0x1450E8420};    // data: where the four rows of the answer go
constexpr size_t kPlaceFloat = 12;
constexpr uint32_t kHandles = 128 * 2048;     // the pages of a view times the states of a page

using Fn = int64_t (*)(int64_t, int64_t, int64_t, int64_t);

bool g_supported = false;
std::mutex g_control;                 // the commands, one at a time
uintptr_t g_main = 0;                 // under g_control
bool g_own_probe = false;
Census* g_census = nullptr;           // made once, freed at the plugin's end
std::atomic<bool> g_on{false};
std::atomic<uint64_t> g_unreadable{0};
// The one object whose transform, as the game sets it, is passed on moved (Shift): a handle, or -1.
std::atomic<int64_t> g_shift_handle{-1};
std::atomic<uint32_t> g_shift_by[3];
std::atomic<uint64_t> g_shifted{0};
LARGE_INTEGER g_started = {};
double g_seconds = 0;

bool ReadGuarded(uint64_t address, void* out, size_t size) {
  __try {
    std::memcpy(out, reinterpret_cast<const void*>(address), size);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

uint64_t Word(uint64_t address) {
  uint64_t value = 0;
  return ReadGuarded(address, &value, sizeof(value)) ? value : 0;
}

uint32_t HandleOf(int64_t value) { return static_cast<uint32_t>(value) - 2; }

double SecondsSince(const LARGE_INTEGER& from) {
  LARGE_INTEGER now, frequency;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&frequency);
  return static_cast<double>(now.QuadPart - from.QuadPart) / static_cast<double>(frequency.QuadPart);
}

// --- the game's calls, on its own threads -------------------------------------------------------
//
// Each notes what it was given and goes on into the game's function with the arguments as they
// came. They are entered straight from the game's call, so the return address is the game's.

int64_t OnSet(int64_t main, int64_t value, int64_t data, int64_t a4) {
  const uint64_t caller = reinterpret_cast<uint64_t>(_ReturnAddress());
  vtable_probe::Inside inside;
  if (g_on.load(std::memory_order_acquire)) {
    alignas(16) float rows[16];
    if (data && ReadGuarded(static_cast<uint64_t>(data), rows, sizeof(rows))) {
      g_census->Set(HandleOf(value), rows + kPlaceFloat, caller);
      if (static_cast<int64_t>(HandleOf(value)) == g_shift_handle.load(std::memory_order_relaxed)) {
        // The game's own write, with the place moved: the picture follows it or it does not.
        for (int k = 0; k < 3; ++k) {
          uint32_t bits = g_shift_by[k].load(std::memory_order_relaxed);
          float by = 0;
          std::memcpy(&by, &bits, sizeof(by));
          rows[kPlaceFloat + k] += by;
        }
        g_shifted.fetch_add(1, std::memory_order_relaxed);
        return reinterpret_cast<Fn>(kSet.function)(main, value, reinterpret_cast<int64_t>(rows), a4);
      }
    } else {
      g_unreadable.fetch_add(1, std::memory_order_relaxed);
    }
  }
  return reinterpret_cast<Fn>(kSet.function)(main, value, data, a4);
}

int64_t OnParts(int64_t main, int64_t value, int64_t data, int64_t a4) {
  const uint64_t caller = reinterpret_cast<uint64_t>(_ReturnAddress());
  vtable_probe::Inside inside;
  if (g_on.load(std::memory_order_acquire)) {
    uint32_t count = 0;
    if (!data || !ReadGuarded(static_cast<uint64_t>(data), &count, sizeof(count))) {
      g_unreadable.fetch_add(1, std::memory_order_relaxed);
    }
    g_census->Parts(HandleOf(value), count, caller);
  }
  return reinterpret_cast<Fn>(kParts.function)(main, value, data, a4);
}

int64_t OnParent(int64_t main, int64_t value, int64_t data, int64_t a4) {
  const uint64_t caller = reinterpret_cast<uint64_t>(_ReturnAddress());
  vtable_probe::Inside inside;
  if (g_on.load(std::memory_order_acquire)) {
    uint32_t parent = 0;
    if (!data || !ReadGuarded(static_cast<uint64_t>(data), &parent, sizeof(parent))) {
      g_unreadable.fetch_add(1, std::memory_order_relaxed);
    }
    g_census->Parent(HandleOf(value), parent, caller);
  }
  return reinterpret_cast<Fn>(kParent.function)(main, value, data, a4);
}

int64_t OnValue(int64_t main, int64_t value, int64_t data, int64_t a4) {
  const uint64_t caller = reinterpret_cast<uint64_t>(_ReturnAddress());
  vtable_probe::Inside inside;
  if (g_on.load(std::memory_order_acquire)) g_census->Value(HandleOf(value), caller);
  return reinterpret_cast<Fn>(kValue.function)(main, value, data, a4);
}

int64_t OnWorld(int64_t main, int64_t value, int64_t data, int64_t a4) {
  const uint64_t caller = reinterpret_cast<uint64_t>(_ReturnAddress());
  vtable_probe::Inside inside;
  const int64_t result = reinterpret_cast<Fn>(kWorld.function)(main, value, data, a4);
  if (g_on.load(std::memory_order_acquire)) {
    float rows[16];
    if (data && ReadGuarded(static_cast<uint64_t>(data), rows, sizeof(rows))) {
      g_census->World(HandleOf(value), rows + kPlaceFloat, caller);
    } else {
      g_unreadable.fetch_add(1, std::memory_order_relaxed);
    }
  }
  return result;
}

struct Hook {
  Slot slot;
  uintptr_t function;
};
const Hook kHooks[] = {
    {kSet, reinterpret_cast<uintptr_t>(&OnSet)},       {kParts, reinterpret_cast<uintptr_t>(&OnParts)},
    {kParent, reinterpret_cast<uintptr_t>(&OnParent)}, {kValue, reinterpret_cast<uintptr_t>(&OnValue)},
    {kWorld, reinterpret_cast<uintptr_t>(&OnWorld)},
};

// Under g_control.
void TakeOut(size_t hooks_in) {
  std::string ignored;
  bool all_back = true;
  for (size_t i = 0; i < hooks_in; ++i) all_back = vtable_probe::Restore(g_main, kHooks[i].slot.slot, &ignored) && all_back;
  if (all_back && g_own_probe) vtable_probe::Remove(g_main, &ignored);
  g_own_probe = false;
}

bool StopLocked() {
  if (!g_on.load(std::memory_order_acquire)) return true;
  g_shift_handle.store(-1, std::memory_order_relaxed);
  g_on.store(false, std::memory_order_release);
  g_seconds = SecondsSince(g_started);
  TakeOut(sizeof(kHooks) / sizeof(kHooks[0]));
  const write_census::Totals totals = g_census->totals();
  log::Line("replay census: off after %.1f s; set %llu on %u objects, parts %llu on %u, world asked %llu of %u", g_seconds,
            static_cast<unsigned long long>(totals.calls[0]), totals.handles[0],
            static_cast<unsigned long long>(totals.calls[1]), totals.handles[1],
            static_cast<unsigned long long>(totals.calls[4]), totals.handles[4]);
  return true;
}

}  // namespace

void Init(bool supported_build) { g_supported = supported_build; }

bool On() { return g_on.load(std::memory_order_acquire); }

bool Start(std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (!g_supported) {
    *error = "the census needs the supported build's transform stream";
    return false;
  }
  if (g_on.load(std::memory_order_acquire)) {
    *error = "the census is on already: replay census off first";
    return false;
  }
  if (scene_take::On()) {
    *error = "a take of the scene or the vehicles' pins are on the transform stream's calls: scene end, scene stop or vehicle pin off first";
    return false;
  }
  uintptr_t main = 0, table = 0;
  if (!replay_player::TransformCalls(&main, &table, error)) return false;
  for (const Hook& hook : kHooks) {
    if (Word(table + hook.slot.slot * 8) != hook.slot.function) {
      *error = "the transform stream's call " + std::to_string(hook.slot.slot) + " is not the one expected";
      return false;
    }
  }
  if (!g_census) {
    g_census = new (std::nothrow) Census(kHandles);
    if (!g_census || !g_census->ok()) {
      delete g_census;
      g_census = nullptr;
      *error = "no memory for the census";
      return false;
    }
  }
  g_census->Clear();
  g_unreadable.store(0, std::memory_order_relaxed);
  g_shift_handle.store(-1, std::memory_order_relaxed);
  g_shifted.store(0, std::memory_order_relaxed);
  g_main = main;
  g_own_probe = false;
  if (!vtable_probe::Has(main)) {
    uint32_t watched = 0;
    if (!vtable_probe::Add(main, 0, error, &watched)) return false;
    g_own_probe = true;
  }
  QueryPerformanceCounter(&g_started);
  g_seconds = 0;
  g_on.store(true, std::memory_order_release);
  size_t in = 0;
  for (const Hook& hook : kHooks) {
    if (!vtable_probe::Redirect(main, hook.slot.slot, hook.function, error)) break;
    ++in;
  }
  if (in != sizeof(kHooks) / sizeof(kHooks[0])) {
    g_on.store(false, std::memory_order_release);
    TakeOut(in);
    return false;
  }
  log::Line("replay census: on; the transform stream's five calls pass through");
  return true;
}

bool Stop(std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  return StopLocked();
}

bool Shift(uint32_t handle, const float by[3], std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (!g_on.load(std::memory_order_acquire)) {
    *error = "the census is not on: replay census on first";
    return false;
  }
  g_shift_handle.store(-1, std::memory_order_relaxed);
  for (int k = 0; k < 3; ++k) {
    uint32_t bits = 0;
    std::memcpy(&bits, &by[k], sizeof(bits));
    g_shift_by[k].store(bits, std::memory_order_relaxed);
  }
  g_shift_handle.store(static_cast<int64_t>(handle), std::memory_order_relaxed);
  log::Line("replay census: the game's transforms of handle %u pass on moved by (%.2f, %.2f, %.2f)", handle, by[0], by[1], by[2]);
  return true;
}

void ShiftOff() {
  std::lock_guard<std::mutex> control(g_control);
  g_shift_handle.store(-1, std::memory_order_relaxed);
}

State Get() {
  std::lock_guard<std::mutex> control(g_control);
  State state;
  state.supported = g_supported;
  state.on = g_on.load(std::memory_order_acquire);
  state.counted = g_census != nullptr;
  state.seconds = state.on ? SecondsSince(g_started) : g_seconds;
  state.unreadable = g_unreadable.load(std::memory_order_relaxed);
  state.shift_handle = g_shift_handle.load(std::memory_order_relaxed);
  state.shifted = g_shifted.load(std::memory_order_relaxed);
  if (g_census) state.totals = g_census->totals();
  return state;
}

const write_census::Census* Counted() {
  std::lock_guard<std::mutex> control(g_control);
  return g_census;
}

void Shutdown() {
  std::lock_guard<std::mutex> control(g_control);
  StopLocked();
}

void Free() {
  std::lock_guard<std::mutex> control(g_control);
  if (g_on.load(std::memory_order_acquire)) return;
  delete g_census;
  g_census = nullptr;
}

}  // namespace bf6d::replay_census
