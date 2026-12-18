#include "plugin/vehicles.h"

#include <windows.h>
#include <intrin.h>
#include <xmmintrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

#include "core/drive_plan.h"
#include "core/explosion_reconstruction.h"
#include "core/fast_write.h"
#include "core/machine_params.h"
#include "core/vehicle_cue.h"
#include "core/vehicle_engine.h"
#include "core/vehicle_keeper.h"
#include "core/vehicle_spawner.h"
#include "core/drawn_pose.h"
#include "plugin/drawn_pins.h"
#include "plugin/ground.h"
#include "plugin/log.h"
#include "plugin/playback_trace.h"
#include "plugin/settings.h"
#include "plugin/stage.h"
#include "plugin/vtable_probe.h"
#include "plugin/overlay.h"
#include "plugin/world_time.h"
#include "kinhook/core/memory.hpp"
#include "kinhook/hooks/mid_hook.hpp"

namespace bf6d::vehicles {
namespace {

// Campaign build 1.0.387.51411 (no ASLR). Measured live 2026-12-09 (vehicles.h). The spawner's and
// the follower's tables and the spawner's fields are in core/vehicle_spawner.h.
constexpr uintptr_t kCatalog = 0x149FDED30;          // [it]: the game's vehicle customizations
constexpr uintptr_t kVehicleTable = 0x1485D32B8;     // a server vehicle
constexpr uintptr_t kClientVehicleTable = 0x1485BBA88;
constexpr uintptr_t kClientVehicleList = 0x14994C830 + 0x78;
constexpr uintptr_t kClientVehicleLink = 0x98;
constexpr uintptr_t kClientVehicleBody = 0x288;
constexpr uintptr_t kClientBodyTable = 0x1488B3FA8;
// What the game draws of a client vehicle is an object of its transform stream (plugin/drawn_pins.h).
// The vehicle's components that hang on that object name it (measured live 2026-12-14 on a Marauder,
// a Little Bird, an F-16 and a Flyer 60: each has one to five of them, all naming the one object).
constexpr uintptr_t kClientComponents = 0x68;     // [it]: count byte at +8, 32-byte entries from +0x10, the component at an entry's +0x10
constexpr uintptr_t kClientPartTable = 0x1485EE9C8;
constexpr uintptr_t kPartDrawnOn = 0xF28;         // u32: the drawn object's handle + 2
constexpr double kPinLookEvery = 0.25;   // its drawn object is looked up again this often
constexpr uintptr_t kVehicleData = 0x40;       // shared by the server and client copies
constexpr uintptr_t kVehicleInstance = 0x5C;  // replicated instance ID, same offset on both copies
constexpr uintptr_t kServerSoldier = 0x148643910;    // ServerSPAICharacterEntity
constexpr uintptr_t kSpawn = 0x14126EF80;            // (spawner)
constexpr uintptr_t kUnspawn = 0x14126F610;          // (spawner)
constexpr uintptr_t kFollowerOnEvent = 0x1411FDD10;  // the follower's table slot 5
constexpr uintptr_t kVehicleOnEvent = 0x140E2BD10;   // the server vehicle's table slot 5 (read live 2026-12-09)
constexpr uintptr_t kEntityEvent = 0x148588E40;      // a plain entity event: {table, u32 id, u32 0}
constexpr uint32_t kPauseFollow = 0x8C15382B;        // djb2-xor of "PauseSplineFollow"
constexpr uint32_t kResumeFollow = 0x26B4CEE0;       // and "ResumeSplineFollow"
constexpr uint32_t kStartFollow = 0x005B84F9;        // "StartSplineFollow": its updates on, in any state
constexpr uint32_t kStopFollow = 0x01FF85A1;         // "StopSplineFollow": its updates off, in any state

// A server vehicle.
constexpr uintptr_t kPosition = 0x240;
constexpr uintptr_t kBody = 0x208;       // its motion machine's body
constexpr uintptr_t kSeats = 0xD8;       // begin, end: pointers to seats, the occupant at +0x10
// A seat's occupant (a server player) and his soldier.
constexpr uintptr_t kPlayerSoldier = 0xE0;
constexpr uintptr_t kSoldierPlayer = 0xF8;
constexpr uintptr_t kSoldierSpawner = 0x130;
// A spline follower.
constexpr uintptr_t kFollowerHandle = 0x48;   // [[it]] - 0x10: the body of the vehicle it moves
constexpr uintptr_t kFollowerState = kSplineFollowerState;   // core/vehicle_kinds.h kFollower*: 1 jumping, 2 running, 3 paused

constexpr double kTryAgainSeconds = 2.0;      // after a call that did not run
constexpr double kFailedSeconds = 20.0;       // after one that ran and made nothing
constexpr double kCrewEvery = 0.5;            // seats looked at this often
constexpr uint32_t kSettlesMost = 3;          // falls from the air set on the ground again, per place
constexpr double kRescanSeconds = 30.0;       // a level without a vehicle spawner is read again this often
constexpr size_t kMostInCatalog = 4096;

std::atomic<bool> g_supported{false};
std::atomic<bool> g_level_blasted{false};
std::atomic<uint64_t> g_blast_count{0};
std::atomic<bool> g_level_reset{false};
std::atomic<bool> g_clear_emitters{false};

bool Plausible(uintptr_t pointer) { return pointer >= 0x10000 && pointer < 0x7FFFFFFF0000ull && (pointer & 7) == 0; }

template <typename T>
bool ReadAt(uintptr_t address, T* out) {
  return address > 0x10000 && kinhook::memory::ReadValue(address, out);
}

uintptr_t Word(uintptr_t address) {
  uintptr_t value = 0;
  return ReadAt(address, &value) ? value : 0;
}

uint32_t Dword(uintptr_t address) {
  uint32_t value = 0;
  return ReadAt(address, &value) ? value : 0;
}

bool IsA(uintptr_t object, uintptr_t table) { return Plausible(object) && vtable_probe::TableOf(object) == table; }

using Clock = std::chrono::steady_clock;
const Clock::time_point g_epoch = Clock::now();
double Now() { return std::chrono::duration<double>(Clock::now() - g_epoch).count(); }
// The same clock in nanoseconds, as core/vehicle_keeper.h VehicleClock::wall_ns counts it.
int64_t NowNs() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }

// --- the catalog ---------------------------------------------------------------------------------

std::mutex g_kinds_mutex;
std::vector<VehicleKind> g_kinds;
double g_kinds_read_at = -1e9;

std::string CString(uintptr_t address) {
  char text[256] = {};
  if (!Plausible(address & ~uintptr_t{7}) || !kinhook::memory::ReadSafe(address, text, sizeof(text) - 1)) return {};
  text[sizeof(text) - 1] = 0;
  return text;
}

std::vector<VehicleKind> ReadCatalog() {
  std::vector<VehicleKind> kinds;
  const uintptr_t catalog = Word(kCatalog);
  if (!Plausible(catalog)) return kinds;
  const uintptr_t buckets = Word(catalog + 0x10);
  const uint32_t count = Dword(catalog + 0x18);
  if (!Plausible(buckets) || count == 0 || count > 1u << 20) return kinds;
  const uintptr_t end = Word(buckets + 8ull * count);   // the buckets' sentinel
  size_t seen = 0;
  for (uint32_t i = 0; i < count && seen < kMostInCatalog; ++i) {
    uintptr_t node = Word(buckets + 8ull * i);
    for (int guard = 0; node && node != end && Plausible(node) && guard < 64 && seen < kMostInCatalog; ++guard) {
      ++seen;
      const uint32_t key = Dword(node);
      const uintptr_t flags = Word(node + 8);
      const uintptr_t value = Word(node + 0x10);
      const uintptr_t record = (flags & 0xFF) ? Word(Word(value)) : value;
      node = Word(node + 0x28);
      if (!Plausible(record)) continue;
      VehicleKind kind;
      if (!ParseVehicleKind(CString(Word(record + 0x18)), &kind)) continue;
      kind.id = key;
      kinds.push_back(std::move(kind));
    }
  }
  std::sort(kinds.begin(), kinds.end(), [](const VehicleKind& a, const VehicleKind& b) { return a.path < b.path; });
  kinds.erase(std::unique(kinds.begin(), kinds.end(), [](const VehicleKind& a, const VehicleKind& b) { return a.id == b.id; }),
              kinds.end());
  return kinds;
}

// --- calls on the server's thread ----------------------------------------------------------------
// Plain data only: a fault in the game's code is caught by the call's guard, which runs no destructors,
// and stops the call where it faulted.

using GameCall = uint64_t (*)(uintptr_t, uint64_t, uint64_t, uint64_t);

// What a spawner tells the level of the vehicle it made: core/vehicle_spawner.h. That is how the
// Prologue's fly-in got hold of the film's vehicles (live 2026-12-09): a crew of three boarded and the
// level's spline follower flew the vehicle off, and an AI still holding the activity entry of one taken
// away crashed the game (0x142F064B6, ServerActivityEntryComponentInterface). So a quiet make cuts those
// links for the call and puts the level's own back after: the level keeps the vehicle it had, and never
// hears of the film's through them.
constexpr uintptr_t kReleaseRef = 0x1405109D0;   // (object): its count at +0x10 down, destroyed at 0
constexpr uintptr_t kFreeBlock = 0x140C496D0;    // (block): a ref block at its last ref

SpawnerReleases GameReleases() {
  return {reinterpret_cast<void (*)(uintptr_t)>(kReleaseRef), reinterpret_cast<void (*)(uintptr_t)>(kFreeBlock)};
}

struct MakeOrder {
  uintptr_t spawner;
  uint32_t key;
  bool quiet;          // the level is not told of it (QuietSpawner)
  float place[16];
  uintptr_t handle;    // out: the vehicle's handle, kept aside
  uint64_t spawned;    // out: what Spawn returned
  uint32_t cut;        // out: kCut* of what the level would have been told
  SpawnerLoan loan;    // out: the level's, kept for the call; still lent when it faulted with ours in
};

// Keeps the level's handle, key, living id and place aside, writes ours, runs Spawn, takes the handle
// it left and puts the level's back: one call, so the level never sees the spawner half ours. One that
// faults part-way leaves `loan` lent, and the keeper puts the level's back (PutBackAfterFault).
uint64_t RunMake(uint64_t order_address, uint64_t, uint64_t, uint64_t) {
  auto* order = reinterpret_cast<MakeOrder*>(order_address);
  const uintptr_t spawner = order->spawner;
  if (!stage::IsVehicleSpawner(spawner)) return 0;
  LendSpawner(spawner, order->quiet, &order->loan);
  SpawnerFields ours = order->loan.level;
  ours.handle = 0;
  ours.key = order->key;
  ours.own = 1;
  std::memcpy(ours.place, order->place, sizeof(ours.place));
  // The loan marked before the first of the film's fields goes in: a fault before it (in the quiet) leaves
  // the spawner's fields to the game, never taken for the film's or written over (core LendFields).
  LendFields(spawner, ours, &order->loan);
  order->spawned = reinterpret_cast<GameCall>(kSpawn)(spawner, 0, 0, 0);
  order->handle = *reinterpret_cast<uintptr_t*>(spawner + kSpawnerHandle);
  order->cut = ReturnSpawner(spawner, &order->loan, GameReleases());
  return 1;
}

struct RemoveOrder {
  uintptr_t spawner;
  uintptr_t handle;
  bool quiet;        // the level is not told of it (QuietSpawner)
  uint64_t result;   // out
  uint32_t cut;      // out: as MakeOrder's
  uint32_t thread;   // out: the game's thread Unspawn ran on
  uint64_t from;     // out: the time stamp counter before Unspawn
  uint64_t to;       // out: and after (to set against the physics guard's gate_tsc)
  SpawnerLoan loan;  // out: as MakeOrder's
};

// Ours goes in for the Unspawn, the level's comes back after. Unspawn's follow-up (0x141271850, read
// 2026-12-09) tells the level its vehicle is gone through the same links a spawn does: it empties the
// list, pushes the values, lets go of the entry object, clears the client's id and starts the
// spawner's own respawn timer (+0x154, +0x158). A quiet removal keeps all of that from the level, as
// a quiet make does; the spawner's OnUnspawned event still goes out.
uint64_t RunRemove(uint64_t order_address, uint64_t, uint64_t, uint64_t) {
  auto* order = reinterpret_cast<RemoveOrder*>(order_address);
  const uintptr_t spawner = order->spawner;
  if (!stage::IsVehicleSpawner(spawner)) return 0;
  LendSpawner(spawner, order->quiet, &order->loan);
  SpawnerFields ours = order->loan.level;   // the level's, but for the handle
  ours.handle = order->handle;
  LendFields(spawner, ours, &order->loan);
  order->thread = GetCurrentThreadId();
  order->from = __rdtsc();
  order->result = reinterpret_cast<GameCall>(kUnspawn)(spawner, 0, 0, 0);
  order->to = __rdtsc();
  order->cut = ReturnSpawner(spawner, &order->loan, GameReleases());
  return 1;
}

// The level's own back after a call that faulted with the film's in (PutBackAfterFault).
struct ReturnOrder {
  uintptr_t spawner;
  SpawnerLoan* loan;
  uint32_t cut;   // out
};

// The spawner's identity alone is asked (stage::IsVehicleSpawnerEntity): the call that faulted may have
// torn its list or handle, the very words given back here (found in review, 2026-12-09: the whole check
// would have left everything of the level's out). UnquietSpawner checks the list's shape itself.
uint64_t RunReturn(uint64_t order_address, uint64_t, uint64_t, uint64_t) {
  auto* order = reinterpret_cast<ReturnOrder*>(order_address);
  if (!stage::IsVehicleSpawnerEntity(order->spawner)) return 0;
  order->cut = ReturnSpawner(order->spawner, order->loan, GameReleases());
  return 1;
}

struct Event {
  uintptr_t table;
  uint32_t id;
  uint32_t zero;
};
static_assert(sizeof(Event) == 16, "an entity event is 16 bytes");

#pragma warning(push)
#pragma warning(disable : 4324)   // padded for the event's alignment: as meant
struct EventOrder {
  uintptr_t entity;
  uintptr_t handler;
  alignas(16) Event event;   // 16-byte aligned, as the game's own on its stack are
};
#pragma warning(pop)

uint64_t RunEvent(uint64_t order_address, uint64_t, uint64_t, uint64_t) {
  auto* order = reinterpret_cast<EventOrder*>(order_address);
  if (!stage::IsSplineFollower(order->entity)) return 0;
  using Handler = void (*)(uintptr_t, Event*, uint64_t, uint64_t);
  reinterpret_cast<Handler>(order->handler)(order->entity, &order->event, 0, 0);
  return 1;
}

uintptr_t VehicleOf(uintptr_t handle);

// An event for one of the film's vehicles: sent only while its handle still leads to it, and its table's
// slot 5 is the server vehicle's own handler (both read again on the server's thread).
#pragma warning(push)
#pragma warning(disable : 4324)
struct VehicleEventOrder {
  uintptr_t vehicle;
  uintptr_t handle;
  alignas(16) Event event;
};
#pragma warning(pop)

constexpr uint32_t kDestroyEvent = 0xEFA23F67;   // djb2-xor of "Destroy"

uint64_t RunVehicleEvent(uint64_t order_address, uint64_t, uint64_t, uint64_t) {
  auto* order = reinterpret_cast<VehicleEventOrder*>(order_address);
  if (VehicleOf(order->handle) != order->vehicle) return 0;
  if (Word(Word(order->vehicle) + 5 * 8) != kVehicleOnEvent) return 0;
  using Handler = void (*)(uintptr_t, Event*, uint64_t, uint64_t);
  reinterpret_cast<Handler>(kVehicleOnEvent)(order->vehicle, &order->event, 0, 0);
  return 1;
}

// An entity event to the server vehicle `vehicle` (the one `handle` leads to), on the server's thread. False,
// with why, when the vehicle is not that one any more or the server did not take the call.
bool SendVehicleEvent(uintptr_t vehicle, uintptr_t handle, uint32_t event, std::string* error) {
  if (!vehicle || !handle) {
    *error = "the keeper holds no vehicle of that item";
    return false;
  }
  VehicleEventOrder order{vehicle, handle, Event{kEntityEvent, event, 0}};
  const uint64_t args[4] = {reinterpret_cast<uint64_t>(&order), 0, 0, 0};
  uint64_t ran = 0;
  if (!stage::CallOnServer(reinterpret_cast<uintptr_t>(&RunVehicleEvent), args, &ran, error)) return false;
  if (!ran) {
    *error = "the vehicle is not the one its handle leads to any more";
    return false;
  }
  return true;
}

// --- reading the level ---------------------------------------------------------------------------

uintptr_t VehicleOf(uintptr_t handle) {
  if (!Plausible(handle)) return 0;
  const uintptr_t inner = Word(handle);
  if (!Plausible(inner)) return 0;
  const uintptr_t vehicle = inner - 8;
  return IsA(vehicle, kVehicleTable) ? vehicle : 0;
}

bool PositionOf(uintptr_t vehicle, float out[3]) {
  return kinhook::memory::ReadSafe(vehicle + kPosition, out, sizeof(float) * 3) && std::isfinite(out[0]) &&
         std::isfinite(out[1]) && std::isfinite(out[2]);
}

// The body of the vehicle a follower moves; 0 when it moves none.
uintptr_t FollowedBody(uintptr_t follower) {
  const uintptr_t handle = Word(follower + kFollowerHandle);
  if (!Plausible(handle)) return 0;
  const uintptr_t inner = Word(handle);
  return Plausible(inner) ? inner - 0x10 : 0;
}

// The spawners of the soldiers sitting in a vehicle: the level's crew.
std::vector<uintptr_t> CrewSpawners(uintptr_t vehicle, uint32_t* soldiers) {
  std::vector<uintptr_t> spawners;
  *soldiers = 0;
  const uintptr_t begin = Word(vehicle + kSeats), end = Word(vehicle + kSeats + 8);
  if (!Plausible(begin) || end < begin || end - begin > 8 * 64) return spawners;
  for (uintptr_t at = begin; at < end; at += 8) {
    const uintptr_t seat = Word(at);
    const uintptr_t player = Plausible(seat) ? Word(seat + 0x10) : 0;
    if (!Plausible(player)) continue;
    const uintptr_t soldier = Word(player + kPlayerSoldier);
    if (!IsA(soldier, kServerSoldier) || Word(soldier + kSoldierPlayer) != player) continue;
    ++*soldiers;
    const uintptr_t spawner = Word(soldier + kSoldierSpawner);
    if (Plausible(spawner) && std::find(spawners.begin(), spawners.end(), spawner) == spawners.end()) {
      spawners.push_back(spawner);
    }
  }
  return spawners;
}

// Those the stage knows that still read as one (stage::IsVehicleSpawner: its table alone is no proof),
// the last scan's first.
std::vector<uintptr_t> LiveSpawners() {
  std::vector<uintptr_t> out;
  for (uintptr_t spawner : stage::VehicleSpawners()) {
    if (stage::IsVehicleSpawner(spawner)) out.push_back(spawner);
  }
  return out;
}

std::vector<uintptr_t> LiveFollowers() {
  std::vector<uintptr_t> out;
  for (uintptr_t follower : stage::SplineFollowers()) {
    if (stage::IsSplineFollower(follower)) out.push_back(follower);
  }
  return out;
}

// --- the keeper ----------------------------------------------------------------------------------

std::mutex g_error_mutex;
std::string g_error;
std::atomic<uint64_t> g_made{0}, g_removed{0}, g_puts{0}, g_paused{0}, g_resumed{0}, g_quiet_makes{0};
std::atomic<uint64_t> g_waits{0};   // passes on which a removal waited for a vehicle too young (VehicleMayGo)
std::atomic<uint64_t> g_remove_thread{0}, g_remove_from{0}, g_remove_to{0};   // the last Unspawn: thread, tsc
std::atomic<bool> g_quiet{true};
std::atomic<uint32_t> g_last_cut{0};

void SetError(const std::string& error) {
  std::lock_guard<std::mutex> lock(g_error_mutex);
  g_error = error;
}

// Named motion machine parameters cached per vehicle body (core/machine_params.h): looked up once per
// made vehicle.
struct VehicleParams {
  uintptr_t body = 0;
  MachineParam rpm;
  MachineParam linear;
  MachineParam angular;
  MachineParam steering;
};

struct RotorClient {
  uintptr_t vehicle = 0;
  uintptr_t body = 0;
  MachineParam rpm;
  double retry_at = 0;
  int slot = -1;
};

// Only the presentation RPM of the film's own client vehicles is overridden. The client copies
// and interpolates its replicated values on the same tick that reads RPM for the blade rig.
// A keeper write between ticks cannot prevent the intermediate near-zero value from showing.
struct RotorValue {
  std::atomic<uintptr_t> address{0};
  std::atomic<float> rpm{0};
};
std::array<RotorValue, 64> g_rotor_values;
kinhook::hooks::MidHook g_rotor_copy, g_rotor_blend;

bool RotorValueAt(uintptr_t address, float* rpm) {
  for (const RotorValue& value : g_rotor_values) {
    if (value.address.load(std::memory_order_acquire) != address) continue;
    *rpm = value.rpm.load(std::memory_order_relaxed);
    return value.address.load(std::memory_order_acquire) == address;
  }
  return false;
}

void BeforeRotorCopy(kinhook::hooks::MidHookContext& frame, void*) {
  float rpm;
  if (frame.rdx != 2 || !RotorValueAt(frame.r10 + frame.rdx * 4, &rpm)) return;
  uint32_t bits = 0;
  std::memcpy(&bits, &rpm, sizeof(bits));
  frame.rax = (frame.rax & ~static_cast<uintptr_t>(UINT32_MAX)) | bits;
}

void BeforeRotorBlend(kinhook::hooks::MidHookContext& frame, void*) {
  float rpm;
  if (frame.rax == 2 && RotorValueAt(frame.r11 + frame.rax * 4, &rpm)) frame.xmm[2].f32[0] = rpm;
}

std::mutex g_rotor_hook_mutex;
std::atomic<bool> g_rotor_copy_ok{false}, g_rotor_blend_ok{false};
std::atomic<bool> g_rotor_shutting_down{false};
std::atomic<int64_t> g_rotor_retry_ns{0};

void InstallRotorOverrides(bool quiet_fail = false) {
  std::lock_guard<std::mutex> lock(g_rotor_hook_mutex);
  if (g_rotor_shutting_down.load(std::memory_order_acquire)) return;
  const auto install = [quiet_fail](kinhook::hooks::MidHook& hook, std::atomic<bool>& flag, uintptr_t address,
                                    const char* instruction, kinhook::hooks::MidHookCallback callback, const char* name) {
    if (flag.load(std::memory_order_acquire)) return;
    kinhook::hooks::MidHookConfig config;
    config.name = name;
    config.target = address;
    config.callback = callback;
    config.preimages.push_back({name, address, instruction});
    config.allow_far_patch = true;
    const auto status = hook.Install(config);
    if (status) {
      flag.store(true, std::memory_order_release);
      log::Line("vehicles: installed %s", name);
    } else if (!quiet_fail) {
      log::Line("vehicles: %s unavailable: %s", name, status.detail.c_str());
    }
  };
  // The preimages cover the full displaced span of both the short and long jump.
  install(g_rotor_copy, g_rotor_copy_ok, 0x143C860A8, "418904924883F940732A488B442428", BeforeRotorCopy,
          "rotor RPM copy override");
  install(g_rotor_blend, g_rotor_blend_ok, 0x143CA4702, "F3410F1114834883F940732B488B45B8", BeforeRotorBlend,
          "rotor RPM blend override");
}

// During a hot-swap the previous DLL still holds the rotor mid-hooks while Init() runs; retry
// every 500 ms until the old DLL drains and releases both sites.
void EnsureRotorOverrides() {
  if (!g_supported || g_rotor_shutting_down.load(std::memory_order_acquire)) return;
  if (g_rotor_copy_ok.load(std::memory_order_acquire) && g_rotor_blend_ok.load(std::memory_order_acquire)) return;
  const int64_t now_ns = NowNs();
  int64_t prev = g_rotor_retry_ns.load(std::memory_order_relaxed);
  if (now_ns - prev < 500'000'000LL) return;
  if (!g_rotor_retry_ns.compare_exchange_strong(prev, now_ns)) return;
  InstallRotorOverrides(true);
}

void ReleaseRotorValue(RotorClient& visual) {
  if (visual.slot < 0) return;
  g_rotor_values[static_cast<size_t>(visual.slot)].address.store(0, std::memory_order_release);
  visual.slot = -1;
}

void PublishRotorValue(RotorClient& visual, uintptr_t address, float rpm) {
  if (visual.slot < 0) {
    for (size_t i = 0; i < g_rotor_values.size(); ++i) {
      if (g_rotor_values[i].address.load(std::memory_order_relaxed) != 0) continue;
      visual.slot = static_cast<int>(i);
      break;
    }
  }
  if (visual.slot < 0) return;
  RotorValue& value = g_rotor_values[static_cast<size_t>(visual.slot)];
  value.rpm.store(rpm, std::memory_order_relaxed);
  value.address.store(address, std::memory_order_release);
}

// Its fight to stay on its place (lift_at, settles, up, unsettled, placed_since, next_put) is core's
// VehicleFight, begun afresh for each vehicle made (BeginVehicleFight).
struct Record : VehicleFight {
  int burst_frame = -1;
  int item = 0;
  uint32_t kind = 0;
  uint32_t take = 0;   // Wish::take
  bool rotors = false;     // it has rotors to turn (core/vehicle_engine.h TurnsRotors)
  float wheelbase = 3.5f;  // metres between front and rear axles, for front-wheel steering on curves
  bool engine = true;      // its engine is switched on (Wish::engine)
  float rpm = 0;           // engine's ramp, retained through a pause
  float rotor_rpm = 0;     // RPM presented by the rotor animation
  double rpm_at = 0;       // Now() when rpm was last stepped
  float steer = 0;         // last written "SteeringAngle" [-1, 1]
  bool velocity_live = false;      // non-zero velocity was written to this body's motion machine
  double velocity_zeroed_at = 0;   // Now() when live drive/scrub velocity was last zeroed
  double stop_until = 0;           // keep zeroing velocity until this time after stopping
  ScrubMotion scrub;            // tracks playhead motion during scrubbing so wheels roll with the scrub
  VehicleParams params;
  RotorClient rotor_client;
  float position[3] = {0, 0, 0};
  float heading = 0;
  uintptr_t handle = 0;
  uintptr_t spawner = 0;
  bool quiet = false;       // made without the level hearing of it (MakeOrder::quiet): taken away so too
  double made_at = 0;
  double next_try = 0;
  double next_crew = 0;
  bool placed = false;
  float ground = NAN;       // the ground's height under its place, when known (VehicleAirborne)
  uint32_t puts = 0;
  bool stuck = false;       // taken away, the level being in its way (VehicleStuck), until the film moves it
  bool destroyed = false;   // the game's Destroy was sent to the vehicle it made (Wish::wrecked): it is a wreck, not held
  ExplosionCursor blast_cursor;
  double blast_age = 0;         // simulation seconds elapsed since kDestroyEvent was sent
  ExplosionProgress blast_progress;
  bool was_flying = false;      // held airborne on a flight track: removing the flight respawns cleanly on its mark
  bool respawn_pending = false; // waiting to unspawn safely before respawning on its ground mark
  uint32_t crew = 0;
  bool failed = false;
  std::string note;        // of making it or taking it away
  std::string hold_note;   // of how it holds, afresh at each pass (core VehicleHoldNote); shown when `note` is empty
  float ground_at[3] = {NAN, NAN, NAN};   // the place `ground` was read under

  // On a drive (Wish::track): the pose it is held at now (HeldPose), when that last changed, and how the
  // glide and the read-back went.
  bool wished = false;                    // the film wishes it at the last pass (else it is being taken away)
  std::shared_ptr<const DriveTrack> track;
  bool has_held = false;
  float held_at[3] = {0, 0, 0};
  float held_turn[4] = {0, 0, 0, 1};
  float held_heading = 0;
  int64_t held_changed_ns = 0;
  int64_t flight_seek_until_ns = 0;
  int64_t lifted_until_ns = 0;
  ExportPositionCorrection export_position;
  bool moving = false;                    // HoldWay::Moving, as of the last HeldPose
  double clock_frame = 0;                 // the film's frame it was last held for
  uint64_t writes = 0;
  uint64_t stalls = 0;
  int64_t last_glide_ns = 0;              // 0 while it does not glide
  int64_t next_lag_ns = 0;
  int64_t next_look_ns = 0;
  float lag_ms = 0;
  uint64_t posed_epoch = 0;
  bool posed = false;
  // What the game draws of it (PinDrawn): the server vehicle it was looked up for, its handle in the
  // transform stream (PinTable::kNoHandle while not found) and when it is looked up again.
  // A handle is taken only once two looks a quarter of a second apart name the same one, for the
  // vehicle as it was made this time (pin_made = made_at), and never while it is young.
  PinChoice pin;
  uint32_t pin_handle = PinTable::kNoHandle;   // what is in the pins' table for it now
  double pin_next = 0;
  bool read = false;                      // read_at and read_turn hold what the game had
  float read_at[3] = {0, 0, 0};
  float read_turn[4] = {0, 0, 0, 1};
  std::string write_error;
};

// The pose the keeper holds a vehicle at: its origin, its turn (x y z w) and its heading (radians).
struct Pose {
  float position[3] = {0, 0, 0};
  float turn[4] = {0, 0, 0, 1};
  float heading = 0;
};

std::mutex g_mutex;   // the wishes handed over, and what Get shows
std::condition_variable g_wake;
std::condition_variable g_done;
std::vector<Wish> g_wishes;
uint64_t g_serial = 0;
uint64_t g_kept = 0;
uint64_t g_blast_request = 0;  // latest request that may replace a paused exposure, under g_mutex
bool g_stop = false;
bool g_busy = false;          // after the last pass: something is made, or a follower is the film's
std::vector<Held> g_shown;
std::thread g_thread;
bool g_running = false;
// The film's clock (SetClock, SetClockFrame), what the keeper did with it, and the vehicles on a drive as
// the keeper last held them.
VehicleClock g_clock;
uint64_t g_epoch_serial = 0;  // the wishes' serial when the epoch was set: WaitPosed waits for that pass
std::atomic<bool> g_film_active{false};
std::atomic<bool> g_editor_clock{false};
std::atomic<float> g_seek_scale{0};
ExplosionCleanup g_cleanup;  // accessed only by the vehicle thread
std::atomic<bool> g_clearing{false};
bool g_kicked = false;        // the clock jumped: the keeper's thread holds the new pose at once
bool g_gliding = false;       // after the keeper's last round: a vehicle is moving along its drive
std::atomic<bool> g_explosion_seeking{false};   // wake at 10 ms precision while seeking
std::atomic<bool> g_flight_settling{false};     // wake at 15 ms precision while a paused flight settles
std::vector<Mover> g_movers;
std::atomic<bool> g_glide{true};
std::atomic<uint64_t> g_glides{0}, g_drive_writes{0};

// How often the keeper's thread looks while a vehicle moves along its drive (the glide), and how often its
// passes run (makes, removals, the rules of a vehicle at rest).
constexpr std::chrono::milliseconds kGlideEvery{4};
constexpr int64_t kPassEveryNs = 50'000'000;
constexpr int64_t kStallNs = 20'000'000;     // a glide later than this after the one before is a stall
constexpr int64_t kLagEveryNs = 50'000'000;  // how often the lag behind the track is read
constexpr int64_t kBreathEveryNs = 100'000'000;

// The keeper's own: touched by its thread alone (and by Shutdown once that has stopped).
std::map<int, Record> g_records;
std::set<uintptr_t> g_held_followers;   // followers this plugin paused, to be resumed
std::map<uintptr_t, double> g_crew_asked;   // crew spawners asked to take their soldiers away, and when
double g_scan_asked = -1e9;
constexpr double kCrewAskEvery = 5.0;   // a spawner whose crew stays is asked again this much later

std::string g_last_logged;
double g_logged_at = -1e9;
void LogOnce(const std::string& line) {
  const double now = Now();
  if (line == g_last_logged && now - g_logged_at < 30.0) return;
  g_last_logged = line;
  g_logged_at = now;
  log::Line("vehicles: %s", line.c_str());
}

bool Send(uintptr_t follower, uint32_t event, std::string* error) {
  EventOrder order{follower, kFollowerOnEvent, Event{kEntityEvent, event, 0}};
  const uint64_t args[4] = {reinterpret_cast<uint64_t>(&order), 0, 0, 0};
  uint64_t ran = 0;
  if (!stage::CallOnServer(reinterpret_cast<uintptr_t>(&RunEvent), args, &ran, error)) return false;
  if (!ran) {
    *error = "the follower left the level";
    return false;
  }
  return true;
}

// Pauses a running follower for the film, whoever paused it before (FollowerToPause): the level may
// have started again one this keeper paused.
void PauseFollower(uintptr_t follower) {
  if (!FollowerToPause(Dword(follower + kFollowerState))) return;
  std::string error;
  if (!Send(follower, kPauseFollow, &error)) {
    LogOnce("a spline follower could not be paused: " + error);
    return;
  }
  g_held_followers.insert(follower);
  ++g_paused;
  log::Line("vehicles: spline follower %p paused for the film", reinterpret_cast<void*>(follower));
}

void ResumeFollowers() {
  for (auto it = g_held_followers.begin(); it != g_held_followers.end();) {
    const uintptr_t follower = *it;
    if (!stage::IsSplineFollower(follower)) {
      it = g_held_followers.erase(it);   // gone with its level
      continue;
    }
    if (Dword(follower + kFollowerState) == kFollowerPaused) {
      std::string error;
      if (!Send(follower, kResumeFollow, &error)) {
        LogOnce("a spline follower could not be resumed: " + error);
        ++it;
        continue;
      }
      ++g_resumed;
      log::Line("vehicles: spline follower %p resumed", reinterpret_cast<void*>(follower));
    }
    it = g_held_followers.erase(it);
  }
}

// The ground's height under `place` (the record's mark, or the pose on its drive it is held at), asked
// of the game once per place: again only once the place is more than a metre away along the ground from
// where it was last asked (the next frame casts it for this thread, ground.h). False while it cannot be
// known: no frame drawn within 0.3 s, or nothing under it.
bool GroundUnder(Record* record, const float place[3]) {
  if (std::isfinite(record->ground) && std::isfinite(record->ground_at[0])) {
    const float dx = place[0] - record->ground_at[0], dz = place[2] - record->ground_at[2];
    if (dx * dx + dz * dz <= 1.0f) return true;
  }
  const float from[3] = {place[0], place[1] + 0.5f, place[2]};
  const float to[3] = {place[0], place[1] - 100.0f, place[2]};
  float hit[3];
  std::string error;
  if (!ground::CastNextFrame(from, to, hit, 300, &error)) return false;
  record->ground = hit[1];
  for (int i = 0; i < 3; ++i) record->ground_at[i] = place[i];
  return true;
}

// Whether two turns (x y z w) are the same, to a millionth.
bool SameTurn(const float a[4], const float b[4]) {
  for (int i = 0; i < 4; ++i) {
    if (std::fabs(a[i] - b[i]) > 1e-6f) return false;
  }
  return true;
}

// The pose the film has the record's vehicle at now: on its drive, its track's at the film's clock
// (core/vehicle_keeper.h ClockFrame); else its mark, upright. A pose that changed is held from now: the
// fight of the pose before is forgotten (but for a lift: one made on the ground under its place in the
// air still settles there first), and the vehicle is Moving for the next kSettlesAfterNs.
// Whether the world stands frozen, read at most every 100 ms (world_time::Get looks the setting up). The
// keeper's thread only.
struct WorldSim {
  double wheel_factor = 1.0;
  bool frozen = false;
  double scale = 1.0;   // effective simulation time scale (for slow-mo and video export parity)
};
WorldSim WorldSimLately(int64_t now_ns) {
  static int64_t read_ns = 0;
  static WorldSim sim;
  if (read_ns == 0 || now_ns - read_ns >= 50'000'000) {
    const world_time::State st = world_time::Get();
    sim.frozen = st.stopped();
    sim.scale = st.found && std::isfinite(st.value) ? std::clamp(static_cast<double>(st.value), 0.0, 4.0) : 1.0;
    sim.wheel_factor = st.stopped() ? 1.0 : WheelRateFactor(st.motion_scale(), st.value);
    if (!st.stopped() && st.effect_window && st.value > 0)
      sim.wheel_factor = st.motion_scale() / st.value;
    read_ns = now_ns;
  }
  return sim;
}


constexpr int64_t kFlightSeekNs = 800'000'000;

Pose HeldPose(Record* record, const VehicleClock& clock, int64_t now_ns) {
  Pose pose;
  if (!clock.exporting || !record->track || std::fabs(clock.frame - record->clock_frame) > 4)
    record->export_position = {};
  if (record->track) {
    // On a seek past a blast, put the intact vehicle at the blast, not at a
    // later point along the drive. This also keeps nearby death cues lined up.
    const double frame = VehiclePathFrame(ClockFrame(clock, now_ns), record->burst_frame);
    if (clock.rate == 0 && !clock.exporting && record->track->flies &&
        (!record->has_held || std::fabs(record->clock_frame - frame) > 2.0)) {
      // The client interpolates from its prior flight even after the server
      // reads back the new pose. Give large seeks time to settle before pinning.
      record->flight_seek_until_ns = now_ns + kFlightSeekNs;
    }
    const VehiclePose at = TrackAt(*record->track, frame);
    for (int i = 0; i < 3; ++i) pose.position[i] = at.position[i];
    for (int i = 0; i < 4; ++i) pose.turn[i] = at.rotation[i];
    pose.heading = at.heading;
    record->clock_frame = frame;
  } else {
    for (int i = 0; i < 3; ++i) pose.position[i] = record->position[i];
    VehicleTurn(record->heading, pose.turn);
    pose.heading = record->heading;
  }
  bool changed = !record->has_held || !SameTurn(pose.turn, record->held_turn);
  for (int i = 0; i < 3 && !changed; ++i) changed = std::fabs(pose.position[i] - record->held_at[i]) > 1e-4f;
  if (changed) {
    // (A mark that moved is reset by the pass too; a drive taken away puts it back on its mark at once.)
    if (record->has_held) {
      record->unsettled = 0;
      record->next_put = 0;
      record->settles = 0;
      record->up = false;
    }
    for (int i = 0; i < 3; ++i) record->held_at[i] = pose.position[i];
    for (int i = 0; i < 4; ++i) record->held_turn[i] = pose.turn[i];
    record->held_heading = pose.heading;
    record->held_changed_ns = now_ns;
    record->has_held = true;
  }
  // A clock the director stopped anchoring (record mode) runs no more: ClockFrame holds it there.
  const double rate = now_ns - clock.wall_ns <= kClockReachNs ? clock.rate : 0.0;
  // An explosion freeze must not route a flying machine into the parked
  // vehicle recovery logic, which can remove it after repeated failed puts.
  const bool flies = record->track && record->track->flies;
  // While previous effects expire, the accelerated simulation can push a
  // freshly replaced car metres off its mark between ordinary parked checks.
  // Keep every drive on its path until the world returns to the film clock.
  record->moving = (record->track && g_clearing.load()) ||
      HoldWayOf(record->track != nullptr, rate, now_ns - record->held_changed_ns, flies, clock.exporting) == HoldWay::Moving;
  return pose;
}

// One made on the ground under its place in the air (VehicleAirborne) is left there until it settled:
// true while it is. Once it has, it is lifted (by the next put, or by the glide) and its fight begins
// at its place up there.
bool StillSettling(Record* record, double now, float lifted_to) {
  if (record->lift_at <= 0) return false;
  if (now < record->lift_at) return true;
  record->lift_at = 0;
  // On load the requested pose can predate the aircraft by several
  // seconds. The client only starts interpolating when it leaves the ground.
  if (record->track && record->track->flies) {
    record->held_changed_ns = NowNs();
    record->flight_seek_until_ns = record->held_changed_ns + kFlightSeekNs;
    record->lifted_until_ns = record->flight_seek_until_ns;
  }
  record->unsettled = 0;
  record->next_put = 0;
  record->up = false;
  float at[3] = {NAN, NAN, NAN};
  const uintptr_t vehicle = VehicleOf(record->handle);
  if (vehicle) PositionOf(vehicle, at);
  log::Line("vehicles: item %d: settled at %.2f, lifted to %.2f", record->item, at[1], lifted_to);
  return false;
}

// Runs a call on a spawner (RunMake, RunRemove) with its order on the server's thread, and says how it
// ended (core/vehicle_spawner.h).
SpawnerCallEnd CallSpawner(uint64_t (*function)(uint64_t, uint64_t, uint64_t, uint64_t), void* order, std::string* error) {
  const uint64_t args[4] = {reinterpret_cast<uint64_t>(order), 0, 0, 0};
  uint64_t ran = 0;
  const bool called = stage::CallOnServer(reinterpret_cast<uintptr_t>(function), args, &ran, error);
  return SpawnerCallEndOf(called, ran, *error);
}

// The game's memory as core GiveBackPlainly writes it. Uses WriteFast so hot 250 Hz motion
// machine writes verify writable pages via K32QueryWorkingSetEx instead of VirtualQuery walks.
bool WriteGame(uintptr_t address, const void* in, size_t size) {
  return address >= 0x10000 && WriteFast(address, in, size);
}

bool ReadMachine(uintptr_t address, void* out, size_t size) {
  return address >= 0x10000 && kinhook::memory::ReadSafe(address, out, size);
}

bool KindRotors(uint32_t id) {
  std::lock_guard<std::mutex> lock(g_kinds_mutex);
  for (const VehicleKind& kind : g_kinds) {
    if (kind.id == id) return TurnsRotors(kind.path);
  }
  return false;
}

float KindWheelbase(uint32_t id) {
  std::lock_guard<std::mutex> lock(g_kinds_mutex);
  for (const VehicleKind& kind : g_kinds) {
    if (kind.id == id) return std::clamp(VehicleSizeOf(kind.path).length * 0.55f, 1.5f, 5.0f);
  }
  return 3.5f;
}

bool StoreVec4(uintptr_t address, const float v[4]) {
  if (address < 0x10000) return false;
  if (address % 16 != 0) return WriteGame(address, v, sizeof(float) * 4);
  __try {
    _mm_store_ps(reinterpret_cast<float*>(address), _mm_loadu_ps(v));
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

uintptr_t ResolveParams(Record* record, uintptr_t vehicle) {
  const uintptr_t body = Word(vehicle + kBody);
  if (!Plausible(body)) return 0;
  if (record->params.body == body) return body;
  VehicleParams found;
  FindMachineParam(body, "RPM", &ReadMachine, &found.rpm);
  FindMachineParam(body, "LinearVelocity", &ReadMachine, &found.linear);
  FindMachineParam(body, "AngularVelocity", &ReadMachine, &found.angular);
  FindMachineParam(body, "SteeringAngle", &ReadMachine, &found.steering);
  // Wait for the body's layout to appear if nothing read yet (a vehicle just made).
  if (found.rpm.found() || found.linear.found() || found.angular.found() || found.steering.found()) {
    found.body = body;
    record->params = found;
  }
  return body;
}

bool SetParamBit(const MachineParamPlace& place) {
  uint8_t byte = 0;
  if (!ReadAt(place.bits, &byte)) return false;
  const uint8_t wanted = static_cast<uint8_t>(byte | (1u << place.bit));
  return wanted == byte || WriteGame(place.bits, &wanted, 1);
}

bool ReadParamFloat(uintptr_t body, const MachineParam& param, float* out) {
  if (!param.found()) return false;
  const uintptr_t ctx = MachineFrameNow(body, &ReadMachine);
  MachineParamPlace place;
  if (!ctx || !MachineParamPlaceIn(ctx, param, &ReadMachine, &place)) return false;
  return ReadAt(place.value, out);
}

bool WriteParamFloat(uintptr_t body, const MachineParam& param, float value, bool include_history = false) {
  if (!param.found()) return false;
  uintptr_t frames[4];
  const int count = MachineFrameContexts(body, &ReadMachine, frames, include_history);
  bool wrote = false;
  for (int f = 0; f < count; ++f) {
    MachineParamPlace place;
    if (!MachineParamPlaceIn(frames[f], param, &ReadMachine, &place)) continue;
    if (!WriteGame(place.value, &value, sizeof(float))) continue;
    if (!SetParamBit(place)) continue;
    wrote = true;
  }
  return wrote;
}

// The client copy of a server vehicle: the one of the same data with the same replicated instance id.
uintptr_t ClientTwinOf(uintptr_t server) {
  uint32_t instance = 0;
  const uintptr_t data = Word(server + kVehicleData);
  if (!data || !ReadAt(server + kVehicleInstance, &instance) || !instance) return 0;
  uintptr_t link = Word(kClientVehicleList);
  for (int i = 0; i < 256 && Plausible(link); ++i) {
    const uintptr_t client = link - kClientVehicleLink;
    uint32_t id = 0;
    if (IsA(client, kClientVehicleTable) && ReadAt(client + kVehicleInstance, &id) && id == instance &&
        Word(client + kVehicleData) == data) {
      return client;
    }
    link = Word(link);
  }
  return 0;
}

// The handle of what the game draws of a client vehicle, as its part components name it; kNoHandle
// when it has none, or when they do not agree.
uint32_t DrawnHandleOf(uintptr_t client) {
  const uintptr_t list = Word(client + kClientComponents);
  uint8_t count = 0;
  if (!Plausible(list) || !ReadAt(list + 8, &count)) return PinTable::kNoHandle;
  uint32_t found = PinTable::kNoHandle;
  for (uint32_t i = 0; i < count; ++i) {
    const uintptr_t part = Word(list + 0x10 + i * 32 + 0x10);
    if (!Plausible(part) || !IsA(part, kClientPartTable)) continue;
    uint32_t named = 0;
    if (!ReadAt(part + kPartDrawnOn, &named) || named < 2 || named == PinTable::kNoHandle) continue;
    if (found != PinTable::kNoHandle && found != named - 2) return PinTable::kNoHandle;
    found = named - 2;
  }
  return found;
}

// What the game draws of the record's vehicle is the game's own again, at once: it is being wrecked,
// taken away or made anew, or is on no drive any more.
void Unpin(Record* record) {
  if (record->pin_handle != PinTable::kNoHandle) drawn_pins::Drop(record->pin_handle);
  record->pin_handle = PinTable::kNoHandle;
  record->pin.Forget();
  record->pin_next = 0;
}

// The vehicle is drawn at `pose` from now on: what the game draws of it is pinned there
// (plugin/drawn_pins.h), whatever its client copy has caught up with. Never a young vehicle (the game
// is still setting it up, and its client copy may name the object of the vehicle before it), and its
// drawn object only once two looks name the same one.
void PinDrawn(Record* record, uintptr_t server, const Pose& pose, double now) {
  if (!server || !drawn_pins::Enabled() || record->destroyed) {
    Unpin(record);
    return;
  }
  if (now >= record->pin_next) {
    record->pin_next = now + kPinLookEvery;
    const uintptr_t client = ClientTwinOf(server);
    const uint32_t settled =
        record->pin.Look(record->made_at, now - record->made_at, client ? DrawnHandleOf(client) : PinTable::kNoHandle);
    if (settled != record->pin_handle) {
      if (record->pin_handle != PinTable::kNoHandle) drawn_pins::Drop(record->pin_handle);
      record->pin_handle = settled;
      if (settled != PinTable::kNoHandle) {
        log::Line("vehicles: item %d: drawn as object %u of the transform stream (client %p): pinned to the film's pose",
                  record->item, settled, reinterpret_cast<void*>(client));
      }
    }
  }
  if (record->pin_handle == PinTable::kNoHandle) return;
  DrawnPose drawn;
  for (int i = 0; i < 3; ++i) drawn.position[i] = pose.position[i];
  for (int i = 0; i < 4; ++i) drawn.turn[i] = pose.turn[i];
  drawn_pins::Put(record->pin_handle, drawn);
}
// Resolve the exact rendered twin. Crafted and level-owned helicopters can share a model or a
// position; the replicated instance and the shared vehicle data identify the one the film owns.
void DriveClientRotors(Record* record, uintptr_t server, float rpm, double now) {
  RotorClient& visual = record->rotor_client;
  uint32_t instance = 0;
  const uintptr_t data = Word(server + kVehicleData);
  if (!data || !ReadAt(server + kVehicleInstance, &instance) || !instance) {
    ReleaseRotorValue(visual);
    return;
  }
  const auto is_twin = [&](uintptr_t client) {
    uint32_t id = 0;
    return IsA(client, kClientVehicleTable) && ReadAt(client + kVehicleInstance, &id) && id == instance &&
           Word(client + kVehicleData) == data;
  };
  if (!is_twin(visual.vehicle)) {
    ReleaseRotorValue(visual);
    if (now < visual.retry_at) return;
    visual = RotorClient{};
    visual.retry_at = now + 0.25;
    uintptr_t link = Word(kClientVehicleList);
    for (int i = 0; i < 256 && Plausible(link); ++i) {
      const uintptr_t client = link - kClientVehicleLink;
      if (is_twin(client)) {
        visual.vehicle = client;
        break;
      }
      link = Word(link);
    }
  }
  if (!visual.vehicle) return;
  const uintptr_t body = Word(visual.vehicle + kClientVehicleBody);
  if (!IsA(body, kClientBodyTable)) {
    ReleaseRotorValue(visual);
    return;
  }
  if (body != visual.body || !visual.rpm.found()) {
    if (body == visual.body && now < visual.retry_at) return;
    ReleaseRotorValue(visual);
    visual.body = body;
    visual.retry_at = now + 0.25;
    FindMachineParam(body, "RPM", &ReadMachine, &visual.rpm);
  }
  MachineParamPlace place;
  const uintptr_t frame = MachineFrameNow(body, &ReadMachine);
  if (visual.rpm.slot == 2 && frame && MachineParamPlaceIn(frame, visual.rpm, &ReadMachine, &place)) {
    PublishRotorValue(visual, place.value, rpm);
  } else {
    ReleaseRotorValue(visual);
  }
  // The fixed frame is reconstructed from the client's history. Feeding only the fixed frame
  // leaves the interpolator alternating between the saved driverless RPM and the film's RPM.
  WriteParamFloat(body, visual.rpm, rpm, true);
}

bool WriteParamVector(uintptr_t body, const MachineParam& param, const float vec[3]) {
  if (!param.found()) return false;
  const float v4[4] = {vec[0], vec[1], vec[2], 0.0f};
  uintptr_t frames[4];
  const int count = MachineFrameContexts(body, &ReadMachine, frames);
  bool wrote = false;
  for (int f = 0; f < count; ++f) {
    MachineParamPlace place;
    if (!MachineParamPlaceIn(frames[f], param, &ReadMachine, &place)) continue;
    if (!StoreVec4(place.value, v4)) continue;
    if (!SetParamBit(place)) continue;
    wrote = true;
  }
  return wrote;
}

void ZeroVehicleVelocity(Record* record, uintptr_t vehicle) {
  if (!record || !vehicle || record->rotors || (record->track && record->track->flies)) return;
  const uintptr_t body = ResolveParams(record, vehicle);
  if (!body) return;
  static constexpr float kZero[3] = {0, 0, 0};
  WriteParamVector(body, record->params.linear, kZero);
  WriteParamVector(body, record->params.angular, kZero);
}

// Writes the track's linear and angular velocity while a ground vehicle moves along a drive so its physics
// rolls its wheels and tracks (core/drive_plan.h TrackMotion), and zeroes them cleanly for half a second
// after it stops so the client never drifts by extrapolating stale velocity. Airborne flights and rotorcraft
// skip velocity writes so their physics bodies stay asleep in the air and their engines do not latch awake
// (measured live 2026-12-10).
void WriteVelocity(Record* record, uintptr_t vehicle, const float velocity[3], const float spin[3], bool moving,
                   double now) {
  const bool ground_drive = moving && !record->rotors && !(record->track && record->track->flies);
  const bool has_vel =
      ground_drive && (velocity[0] * velocity[0] + velocity[1] * velocity[1] + velocity[2] * velocity[2] > 1e-4f ||
                       spin[0] * spin[0] + spin[1] * spin[1] + spin[2] * spin[2] > 1e-4f);
  if (has_vel) {
    const uintptr_t body = ResolveParams(record, vehicle);
    if (!body) return;
    WriteParamVector(body, record->params.linear, velocity);
    WriteParamVector(body, record->params.angular, spin);
    record->velocity_live = true;
    record->velocity_zeroed_at = 0.0;
    record->stop_until = 0.0;
    return;
  }
  if (record->velocity_live) {
    record->velocity_live = false;
    record->velocity_zeroed_at = now;
    record->stop_until = now + 0.5;
  }
  if (record->stop_until > 0.0) {
    ZeroVehicleVelocity(record, vehicle);
    if (now >= record->stop_until) record->stop_until = 0.0;
  }
}

// Writes front-wheel steering to the motion machine's replicated "SteeringAngle" parameter.
// TrackSteering returns +1 left / -1 right, while Frostbite's "SteeringAngle" is -1 full left / +1 full right
// (verified visually on Marauder and Flyer 60, 2026-12-10), so MachineSteeringAngle converts the sign.
// Safe to write while parked, scrubbing, playing, or exporting.
void WriteSteering(Record* record, uintptr_t vehicle, float steer) {
  if (!vehicle || record->destroyed || record->rotors) return;
  const float machine = MachineSteeringAngle(steer);
  if (std::fabs(machine) < 1e-4f && std::fabs(record->steer) < 1e-4f) return;
  const uintptr_t body = ResolveParams(record, vehicle);
  if (!body || !record->params.steering.found()) return;
  WriteParamFloat(body, record->params.steering, machine);
  record->steer = machine;
}

// Drives a rotorcraft's rotors directly through its motion machine's float "RPM" (core/vehicle_engine.h):
// smoothly ramps up to kRotorRpm when on and down to 0 when off, both at rest and in flight, without
// setting DriverOccupied (which wakes an airborne helicopter and latches its engine awake, live 2026-12-10).
// Scaled by `sim_scale` so spin-up/down matches film time in slow-mo; during frame-stepped export
// (`exporting`), snaps deterministically to governed RPM independent of wall-clock render speed.
void DriveEngine(Record* record, uintptr_t vehicle, double now, bool running, double sim_scale, bool exporting = false) {
  if (!record->rotors || !vehicle || record->destroyed) return;
  const uintptr_t body = ResolveParams(record, vehicle);
  if (!body) return;
  const double dt = running && record->rpm_at > 0.0 ? std::clamp(now - record->rpm_at, 0.0, 0.5) * sim_scale : 0.0;
  record->rpm_at = now;
  if (!record->params.rpm.found()) return;
  const float target = record->engine ? GovernedRpm(0.0f) : 0.0f;
  record->rpm = exporting ? target : EngineRpmAfter(record->rpm, target, dt);
  const float drive = record->track ? record->track->RotorDrive(record->clock_frame) : 1.0f;
  const float visible = running ? record->rpm * drive : 0.0f;
  if (record->engine || visible > 0.0f || record->rotor_rpm > 0.0f) {
    WriteParamFloat(body, record->params.rpm, visible);
  } else {
    float live = 0.0f;
    if (ReadParamFloat(body, record->params.rpm, &live) && std::fabs(live) > 0.01f) {
      WriteParamFloat(body, record->params.rpm, 0.0f);
    }
  }
  record->rotor_rpm = visible;
  DriveClientRotors(record, vehicle, visible, now);
}

// After a call that faulted while the spawner was still lent (SpawnerLoan::lent): everything the call
// kept of the level's goes back, in a call of its own on the server's thread, since putting the links
// back lets go of refs through the game's code. When that call cannot run, the plain fields (if the
// film's went in) and links (if the quiet cut them) at least are written from here, while the object is
// still the spawner by its identity (stage::IsVehicleSpawnerEntity: its list and handle may be torn);
// the refs held for the call then stay held.
void PutBackAfterFault(uintptr_t spawner, SpawnerLoan* loan, int item) {
  if (!loan->lent) return;
  ReturnOrder order{spawner, loan, 0};
  const uint64_t args[4] = {reinterpret_cast<uint64_t>(&order), 0, 0, 0};
  uint64_t ran = 0;
  std::string error;
  const bool called = stage::CallOnServer(reinterpret_cast<uintptr_t>(&RunReturn), args, &ran, &error);
  if (called && ran) {
    log::Line("vehicles: item %d: the spawner %p given back to the level after the fault%s%s", item,
              reinterpret_cast<void*>(spawner), loan->quieted ? ", kept from the level: " : "",
              loan->quieted ? CutNames(order.cut).c_str() : "");
    return;
  }
  if (!loan->lent) {
    // It began and faulted in the game's release code: nothing is put back twice.
    log::Line("vehicles: item %d: giving the spawner %p back faulted part-way: %s", item,
              reinterpret_cast<void*>(spawner), error.c_str());
    return;
  }
  if (!stage::IsVehicleSpawnerEntity(spawner)) {
    loan->lent = false;
    loan->fields_lent = false;
    log::Line("vehicles: item %d: the spawner %p is no longer one; nothing of the level's was put back", item,
              reinterpret_cast<void*>(spawner));
    return;
  }
  // Only what the call changed (found in review, 2026-12-09: the fields were written whatever the call
  // came to, and after a fault in the quiet that was a stale reading over a vehicle the game made since).
  const PlainGiveBack back = GiveBackPlainly(spawner, loan, &WriteGame);
  const char* what = back.fields && back.links ? "its fields and links"
                     : back.fields              ? "its fields"
                     : back.links               ? "its links"
                                                : nullptr;
  if (!what) {
    log::Line("vehicles: item %d: the spawner %p could not be given back on the server's thread (%s); nothing of the "
              "film's had gone in, so nothing is written from here, its list and entry object left as they are",
              item, reinterpret_cast<void*>(spawner), error.empty() ? "it refused" : error.c_str());
    return;
  }
  log::Line("vehicles: item %d: the spawner %p could not be given back on the server's thread (%s); %s %s from "
            "here, its list and entry object left as they are",
            item, reinterpret_cast<void*>(spawner), error.empty() ? "it refused" : error.c_str(), what,
            back.written ? "written back" : "could not be written back");
}

// Makes the record's vehicle at `pose` (its mark, or its pose on its drive at the film's clock). Returns
// after one try, whatever came of it.
void Make(Record* record, double now, const Pose& pose) {
  record->failed = false;
  const stage::Status status = stage::Get();
  if (!status.ready || (LiveSpawners().empty() && now - g_scan_asked >= kRescanSeconds)) {
    if (!status.scanning) {
      std::string error;
      if (stage::Refresh(&error)) g_scan_asked = now;
    }
    record->note = "reading the level";
    record->next_try = now + 1.0;
    return;
  }
  const std::vector<uintptr_t> spawners = LiveSpawners();
  if (spawners.empty()) {
    record->failed = true;
    record->note = "this part of the level has no vehicle spawner to make it with";
    record->next_try = now + kRescanSeconds;
    return;
  }
  // The level's idle followers first: one paused does not take the vehicle the spawn makes.
  for (uintptr_t follower : LiveFollowers()) {
    if (FollowedBody(follower) == 0) PauseFollower(follower);
  }
  const uintptr_t spawner = spawners.front();
  MakeOrder order{};
  order.spawner = spawner;
  order.key = record->kind;
  order.quiet = g_quiet;
  // One wished in the air is made on the ground under it and lifted once it settled (VehicleAirborne).
  float made_at[3] = {pose.position[0], pose.position[1], pose.position[2]};
  const bool airborne = GroundUnder(record, pose.position) && VehicleAirborne(pose.position[1], record->ground);
  if (airborne) made_at[1] = record->ground + kVehicleRest;
  log::Trace("spawn_pose id=%d f=%.4f track=%d profiled=%d target=%.3f,%.3f,%.3f ground=%.3f spawn_y=%.3f",
             record->item, record->clock_frame, record->track != nullptr, record->track && record->track->profiled,
             pose.position[0], pose.position[1], pose.position[2], record->ground, made_at[1]);
  VehiclePlace(made_at, pose.heading, order.place);
  // The call, and after a fault the vehicle Spawn had made read off the spawner before the level's own
  // goes back over it (core MakeOnLentSpawner; found in review, 2026-12-09: it would have been left in the
  // level, and another made 60 s later).
  SpawnerPort port;
  port.call = [&order](std::string* error) { return CallSpawner(&RunMake, &order, error); };
  port.handle_now = [spawner] {
    uintptr_t handle = 0;
    return ReadAt(spawner + kSpawnerHandle, &handle) ? handle : uintptr_t{0};
  };
  port.give_back = [spawner, record](SpawnerLoan* loan) { PutBackAfterFault(spawner, loan, record->item); };
  uintptr_t made = 0;
  std::string error;
  const SpawnerCallEnd end = MakeOnLentSpawner(port, &order.loan, &order.handle, &made, &error);
  const bool called = end == SpawnerCallEnd::kRan || end == SpawnerCallEnd::kRefused;
  const bool ran = end == SpawnerCallEnd::kRan;
  const bool faulted = end == SpawnerCallEnd::kFaulted;
  if (faulted) order.handle = VehicleOf(made) ? made : 0;
  if (!called && !order.handle) {
    record->failed = true;
    record->note = "the game did not make it: " + error;
    record->next_try = now + (faulted ? kFailedSeconds * 3 : kTryAgainSeconds);
    SetError(record->note);
    LogOnce("item " + std::to_string(record->item) + ": " + record->note);
    return;
  }
  const uintptr_t vehicle = VehicleOf(order.handle);
  if (called && (!ran || !vehicle)) {
    record->failed = true;
    record->note = ran ? "the spawner made nothing of that kind here" : "the spawner left the level";
    record->next_try = now + kFailedSeconds;
    SetError(record->note);
    char line[160];
    std::snprintf(line, sizeof(line), "item %d: key 0x%08X: %s (Spawn gave %llu)", record->item, record->kind,
                  record->note.c_str(), static_cast<unsigned long long>(order.spawned));
    LogOnce(line);
    return;
  }
  record->handle = order.handle;
  record->spawner = spawner;
  record->quiet = order.quiet;
  record->made_at = Now();   // when the spawn returned: its age counts from there (VehicleMayGo)
  record->export_position = {};
  record->lifted_until_ns = 0;
  record->posed_epoch = 0;
  record->posed = record->read = false;
  record->rpm = record->rotors && record->engine ? GovernedRpm(0.0f) : 0.0f;
  record->rotor_rpm = 0.0f;
  record->rpm_at = record->made_at;
  ReleaseRotorValue(record->rotor_client);
  record->rotor_client = RotorClient{};
  record->steer = 0.0f;
  record->velocity_live = false;
  record->velocity_zeroed_at = 0.0;
  record->stop_until = 0.0;
  record->was_flying = false;
  record->respawn_pending = false;
  record->blast_cursor = {};
  record->blast_age = 0.0;
  record->blast_progress = {};
  ResetScrubMotion(&record->scrub);
  record->params = VehicleParams{};
  // Its fight begins afresh: none of the one before it carries over (found in review, 2026-12-09: one made
  // again after the last was destroyed kept its count of puts, and would at once have given way or stuck).
  BeginVehicleFight(record, airborne ? record->made_at + kVehicleSettleSeconds : 0);
  record->next_crew = 0;
  record->note.clear();
  ++g_made;
  if (order.quiet) ++g_quiet_makes;
  if (order.quiet && !faulted) g_last_cut = order.cut;
  if (faulted) {
    SetError("the game's code faulted while making item " + std::to_string(record->item) +
             "; the vehicle it had made is kept: " + error);
  }
  log::Line("vehicles: item %d made%s%s: key 0x%08X, vehicle %p at %.2f %.2f %.2f%s%s%s", record->item,
            order.quiet ? " quietly" : "", faulted ? " before the game's code faulted" : "", record->kind,
            reinterpret_cast<void*>(vehicle), made_at[0], made_at[1], made_at[2],
            airborne ? " (on the ground under its place, to be lifted)" : "",
            order.quiet && !faulted ? ", kept from the level: " : "",
            order.quiet && !faulted ? CutNames(order.cut).c_str() : "");
  // A vehicle made in a frozen world is drawn only once some of the world's time has passed (as a
  // soldier is, stage.h).
  if (world_time::Get().stopped()) world_time::Pass(0.12f);
}

// Forward declaration for wreck cleanup below.
bool StoreSlot(uintptr_t slot, const float place[4], const float turn[4]);
void WaitDuringCleanup(std::chrono::milliseconds duration);

// Pulse the graph with rendering hidden. Only world_time owns the particle
// clock. A 150x step here also affected unrelated level particles and exceeded
// the clock reader's limit during a concurrent pause. ExplosionTail advances
// detached effects on the shared simulation clock.
void ClearExplosionEmitters() {
  constexpr uintptr_t kEmitterEnableOffset = 0x133;
  constexpr uintptr_t kEmitterGraphOffset = 0x135;
  constexpr uintptr_t kEmitterRenderOffset = 0x15A;
  const uintptr_t group = settings::Find("EmitterSystem");
  if (!group) return;
  uint8_t was_enable = 0, was_graph = 0, was_render = 0;
  const bool have_enable = kinhook::memory::ReadValue(group + kEmitterEnableOffset, &was_enable) && was_enable == 1;
  const bool have_graph = kinhook::memory::ReadValue(group + kEmitterGraphOffset, &was_graph) && was_graph == 1;
  const bool have_render = kinhook::memory::ReadValue(group + kEmitterRenderOffset, &was_render) && was_render == 1;
  if (!have_enable && !have_graph) return;
  const uint8_t off = 0, on = 1;
  if (have_render) kinhook::memory::WriteSafe(group + kEmitterRenderOffset, &off, sizeof(off));
  if (have_enable) kinhook::memory::WriteSafe(group + kEmitterEnableOffset, &off, sizeof(off));
  if (have_graph) kinhook::memory::WriteSafe(group + kEmitterGraphOffset, &off, sizeof(off));
  WaitDuringCleanup(std::chrono::milliseconds(50));
  if (have_enable) kinhook::memory::WriteSafe(group + kEmitterEnableOffset, &on, sizeof(on));
  if (have_graph) kinhook::memory::WriteSafe(group + kEmitterGraphOffset, &on, sizeof(on));
  if (have_render) kinhook::memory::WriteSafe(group + kEmitterRenderOffset, &on, sizeof(on));
  log::Line("vehicles: cleared explosion emitters (enable=%d graph=%d)", have_enable ? 1 : 0, have_graph ? 1 : 0);
}

// Takes the record's vehicle away, and says how that ended (core VehicleRemoval; found in review,
// 2026-12-09: a removal that faulted or found no spawner answered as one that took it away, and the
// stuck rule said "taken away"). `why`, when given, is the reason of one that did not end cleanly.
VehicleRemoval Remove(Record* record, std::string* why = nullptr) {
  Unpin(record);   // before anything of it goes: the game's calls for it pass as they come
  ReleaseRotorValue(record->rotor_client);
  const uintptr_t vehicle = VehicleOf(record->handle);
  if (!vehicle) return VehicleRemoval::kGoneAlready;   // caller still clears detached effects
  // Never before the game has set it up (core VehicleMayGo): it stays, and is asked again at a later
  // pass, until it is old enough.
  if (!VehicleMayGo(Now() - record->made_at)) {
    record->note = "taken away in a moment: the game is still setting it up";
    ++g_waits;
    LogOnce("item " + std::to_string(record->item) + ": waits to be taken away until the game has set it up");
    return VehicleRemoval::kWaits;
  }
  uintptr_t spawner = stage::IsVehicleSpawner(record->spawner) ? record->spawner : 0;
  if (!spawner) {
    const std::vector<uintptr_t> spawners = LiveSpawners();
    if (!spawners.empty()) spawner = spawners.front();
  }
  if (!spawner) {
    record->note = "no vehicle spawner left to take it away";
    if (why) *why = record->note;
    LogOnce("item " + std::to_string(record->item) + ": " + record->note);
    return VehicleRemoval::kNoSpawner;   // it stays in the level; nothing more can be done for it
  }
  // Unspawning an already-destroyed vehicle triggers a second explosion/debris burst at its transform
  // (captured live 2026-12-10 on Flyer 60). Lift the wreck's MotionMachine slot 2 km into open sky before
  // Unspawn (never into terrain, which triggers a physics impact explosion) so despawn FX fire unseen.
  if (record->destroyed) {
    // Release any explosion freeze before lifting and unspawning the wreck so the 2 km lift and
    // emitter burnout run in a live tick instead of while simulation is paused at 0.
    world_time::SetTimelineFreeze(false);
    std::string ignored;
    const uintptr_t slot = stage::MachineSlot(vehicle, true, &ignored);
    if (slot && slot % 16 == 0) {
      float place[4], turn[4];
      if (kinhook::memory::ReadSafe(slot, place, sizeof(place)) &&
          kinhook::memory::ReadSafe(slot + 16, turn, sizeof(turn))) {
        place[1] += 2000.0f;
        if (StoreSlot(slot, place, turn)) {
          WaitDuringCleanup(std::chrono::milliseconds(60));
        }
      }
    }
  }
  // Taken away as it was made: the level hears of it going only if it heard of it coming.
  RemoveOrder order{};
  order.spawner = spawner;
  order.handle = record->handle;
  order.quiet = record->quiet;
  // After a fault everything the call kept of the level's goes back (core RemoveOnLentSpawner).
  SpawnerPort port;
  port.call = [&order](std::string* error) { return CallSpawner(&RunRemove, &order, error); };
  port.give_back = [spawner, record](SpawnerLoan* loan) { PutBackAfterFault(spawner, loan, record->item); };
  std::string error;
  const VehicleRemoval how = VehicleRemovalAfter(RemoveOnLentSpawner(port, &order.loan, &error));
  if (how != VehicleRemoval::kTakenAway) {
    const std::string reason = error.empty() ? std::string("the spawner left the level") : error;
    if (why) *why = reason;
    record->note = "it could not be taken away: " + reason;
    SetError(record->note);
    LogOnce("item " + std::to_string(record->item) + ": " + record->note);
    return how;   // a fault is never asked again; anything else is
  }
  ++g_removed;
  g_remove_thread = order.thread;
  g_remove_from = order.from;
  g_remove_to = order.to;
  log::Line("vehicles: item %d taken away%s (vehicle %p, thread %u, tsc %llu-%llu)%s%s", record->item,
            order.quiet ? " quietly" : "", reinterpret_cast<void*>(vehicle), order.thread,
            static_cast<unsigned long long>(order.from), static_cast<unsigned long long>(order.to),
            order.quiet ? ", kept from the level: " : "", order.quiet ? CutNames(order.cut).c_str() : "");
  return VehicleRemoval::kTakenAway;
}

// The place and the turn, each in one aligned 16-byte store, so the game never reads half of one.
bool StoreSlot(uintptr_t slot, const float place[4], const float turn[4]) {
  __try {
    _mm_store_ps(reinterpret_cast<float*>(slot), _mm_loadu_ps(place));
    _mm_store_ps(reinterpret_cast<float*>(slot + 16), _mm_loadu_ps(turn));
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// The vehicle where the film has it at rest (`pose`: its mark, or where its drive has it at the film's
// clock while that stands): its motion machine's slot written when it strayed. Its heading is read through
// any tilt (VehicleStrayed); a tilt alone is not put back at rest.
void Hold(Record* record, double now, const Pose& pose) {
  const uintptr_t vehicle = VehicleOf(record->handle);
  if (!vehicle) return;
  float at[3];
  if (!PositionOf(vehicle, at)) return;
  std::string error;
  const uintptr_t slot = stage::MachineSlot(vehicle, true, &error);
  if (!slot || slot % 16 != 0) {
    record->placed = false;
    record->hold_note = "it cannot be held: " + error;
    return;
  }
  float turn[4];
  if (!kinhook::memory::ReadSafe(slot + 16, turn, sizeof(turn))) return;
  const float* wanted = pose.turn;
  float upright[4];
  VehicleTurn(pose.heading, upright);
  // Settling on the ground under its place in the air (VehicleAirborne): left alone until it is lifted.
  if (StillSettling(record, now, pose.position[1])) {
    record->placed = false;
    record->hold_note = "settling on the ground under its place; lifted in a moment";
    return;
  }
  const bool strayed = VehicleStrayed(pose.position, pose.heading, at, turn);
  if (!strayed) record->up = true;
  // Fallen from its place in the air, where it was seen (made in a frozen world, or woken by
  // something): set on the ground under it to settle and lifted again, at most kSettlesMost times;
  // after that its fight goes on. Not before it was seen up there: a put shows a tick or two late.
  if (record->up && strayed && at[1] < pose.position[1] - kVehicleHeight && record->settles < kSettlesMost &&
      !world_time::Get().stopped() && GroundUnder(record, pose.position) &&
      VehicleAirborne(pose.position[1], record->ground)) {
    record->up = false;
    float place[4];
    if (!kinhook::memory::ReadSafe(slot, place, sizeof(place))) return;
    place[0] = pose.position[0];
    place[1] = record->ground + kVehicleRest;
    place[2] = pose.position[2];
    if (!StoreSlot(slot, place, upright)) return;
    ++record->settles;
    ++record->puts;
    ++g_puts;
    record->lift_at = now + kVehicleSettleSeconds;
    record->placed = false;
    record->placed_since = -1;
    record->hold_note = "settling on the ground under its place; lifted in a moment";
    log::Line("vehicles: item %d: fell from its place in the air to %.2f; set on the ground (%.2f) to settle, %u of %u",
              record->item, at[1], record->ground, record->settles, kSettlesMost);
    return;
  }
  // A fight lost near the place: it stands where the game holds it, still.
  const bool gave_way = strayed && record->unsettled >= kVehicleUnsettledPuts &&
                        VehicleWithinGiveWay(pose.position, pose.heading, at, turn);
  const float dx = at[0] - pose.position[0], dz = at[2] - pose.position[2];
  const float along = std::sqrt(dx * dx + dz * dz);
  const std::string note = VehicleHoldNote(strayed, gave_way, record->unsettled, along);
  if (gave_way && note != record->hold_note) {
    log::Line("vehicles: item %d: left %.0f cm off (%.2f, %.2f, %.2f) after %u puts", record->item, along * 100, at[0],
              at[1], at[2], record->unsettled);
  }
  record->hold_note = note;
  record->placed = !strayed || gave_way;
  if (!strayed) {
    // The fight is over only once it stays put (one that falls after each put keeps counting).
    if (record->placed_since < 0) record->placed_since = now;
    record->unsettled = VehicleUnsettledAfter(record->unsettled, false, now - record->placed_since);
    return;
  }
  record->placed_since = -1;
  if (gave_way || now < record->next_put) return;
  if (VehicleStuck(record->unsettled)) {
    // Thrown off again and again (core VehicleStuck): taken away, so that it does not fly about the
    // level, until the film moves it or makes it again. Told once the keeper is done with it: while it is
    // too young to go, Remove waits (and says so, once) and this rule comes back at every pass. One whose
    // removal faulted or found no spawner is given up all the same, and told as such: it may still stand
    // in the level (core VehicleStuckNote).
    const float dy = at[1] - pose.position[1];
    const int off = static_cast<int>(std::lround(std::sqrt(along * along + dy * dy)));
    std::string why;
    const VehicleRemoval how = Remove(record, &why);
    if (VehicleRemovalOver(how)) {
      if (VehicleRemovalClean(how)) {
        log::Line("vehicles: item %d: thrown %d m off (%.2f, %.2f, %.2f) after %u puts; taken away until it is moved",
                  record->item, off, at[0], at[1], at[2], record->unsettled);
      } else {
        log::Line("vehicles: item %d: thrown %d m off (%.2f, %.2f, %.2f) after %u puts; it could not be taken away "
                  "cleanly (%s), given up until it is moved",
                  record->item, off, at[0], at[1], at[2], record->unsettled, why.c_str());
      }
      record->handle = 0;
      record->spawner = 0;
      record->placed = false;
      record->stuck = true;
      record->hold_note.clear();
      record->note = VehicleStuckNote(how, off, why);
    }
    return;
  }
  record->next_put = now + VehiclePutPause(record->unsettled);
  if (record->unsettled == kVehicleUnsettledPuts) {
    log::Line("vehicles: item %d: %u puts without settling at (%.2f, %.2f, %.2f), now (%.2f, %.2f, %.2f); "
              "put back once a second", record->item, record->unsettled, pose.position[0], pose.position[1],
              pose.position[2], at[0], at[1], at[2]);
  }
  ++record->unsettled;
  // Its motion machine works only while the world's clock moves (world_time.h).
  if (world_time::Get().stopped()) world_time::Breathe(400);
  float place[4];
  if (!kinhook::memory::ReadSafe(slot, place, sizeof(place))) return;
  place[0] = pose.position[0];
  place[1] = pose.position[1];
  place[2] = pose.position[2];
  if (!StoreSlot(slot, place, wanted)) return;
  ++record->puts;
  ++g_puts;
}

// The glide: the record's vehicle put at `pose` at once, its motion machine's slot found again for each
// write (the game may move it): the place (its fourth float kept), then the turn, and its track's velocity
// so the game's physics rolls its wheels and tracks. False, with why in write_error, when it could not be.
bool GlideWrite(Record* record, const Pose& pose, const VehicleClock& clock, double now, int64_t now_ns, bool frozen,
                uintptr_t* out_slot = nullptr) {
  const uintptr_t vehicle = VehicleOf(record->handle);
  if (!vehicle) {
    record->write_error = "it is not made";
    return false;
  }
  std::string error;
  const uintptr_t slot = stage::MachineSlot(vehicle, true, &error);
  if (!slot || slot % 16 != 0) {
    record->write_error = "it cannot be held: " + (error.empty() ? std::string("its slot is not aligned") : error);
    return false;
  }
  if (out_slot) *out_slot = slot;
  float place[4];
  if (!kinhook::memory::ReadSafe(slot, place, sizeof(place))) {
    record->write_error = "its slot cannot be read";
    return false;
  }
  for (int i = 0; i < 3; ++i) place[i] = pose.position[i];
  if (clock.exporting && record->track) {
    record->export_position.Begin(clock.epoch, now_ns);
    for (int i = 0; i < 3; ++i) place[i] += record->export_position.offset[i];
  }
  if (!StoreSlot(slot, place, pose.turn)) {
    record->write_error = "its slot cannot be written";
    return false;
  }
  const double frame = record->clock_frame;
  const int track_fps = record->track ? record->track->fps : 0;
  const bool calm_for_blast =
      ShouldCalmVelocityForBlast(frame, record->burst_frame, record->track && record->track->flies);
  double motion_rate = (frozen || calm_for_blast) ? 0.0 : VehicleMotionRate(clock, track_fps, now_ns);
  if (calm_for_blast) {
    ResetScrubMotion(&record->scrub);
  } else if (g_clearing.load() && !clock.exporting) {
    motion_rate = 0;
    ResetScrubMotion(&record->scrub);
    if (record->track && !record->track->flies) record->stop_until = now + 0.12;
  } else if (motion_rate != 0.0 || clock.exporting || frozen) {
    if (motion_rate != 0.0 && record->track && !record->track->flies) {
      motion_rate *= WorldSimLately(now_ns).wheel_factor;
    }
    ResetScrubMotion(&record->scrub);
  } else {
    motion_rate = VehicleScrubRate(&record->scrub, frame, track_fps, now_ns);
  }
  float world_vel[3] = {0, 0, 0}, world_spin[3] = {0, 0, 0};
  float velocity[3] = {0, 0, 0}, spin[3] = {0, 0, 0};
  const bool has_motion = !calm_for_blast && std::fabs(motion_rate) > 1e-4;
  if (record->track && !record->track->flies && has_motion) {
    TrackMotion(*record->track, frame, motion_rate, world_vel, world_spin);
    WorldToVehicleLocal(pose.turn, world_vel, velocity);
    WorldToVehicleLocal(pose.turn, world_spin, spin);
  }
  WriteVelocity(record, vehicle, velocity, spin, has_motion, now);
  if (calm_for_blast && record->stop_until <= 0.0) ZeroVehicleVelocity(record, vehicle);
  const float steer = (record->track && !record->rotors && !record->track->flies)
                          ? TrackSteering(*record->track, frame, record->wheelbase)
                          : 0.0f;
  WriteSteering(record, vehicle, steer);
  ++record->writes;
  ++g_drive_writes;
  record->write_error.clear();
  return true;
}

// How far behind its track a vehicle read back at `at` is, in milliseconds of the wall clock while the
// film's clock runs at `rate` frames a second from `frame`: the moment of the track nearest to where it
// stands, looked for back from `frame` over two seconds of film (the latest of those as near, to a
// millimetre: one standing before its drive is not behind), then between that frame and its neighbours.
float LagBehind(const DriveTrack& track, double frame, double rate, const float at[3]) {
  if (rate <= 0 || track.poses.empty()) return 0;
  auto distance = [at](const float p[3]) {
    const float dx = p[0] - at[0], dy = p[1] - at[1], dz = p[2] - at[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
  };
  double best = frame;
  float nearest = distance(TrackAt(track, frame).position);
  const int top = static_cast<int>(std::floor(frame));
  const int bottom = std::max(0, static_cast<int>(std::floor(frame - 2.0 * std::max(1, track.fps))));
  for (int f = top; f >= bottom; --f) {
    const float d = distance(TrackAt(track, f).position);
    if (d < nearest - 0.001f) {
      nearest = d;
      best = f;
    }
  }
  // Between the frame found and each of its neighbours: the nearest point of the straight line.
  const double whole = std::floor(best);
  for (double from : {whole - 1, whole}) {
    if (from < 0 || from + 1 > frame) continue;
    const VehiclePose a = TrackAt(track, from), b = TrackAt(track, from + 1);
    float ab[3], aa[3];
    float length2 = 0, along = 0;
    for (int i = 0; i < 3; ++i) {
      ab[i] = b.position[i] - a.position[i];
      aa[i] = at[i] - a.position[i];
      length2 += ab[i] * ab[i];
      along += aa[i] * ab[i];
    }
    if (length2 < 1e-8f) continue;
    const double t = std::clamp(static_cast<double>(along / length2), 0.0, 1.0);
    const float d = distance(TrackAt(track, from + t).position);
    if (d < nearest) {
      nearest = d;
      best = from + t;
    }
  }
  return static_cast<float>(std::max(0.0, frame - best) / rate * 1000.0);
}

// What the game has of a vehicle on a drive, read back against the pose it is held at (`pose`, at the
// clock `clock`): where it stands, its motion machine's turn, whether that is the pose (posed_epoch then
// the clock's epoch at least), and while the film plays, how far behind its track it is (every 50 ms).
void Look(Record* record, const Pose& pose, const VehicleClock& clock, int64_t now_ns, uintptr_t known_slot = 0) {
  record->read = false;
  record->posed = false;
  const uintptr_t vehicle = VehicleOf(record->handle);
  if (!vehicle) return;
  float at[3];
  if (!PositionOf(vehicle, at)) return;
  std::string error;
  const uintptr_t slot = known_slot ? known_slot : stage::MachineSlot(vehicle, true, &error);   // as Hold finds it
  float turn[4];
  if (!slot || !kinhook::memory::ReadSafe(slot + 16, turn, sizeof(turn))) return;
  record->read = true;
  for (int i = 0; i < 3; ++i) record->read_at[i] = at[i];
  for (int i = 0; i < 4; ++i) record->read_turn[i] = turn[i];
  record->posed = VehiclePosedWithin(pose.position, pose.turn, at, turn);
  if (clock.exporting && record->track && record->export_position.epoch == clock.epoch && record->lift_at <= 0) {
    if (world_time::Get().stopped()) {
      record->export_position.Defer(now_ns);
    } else {
      record->export_position.Observe(pose.position, at, now_ns, record->track->flies);
    }
  }
  if (record->posed) record->posed_epoch = std::max(record->posed_epoch, clock.epoch);
  const double rate = now_ns - clock.wall_ns <= kClockReachNs ? clock.rate : 0.0;
  if (!record->moving || rate <= 0 || !record->track) {
    if (rate <= 0) record->lag_ms = 0;
    return;
  }
  if (now_ns < record->next_lag_ns) return;
  record->next_lag_ns = now_ns + kLagEveryNs;
  record->lag_ms = LagBehind(*record->track, ClockFrame(clock, now_ns), rate, at);
}

// The level's crew out of a vehicle the film made: their spawners take them away (stage.h). A
// spawner that made a soldier of the film's is left alone, and its crew with it.
void Uncrew(Record* record, double now) {
  if (now < record->next_crew) return;
  record->next_crew = now + kCrewEvery;
  const uintptr_t vehicle = VehicleOf(record->handle);
  if (!vehicle) return;
  uint32_t soldiers = 0;
  std::vector<uintptr_t> spawners = CrewSpawners(vehicle, &soldiers);
  if (spawners.empty()) return;
  std::set<uint64_t> films;
  for (const SpawnerSlot& slot : stage::Spawners()) {
    if (slot.ours > 0) films.insert(slot.id);
  }
  std::vector<uint64_t> ask;
  for (uintptr_t spawner : spawners) {
    if (films.count(spawner)) continue;
    const auto asked = g_crew_asked.find(spawner);
    if (asked != g_crew_asked.end() && now - asked->second < kCrewAskEvery) continue;
    ask.push_back(spawner);
  }
  if (ask.empty()) return;
  if (stage::UnspawnLater(ask)) {
    record->crew += soldiers;
    for (uint64_t spawner : ask) g_crew_asked[static_cast<uintptr_t>(spawner)] = now;
    log::Line("vehicles: item %d: %u soldiers of the level in it, %zu spawners asked to take them away", record->item,
              soldiers, ask.size());
  }
}

double g_followers_held_at = -1.0;

// Followers that took a vehicle of the film's anyway are paused too.
void HoldFollowers(double now, bool force) {
  if (!force && g_followers_held_at >= 0.0 && now - g_followers_held_at < 1.0) return;
  g_followers_held_at = now;
  std::set<uintptr_t> bodies;
  for (const auto& [item, record] : g_records) {
    const uintptr_t vehicle = VehicleOf(record.handle);
    if (vehicle) bodies.insert(Word(vehicle + kBody));
  }
  if (bodies.empty()) return;
  for (uintptr_t follower : LiveFollowers()) {
    const uintptr_t body = FollowedBody(follower);
    if (body && bodies.count(body)) PauseFollower(follower);
  }
}

// A helicopter spin-out touchdown explodes on the ground even though its DriveTrack has flies=true.
bool IsAirborneBurst(const std::shared_ptr<const DriveTrack>& track, int burst_frame) {
  return track && track->flies && !(track->touchdown >= 0 && burst_frame >= track->touchdown);
}

bool Pass(const std::vector<Wish>& wishes, const VehicleClock& clock) {
  const double now = Now();
  const int64_t now_ns = NowNs();
  // The old simulation keeps pulling the aircraft away even while its
  // desired transform is fixed. Let the last seek settle before holding it.
  bool flight_hold = false;
  bool settling = false;
  float flight_scale = 0.0f;
  for (const Wish& w : wishes) {
    const auto it = g_records.find(w.item);
    // Any non-wrecked vehicle still missing its live body (e.g. a ground vehicle respawning after
    // an explosion when returning to frame 0) needs simulation running so spawners update.
    if (!w.wrecked &&
        (it == g_records.end() || (!it->second.failed && !it->second.stuck && (!it->second.handle || it->second.destroyed)))) {
      settling = true;
    }
    if (!w.track || !w.track->flies || w.wrecked) continue;
    if (it == g_records.end() || !it->second.handle || it->second.destroyed || it->second.lift_at > 0) {
      settling = true;
      continue;
    }
    const auto& r = it->second;
    flight_hold = true;
    flight_scale = std::max(flight_scale, FlightSeekScale(r.has_held && r.writes > 0, now_ns - r.held_changed_ns,
                                                         r.flight_seek_until_ns - now_ns));
    if (now_ns < r.flight_seek_until_ns ||
        !HoldFlightFrame(clock, g_editor_clock.load(), w.playing, r.has_held && r.writes > 0,
                         now_ns - r.held_changed_ns) ||
        std::fabs(r.clock_frame - VehiclePathFrame(clock.frame, w.burst_frame)) > 0.01) settling = true;
  }
  flight_hold = flight_hold && !settling;
  std::set<int> wished;
  for (const Wish& wish : wishes) wished.insert(wish.item);
  // Removing one wreck clears the shared effects. Rebuild the paused
  // group together before starting any burst, regardless of item order.
  // Clearing a hidden wreck also clears shared emitters. Rebuild the remaining visible blasts together.
  bool rebuild_blasts = std::any_of(g_records.begin(), g_records.end(), [&](const auto& entry) {
    return entry.second.destroyed && !wished.count(entry.first);
  });
  const auto presented = overlay::PresentCount();
  for (const Wish& wish : wishes) {
    const auto it = g_records.find(wish.item);
    if (it == g_records.end() || !it->second.destroyed) continue;
    auto& r = it->second;
    // A wreck may despawn while its smoke is still visible. Age the
    // effect independently of the vehicle handle, before ordering cues.
    const auto wt = world_time::Get();
    if (!wt.stopped() && !wt.effects_only && r.blast_progress.last > 0) {
      const double dt = r.blast_progress.Step(now, presented, !wish.playing && !clock.exporting);
      const double scale = wt.found && std::isfinite(wt.value) ? std::clamp(static_cast<double>(wt.value), 0.0, 4.0) : 1.0;
      const double ef = std::isfinite(wt.emitter_factor) ? std::clamp(static_cast<double>(wt.emitter_factor), 0.0, 1.0) : 1.0;
      r.blast_age += dt * scale * ef;
    } else {
      r.blast_progress = {now, presented};
    }
    if (!wish.playing && (!wish.wrecked ||
        r.blast_cursor.Follow(wish.wreck_age, r.blast_age, false, wish.hold_live) == ExplosionSeek::ResetAndSeek))
      rebuild_blasts = true;
  }
  // Those the film let go of, or that are to be another kind now, are taken away.
  bool clear_effects = false;
  for (auto it = g_records.begin(); it != g_records.end();) {
    Record& record = it->second;
    bool keep = wished.count(it->first) != 0;
    for (const Wish& wish : wishes) {
      if (wish.item == it->first && (wish.kind != record.kind || wish.take != record.take)) keep = false;
      // A wreck the film wishes whole again goes, and a new vehicle is made where it stood.
      if (wish.item == it->first && record.destroyed && (!wish.wrecked || rebuild_blasts)) keep = false;
    }
    record.wished = keep;
    // A note of taking it away (it waits, it failed) tells of nothing once the film wishes it again (found
    // in review, 2026-12-09: "taken away in a moment" would have stayed, over every note of how it held).
    if (VehicleNoteOutlived(keep, VehicleOf(record.handle) != 0)) record.note.clear();
    if (keep) {
      ++it;
      continue;
    }
    log::Trace("remove f=%.4f id=%d wreck=%d", clock.frame, record.item, record.destroyed);
    const auto removal = Remove(&record);
    log::Trace("remove_end f=%.4f id=%d result=%d", clock.frame, record.item, static_cast<int>(removal));
    if (VehicleRemovalOver(removal)) {
      clear_effects |= record.destroyed;
      if (record.destroyed)
        g_cleanup.Removed(record.burst_frame, IsAirborneBurst(record.track, record.burst_frame), !wished.count(it->first));
      it = g_records.erase(it);
    } else {
      ++it;   // asked again next pass
    }
  }
  // Recheck the target even when the previous pass already removed every
  // wreck. Crossing back over a cue cancels the wait but not the fire.
  if (clock.exporting || (wishes.empty() && !g_film_active.load())) g_cleanup = {};
  // A previous post-cue seek can leave detached effects to drain later.
  // While the ruler crosses that cue, the old wreck is still deliberately
  // held. Running the level fast here would age that exposure and can lose
  // an aircraft on the very first tick of the new flight.
  const bool crossing = std::any_of(wishes.begin(), wishes.end(), [&](const Wish& w) {
    return w.wrecked && w.burst_frame >= 0 && clock.frame < w.burst_frame;
  });
  float cleanup_scale = 0;
  if (!crossing && g_cleanup.BeforeCue(clock.frame)) {
    const auto wt = world_time::Get();
    if (wt.frozen || !wt.found) g_cleanup = {};
    else cleanup_scale = wt.value;
  }
  g_clearing = !crossing && g_cleanup.Follow(clock.frame, Now(), cleanup_scale, presented);
  if (clear_effects) {
    // The emitters are shared. Include wrecks that already despawned and
    // pay the despawn delay only once for the whole rewind.
    // This pass can spend several presents inside the emitter reset. A
    // flight can be lost if the level advances at the ground drain rate
    // before we have reacquired the formation. Start fast only on the
    // next full pass, after the drives have resumed their regular updates.
    if (g_clearing) g_seek_scale = 4.0f;
    world_time::SetTimelineFreeze(false);
    WaitDuringCleanup(std::chrono::milliseconds(80));
    log::Trace("cleanup f=%.4f", clock.frame);
    ClearExplosionEmitters();
    log::Trace("cleanup_end f=%.4f", clock.frame);
    // The interim glides may already be hundreds of milliseconds ahead of
    // this snapshot. Reacquire both clock and wishes before making or posing
    // anything. Never acknowledge this partial pass to a waiting export.
    return false;
  }
  bool made_one = false;
  // Removal and server calls can span several seeks. Recheck the whole
  // request before spawning or bursting, without holding the lock in the game.
  const auto current_request = [&] {
    std::lock_guard<std::mutex> lock(g_mutex);
    return !g_stop && clock.exporting == g_clock.exporting && clock.epoch == g_clock.epoch &&
           (clock.rate != 0 || clock.frame == g_clock.frame) && SameVehicleWishes(wishes, g_wishes);
  };
  bool any_explosion_hold = false;
  bool any_explosion_seeking = false;
  ExplosionPreroll preroll;
  bool group_ready = !rebuild_blasts;
  for (const Wish& wish : wishes) {
    if (!wish.wrecked || wish.playing) continue;
    const auto it = g_records.find(wish.item);
    if (it != g_records.end() && (it->second.stuck || it->second.failed)) continue;
    if (it == g_records.end() || (!it->second.destroyed &&
        (!it->second.handle || !VehicleMayGo(now - it->second.made_at)))) group_ready = false;
    preroll.Include(wish.wreck_age, it == g_records.end() ? 0.0 : it->second.blast_cursor.Elapsed(it->second.blast_age));
  }
  for (const Wish& wish : wishes) {
    Record& record = g_records[wish.item];
    if (record.item == 0) {
      record.item = wish.item;
      record.kind = wish.kind;
      record.take = wish.take;
      record.rotors = KindRotors(wish.kind);
      record.wheelbase = KindWheelbase(wish.kind);
    }
    if (record.kind != wish.kind || record.take != wish.take) continue;   // the old one is still being taken away
    if (record.destroyed && (!wish.wrecked || rebuild_blasts)) continue;   // removal pending
    record.wished = true;   // a record made for this wish is the film's from its first pass
    record.engine = wish.engine;
    record.burst_frame = wish.burst_frame;
    bool moved = record.heading != wish.heading;
    for (int i = 0; i < 3; ++i) {
      moved = moved || record.position[i] != wish.position[i];
      record.position[i] = wish.position[i];
    }
    record.heading = wish.heading;
    // Its drives' track (the same object while its poses are the same, core DriveBakery). A wish whose
    // track alone changed keeps its record as it is: the pose it is held at says what changed (HeldPose).
    // A new track is a move all the same for one given up as stuck: it is made again.
    const bool new_track = record.track != wish.track;
    if (new_track) record.export_position = {};
    // Removing a flight from an airborne aircraft (e.g. F-16): slamming the live flying body straight
    // onto the ground via Hold/StoreSlot triggers violent ground collision and explodes the jet.
    // Unspawn the airborne instance quietly and make a fresh parked one on its mark instead.
    if (record.handle && !record.destroyed &&
        ShouldRespawnOnTrackDrop(record.was_flying, wish.track != nullptr, wish.track && wish.track->flies)) {
      record.respawn_pending = true;
      log::Line("vehicles: item %d: flight removed; respawning cleanly on its mark", record.item);
    }
    record.track = wish.track;
    if (record.handle && !record.destroyed && record.track && record.track->flies) {
      record.was_flying = true;
    }
    if (moved) {
      // A new wish: put at once, and a fight lost at the old place is forgotten.
      record.unsettled = 0;
      record.next_put = 0;
      record.ground = NAN;   // asked again for the new place when it is needed
      record.settles = 0;
      record.up = false;     // to be seen at the new place before a drop from it counts as a fall
    }
    if ((moved || new_track) && record.stuck) {
      record.stuck = false;
      record.note.clear();
      record.next_try = 0;
    }
    if (record.stuck) continue;   // nothing made until the film moves it
    if (record.handle && !VehicleOf(record.handle)) {
      if (record.destroyed) {
        // A wreck the game cleared away: left gone, the film wishes it a wreck (making it again would blow
        // up a new one).
        log::Line("vehicles: item %d: its wreck is gone", record.item);
        record.handle = 0;
        record.hold_note = "its wreck is gone";
      } else {
        // Gone (taken by the level, or destroyed): made again.
        log::Trace("lost id=%d f=%.4f alive_s=%.3f target=%.3f,%.3f,%.3f posed=%d cue=%d",
                   record.item, clock.frame, now - record.made_at, record.held_at[0], record.held_at[1],
                   record.held_at[2], record.posed, record.burst_frame);
        log::Line("vehicles: item %d: its vehicle is gone; made again", record.item);
        record.handle = 0;
      }
    }
    const Pose pose = HeldPose(&record, clock, now_ns);
    if (record.respawn_pending && record.handle) {
      const VehicleRemoval how = Remove(&record);
      if (VehicleRemovalOver(how)) {
        record.handle = 0;
        record.spawner = 0;
        record.respawn_pending = false;
        record.was_flying = false;
        record.placed = false;
        record.has_held = false;
        record.next_try = 0;
        record.note.clear();
        if (!made_one && current_request()) {
          if (world_time::TimelineFrozen()) world_time::SetTimelineFreeze(false);
          made_one = true;
          log::Trace("spawn f=%.4f id=%d", clock.frame, record.item);
          Make(&record, now, pose);
          log::Trace("spawn_end f=%.4f id=%d live=%d", clock.frame, record.item, record.handle != 0);
        }
      } else if (const uintptr_t vehicle = VehicleOf(record.handle); vehicle && record.has_held) {
        // Hold it safely at its last airborne pose while waiting for VehicleMayGo so it never falls.
        std::string ignored;
        if (const uintptr_t slot = stage::MachineSlot(vehicle, true, &ignored); slot && slot % 16 == 0) {
          float place[4] = {record.held_at[0], record.held_at[1], record.held_at[2], 1.0f};
          StoreSlot(slot, place, record.held_turn);
        }
      }
      continue;
    }
    if (!record.handle && !record.destroyed) {
      if (wish.wrecked && !wish.playing && wish.wreck_age >= 0.0) any_explosion_seeking = true;
      record.hold_note.clear();   // nothing held to tell of
      record.read = false;
      record.posed = false;
      // The restored car can take real damage from its own previous fire,
      // even though the keeper reports it as intact. Wait for the world to
      // actually reach the normal-speed finish before placing any intact
      // vehicle, including jets already on their flight path. Only a pending
      // airborne burst can prepare off the ground in parallel.
      const bool airborne_burst = wish.wrecked && IsAirborneBurst(wish.track, wish.burst_frame) &&
                                  clock.frame >= wish.track->moves_from;
      if (g_clearing && !airborne_burst && !g_cleanup.tail.ReadyToRestore(cleanup_scale)) continue;
      if (!made_one && now >= record.next_try && current_request()) {
        if (world_time::TimelineFrozen()) world_time::SetTimelineFreeze(false);
        made_one = true;   // one at a time: each waits on the game's server thread
        log::Trace("spawn f=%.4f id=%d", clock.frame, record.item);
        Make(&record, now, pose);
        log::Trace("spawn_end f=%.4f id=%d live=%d", clock.frame, record.item, record.handle != 0);
      }
      continue;
    }
    if (wish.wrecked && !record.destroyed) {
      if (!wish.playing && wish.wreck_age >= 0.0) any_explosion_seeking = true;
      if (!g_clearing && (wish.playing || (group_ready && preroll.Due(wish.wreck_age))) && VehicleMayGo(now - record.made_at)) {
        if (!current_request()) continue;
        // An Explode cue the film has passed: the game's own Destroy, once, when the game has set the vehicle up.
        // Calm ground-vehicle synthetic velocity to zero first so Havok's Destroy impulse never combines with
        // drive/scrub momentum to pitch heavy trucks (e.g. Marauder) vertically onto their front bumper/engine.
        // From then on it is the game's wreck and is not held.
        const uintptr_t vehicle = VehicleOf(record.handle);
        const bool ground_vehicle = vehicle && !record.rotors && !(record.track && record.track->flies);
        bool calm_ready = true;
        if (ground_vehicle) {
          if (record.velocity_live) {
            ZeroVehicleVelocity(&record, vehicle);
            record.velocity_live = false;
            record.velocity_zeroed_at = now;
            record.stop_until = now + 0.5;
            calm_ready = false;
          } else if (record.velocity_zeroed_at > 0.0 && now - record.velocity_zeroed_at < kBlastCalmWaitSeconds) {
            ZeroVehicleVelocity(&record, vehicle);
            calm_ready = false;
          } else {
            ZeroVehicleVelocity(&record, vehicle);
          }
        }
        std::string error;
        if (!calm_ready) {
          if (!wish.playing) any_explosion_seeking = true;
        } else {
          log::Trace("burst f=%.4f id=%d cue=%d age=%.4f", clock.frame, record.item, wish.burst_frame, wish.wreck_age);
          Unpin(&record);   // the blast is the game's: nothing of the wreck is held at the film's pose
          if (SendVehicleEvent(vehicle, record.handle, kDestroyEvent, &error)) {
            g_level_blasted.store(true, std::memory_order_relaxed);
            g_blast_count.fetch_add(1, std::memory_order_relaxed);
            ReleaseRotorValue(record.rotor_client);
            record.destroyed = true;
            record.blast_age = 0.0;
            record.blast_progress = {Now(), overlay::PresentCount()};
            record.moving = false;
            record.velocity_live = false;
            record.velocity_zeroed_at = 0.0;
            record.stop_until = 0.0;
            record.rpm = 0.0f;
            record.rotor_rpm = 0.0f;
            log::Line("vehicles: item %d: wrecked (an Explode cue; vehicle %p)", record.item,
                      reinterpret_cast<void*>(vehicle));
          } else if (error != record.note) {
            record.note = error;
            log::Line("vehicles: item %d: could not be wrecked: %s", record.item, error.c_str());
          }
        }
      }
    }
    if (record.destroyed) {
      const ExplosionSeek seek = record.blast_cursor.Follow(wish.wreck_age, record.blast_age, wish.playing, wish.hold_live);
      if (seek == ExplosionSeek::Forward) any_explosion_seeking = true;
      if (seek == ExplosionSeek::Hold) any_explosion_hold = true;
      record.placed = record.posed = record.handle != 0;
      record.moving = false;
      if (record.handle) {
        record.hold_note = seek == ExplosionSeek::Hold ? "explosion frozen" : "a wreck";
        Uncrew(&record, now);
      } else {
        record.read = false;
      }
      continue;
    }
    const WorldSim sim = WorldSimLately(now_ns);
    if (record.track) {
      // On a drive it is drawn at the pose it is held at, moving or standing (a wreck is the game's).
      PinDrawn(&record, VehicleOf(record.handle), pose, now);
    }
    if (record.track && record.moving) {
      // On its way along its drive (or scrubbed): put at its pose by the glide every few milliseconds,
      // or by this pass when the glide is off; none of the rules of a vehicle at rest. One settling on
      // the ground under its place in the air waits there first.
      record.placed_since = -1;
      uintptr_t written_slot = 0;
      if (StillSettling(&record, now, pose.position[1])) {
        record.hold_note = "settling on the ground under its place; lifted in a moment";
      } else {
        if (!g_glide) {
          if (sim.frozen && now_ns - record.held_changed_ns < kSettlesAfterNs) world_time::Breathe(400);
          GlideWrite(&record, pose, clock, now, now_ns, sim.frozen, &written_slot);
        }
        record.hold_note = record.write_error;
      }
      Look(&record, pose, clock, now_ns, written_slot);
      record.placed = record.posed;
    } else {
      static constexpr float kZero[3] = {0, 0, 0};
      if (const uintptr_t vehicle = VehicleOf(record.handle)) {
        WriteVelocity(&record, vehicle, kZero, kZero, false, now);
        const float steer = (record.track && !record.rotors && !record.track->flies)
                                ? TrackSteering(*record.track, ClockFrame(clock, now_ns), record.wheelbase)
                                : 0.0f;
        WriteSteering(&record, vehicle, steer);
      }
      Hold(&record, now, pose);
      if (record.track) Look(&record, pose, clock, now_ns);
    }
    const bool rotor_clock = !sim.frozen && VehicleMotionRate(clock, 1, now_ns) > 0.0;
    DriveEngine(&record, VehicleOf(record.handle), now, rotor_clock, sim.scale, clock.exporting);
    Uncrew(&record, now);
  }
  // Never freeze SimulationTime during video export: actors and vehicles need the simulation clock
  // running to pose each exported frame cleanly. If an explosion catches up to its target age early
  // during a slow matte/supersample export frame, hold ONLY EmitterSystem.TimeScale via effects_only.
  const bool export_hold_effects = clock.exporting && any_explosion_hold && !any_explosion_seeking && !g_clearing;
  const bool hold = !clock.exporting && (flight_hold || any_explosion_hold) && !any_explosion_seeking && !g_clearing &&
                    g_editor_clock.load();
  // A lost aircraft can be replaced halfway through a paused blast. The
  // particle clock can stop at its mark, but pinning the simulation as well
  // would leave the replacement on the road until another seek. Only a
  // successful spawn gets this bounded settling window.
  const bool lifting = hold && any_explosion_hold && !clock.exporting && clock.rate == 0 &&
      std::any_of(g_records.begin(), g_records.end(), [now_ns](const auto& entry) {
        const auto& r = entry.second;
        return r.wished && r.handle && r.track && r.track->flies && !r.destroyed && !r.failed && !r.stuck &&
               (r.lift_at > 0 || now_ns < r.lifted_until_ns);
      });
  const bool catching_up = hold && any_explosion_hold && !clock.exporting && clock.rate == 0 &&
      std::any_of(wishes.begin(), wishes.end(), [](const Wish& w) { return w.wrecked && w.settling_walk; });
  const bool recovering = lifting || catching_up;
  const bool preview = !hold && g_editor_clock.load() && !clock.exporting && clock.rate == 0 &&
                       std::none_of(wishes.begin(), wishes.end(), [](const Wish& w) { return w.playing; });
  // Give client interpolation the last half second at ordinary speed. An
  // immediate 4x-to-frozen transition can pin the aircraft at an older pose
  // even when all four server positions are already correct.
  float scale = 0.0f;
  // Use a bounded rate for walk recovery. At normal speed a stale
  // walk could still be 20 cm off when the recovery window closed.
  if (catching_up && !lifting) scale = 4.0f;
  else if (lifting) scale = 1.0f;
  else if (g_clearing) scale = g_cleanup.tail.SeekScale();
  else if (preview && any_explosion_seeking) scale = group_ready ? preroll.SeekScale() : 1.0f;
  else if (preview && settling) scale = flight_scale;
  g_seek_scale = scale;
  world_time::SetTimelineFreeze(hold && !recovering, recovering || export_hold_effects);
  // Whoever is on no drive any more, wrecked, stuck or gone, is drawn as the game has it again: the
  // pins that stay are those the glide keeps up between two passes (GlideRound), so that none is let
  // go and taken again within a tick of the game's.
  std::vector<uint32_t> pinned;
  for (auto& [item, record] : g_records) {
    const bool on_a_drive = record.track && record.wished && !record.stuck && !record.destroyed && VehicleOf(record.handle) != 0;
    if (!on_a_drive) {
      Unpin(&record);
    } else if (record.pin_handle != PinTable::kNoHandle) {
      pinned.push_back(record.pin_handle);
    }
  }
  drawn_pins::Keep(pinned);
  HoldFollowers(now, made_one);
  const bool any_made = std::any_of(g_records.begin(), g_records.end(), [](const auto& r) { return r.second.handle != 0; });
  if (!any_made && !g_held_followers.empty() && wishes.empty()) ResumeFollowers();
  std::vector<Held> shown;
  for (const auto& [item, record] : g_records) {
    Held held;
    held.item = item;
    held.kind = record.kind;
    held.handle = record.handle;
    held.vehicle = VehicleOf(record.handle);
    held.spawner = record.spawner;
    if (!held.vehicle || !PositionOf(held.vehicle, held.position)) {
      for (int i = 0; i < 3; ++i) held.position[i] = record.position[i];
    }
    held.heading = record.track && record.has_held ? record.held_heading : record.heading;
    held.placed = record.placed;
    held.puts = record.puts;
    held.crew = record.crew;
    held.failed = record.failed;
    held.stuck = record.stuck;
    held.moving = record.track && record.moving;
    held.wrecked = record.destroyed;
    held.rotors = record.rotors;
    held.engine = record.engine;
    held.rpm = record.rotor_rpm;
    held.lag_ms = record.lag_ms;
    held.note = record.note.empty() ? record.hold_note : record.note;
    log::Trace("vehicle f=%.4f id=%d track=%.4f pos=%.3f,%.3f,%.3f live=%d placed=%d failed=%d stuck=%d wreck=%d age=%.4f lag_ms=%.2f note=%s",
               clock.frame, held.item, record.clock_frame, held.position[0], held.position[1], held.position[2],
               held.vehicle != 0, held.placed, held.failed, held.stuck, held.wrecked, record.blast_age, held.lag_ms, held.note.c_str());
    shown.push_back(held);
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  g_shown = std::move(shown);
  g_busy = !g_records.empty() || !g_held_followers.empty();
  g_explosion_seeking = any_explosion_seeking || g_clearing.load();
  g_flight_settling = preview && settling;
  return true;
}

// A frozen world as the glide last read it (every 50 ms), and when it last took a breath for it.
int64_t g_frozen_read_ns = 0;
bool g_frozen = false;
int64_t g_breathed_ns = 0;

// The glide's round, every few milliseconds while a vehicle moves along its drive: each one Moving put at
// its pose at the film's clock now (with the glide on), and every vehicle on a drive read back. A frozen
// world breathes meanwhile, since a motion machine works only while the world's clock moves (world_time.h).
// True while any is Moving.
bool GlideRound(const VehicleClock& clock, bool* spinning, const std::vector<Wish>* during_cleanup = nullptr) {
  const double now = Now();
  const int64_t now_ns = NowNs();
  const bool glide = g_glide;
  bool any = false;
  *spinning = false;
  for (auto& [item, record] : g_records) {
    if (during_cleanup && (!record.wished || record.destroyed || !record.track ||
        std::none_of(during_cleanup->begin(), during_cleanup->end(), [&](const Wish& w) {
          return w.item == item && w.kind == record.kind && w.take == record.take &&
                 w.track == record.track && !w.wrecked;
        }))) continue;
    const uintptr_t vehicle = VehicleOf(record.handle);
    if (!vehicle) ReleaseRotorValue(record.rotor_client);
    if (record.respawn_pending && record.wished && !record.destroyed) {
      if (vehicle && record.has_held) {
        any = true;
        std::string ignored;
        if (const uintptr_t slot = stage::MachineSlot(vehicle, true, &ignored); slot && slot % 16 == 0) {
          float place[4] = {record.held_at[0], record.held_at[1], record.held_at[2], 1.0f};
          StoreSlot(slot, place, record.held_turn);
        }
      }
      continue;
    }
    if (vehicle && record.wished && record.rotors && !record.destroyed && (record.engine || record.rpm > 0.0f)) {
      // While flying or spinning, keep the rotor input up to date between the slower keeper passes.
      const WorldSim sim = WorldSimLately(now_ns);
      const bool rotor_clock = !sim.frozen && VehicleMotionRate(clock, 1, now_ns) > 0.0;
      DriveEngine(&record, vehicle, now, rotor_clock, sim.scale, clock.exporting);
      *spinning = *spinning || rotor_clock;
    }
    if (!record.track || !record.wished || record.stuck || record.destroyed || !vehicle) {
      record.last_glide_ns = 0;
      continue;
    }
    const Pose pose = HeldPose(&record, clock, now_ns);
    PinDrawn(&record, vehicle, pose, now);
    uintptr_t written_slot = 0;
    if (record.moving && !StillSettling(&record, now, pose.position[1])) {
      any = true;
      if (glide) {
        if (record.last_glide_ns && now_ns - record.last_glide_ns > kStallNs) ++record.stalls;
        record.last_glide_ns = now_ns;
        if (now_ns - g_frozen_read_ns >= kLagEveryNs) {
          g_frozen = world_time::Get().stopped();
          g_frozen_read_ns = now_ns;
        }
        if (g_frozen && now_ns - record.held_changed_ns < kSettlesAfterNs && now_ns - g_breathed_ns >= kBreathEveryNs) {
          world_time::Breathe(400);
          g_breathed_ns = now_ns;
        }
        GlideWrite(&record, pose, clock, now, now_ns, g_frozen, &written_slot);
      }
    } else {
      record.last_glide_ns = 0;
      if (record.velocity_live || record.stop_until > 0.0) {
        static constexpr float kZero[3] = {0, 0, 0};
        WriteVelocity(&record, vehicle, kZero, kZero, false, now);
      }
    }
    // The regular keeper pass already reads back every vehicle. Between
    // passes give flight placement priority over redundant telemetry.
    if (clock.exporting || clock.epoch > record.posed_epoch || now_ns >= record.next_look_ns) {
      Look(&record, pose, clock, now_ns, written_slot);
      record.next_look_ns = now_ns + 25'000'000;
    }
  }
  if (any && glide) ++g_glides;
  return any;
}

// How each vehicle on a drive is held now, for GetDrives and WaitPosed.
std::vector<Mover> MoversNow() {
  std::vector<Mover> movers;
  for (const auto& [item, record] : g_records) {
    if (!record.track || !record.wished) continue;
    Mover mover;
    mover.item = item;
    mover.made = VehicleOf(record.handle) != 0;
    mover.moving = record.moving;
    mover.lifting = mover.made && record.lift_at > 0;
    mover.writes = record.writes;
    mover.stalls = record.stalls;
    mover.lag_ms = record.lag_ms;
    mover.clock_frame = record.clock_frame;
    mover.posed_epoch = record.posed_epoch;
    mover.posed = record.posed;
    mover.waited = !record.stuck && !record.failed && !record.destroyed;
    for (int i = 0; i < 3; ++i) mover.wanted[i] = record.held_at[i];
    for (int i = 0; i < 4; ++i) mover.wanted_turn[i] = record.held_turn[i];
    if (record.read) {
      for (int i = 0; i < 3; ++i) mover.at[i] = record.read_at[i];
      for (int i = 0; i < 4; ++i) mover.turn[i] = record.read_turn[i];
    }
    mover.error = !record.write_error.empty() ? record.write_error
                                              : (!record.note.empty() ? record.note : record.hold_note);
    movers.push_back(std::move(mover));
  }
  return movers;
}

// Despawn and particle drains require elapsed time. Keep the other drives
// responsive on this same worker without nesting Pass, spawning or acknowledging
// a partially processed set of wishes. Never hold the editor lock during a glide.
void WaitDuringCleanup(std::chrono::milliseconds duration) {
  const auto until = Clock::now() + duration;
  std::unique_lock<std::mutex> lock(g_mutex);
  while (!g_stop && Clock::now() < until) {
    if (g_wishes.empty() || !g_glide) {
      g_wake.wait_until(lock, until);
      continue;
    }
    const auto clock = g_clock;
    const auto live = g_wishes;
    lock.unlock();
    bool spinning = false;
    GlideRound(clock, &spinning, &live);
    auto movers = MoversNow();
    lock.lock();
    // Do not replace the export's set of awaited movers halfway through a pass.
    if (!g_clock.exporting && !clock.exporting && g_clock.epoch == clock.epoch)
      g_movers = std::move(movers);
    g_wake.wait_until(lock, std::min(until, Clock::now() + kGlideEvery));
  }
}

void KeeperThread() {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  bool raised = false;
  bool spinning = false;
  int64_t last_pass_ns = 0;
  std::unique_lock<std::mutex> lock(g_mutex);
  uint64_t seen = ~0ull;
  while (!g_stop) {
    // Every few milliseconds while a vehicle moves along its drive (the glide); twenty looks a second
    // while anything is made or asked (the level or physics may move a vehicle); else only when wishes
    // come or the film's clock jumps.
    const auto woken = [&] { return g_stop || g_serial != seen || g_kicked; };
    if ((g_gliding && g_glide) || spinning) {
      g_wake.wait_for(lock, kGlideEvery, woken);
    } else if (g_explosion_seeking) {
      g_wake.wait_for(lock, std::chrono::milliseconds(10), woken);
    } else if (g_busy || !g_wishes.empty()) {
      g_wake.wait_for(lock, std::chrono::milliseconds(50), woken);
    } else {
      g_wake.wait(lock, woken);
    }
    if (g_stop) break;
    if (g_level_reset.exchange(false)) {
      lock.unlock();
      for (auto& [_, record] : g_records) ReleaseRotorValue(record.rotor_client);
      drawn_pins::Keep({});
      g_records.clear();
      g_held_followers.clear();
      g_crew_asked.clear();
      g_cleanup = {};
      g_followers_held_at = -1.0;
      g_clearing.store(false);
      g_explosion_seeking.store(false);
      g_flight_settling.store(false);
      g_seek_scale = 0.0f;
      lock.lock();
      g_shown.clear();
      g_movers.clear();
      g_busy = false;
      g_gliding = false;
      g_done.notify_all();
      continue;
    }
    const bool do_clear_emitters = g_clear_emitters.exchange(false);
    const bool kicked = g_kicked;
    g_kicked = false;
    const uint64_t serial = g_serial;
    const int64_t pass_every =
        g_explosion_seeking ? 10'000'000 : (g_flight_settling ? 15'000'000 : kPassEveryNs);
    const bool pass_due = serial != seen || (kicked && g_clock.rate == 0) || NowNs() - last_pass_ns >= pass_every;
    std::vector<Wish> wishes;
    if (pass_due) wishes = g_wishes;
    const VehicleClock pass_clock = g_clock;
    lock.unlock();
    EnsureRotorOverrides();
    if (do_clear_emitters) ClearExplosionEmitters();
    if (pass_due) {
      log::Trace("pass f=%.4f rate=%.3f serial=%llu count=%zu", pass_clock.frame, pass_clock.rate, serial, wishes.size());
      const bool complete = Pass(wishes, pass_clock);
      log::Trace("pass_end serial=%llu complete=%d clear=%d seeking=%d", serial, complete, g_clearing.load(), g_explosion_seeking.load());
      if (!complete) {
        lock.lock();
        seen = ~0ull;
        continue;
      }
      last_pass_ns = NowNs();
    }
    // The clock as it is now: a pass that made a vehicle may have taken a while.
    lock.lock();
    const VehicleClock clock = g_clock;
    if (serial != g_serial && (clock.rate == 0 || clock.rate != pass_clock.rate)) {
      seen = serial;
      continue;
    }
    lock.unlock();
    const bool moving = GlideRound(clock, &spinning);
    std::vector<Mover> movers = MoversNow();
    const bool frequent = (moving && g_glide) || spinning;
    if (frequent && !raised) {
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);   // a glide late by a slice shows
      raised = true;
    } else if (!frequent && raised) {
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
      raised = false;
    }
    lock.lock();
    if (pass_due) {
      seen = serial;
      g_kept = serial;
    }
    g_gliding = moving;
    g_movers = std::move(movers);
    g_done.notify_all();
  }
}

void StartLocked() {
  if (g_running || !g_supported) return;
  g_stop = false;
  g_running = true;
  g_thread = std::thread(KeeperThread);
}

}  // namespace

void Init(bool supported_build) {
  g_supported = supported_build;
  if (supported_build) InstallRotorOverrides();
}

namespace {

// Read once it gives something; before that at most every two seconds (the menu has no catalog).
void ReadKindsLocked() {
  const double now = Now();
  if (g_kinds.empty() && now - g_kinds_read_at >= 2.0) {
    g_kinds = ReadCatalog();
    g_kinds_read_at = now;
    if (!g_kinds.empty()) log::Line("vehicles: %zu kinds in the game's catalog", g_kinds.size());
  }
}

}  // namespace

std::vector<VehicleKind> Kinds() {
  if (!g_supported) return {};
  std::lock_guard<std::mutex> lock(g_kinds_mutex);
  ReadKindsLocked();
  return g_kinds;
}

uint32_t KindOf(const std::string& path) {
  if (!g_supported || path.empty()) return 0;
  std::lock_guard<std::mutex> lock(g_kinds_mutex);
  ReadKindsLocked();
  for (const VehicleKind& kind : g_kinds) {
    if (kind.path == path) return kind.id;
  }
  return 0;
}

static void AnchorClock(double frame, double rate) {
  const int64_t now = NowNs();
  // A jump (a scrub, a frame stepped) or a new rate is held at once; a clock that goes on as it went is
  // read by the keeper's thread on its own.
  const bool jumped = std::fabs(frame - ClockFrame(g_clock, now)) > 0.5 || rate != g_clock.rate;
  g_clock.frame = frame;
  g_clock.rate = rate;
  g_clock.exporting = false;
  g_clock.wall_ns = now;
  if (g_running && (jumped || (g_gliding && rate > 0))) {
    g_kicked = true;
    g_wake.notify_all();
  }
}

float SeekScale() {
  const float scale = g_seek_scale.load();
  // The worker publishes the end of a drain before calculating the next
  // rate. Do not carry its fast clock into the following burst or flight.
  return scale > 4.0f && !g_clearing.load() ? 0.0f : scale;
}
bool ClearingEffects() { return g_clearing.load(); }
bool SeekingExplosion() {
  std::lock_guard<std::mutex> lock(g_mutex);
  // A cleanup pass can yield before it publishes the new group's status.
  // Keep the preview protected until a full pass acknowledges this request.
  return g_kept < g_blast_request || g_explosion_seeking.load();
}

uint64_t Keep(std::vector<Wish> wishes, double frame, double rate, bool editor) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_supported) return g_serial;
  g_film_active.store(frame >= 0);
  g_editor_clock.store(editor);
  if (frame >= 0) AnchorClock(frame, rate);
  if (SameVehicleWishes(wishes, g_wishes) && g_running) {
    // A rolling blast ages continuously. Keep its latest position for the
    // next pass without waking the full spawn/removal pass every film tick.
    for (size_t i = 0; i < wishes.size(); ++i) g_wishes[i].wreck_age = wishes[i].wreck_age;
    return g_serial;
  }
  if (wishes.empty() && g_wishes.empty() && !g_busy && !g_running) return g_serial;
  ++g_serial;
  const auto has_blast = [](const Wish& w) { return w.wrecked; };
  if (std::any_of(wishes.begin(), wishes.end(), has_blast) ||
      std::any_of(g_wishes.begin(), g_wishes.end(), has_blast)) g_blast_request = g_serial;
  g_wishes = std::move(wishes);
  StartLocked();
  g_wake.notify_all();
  return g_serial;
}

bool WaitKept(uint64_t serial, int ms) {
  std::unique_lock<std::mutex> lock(g_mutex);
  if (!g_running) return true;
  return g_done.wait_for(lock, std::chrono::milliseconds(std::max(0, ms)), [&] { return g_kept >= serial || g_stop; });
}

bool GiveBackAll(int ms) {
  const uint64_t serial = Keep({});
  const auto until = Clock::now() + std::chrono::milliseconds(std::max(0, ms));
  std::unique_lock<std::mutex> lock(g_mutex);
  if (!g_running) return true;
  while (true) {
    if (g_kept >= serial && !g_busy) return true;
    if (g_done.wait_until(lock, until) == std::cv_status::timeout) return g_kept >= serial && !g_busy;
  }
}

bool ResetStage(int ms) {
  world_time::SetTimelineFreeze(false);
  world_time::SetPassFreeze(false);
  const bool gave = GiveBackAll(ms);
  g_clear_emitters.store(true);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_kicked = true;
    g_wake.notify_all();
  }
  return gave;
}

void OnLevelChanged() {
  g_level_blasted.store(false, std::memory_order_relaxed);
  g_blast_count.store(0, std::memory_order_relaxed);
  g_level_reset.store(true);
  std::lock_guard<std::mutex> lock(g_mutex);
  g_wishes.clear();
  g_kicked = true;
  g_wake.notify_all();
}

bool LevelBlasted() { return g_level_blasted.load(std::memory_order_relaxed); }
uint64_t BlastCount() { return g_blast_count.load(std::memory_order_relaxed); }

State Get() {
  State state;
  state.supported = g_supported;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    state.running = g_running;
    state.serial = g_serial;
    state.kept = g_kept;
    state.held = g_shown;
  }
  state.made = g_made;
  state.removed = g_removed;
  state.waits = g_waits;
  state.remove_thread = g_remove_thread;
  state.remove_from = g_remove_from;
  state.remove_to = g_remove_to;
  state.puts = g_puts;
  state.paused = g_paused;
  state.resumed = g_resumed;
  state.quiet = g_quiet;
  state.quiet_makes = g_quiet_makes;
  state.last_cut = g_last_cut;
  state.spawners = LiveSpawners().size();
  state.followers = LiveFollowers().size();
  {
    std::lock_guard<std::mutex> lock(g_kinds_mutex);
    state.kinds = g_kinds.size();
  }
  {
    std::lock_guard<std::mutex> lock(g_error_mutex);
    state.error = g_error;
  }
  return state;
}

bool HeldOf(int item, Held* out) {
  std::lock_guard<std::mutex> lock(g_mutex);
  for (const Held& held : g_shown) {
    if (held.item != item) continue;
    *out = held;
    return true;
  }
  return false;
}

std::vector<Held> SnapshotHeld() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_shown;
}

std::vector<Follower> Followers() {
  std::vector<Held> shown;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    shown = g_shown;
  }
  std::vector<Follower> out;
  for (uintptr_t address : LiveFollowers()) {
    Follower one;
    one.address = address;
    one.state = Dword(address + kFollowerState);
    one.body = FollowedBody(address);
    for (const Held& held : shown) {
      if (held.vehicle && one.body && Word(held.vehicle + kBody) == one.body) one.item = held.item;
    }
    out.push_back(one);
  }
  return out;
}

bool TellFollower(uintptr_t follower, const std::string& what, std::string* error) {
  if (!stage::IsSplineFollower(follower)) {
    *error = "no spline follower there";
    return false;
  }
  uint32_t event = 0;
  if (what == "pause") event = kPauseFollow;
  if (what == "resume") event = kResumeFollow;
  if (what == "start") event = kStartFollow;
  if (what == "stop") event = kStopFollow;
  if (!event) {
    *error = "say pause, resume, start or stop";
    return false;
  }
  return Send(follower, event, error);
}

bool TellVehicle(int item, const std::string& what, uint32_t* sent, std::string* error) {
  static const std::pair<const char*, uint32_t> kNamed[] = {
      {"destroy", 0xEFA23F67}, {"selfdestruct", 0x2804E62F}, {"enable", 0x8BA423E4}, {"disable", 0xF90216B1}};
  uint32_t event = 0;
  for (const auto& [name, hash] : kNamed) {
    if (what == name) event = hash;
  }
  if (!event && what.size() > 2 && what[0] == '0' && (what[1] == 'x' || what[1] == 'X')) {
    event = static_cast<uint32_t>(std::strtoul(what.c_str() + 2, nullptr, 16));
  }
  if (!event) {
    *error = "say destroy, selfdestruct, enable, disable or an event's hash (0x...)";
    return false;
  }
  Held held;
  if (!HeldOf(item, &held) || !held.vehicle || !held.handle) {
    *error = "the keeper holds no vehicle of that item";
    return false;
  }
  if (!SendVehicleEvent(held.vehicle, held.handle, event, error)) return false;
  if (event == kDestroyEvent) {
    g_level_blasted.store(true, std::memory_order_relaxed);
    g_blast_count.fetch_add(1, std::memory_order_relaxed);
  }
  *sent = event;
  log::Line("vehicles: item %d sent event 0x%08X (vehicle %p)", item, event, reinterpret_cast<void*>(held.vehicle));
  return true;
}

void SetClock(double frame, double rate) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_film_active.store(false);
  g_editor_clock.store(false);
  g_seek_scale = 0;
  AnchorClock(frame, rate);
}

uint64_t SetClockFrame(double frame, bool exporting) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_clock.frame = frame;
  g_clock.rate = 0;
  g_clock.exporting = exporting;
  g_clock.wall_ns = NowNs();
  ++g_clock.epoch;
  g_epoch_serial = g_serial;
  g_kicked = true;
  g_wake.notify_all();
  return g_clock.epoch;
}

bool WaitPosed(uint64_t epoch, int ms) {
  std::unique_lock<std::mutex> lock(g_mutex);
  if (!g_running) return true;
  return g_done.wait_for(lock, std::chrono::milliseconds(std::max(0, ms)), [&] {
    if (g_stop) return true;
    if (g_kept < g_epoch_serial) return false;   // the wishes of that moment not acted on yet
    for (const Mover& mover : g_movers) {
      if (mover.waited && mover.posed_epoch < epoch) return false;
    }
    return true;
  });
}

void SetGlide(bool on) {
  g_glide = on;
  log::Line("vehicles: the glide of vehicles on a drive %s", on ? "on" : "off (the keeper's passes put them)");
  std::lock_guard<std::mutex> lock(g_mutex);
  g_kicked = true;
  g_wake.notify_all();
}

DriveState GetDrives() {
  DriveState state;
  state.supported = g_supported;
  state.glide = g_glide;
  state.glides = g_glides;
  state.writes = g_drive_writes;
  std::lock_guard<std::mutex> lock(g_mutex);
  state.clock_frame = g_clock.frame;
  state.clock_rate = g_clock.rate;
  state.epoch = g_clock.epoch;
  state.movers = g_movers;
  return state;
}

void SetQuiet(bool on) {
  g_quiet = on;
  log::Line("vehicles: quiet make %s", on ? "on" : "off");
}

std::string CutNames(uint32_t cut) {
  static const std::pair<uint32_t, const char*> kNames[] = {
      {kCutPushIds, "pushed ids"},       {kCutPushValue, "pushed value"}, {kCutActivity, "AI activity"},
      {kCutActivityTaker, "entry taker"}, {kCutActivityRef, "entry"},      {kCutList, "spawner's list"},
      {kCutClientId, "client id"},       {kListUntouched, "list left to the game"}};
  std::string out;
  for (const auto& [bit, name] : kNames) {
    if (!(cut & bit)) continue;
    if (!out.empty()) out += ", ";
    out += name;
  }
  return out.empty() ? "nothing" : out;
}

bool Shutdown() {
  world_time::SetTimelineFreeze(false);
  drawn_pins::Keep({});
  if (!GiveBackAll(6000)) log::Line("vehicles: not every vehicle could be taken away before unloading");
  std::thread thread;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_stop = true;
    thread = std::move(g_thread);
    g_wake.notify_all();
  }
  if (thread.joinable()) thread.join();
  for (auto& [_, record] : g_records) ReleaseRotorValue(record.rotor_client);
  g_rotor_shutting_down.store(true, std::memory_order_release);
  bool copy_clean = true, blend_clean = true;
  {
    std::lock_guard<std::mutex> hook_lock(g_rotor_hook_mutex);
    if (g_rotor_copy_ok.exchange(false, std::memory_order_acq_rel)) copy_clean = static_cast<bool>(g_rotor_copy.Remove(100));
    if (g_rotor_blend_ok.exchange(false, std::memory_order_acq_rel)) blend_clean = static_cast<bool>(g_rotor_blend.Remove(100));
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  g_running = false;
  g_records.clear();
  g_held_followers.clear();
  g_crew_asked.clear();
  g_wishes.clear();
  g_shown.clear();
  g_busy = false;
  g_movers.clear();
  g_gliding = false;
  g_kicked = false;
  return copy_clean && blend_clean;
}

}  // namespace bf6d::vehicles
