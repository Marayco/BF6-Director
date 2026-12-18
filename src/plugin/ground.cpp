#include "plugin/ground.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>

#include "plugin/log.h"
#include "kinhook/core/memory.hpp"

namespace bf6d::ground {
namespace {

// Campaign build 1.0.387.51411 (no ASLR: static addresses hold).
constexpr uintptr_t kWorld = 0x1498806A8;            // [it]: the client's physics world holder
constexpr uintptr_t kQuerySystemKey = 0x14AD902C0;   // what the holder is asked for
constexpr uintptr_t kFindSystem = 0x1447897D0;       // (holder, key) -> an object, its +0x40 the query system
constexpr uintptr_t kRayCast = 0x142F8EC90;
constexpr uintptr_t kPresets = 0x149AD4AC0;          // an EASTL map, hash of a preset's name -> its mask; root at +0x10
constexpr uintptr_t kAllocator = 0x1491EE490;        // [it]: the allocator whose slot 1 ends a scratch scope
constexpr uintptr_t kNoTurn = 0x147CB07B0;           // the quaternion (0, 0, 0, 1)
constexpr uint32_t kStaticAndTerrain = 0xAFF4F76E;   // djb2x("PhysicsQueryPreset_OnlyStaticAndTerrain")
constexpr uint32_t kCollision = 0xB0B9BDE0;          // djb2x("PhysicsQueryPreset_Collision"): what walk mode uses

std::atomic<bool> g_supported{false};
std::atomic<bool> g_faulted{false};
std::atomic<uint64_t> g_casts{0}, g_hits{0}, g_faults{0};
std::atomic<uint32_t> g_preset{0};
std::atomic<int32_t> g_mask{0};
thread_local bool t_game_thread = false;

template <typename T>
bool Read(uintptr_t address, T* out) {
  return address > 0x10000 && kinhook::memory::ReadValue(address, out);
}

uintptr_t Word(uintptr_t address) {
  uintptr_t value = 0;
  return Read(address, &value) ? value : 0;
}

// The mask of a preset the game has looked up before, as its own code finds it (0x14365258e):
// keys compare as signed ints. The game adds a missing one; this only reads.
bool PresetMask(uint32_t hash, int32_t* mask) {
  const int32_t wanted = static_cast<int32_t>(hash);
  uintptr_t node = Word(kPresets + 0x10);
  uintptr_t best = kPresets;
  for (int i = 0; node && i < 64; ++i) {
    int32_t key = 0;
    if (!Read(node + 0x20, &key)) return false;
    if (key < wanted) {
      node = Word(node);
    } else {
      best = node;
      node = Word(node + 8);
    }
  }
  int32_t key = 0;
  if (best == kPresets || !Read(best + 0x20, &key) || key != wanted) return false;
  return Read(best + 0x24, mask) && *mask != 0;
}

using FindSystem = void* (*)(void* holder, void* key);
using RayCast = void* (*)(void* system, void* result, void* allocator, const float* from, const float* to, float radius,
                          int mask, unsigned most, unsigned bit, float one, const float* turn, float zero,
                          const char* name, unsigned flags, void* skip);

// The call itself, as walk mode makes it, and its tidying up. Plain data only: a fault in the
// game's code is caught here.
bool CastRaw(void* holder, int mask, const float* from, const float* to, float* hit) {
  __try {
    void* found = reinterpret_cast<FindSystem>(kFindSystem)(holder, reinterpret_cast<void*>(kQuerySystemKey));
    if (!found) return false;
    void* system = *reinterpret_cast<void**>(reinterpret_cast<char*>(found) + 0x40);
    if (!system) return false;
    alignas(16) unsigned char result[0x80];
    std::memset(result, 0, sizeof(result));
    // Nothing is left out of the cast: a list with no entries (begin == end).
    alignas(16) void* skip[4] = {result, result, result, nullptr};
    reinterpret_cast<RayCast>(kRayCast)(system, result, nullptr, from, to, 0.0f, mask, 1, 0, 1.0f,
                                        reinterpret_cast<const float*>(kNoTurn), 0.0f, "BF6-DIRECTOR-GROUND", 0, skip);
    const uint32_t first = *reinterpret_cast<uint32_t*>(result + 0x18);
    const uint32_t count = *reinterpret_cast<uint32_t*>(result + 0x1C);
    void* store = *reinterpret_cast<void**>(result + 0x08);
    bool ok = false;
    if (count != 0 && store) {
      const float* points = *reinterpret_cast<const float**>(reinterpret_cast<char*>(store) + 0x18);
      if (points) {
        for (int i = 0; i < 3; ++i) hit[i] = points[first * 4u + i];
        ok = true;
      }
    }
    // The scratch scope the cast opened on this thread is closed, as the game closes it.
    if (*reinterpret_cast<uint64_t*>(result + 0x38) != 0) {
      void* allocator = *reinterpret_cast<void**>(kAllocator);
      using End = void (*)(void*, void*);
      End end = *reinterpret_cast<End*>(*reinterpret_cast<uintptr_t*>(allocator) + 8);
      end(allocator, result + 0x28);
    }
    return ok;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_faulted = true;
    return false;
  }
}

bool Usable(void** holder, int32_t* mask, std::string* error) {
  if (!g_supported) {
    *error = "not the supported build";
    return false;
  }
  if (g_faulted) {
    *error = "a cast faulted: the ground is not asked again until the plugin is loaded anew";
    return false;
  }
  *holder = reinterpret_cast<void*>(Word(kWorld));
  if (!*holder) {
    *error = "no physics world (no level)";
    return false;
  }
  // A preset's mask does not change once the game has made it: looked up once.
  if (const int32_t known = g_mask.load()) {
    *mask = known;
    return true;
  }
  if (PresetMask(kStaticAndTerrain, mask)) {
    g_preset = kStaticAndTerrain;
  } else if (PresetMask(kCollision, mask)) {
    g_preset = kCollision;
  } else {
    *error = "the game has not looked up a preset to cast with yet";
    return false;
  }
  g_mask = *mask;
  return true;
}

// One cast asked for by a thread that is not the game's, for the next frame.
std::mutex g_mutex;
std::condition_variable g_done;
struct Request {
  bool waiting = false;
  bool answered = false;
  bool hit = false;
  float from[3] = {};
  float to[3] = {};
  float at[3] = {};
};
Request g_request;

}  // namespace

void Init(bool supported_build) { g_supported = supported_build; }

GameThread::GameThread() : before_(t_game_thread) { t_game_thread = true; }
GameThread::~GameThread() { t_game_thread = before_; }

bool Cast(const float from[3], const float to[3], float hit[3]) {
  if (!t_game_thread) return false;
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(from[i]) || !std::isfinite(to[i]) || std::fabs(from[i]) > 1e6f || std::fabs(to[i]) > 1e6f) return false;
  }
  void* holder = nullptr;
  int32_t mask = 0;
  std::string error;
  if (!Usable(&holder, &mask, &error)) return false;
  alignas(16) const float a[4] = {from[0], from[1], from[2], 0.0f};
  alignas(16) const float b[4] = {to[0], to[1], to[2], 0.0f};
  float at[3] = {0, 0, 0};
  ++g_casts;
  const bool ok = CastRaw(holder, mask, a, b, at);
  if (g_faulted.exchange(false)) {
    g_faulted = true;
    ++g_faults;
    log::Line("ground: the game's ray cast faulted; the ground is not asked again");
    return false;
  }
  if (!ok || !std::isfinite(at[0]) || !std::isfinite(at[1]) || !std::isfinite(at[2])) return false;
  ++g_hits;
  for (int i = 0; i < 3; ++i) hit[i] = at[i];
  return true;
}

bool Below(const float point[3], float above, float below, float* height) {
  const float from[3] = {point[0], point[1] + above, point[2]};
  const float to[3] = {point[0], point[1] - below, point[2]};
  float hit[3];
  if (!Cast(from, to, hit)) return false;
  *height = hit[1];
  return true;
}

bool CastNextFrame(const float from[3], const float to[3], float hit[3], int ms, std::string* error) {
  if (t_game_thread) return Cast(from, to, hit);
  void* holder = nullptr;
  int32_t mask = 0;
  if (!Usable(&holder, &mask, error)) return false;
  std::unique_lock<std::mutex> lock(g_mutex);
  if (g_request.waiting) {
    *error = "another cast is waiting for a frame";
    return false;
  }
  g_request = Request();
  g_request.waiting = true;
  for (int i = 0; i < 3; ++i) g_request.from[i] = from[i], g_request.to[i] = to[i];
  const bool answered = g_done.wait_for(lock, std::chrono::milliseconds(ms), [] { return g_request.answered; });
  const Request done = g_request;
  g_request = Request();
  if (!answered) {
    *error = "no frame came to cast in (the editor is not being drawn)";
    return false;
  }
  if (!done.hit) {
    *error = "the line met nothing";
    return false;
  }
  for (int i = 0; i < 3; ++i) hit[i] = done.at[i];
  return true;
}

void Pump() {
  if (!t_game_thread) return;
  float from[3], to[3];
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_request.waiting || g_request.answered) return;
    for (int i = 0; i < 3; ++i) from[i] = g_request.from[i], to[i] = g_request.to[i];
  }
  float at[3] = {0, 0, 0};
  const bool hit = Cast(from, to, at);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_request.waiting) return;   // the asker gave up
    g_request.answered = true;
    g_request.hit = hit;
    for (int i = 0; i < 3; ++i) g_request.at[i] = at[i];
  }
  g_done.notify_all();
}

State Get() {
  State state;
  state.supported = g_supported;
  void* holder = nullptr;
  int32_t mask = 0;
  state.usable = Usable(&holder, &mask, &state.error);
  state.preset = g_preset;
  state.casts = g_casts;
  state.hits = g_hits;
  state.faults = g_faults;
  return state;
}

}  // namespace bf6d::ground
