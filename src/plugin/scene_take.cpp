#include "plugin/scene_take.h"

#include "plugin/drawn_pins.h"

#include <windows.h>

#include <intrin.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <new>

#include "core/replay_track.h"
#include "core/take_clock.h"
#include "plugin/log.h"
#include "plugin/replay_census.h"
#include "plugin/replay_player.h"
#include "plugin/vtable_probe.h"

namespace bf6d::scene_take {
namespace {

using write_take::Take;

// The state stream manager's end of a tick, and the transform stream's two setters: see the research
// note of 2026-12-14, "The game's own setter" and "A take of writes".
constexpr uintptr_t kManager = 0x14990AD50;
constexpr uintptr_t kManagerTable = 0x1489B5C70;
constexpr uint32_t kEndOfTickSlot = 31;
constexpr uintptr_t kEndOfTick = 0x1450F4B10;   // (manager, view, 0)
constexpr uint32_t kSetSlot = 7;
constexpr uintptr_t kSet = 0x1450E7FD0;         // (stream, handle + 2, four rows of 16 bytes)
constexpr uint32_t kPartsSlot = 9;
constexpr uintptr_t kParts = 0x1450E8120;       // (stream, handle + 2, block)
// The block a parts call is given: a u32 count, the parts at +0x10, and smaller things up to +0x34.
constexpr size_t kBlockSize = 0x40;
constexpr size_t kBlockParts = 0x10;
constexpr uint32_t kMostParts = 512;            // copied on the game's thread's stack; its largest body has 291
constexpr uint32_t kHandles = 128 * 2048;
constexpr uint32_t kMostTicks = 3600 * 40;      // an hour of ticks and some: the commands take no longer
// The view's own transforms (the camera, and what hangs on it) are set by one function of the game's
// camera manager, four times a tick. A take holds them like every other; shown, they stay the
// game's unless asked, so that the director's camera is still the director's.
constexpr uintptr_t kViewFrom = 0x143608E50;
constexpr uintptr_t kViewTo = 0x1436093A9;

using Fn = int64_t (*)(int64_t, int64_t, int64_t, int64_t);

enum Mode : int { kOff, kRecording, kShowing };
enum Ended : int { kNotEnded, kAsked, kFull, kTime };

bool g_supported = false;
std::mutex g_control;                 // the commands, one at a time
bool g_installed = false;             // under g_control: the three calls pass through the plugin
std::atomic<bool> g_hooked{false};    // the same, for the others that stand on those calls to ask
bool g_keep_calls = false;            // under g_control: the calls stay the plugin's for the pins (KeepCalls)
bool g_unended = false;               // under g_control: a recording was begun and End has not been asked
bool g_own_probe = false;
bool g_own_main_probe = false;
uintptr_t g_main = 0;
Take* g_take = nullptr;               // changed under g_control, with the mode off and nobody inside

std::atomic<int> g_mode{kOff};
std::atomic<int32_t> g_inside{0};     // calls of the game's that are in the plugin's functions
std::atomic<uint32_t> g_tick{0};      // recording: the tick that is being taken
std::atomic<uint32_t> g_shown{0};     // showing: the tick that is given back
std::atomic<uint64_t> g_game_ticks{0};
std::atomic<uint64_t> g_given_sets{0};
std::atomic<uint64_t> g_given_parts{0};
std::atomic<uint64_t> g_other_parts{0};
std::atomic<uint64_t> g_unreadable{0};
std::atomic<uint64_t> g_view_left{0};
std::atomic<bool> g_view_too{false};  // showing: the view's transforms are the take's as well
std::atomic<bool> g_rest{false};      // showing: everything passes as it came, the calls stay the plugin's
std::atomic<int> g_ended{kNotEnded};
std::atomic<uint64_t> g_generation{0};  // counts the takes: one more with each that is begun or let go
TickClock g_clock(kMostTicks);        // recording: when each tick began; read once the take is sealed

std::mutex g_mutex;                   // the clock and the playhead; a tick only tries it
replay_track::Playhead g_head;
LARGE_INTEGER g_started = {};         // recording
double g_most_seconds = 0;
double g_seconds = 0;                 // the finished take's length
uint32_t g_ticks = 0;
LARGE_INTEGER g_last = {};            // showing: when the playhead was last moved

struct Entered {
  Entered() { g_inside.fetch_add(1, std::memory_order_acquire); }
  ~Entered() { g_inside.fetch_sub(1, std::memory_order_release); }
};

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

double Seconds(const LARGE_INTEGER& from, const LARGE_INTEGER& to) {
  static const double per_second = [] {
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(frequency.QuadPart);
  }();
  return static_cast<double>(to.QuadPart - from.QuadPart) / per_second;
}

// The recording ends here, whoever ends it: the first to ask seals the take.
void Finish(Ended by) {
  int expected = kRecording;
  if (!g_mode.compare_exchange_strong(expected, kOff, std::memory_order_acq_rel)) return;
  g_take->Seal();
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  std::lock_guard<std::mutex> lock(g_mutex);
  g_seconds = Seconds(g_started, now);
  g_ticks = g_take->ticks();
  g_head.Reset(g_ticks, g_ticks ? g_seconds / g_ticks : 0);
  g_shown.store(0, std::memory_order_relaxed);
  g_ended.store(by, std::memory_order_relaxed);
}

// --- the game's calls, on its own threads -------------------------------------------------------

void Tick() {
  const int mode = g_mode.load(std::memory_order_acquire);
  if (mode == kOff) return;
  g_game_ticks.fetch_add(1, std::memory_order_relaxed);
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  if (mode == kRecording) {
    const double seconds = Seconds(g_started, now);
    const uint32_t tick = g_tick.fetch_add(1, std::memory_order_relaxed) + 1;
    // A recording longer than the clock has room for ends there: its ticks would have no moments.
    if (!g_clock.Mark(tick, seconds)) {
      Finish(kTime);
      return;
    }
    if (g_take->full()) {
      Finish(kFull);
    } else if (g_most_seconds > 0 && seconds >= g_most_seconds) {
      Finish(kTime);
    }
    return;
  }
  std::unique_lock<std::mutex> lock(g_mutex, std::try_to_lock);
  if (!lock.owns_lock()) return;   // a command has the playhead: the moment stays for a tick
  g_head.Advance(Seconds(g_last, now));
  g_last = now;
  g_shown.store(g_head.tick(), std::memory_order_relaxed);
}

int64_t OnTick(int64_t manager, int64_t view, int64_t a3, int64_t a4) {
  vtable_probe::Inside inside;
  Entered entered;
  if ((view & 0xFF) == 0) Tick();
  return reinterpret_cast<Fn>(kEndOfTick)(manager, view, a3, a4);
}

int64_t OnSet(int64_t main, int64_t value, int64_t data, int64_t a4) {
  const uintptr_t from = reinterpret_cast<uintptr_t>(_ReturnAddress());
  vtable_probe::Inside inside;
  Entered entered;
  const int mode = g_mode.load(std::memory_order_acquire);
  const bool pins = drawn_pins::Any();
  if ((mode != kOff || pins) && data) {
    alignas(16) uint8_t rows[write_take::kRowsSize];
    // A vehicle of the film's is drawn at the film's pose (plugin/drawn_pins.h): its rows are the
    // pin's from here on, for the recording too (a take keeps what was drawn).
    const bool pinned = pins && drawn_pins::Give(from, HandleOf(value), static_cast<uint64_t>(data), rows);
    if (mode == kRecording) {
      if (pinned || ReadGuarded(static_cast<uint64_t>(data), rows, sizeof(rows))) {
        g_take->Set(g_tick.load(std::memory_order_relaxed), HandleOf(value), rows);
      } else {
        g_unreadable.fetch_add(1, std::memory_order_relaxed);
      }
    } else if (mode != kShowing || g_rest.load(std::memory_order_relaxed)) {
      // Nothing of a take is shown now.
    } else if (from >= kViewFrom && from < kViewTo && !g_view_too.load(std::memory_order_relaxed)) {
      g_view_left.fetch_add(1, std::memory_order_relaxed);
    } else if (const uint8_t* had = g_take->SetAt(HandleOf(value), g_shown.load(std::memory_order_relaxed))) {
      std::memcpy(rows, had, sizeof(rows));
      g_given_sets.fetch_add(1, std::memory_order_relaxed);
      return reinterpret_cast<Fn>(kSet)(main, value, reinterpret_cast<int64_t>(rows), a4);
    }
    if (pinned) return reinterpret_cast<Fn>(kSet)(main, value, reinterpret_cast<int64_t>(rows), a4);
  }
  return reinterpret_cast<Fn>(kSet)(main, value, data, a4);
}

// The parts as the game gives them, copied off its own memory before the take sees them (a read
// that faults must not happen inside the take).
void KeepParts(uint32_t handle, int64_t data) {
  uint8_t block[kBlockSize];
  if (!ReadGuarded(static_cast<uint64_t>(data), block, sizeof(block))) {
    g_unreadable.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  uint32_t count = 0;
  uint64_t parts = 0;
  std::memcpy(&count, block, sizeof(count));
  std::memcpy(&parts, block + kBlockParts, sizeof(parts));
  if (!parts || !count) return;   // the game takes that as no parts
  if (count > kMostParts) {
    g_unreadable.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  uint8_t copy[kMostParts * write_take::kPartSize];
  if (!ReadGuarded(parts, copy, static_cast<size_t>(count) * write_take::kPartSize)) {
    g_unreadable.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  g_take->Parts(g_tick.load(std::memory_order_relaxed), handle, count, copy);
}

int64_t OnParts(int64_t main, int64_t value, int64_t data, int64_t a4) {
  vtable_probe::Inside inside;
  Entered entered;
  const int mode = g_mode.load(std::memory_order_acquire);
  if (mode == kRecording && data) {
    KeepParts(HandleOf(value), data);
  } else if (mode == kShowing && data && !g_rest.load(std::memory_order_relaxed)) {
    uint32_t had_count = 0;
    const uint8_t* had = g_take->PartsAt(HandleOf(value), g_shown.load(std::memory_order_relaxed), &had_count);
    alignas(16) uint8_t block[kBlockSize];
    if (had && ReadGuarded(static_cast<uint64_t>(data), block, sizeof(block))) {
      uint32_t count = 0;
      uint64_t parts = 0;
      std::memcpy(&count, block, sizeof(count));
      std::memcpy(&parts, block + kBlockParts, sizeof(parts));
      if (parts && count == had_count) {
        // The game's own block, with the take's parts in the place of the game's.
        const uint64_t theirs = reinterpret_cast<uint64_t>(had);
        std::memcpy(block + kBlockParts, &theirs, sizeof(theirs));
        g_given_parts.fetch_add(1, std::memory_order_relaxed);
        return reinterpret_cast<Fn>(kParts)(main, value, reinterpret_cast<int64_t>(block), a4);
      }
      g_other_parts.fetch_add(1, std::memory_order_relaxed);
    }
  }
  return reinterpret_cast<Fn>(kParts)(main, value, data, a4);
}

// --- the commands' side -------------------------------------------------------------------------
// Everything below runs under g_control.

bool Install(std::string* error) {
  if (g_installed) return true;
  if (replay_census::On()) {
    *error = "the census is on the transform stream's calls: replay census off first";
    return false;
  }
  uintptr_t main = 0, table = 0;
  if (!replay_player::TransformCalls(&main, &table, error)) return false;
  if (Word(kManagerTable + kEndOfTickSlot * 8) != kEndOfTick || Word(table + kSetSlot * 8) != kSet ||
      Word(table + kPartsSlot * 8) != kParts) {
    *error = "the game's calls for a tick's end, a transform or the parts are not the ones expected";
    return false;
  }
  g_main = main;
  g_own_probe = false;
  g_own_main_probe = false;
  std::string ignored;
  if (!vtable_probe::Has(kManager)) {
    uint32_t watched = 0;
    if (!vtable_probe::Add(kManager, 0, error, &watched)) return false;
    g_own_probe = true;
  }
  if (!vtable_probe::Has(main)) {
    uint32_t watched = 0;
    if (!vtable_probe::Add(main, 0, error, &watched)) {
      if (g_own_probe) vtable_probe::Remove(kManager, &ignored);
      return false;
    }
    g_own_main_probe = true;
  }
  const bool tick_in = vtable_probe::Redirect(kManager, kEndOfTickSlot, reinterpret_cast<uintptr_t>(&OnTick), error);
  const bool set_in = tick_in && vtable_probe::Redirect(main, kSetSlot, reinterpret_cast<uintptr_t>(&OnSet), error);
  const bool parts_in = set_in && vtable_probe::Redirect(main, kPartsSlot, reinterpret_cast<uintptr_t>(&OnParts), error);
  if (!parts_in) {
    if (set_in) vtable_probe::Restore(main, kSetSlot, &ignored);
    if (tick_in) vtable_probe::Restore(kManager, kEndOfTickSlot, &ignored);
    if (g_own_main_probe) vtable_probe::Remove(main, &ignored);
    if (g_own_probe) vtable_probe::Remove(kManager, &ignored);
    return false;
  }
  g_installed = true;
  g_hooked.store(true, std::memory_order_release);
  return true;
}

// The calls are the game's own again. The mode is off before this: a call that is still inside
// passes what it was given. True once none is inside any more.
bool Uninstall() {
  if (!g_installed) return true;
  std::string ignored;
  const bool parts_back = vtable_probe::Restore(g_main, kPartsSlot, &ignored);
  const bool set_back = vtable_probe::Restore(g_main, kSetSlot, &ignored);
  const bool tick_back = vtable_probe::Restore(kManager, kEndOfTickSlot, &ignored);
  if (parts_back && set_back && g_own_main_probe) vtable_probe::Remove(g_main, &ignored);
  if (tick_back && g_own_probe) vtable_probe::Remove(kManager, &ignored);
  g_own_probe = false;
  g_own_main_probe = false;
  g_installed = false;
  g_hooked.store(false, std::memory_order_release);
  for (int waited = 0; waited < 200 && g_inside.load(std::memory_order_acquire) > 0; ++waited) Sleep(10);
  return g_inside.load(std::memory_order_acquire) == 0;
}

// The calls are given back unless the pins keep them (KeepCalls). True once they are the game's own,
// or kept.
bool Release() { return g_keep_calls ? true : Uninstall(); }

// A recording that ended by itself still has the calls: give them back.
void Tidy() {
  if (g_installed && g_mode.load(std::memory_order_acquire) == kOff) {
    Release();
    g_unended = false;
  }
}

// With the mode off: true once no call of the game's that could still hold the take is inside. The
// calls may be the plugin's all along (the pins keep them), so one is inside now and then for a
// moment; whichever comes in after the mode went off does not touch the take.
bool Quiet() {
  for (int waited = 0; waited < 2000 && g_inside.load(std::memory_order_acquire) > 0; ++waited) Sleep(0);
  return g_inside.load(std::memory_order_acquire) == 0;
}

bool Show(std::string* error) {
  Tidy();
  const int mode = g_mode.load(std::memory_order_acquire);
  if (mode == kShowing) return true;
  if (mode == kRecording) {
    *error = "a take is being recorded: scene end first";
    return false;
  }
  if (!g_take || !g_take->sealed() || !g_take->ticks()) {
    *error = "there is no take to show: scene record, then scene end";
    return false;
  }
  if (!Install(error)) return false;
  g_game_ticks.store(0, std::memory_order_relaxed);
  g_given_sets.store(0, std::memory_order_relaxed);
  g_given_parts.store(0, std::memory_order_relaxed);
  g_other_parts.store(0, std::memory_order_relaxed);
  g_view_left.store(0, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    QueryPerformanceCounter(&g_last);
    g_shown.store(g_head.tick(), std::memory_order_relaxed);
  }
  g_mode.store(kShowing, std::memory_order_release);
  log::Line("scene take: showing (%u ticks, %.1f s); the game's transforms and parts pass through", g_ticks, g_seconds);
  return true;
}

bool StopLocked(std::string* error) {
  int expected = kShowing;
  g_mode.compare_exchange_strong(expected, kOff, std::memory_order_acq_rel);
  Finish(kAsked);
  if (!Release()) {
    *error = "a call of the game's is still inside the plugin";
    return false;
  }
  return true;
}

const char* EndedName(int ended) {
  switch (ended) {
    case kAsked: return "asked";
    case kFull: return "full";
    case kTime: return "time";
    default: return "";
  }
}

}  // namespace

void Init(bool supported_build) { g_supported = supported_build; }

bool On() { return g_hooked.load(std::memory_order_acquire); }

uint64_t Generation() { return g_generation.load(std::memory_order_acquire); }

bool Record(size_t budget, double most_seconds, std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (!g_supported) {
    *error = "a take of the scene needs the supported build's transform stream";
    return false;
  }
  Tidy();
  if (g_mode.load(std::memory_order_acquire) != kOff) {
    *error = "a take is being recorded or shown: scene end or scene stop first";
    return false;
  }
  if (!Quiet()) {
    *error = "a call of the game's is still inside the plugin";
    return false;
  }
  if (!Install(error)) return false;
  // Nobody reads the old take any more: the mode is off and no call is inside.
  delete g_take;
  g_take = new (std::nothrow) Take(kHandles, budget);
  g_generation.fetch_add(1, std::memory_order_release);
  if (!g_take) {
    Release();
    *error = "no memory for a take";
    return false;
  }
  g_tick.store(0, std::memory_order_relaxed);
  g_game_ticks.store(0, std::memory_order_relaxed);
  g_unreadable.store(0, std::memory_order_relaxed);
  g_ended.store(kNotEnded, std::memory_order_relaxed);
  g_rest.store(false, std::memory_order_relaxed);
  g_clock.Reset();
  g_clock.Mark(0, 0);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_most_seconds = most_seconds;
    g_seconds = 0;
    g_ticks = 0;
    g_head.Reset(0, 0);
    QueryPerformanceCounter(&g_started);
  }
  g_unended = true;
  g_mode.store(kRecording, std::memory_order_release);
  log::Line("scene take: recording (at most %zu MB%s); the game's transforms and parts pass through", budget >> 20,
            most_seconds > 0 ? ", timed" : "");
  return true;
}

bool End(std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  const bool was_recording = g_mode.load(std::memory_order_acquire) == kRecording;
  // (A recording that ended by itself, full or timed, is ended here too. The calls being the plugin's
  // says nothing of it since the pins may keep them: g_unended does.)
  if (!was_recording && !(g_unended && g_take && g_mode.load(std::memory_order_acquire) == kOff)) {
    *error = "no take is being recorded";
    return false;
  }
  g_unended = false;
  Finish(kAsked);
  if (!Release()) {
    *error = "a call of the game's is still inside the plugin";
    return false;
  }
  const write_take::Counts counts = g_take->counts();
  log::Line("scene take: recorded %u ticks in %.1f s, %zu objects, %.1f MB (%llu kept, %llu repeats)%s", g_ticks, g_seconds,
            counts.objects, static_cast<double>(counts.bytes) / (1024.0 * 1024.0), static_cast<unsigned long long>(counts.kept),
            static_cast<unsigned long long>(counts.repeats), counts.full ? "; the budget was used up" : "");
  return true;
}

bool Play(double rate, std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (!Show(error)) return false;
  g_rest.store(false, std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(g_mutex);
  // From an end, playing starts over from the other one.
  if (rate >= 0 && g_head.at_end()) g_head.Seek(0);
  if (rate < 0 && g_head.at() <= 0) g_head.Seek(static_cast<double>(g_ticks));
  g_head.Play(rate);
  QueryPerformanceCounter(&g_last);
  g_shown.store(g_head.tick(), std::memory_order_relaxed);
  return true;
}

bool Pause(std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (!Show(error)) return false;
  g_rest.store(false, std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(g_mutex);
  g_head.Pause();
  return true;
}

bool Seek(double tick, std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (!Show(error)) return false;
  g_rest.store(false, std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(g_mutex);
  g_head.Seek(tick);
  g_shown.store(g_head.tick(), std::memory_order_relaxed);
  return true;
}

bool ShowAt(double seconds, std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (!Show(error)) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  g_head.Pause();
  g_head.Seek(static_cast<double>(g_clock.TickAt(seconds)));
  g_shown.store(g_head.tick(), std::memory_order_relaxed);
  g_rest.store(false, std::memory_order_relaxed);
  return true;
}

void Rest() {
  std::lock_guard<std::mutex> control(g_control);
  if (g_mode.load(std::memory_order_acquire) == kShowing) g_rest.store(true, std::memory_order_relaxed);
}

void ViewToo(bool take) { g_view_too.store(take, std::memory_order_relaxed); }

bool Stop(std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (g_mode.load(std::memory_order_acquire) == kRecording) {
    *error = "a take is being recorded: scene end";
    return false;
  }
  const bool was_showing = g_mode.load(std::memory_order_acquire) == kShowing;
  if (!StopLocked(error)) return false;
  g_rest.store(false, std::memory_order_relaxed);
  if (was_showing) log::Line("scene take: no longer shown; the game's writes are its own");
  return true;
}

bool Drop(std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  Tidy();
  if (g_mode.load(std::memory_order_acquire) != kOff || !Quiet()) {
    *error = "the take is being recorded or shown: scene end or scene stop first";
    return false;
  }
  delete g_take;
  g_take = nullptr;
  g_generation.fetch_add(1, std::memory_order_release);
  std::lock_guard<std::mutex> lock(g_mutex);
  g_seconds = 0;
  g_ticks = 0;
  g_head.Reset(0, 0);
  return true;
}

State Get() {
  std::lock_guard<std::mutex> control(g_control);
  Tidy();
  State state;
  state.supported = g_supported;
  const int mode = g_mode.load(std::memory_order_acquire);
  state.recording = mode == kRecording;
  state.showing = mode == kShowing;
  state.have = g_take && g_take->sealed() && g_take->ticks() > 0;
  if (g_take) state.counts = g_take->counts();
  state.game_ticks = g_game_ticks.load(std::memory_order_relaxed);
  state.given_sets = g_given_sets.load(std::memory_order_relaxed);
  state.given_parts = g_given_parts.load(std::memory_order_relaxed);
  state.other_parts = g_other_parts.load(std::memory_order_relaxed);
  state.unreadable = g_unreadable.load(std::memory_order_relaxed);
  state.view_left = g_view_left.load(std::memory_order_relaxed);
  state.view_take = g_view_too.load(std::memory_order_relaxed);
  state.resting = state.showing && g_rest.load(std::memory_order_relaxed);
  state.ended_by = EndedName(g_ended.load(std::memory_order_relaxed));
  std::lock_guard<std::mutex> lock(g_mutex);
  if (state.recording) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    state.seconds = Seconds(g_started, now);
  } else {
    state.seconds = g_seconds;
    state.shown_seconds = state.have ? g_clock.SecondsOf(g_head.tick()) : 0;
    state.tick_seconds = g_ticks ? g_seconds / g_ticks : 0;
    state.playhead = g_head.at();
    state.rate = g_head.rate();
    state.playing = state.showing && g_head.playing();
    state.at_end = state.have && g_head.at_end();
  }
  return state;
}

bool KeepCalls(bool wanted, std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (!g_supported) {
    *error = "the supported build's transform stream is needed";
    return false;
  }
  if (wanted) {
    if (!Install(error)) return false;
    g_keep_calls = true;
    return true;
  }
  g_keep_calls = false;
  if (g_mode.load(std::memory_order_acquire) == kOff && !Uninstall()) {
    *error = "a call of the game's is still inside the plugin";
    return false;
  }
  return true;
}

void Shutdown() {
  std::lock_guard<std::mutex> control(g_control);
  g_keep_calls = false;
  std::string ignored;
  StopLocked(&ignored);
}

void Free() {
  std::lock_guard<std::mutex> control(g_control);
  if (g_mode.load(std::memory_order_acquire) != kOff || g_inside.load(std::memory_order_acquire) > 0) return;
  delete g_take;
  g_take = nullptr;
}

}  // namespace bf6d::scene_take
