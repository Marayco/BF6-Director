#include "plugin/mission_flow.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

#include "core/mission_hold.h"
#include "plugin/log.h"
#include "kinhook/core/memory.hpp"

namespace bf6d::mission_flow {
namespace {

// Campaign build 1.0.387.51411 (no ASLR: static addresses hold).
constexpr uintptr_t kDirectorPointer = 0x1498564A0;   // the level's ServerBeatDirectorEntity, 0 between levels
constexpr uintptr_t kDirectorTable = 0x148713248;
constexpr uintptr_t kFlagsAt = 0x28;                  // byte: core kFlowRuns is the bit the update asks for
constexpr uintptr_t kRootFlowAt = 0x60;
constexpr uintptr_t kLoadingCount = 0x149FC8058;      // u32: pieces of the level being loaded now
constexpr uintptr_t kRunningBegin = 0x14999A1A0;      // the running beats: pointers from here ...
constexpr uintptr_t kRunningEnd = 0x14999A1A8;        // ... to here
constexpr uintptr_t kGamePointer = 0x149875B30;       // the server-side game context
constexpr uintptr_t kServerAt = 0xC8;                 // its BFServer
constexpr uintptr_t kUnloadingAt = 0xD9;              // byte: set when a request to load is taken, until the level is gone
constexpr uintptr_t kLoadPendingAt = 0xF1;            // byte: a full load is pending
constexpr DWORD kLookEveryMs = 10;

std::atomic<bool> g_supported{false};
std::atomic<bool> g_wish{false};
std::atomic<bool> g_stop{false};
std::atomic<bool> g_for_a_map{false};
std::thread g_thread;
HANDLE g_wake = nullptr;
std::mutex g_mutex;      // g_state, g_hold
State g_state;
MissionHold g_hold;

double Now() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

template <typename T>
bool Read(uintptr_t address, T* out) {
  return address > 0x10000 && kinhook::memory::ReadValue(address, out);
}

// The level's beat director, when what the game holds there reads as one.
uintptr_t Director() {
  uintptr_t director = 0;
  uintptr_t table = 0;
  if (!Read(kDirectorPointer, &director) || !director) return 0;
  return Read(director, &table) && table == kDirectorTable ? director : 0;
}

// One look. False when there is a director that could not be read whole.
bool Look(FlowSample* sample, uint64_t* beats) {
  *sample = FlowSample{};
  *beats = 0;
  sample->now = Now();
  Read(kLoadingCount, &sample->loading);
  // The server says a request to load was taken about a second before the level goes (measured:
  // the beat director was gone 1.3 s after the request).
  uintptr_t game = 0;
  uintptr_t server = 0;
  uint8_t unloading = 0;
  uint8_t pending = 0;
  if (Read(kGamePointer, &game) && Read(game + kServerAt, &server)) {
    Read(server + kUnloadingAt, &unloading);
    Read(server + kLoadPendingAt, &pending);
  }
  sample->leaving = unloading != 0 || pending != 0;
  const uintptr_t director = Director();
  if (!director) return true;
  uintptr_t root = 0;
  if (!Read(director + kFlagsAt, &sample->flags) || !Read(director + kRootFlowAt, &root)) return false;
  sample->director = director;
  sample->started = root != 0;
  uintptr_t begin = 0;
  uintptr_t end = 0;
  if (Read(kRunningBegin, &begin) && Read(kRunningEnd, &end) && begin && end >= begin) *beats = (end - begin) / 8;
  return true;
}

// Writes the bit of `director`'s flags, when the game still holds that director. The byte is read
// again just before: the game sets and clears other bits of it at a level's start and end.
bool WriteBit(uintptr_t director, bool runs) {
  if (Director() != director) return false;
  uint8_t flags = 0;
  if (!Read(director + kFlagsAt, &flags)) return false;
  const uint8_t wanted = runs ? FlagsRunning(flags) : FlagsHeld(flags);
  return wanted == flags || kinhook::memory::WriteSafe(director + kFlagsAt, &wanted, sizeof(wanted));
}

void Step() {
  FlowSample sample;
  uint64_t beats = 0;
  const bool read = Look(&sample, &beats);
  std::lock_guard<std::mutex> lock(g_mutex);
  ++g_state.looks;
  if (!read) {
    g_state.note = "the beat director could not be read";
    return;
  }
  g_hold.Wish(g_wish.load());
  const FlowAct act = g_hold.Feed(sample);
  bool held = sample.director && (sample.flags & kFlowRuns) == 0;
  if (act != FlowAct::None) {
    const bool runs = act == FlowAct::LetRun;
    if (WriteBit(sample.director, runs)) {
      held = !runs;
      g_state.note.clear();
      if (runs) {
        ++g_state.lets;
        log::Line("mission: the script runs again (%s; %llu beats)",
                  sample.leaving ? "the game has taken a request to load" : sample.loading ? "the game loads a piece of the level" : "asked",
                  static_cast<unsigned long long>(beats));
      } else {
        ++g_state.holds;
        log::Line("mission: the script is held (%llu beats were running)", static_cast<unsigned long long>(beats));
      }
    } else {
      g_state.note = "the beat director's flags could not be written";
    }
  }
  g_state.director = sample.director;
  g_state.started = sample.started;
  g_state.held = held && sample.started;
  g_state.loading = sample.loading;
  g_state.leaving = sample.leaving;
  g_state.beats = beats;
}

void Run() {
  while (!g_stop.load()) {
    Step();
    WaitForSingleObject(g_wake, kLookEveryMs);
  }
}

}  // namespace

void Init(bool level) {
  g_supported.store(level);
  if (!level || g_thread.joinable()) return;
  g_stop.store(false);
  g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  g_thread = std::thread(Run);
}

void SetWish(bool hold) {
  if (g_wish.exchange(hold) == hold) return;
  log::Line("mission: %s", hold ? "to be held once the level stands" : "left to run");
  if (g_wake) SetEvent(g_wake);
}

void LeaveForAMap() { g_for_a_map.store(true); }

void Shutdown() {
  if (g_thread.joinable()) {
    g_stop.store(true);
    if (g_wake) SetEvent(g_wake);
    g_thread.join();
  }
  if (g_wake) {
    CloseHandle(g_wake);
    g_wake = nullptr;
  }
  if (!g_supported.load()) return;
  // The game is left as it was found: a flow this director held runs again.
  FlowSample sample;
  uint64_t beats = 0;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!Look(&sample, &beats)) return;
  if (!g_hold.LetsRunAtLeave(sample, g_for_a_map.load())) {
    if (g_for_a_map.load() && sample.started && (sample.flags & kFlowRuns) == 0) {
      log::Line("mission: the script stays held (the director leaves for another map)");
    }
    return;
  }
  if (WriteBit(sample.director, true)) {
    ++g_state.lets;
    g_state.held = false;
    log::Line("mission: the script runs again (the director leaves)");
  }
}

State Get() {
  std::lock_guard<std::mutex> lock(g_mutex);
  State state = g_state;
  state.supported = g_supported.load();
  state.wish = g_wish.load();
  return state;
}

}  // namespace bf6d::mission_flow
