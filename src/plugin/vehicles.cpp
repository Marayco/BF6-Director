#include "plugin/vehicles.h"

#include <windows.h>
#include <intrin.h>
#include <xmmintrin.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

#include "plugin/ground.h"
#include "plugin/log.h"
#include "plugin/stage.h"
#include "plugin/vtable_probe.h"
#include "plugin/world_time.h"
#include "xhook/core/memory.hpp"

namespace bf6d::vehicles {
namespace {

// Campaign build 1.0.387.51411 (no ASLR). Measured live 2026-12-09 (vehicles.h).
constexpr uintptr_t kCatalog = 0x149FDED30;          // [it]: the game's vehicle customizations
constexpr uintptr_t kSpawnerTable = 0x148610108;     // ServerBFVehicleSpawnEntity
constexpr uintptr_t kVehicleTable = 0x1485D32B8;     // a server vehicle
constexpr uintptr_t kFollowerTable = 0x1486237F8;    // the level's spline follower
constexpr uintptr_t kServerSoldier = 0x148643910;    // ServerSPAICharacterEntity
constexpr uintptr_t kSpawn = 0x14126EF80;            // (spawner)
constexpr uintptr_t kUnspawn = 0x14126F610;          // (spawner)
constexpr uintptr_t kFollowerOnEvent = 0x1411FDD10;  // the follower's table slot 5
constexpr uintptr_t kEntityEvent = 0x148588E40;      // a plain entity event: {table, u32 id, u32 0}
constexpr uint32_t kPauseFollow = 0x8C15382B;        // djb2-xor of "PauseSplineFollow"
constexpr uint32_t kResumeFollow = 0x26B4CEE0;       // and "ResumeSplineFollow"
constexpr uint32_t kStartFollow = 0x005B84F9;        // "StartSplineFollow": its updates on, in any state
constexpr uint32_t kStopFollow = 0x01FF85A1;         // "StopSplineFollow": its updates off, in any state

// A vehicle spawner.
constexpr uintptr_t kPlace = 0xF0;       // 64 bytes: left, up, forward, position
constexpr uintptr_t kHandle = 0x130;     // its vehicle: [[it]] - 8
constexpr uintptr_t kLiving = 0x138;
constexpr uintptr_t kKey = 0x15C;        // u32: the customization it makes
constexpr uintptr_t kOwnPlace = 0x16A;   // u8: 1 while the place above is used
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
constexpr uintptr_t kFollowerState = 0x130;   // core/vehicle_kinds.h kFollower*: 1 jumping, 2 running, 3 paused

constexpr double kTryAgainSeconds = 2.0;      // after a call that did not run
constexpr double kFailedSeconds = 20.0;       // after one that ran and made nothing
constexpr double kCrewEvery = 0.5;            // seats looked at this often
constexpr uint32_t kSettlesMost = 3;          // falls from the air set on the ground again, per place
constexpr double kRescanSeconds = 30.0;       // a level without a vehicle spawner is read again this often
constexpr size_t kMostInCatalog = 4096;

std::atomic<bool> g_supported{false};

bool Plausible(uintptr_t pointer) { return pointer >= 0x10000 && pointer < 0x7FFFFFFF0000ull && (pointer & 7) == 0; }

template <typename T>
bool ReadAt(uintptr_t address, T* out) {
  return address > 0x10000 && xhook::memory::ReadValue(address, out);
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

// --- the catalog ---------------------------------------------------------------------------------

std::mutex g_kinds_mutex;
std::vector<VehicleKind> g_kinds;
double g_kinds_read_at = -1e9;

std::string CString(uintptr_t address) {
  char text[256] = {};
  if (!Plausible(address & ~uintptr_t{7}) || !xhook::memory::ReadSafe(address, text, sizeof(text) - 1)) return {};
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
// Plain data only: a fault in the game's code is caught by the call's guard, which runs no destructors.

struct SpawnerFields {
  uintptr_t handle;
  uint32_t key;
  uint32_t living;
  uint8_t own;
  float place[16];
};

void ReadFields(uintptr_t spawner, SpawnerFields* out) {
  out->handle = *reinterpret_cast<uintptr_t*>(spawner + kHandle);
  out->key = *reinterpret_cast<uint32_t*>(spawner + kKey);
  out->living = *reinterpret_cast<uint32_t*>(spawner + kLiving);
  out->own = *reinterpret_cast<uint8_t*>(spawner + kOwnPlace);
  std::memcpy(out->place, reinterpret_cast<void*>(spawner + kPlace), sizeof(out->place));
}

void WriteFields(uintptr_t spawner, const SpawnerFields& fields) {
  *reinterpret_cast<uintptr_t*>(spawner + kHandle) = fields.handle;
  *reinterpret_cast<uint32_t*>(spawner + kKey) = fields.key;
  *reinterpret_cast<uint32_t*>(spawner + kLiving) = fields.living;
  *reinterpret_cast<uint8_t*>(spawner + kOwnPlace) = fields.own;
  std::memcpy(reinterpret_cast<void*>(spawner + kPlace), fields.place, sizeof(fields.place));
}

using GameCall = uint64_t (*)(uintptr_t, uint64_t, uint64_t, uint64_t);

struct MakeOrder {
  uintptr_t spawner;
  uint32_t key;
  bool quiet;          // the level is not told of it (QuietFields)
  float place[16];
  uintptr_t handle;    // out: the vehicle's handle, kept aside
  uint64_t spawned;    // out: what Spawn returned
  uint32_t cut;        // out: kCut* of what the level would have been told
};

// What a spawner tells the level of the vehicle it made (decompiled 2026-12-09: Spawn 0x14126EF80 and
// its follow-up 0x14126F660). Besides its OnSpawned event and a message of the spawn, the follow-up
//   - empties its list at +0x190 (a vector: begin, end, capacity; refs with a count at +8; the state
//     at +0x1B4) and puts the new vehicle's ref in: the level reads "the spawner's vehicle" from it;
//   - pushes two of its values to whatever the level connected to them (+0x1D0, +0x1D8: skipped while 0);
//   - links the AI activity at +0x1E0 to the vehicle's activity entry (skipped while 0), keeps that
//     entry's object at +0x1F0 (a count at +0x10, flags at +0x14: 0x2000 not counted) and hands that
//     object's +0x18 to the object at +0x1E8 (0x14126FAB0, skipped while 0);
//   - keeps the vehicle's id for the client at +0x250, and the spawn's team, flag and timer at +0x13C,
//     +0x140, +0x154.
// That is how the Prologue's fly-in got hold of the film's vehicles (live 2026-12-09): a crew of three
// boarded and the level's spline follower flew the vehicle off, and an AI still holding the activity
// entry of one taken away crashed the game (0x142F064B6, ServerActivityEntryComponentInterface).
// So a quiet make cuts those links for the call and puts the level's own back after: the level
// keeps the vehicle it had, and never hears of the film's through them.
constexpr uintptr_t kList = 0x190;
constexpr uintptr_t kListState = 0x1B4;
constexpr uintptr_t kPushIds = 0x1D0;
constexpr uintptr_t kPushValue = 0x1D8;
constexpr uintptr_t kActivity = 0x1E0;
constexpr uintptr_t kActivityTaker = 0x1E8;
constexpr uintptr_t kActivityRef = 0x1F0;
constexpr uintptr_t kClientId = 0x250;
constexpr uintptr_t kTeam = 0x13C;
constexpr uintptr_t kFlag = 0x140;
constexpr uintptr_t kTimer = 0x154;
constexpr uintptr_t kReleaseRef = 0x1405109D0;   // (object): its count at +0x10 down, destroyed at 0
constexpr uintptr_t kFreeBlock = 0x140C496D0;    // (block): a ref block at its last ref
constexpr size_t kListMost = 64;                 // the follow-up never fills it past 64
constexpr uint32_t kCutPushIds = 1, kCutPushValue = 2, kCutActivity = 4, kCutActivityRef = 8, kCutList = 16,
                   kCutClientId = 32, kCutActivityTaker = 64, kListUntouched = 128;

struct QuietFields {
  uintptr_t push_ids, push_value, activity, activity_taker, activity_ref;
  uintptr_t list[kListMost];
  size_t list_count;
  bool list_kept;      // false: the list was too long or broken, and was left to the game
  uint32_t list_state;
  uint64_t client_id;
  uint32_t team;
  uint8_t flag;
  uint64_t timer;
};

template <typename T>
T& At(uintptr_t object, uintptr_t offset) {
  return *reinterpret_cast<T*>(object + offset);
}

bool Counted(uintptr_t object) { return object && (At<uint16_t>(object, 0x14) & 0x2000) == 0; }

void LetGoOfBlock(uintptr_t block) {
  if (block && _InterlockedExchangeAdd(reinterpret_cast<volatile long*>(block + 8), -1) == 1) {
    reinterpret_cast<void (*)(uintptr_t)>(kFreeBlock)(block);
  }
}

void Quiet(uintptr_t spawner, QuietFields* level) {
  level->push_ids = At<uintptr_t>(spawner, kPushIds);
  level->push_value = At<uintptr_t>(spawner, kPushValue);
  level->activity = At<uintptr_t>(spawner, kActivity);
  level->activity_taker = At<uintptr_t>(spawner, kActivityTaker);
  level->activity_ref = At<uintptr_t>(spawner, kActivityRef);
  level->list_state = At<uint32_t>(spawner, kListState);
  level->client_id = At<uint64_t>(spawner, kClientId);
  level->team = At<uint32_t>(spawner, kTeam);
  level->flag = At<uint8_t>(spawner, kFlag);
  level->timer = At<uint64_t>(spawner, kTimer);
  // The level's refs are held for the call (the follow-up lets go of each as it empties the list) and
  // put back after.
  const auto* begin = At<uintptr_t*>(spawner, kList);
  const auto* end = At<uintptr_t*>(spawner, kList + 8);
  level->list_count = 0;
  level->list_kept = begin && end >= begin && static_cast<size_t>(end - begin) <= kListMost;
  if (level->list_kept) {
    for (const uintptr_t* at = begin; at < end; ++at) {
      level->list[level->list_count++] = *at;
      if (*at) _InterlockedIncrement(reinterpret_cast<volatile long*>(*at + 8));
    }
  }
  At<uintptr_t>(spawner, kPushIds) = 0;
  At<uintptr_t>(spawner, kPushValue) = 0;
  At<uintptr_t>(spawner, kActivity) = 0;
  At<uintptr_t>(spawner, kActivityTaker) = 0;
  // Held for the call too: the follow-up lets go of the spawner's when it takes the new one's.
  if (Counted(level->activity_ref)) _InterlockedIncrement(reinterpret_cast<volatile long*>(level->activity_ref + 0x10));
}

uint32_t Unquiet(uintptr_t spawner, const QuietFields& level) {
  uint32_t cut = 0;
  if (level.push_ids) cut |= kCutPushIds;
  if (level.push_value) cut |= kCutPushValue;
  if (level.activity) cut |= kCutActivity;
  if (level.activity_taker) cut |= kCutActivityTaker;
  At<uintptr_t>(spawner, kPushIds) = level.push_ids;
  At<uintptr_t>(spawner, kPushValue) = level.push_value;
  At<uintptr_t>(spawner, kActivity) = level.activity;
  At<uintptr_t>(spawner, kActivityTaker) = level.activity_taker;
  // The entry object: the level's back (the ref held above is the spawner's again), the new one let go.
  const uintptr_t taken = At<uintptr_t>(spawner, kActivityRef);
  At<uintptr_t>(spawner, kActivityRef) = level.activity_ref;
  if (taken != level.activity_ref) {
    cut |= kCutActivityRef;
    if (Counted(taken)) reinterpret_cast<void (*)(uintptr_t)>(kReleaseRef)(taken);
  } else if (Counted(taken)) {
    reinterpret_cast<void (*)(uintptr_t)>(kReleaseRef)(taken);   // the one held above
  }
  // The list: the new vehicle's refs let go as the game lets go of them (0x142564870), the level's put
  // back in the same buffer. The follow-up only grows it when it was empty, so the level's always fit.
  if (level.list_kept) {
    auto* begin = At<uintptr_t*>(spawner, kList);
    auto* end = At<uintptr_t*>(spawner, kList + 8);
    auto* capacity = At<uintptr_t*>(spawner, kList + 16);
    if (begin && end >= begin && static_cast<size_t>(end - begin) <= kListMost &&
        static_cast<size_t>(capacity - begin) >= level.list_count) {
      for (uintptr_t* at = begin; at < end; ++at) {
        if (*at) cut |= kCutList;
        LetGoOfBlock(*at);
      }
      for (size_t i = 0; i < level.list_count; ++i) begin[i] = level.list[i];
      At<uintptr_t*>(spawner, kList + 8) = begin + level.list_count;
    } else {
      for (size_t i = 0; i < level.list_count; ++i) LetGoOfBlock(level.list[i]);
      cut |= kListUntouched;
    }
  } else {
    cut |= kListUntouched;
  }
  At<uint32_t>(spawner, kListState) = level.list_state;
  if (At<uint64_t>(spawner, kClientId) != level.client_id) cut |= kCutClientId;
  At<uint64_t>(spawner, kClientId) = level.client_id;
  At<uint32_t>(spawner, kTeam) = level.team;
  At<uint8_t>(spawner, kFlag) = level.flag;
  At<uint64_t>(spawner, kTimer) = level.timer;
  return cut;
}

// Keeps the level's handle, key, living id and place aside, writes ours, runs Spawn, takes the handle
// it left and puts the level's back: one call, so the level never sees the spawner half ours.
uint64_t RunMake(uint64_t order_address, uint64_t, uint64_t, uint64_t) {
  auto* order = reinterpret_cast<MakeOrder*>(order_address);
  const uintptr_t spawner = order->spawner;
  if (*reinterpret_cast<uintptr_t*>(spawner) != kSpawnerTable) return 0;
  SpawnerFields level;
  ReadFields(spawner, &level);
  QuietFields quiet{};
  if (order->quiet) Quiet(spawner, &quiet);
  SpawnerFields ours = level;
  ours.handle = 0;
  ours.key = order->key;
  ours.own = 1;
  std::memcpy(ours.place, order->place, sizeof(ours.place));
  WriteFields(spawner, ours);
  order->spawned = reinterpret_cast<GameCall>(kSpawn)(spawner, 0, 0, 0);
  order->handle = *reinterpret_cast<uintptr_t*>(spawner + kHandle);
  WriteFields(spawner, level);
  if (order->quiet) order->cut = Unquiet(spawner, quiet);
  return 1;
}

struct RemoveOrder {
  uintptr_t spawner;
  uintptr_t handle;
  bool quiet;        // the level is not told of it (Quiet)
  uint64_t result;   // out
  uint32_t cut;      // out: as MakeOrder's
  uint32_t thread;   // out: the game's thread Unspawn ran on
  uint64_t from;     // out: the time stamp counter before Unspawn
  uint64_t to;       // out: and after (to set against the physics guard's gate_tsc)
};

// Ours goes in for the Unspawn, the level's comes back after. Unspawn's follow-up (0x141271850, read
// 2026-12-09) tells the level its vehicle is gone through the same links a spawn does: it empties the
// list, pushes the values, lets go of the entry object, clears the client's id and starts the
// spawner's own respawn timer (+0x154, +0x158). A quiet removal keeps all of that from the level, as
// a quiet make does; the spawner's OnUnspawned event still goes out.
uint64_t RunRemove(uint64_t order_address, uint64_t, uint64_t, uint64_t) {
  auto* order = reinterpret_cast<RemoveOrder*>(order_address);
  const uintptr_t spawner = order->spawner;
  if (*reinterpret_cast<uintptr_t*>(spawner) != kSpawnerTable) return 0;
  SpawnerFields level;
  ReadFields(spawner, &level);
  QuietFields quiet{};
  if (order->quiet) Quiet(spawner, &quiet);
  *reinterpret_cast<uintptr_t*>(spawner + kHandle) = order->handle;
  order->thread = GetCurrentThreadId();
  order->from = __rdtsc();
  order->result = reinterpret_cast<GameCall>(kUnspawn)(spawner, 0, 0, 0);
  order->to = __rdtsc();
  WriteFields(spawner, level);
  if (order->quiet) order->cut = Unquiet(spawner, quiet);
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
  if (*reinterpret_cast<uintptr_t*>(order->entity) != kFollowerTable) return 0;
  using Handler = void (*)(uintptr_t, Event*, uint64_t, uint64_t);
  reinterpret_cast<Handler>(order->handler)(order->entity, &order->event, 0, 0);
  return 1;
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
  return xhook::memory::ReadSafe(vehicle + kPosition, out, sizeof(float) * 3) && std::isfinite(out[0]) &&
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

std::vector<uintptr_t> LiveSpawners() {
  std::vector<uintptr_t> out;
  for (uintptr_t spawner : stage::VehicleSpawners()) {
    if (IsA(spawner, kSpawnerTable)) out.push_back(spawner);
  }
  return out;
}

std::vector<uintptr_t> LiveFollowers() {
  std::vector<uintptr_t> out;
  for (uintptr_t follower : stage::SplineFollowers()) {
    if (IsA(follower, kFollowerTable)) out.push_back(follower);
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

struct Record {
  int item = 0;
  uint32_t kind = 0;
  uint32_t take = 0;   // Wish::take
  float position[3] = {0, 0, 0};
  float heading = 0;
  uintptr_t handle = 0;
  uintptr_t spawner = 0;
  bool quiet = false;       // made without the level hearing of it (MakeOrder::quiet): taken away so too
  double made_at = 0;
  double next_try = 0;
  double next_put = 0;
  double next_crew = 0;
  bool placed = false;
  double placed_since = -1; // when it last came to stand where the film has it; -1 while it is off
  float ground = NAN;       // the ground's height under its place, when known (VehicleAirborne)
  double lift_at = 0;       // made or set on that ground, it is lifted to its place then (0: not settling)
  uint32_t settles = 0;     // times it fell from its place in the air and was set on the ground again
  bool up = false;          // seen at its place in the air since it was last lifted: a fall from there is one
  uint32_t puts = 0;
  uint32_t unsettled = 0;   // puts since it last stood where the film has it (VehiclePutPause)
  bool stuck = false;       // taken away, the level being in its way (VehicleStuck), until the film moves it
  uint32_t crew = 0;
  bool failed = false;
  std::string note;        // of making it or taking it away
  std::string hold_note;   // of how it holds, afresh at each pass (core VehicleHoldNote); shown when `note` is empty
};

std::mutex g_mutex;   // the wishes handed over, and what Get shows
std::condition_variable g_wake;
std::condition_variable g_done;
std::vector<Wish> g_wishes;
uint64_t g_serial = 0;
uint64_t g_kept = 0;
bool g_stop = false;
bool g_busy = false;          // after the last pass: something is made, or a follower is the film's
std::vector<Held> g_shown;
std::thread g_thread;
bool g_running = false;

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
    if (!IsA(follower, kFollowerTable)) {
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

// The ground's height under the record's place, asked of the game once per place (the next frame
// casts it for this thread, ground.h). False while it cannot be known: no frame drawn within 0.3 s,
// or nothing under it.
bool GroundUnder(Record* record) {
  if (std::isfinite(record->ground)) return true;
  const float from[3] = {record->position[0], record->position[1] + 0.5f, record->position[2]};
  const float to[3] = {record->position[0], record->position[1] - 100.0f, record->position[2]};
  float hit[3];
  std::string error;
  if (!ground::CastNextFrame(from, to, hit, 300, &error)) return false;
  record->ground = hit[1];
  return true;
}

// Makes the record's vehicle. Returns after one try, whatever came of it.
void Make(Record* record, double now) {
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
  float made_at[3] = {record->position[0], record->position[1], record->position[2]};
  const bool airborne = GroundUnder(record) && VehicleAirborne(record->position[1], record->ground);
  if (airborne) made_at[1] = record->ground + kVehicleRest;
  VehiclePlace(made_at, record->heading, order.place);
  SpawnerFields before{};
  uintptr_t links[4] = {0, 0, 0, 0};   // the quiet make's plain links, put back too if the call faults
  const bool saved = xhook::memory::ReadSafe(spawner + kHandle, &before.handle, sizeof(before.handle)) &&
                     ReadAt(spawner + kKey, &before.key) && ReadAt(spawner + kLiving, &before.living) &&
                     ReadAt(spawner + kOwnPlace, &before.own) &&
                     xhook::memory::ReadSafe(spawner + kPlace, before.place, sizeof(before.place)) &&
                     xhook::memory::ReadSafe(spawner + kPushIds, links, sizeof(links));
  const uint64_t args[4] = {reinterpret_cast<uint64_t>(&order), 0, 0, 0};
  uint64_t ran = 0;
  std::string error;
  const bool called = stage::CallOnServer(reinterpret_cast<uintptr_t>(&RunMake), args, &ran, &error);
  if (!called) {
    // A call that faulted may have left the spawner half ours: the level's fields go back from here.
    if (saved && error.find("faulted") != std::string::npos) {
      xhook::memory::WriteSafe(spawner + kHandle, &before.handle, sizeof(before.handle));
      xhook::memory::WriteSafe(spawner + kKey, &before.key, sizeof(before.key));
      xhook::memory::WriteSafe(spawner + kLiving, &before.living, sizeof(before.living));
      xhook::memory::WriteSafe(spawner + kOwnPlace, &before.own, sizeof(before.own));
      xhook::memory::WriteSafe(spawner + kPlace, before.place, sizeof(before.place));
      if (order.quiet) xhook::memory::WriteSafe(spawner + kPushIds, links, sizeof(links));
    }
    record->failed = true;
    record->note = "the game did not make it: " + error;
    record->next_try = now + (error.find("faulted") != std::string::npos ? kFailedSeconds * 3 : kTryAgainSeconds);
    SetError(record->note);
    LogOnce("item " + std::to_string(record->item) + ": " + record->note);
    return;
  }
  const uintptr_t vehicle = VehicleOf(order.handle);
  if (!ran || !vehicle) {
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
  record->lift_at = airborne ? now + kVehicleSettleSeconds : 0;
  record->settles = 0;
  record->up = false;
  record->placed_since = -1;
  record->next_put = 0;
  record->next_crew = 0;
  record->note.clear();
  ++g_made;
  if (order.quiet) {
    ++g_quiet_makes;
    g_last_cut = order.cut;
  }
  log::Line("vehicles: item %d made%s: key 0x%08X, vehicle %p at %.2f %.2f %.2f%s%s%s", record->item,
            order.quiet ? " quietly" : "", record->kind, reinterpret_cast<void*>(vehicle), made_at[0], made_at[1],
            made_at[2], airborne ? " (on the ground under its place, to be lifted)" : "",
            order.quiet ? ", kept from the level: " : "", order.quiet ? CutNames(order.cut).c_str() : "");
  // A vehicle made in a frozen world is drawn only once some of the world's time has passed (as a
  // soldier is, stage.h).
  if (world_time::Get().frozen) world_time::Pass(0.12f);
}

bool Remove(Record* record) {
  const uintptr_t vehicle = VehicleOf(record->handle);
  if (!vehicle) return true;   // gone already: nothing to take away
  // Never before the game has set it up (core VehicleMayGo): it stays, and is asked again at a later
  // pass, until it is old enough.
  if (!VehicleMayGo(Now() - record->made_at)) {
    record->note = "taken away in a moment: the game is still setting it up";
    ++g_waits;
    LogOnce("item " + std::to_string(record->item) + ": waits to be taken away until the game has set it up");
    return false;
  }
  uintptr_t spawner = IsA(record->spawner, kSpawnerTable) ? record->spawner : 0;
  if (!spawner) {
    const std::vector<uintptr_t> spawners = LiveSpawners();
    if (!spawners.empty()) spawner = spawners.front();
  }
  if (!spawner) {
    record->note = "no vehicle spawner left to take it away";
    LogOnce("item " + std::to_string(record->item) + ": " + record->note);
    return true;   // it stays in the level; nothing more can be done for it
  }
  // Taken away as it was made: the level hears of it going only if it heard of it coming.
  RemoveOrder order{spawner, record->handle, record->quiet, 0, 0, 0, 0, 0};
  uintptr_t links[4] = {0, 0, 0, 0};   // the quiet links, put back if the call faults
  const bool saved = xhook::memory::ReadSafe(spawner + kPushIds, links, sizeof(links));
  const uint64_t args[4] = {reinterpret_cast<uint64_t>(&order), 0, 0, 0};
  uint64_t ran = 0;
  std::string error;
  if (!stage::CallOnServer(reinterpret_cast<uintptr_t>(&RunRemove), args, &ran, &error) || !ran) {
    if (saved && order.quiet && error.find("faulted") != std::string::npos) {
      xhook::memory::WriteSafe(spawner + kPushIds, links, sizeof(links));
    }
    record->note = "it could not be taken away: " + (error.empty() ? std::string("the spawner left the level") : error);
    SetError(record->note);
    LogOnce("item " + std::to_string(record->item) + ": " + record->note);
    return error.find("faulted") != std::string::npos;   // never asked again after a fault
  }
  ++g_removed;
  g_remove_thread = order.thread;
  g_remove_from = order.from;
  g_remove_to = order.to;
  log::Line("vehicles: item %d taken away%s (vehicle %p, thread %u, tsc %llu-%llu)%s%s", record->item,
            order.quiet ? " quietly" : "", reinterpret_cast<void*>(vehicle), order.thread,
            static_cast<unsigned long long>(order.from), static_cast<unsigned long long>(order.to),
            order.quiet ? ", kept from the level: " : "", order.quiet ? CutNames(order.cut).c_str() : "");
  return true;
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

// The vehicle where the film has it: its motion machine's slot written when it strayed.
void Hold(Record* record, double now) {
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
  if (!xhook::memory::ReadSafe(slot + 16, turn, sizeof(turn))) return;
  float wanted[4];
  VehicleTurn(record->heading, wanted);
  // Settling on the ground under its place in the air (VehicleAirborne): left alone until it is lifted.
  if (record->lift_at > 0) {
    if (now < record->lift_at) {
      record->placed = false;
      record->hold_note = "settling on the ground under its place; lifted in a moment";
      return;
    }
    record->lift_at = 0;
    record->unsettled = 0;
    record->next_put = 0;
    record->up = false;
    log::Line("vehicles: item %d: settled at %.2f, lifted to %.2f", record->item, at[1], record->position[1]);
  }
  const bool strayed = VehicleStrayed(record->position, record->heading, at, turn);
  if (!strayed) record->up = true;
  // Fallen from its place in the air, where it was seen (made in a frozen world, or woken by
  // something): set on the ground under it to settle and lifted again, at most kSettlesMost times;
  // after that its fight goes on. Not before it was seen up there: a put shows a tick or two late.
  if (record->up && strayed && at[1] < record->position[1] - kVehicleHeight && record->settles < kSettlesMost &&
      !world_time::Get().frozen && GroundUnder(record) && VehicleAirborne(record->position[1], record->ground)) {
    record->up = false;
    float place[4];
    if (!xhook::memory::ReadSafe(slot, place, sizeof(place))) return;
    place[0] = record->position[0];
    place[1] = record->ground + kVehicleRest;
    place[2] = record->position[2];
    if (!StoreSlot(slot, place, wanted)) return;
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
                        VehicleWithinGiveWay(record->position, record->heading, at, turn);
  const float dx = at[0] - record->position[0], dz = at[2] - record->position[2];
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
    // level, until the film moves it or makes it again.
    const float dy = at[1] - record->position[1];
    const int off = static_cast<int>(std::lround(std::sqrt(along * along + dy * dy)));
    log::Line("vehicles: item %d: thrown %d m off (%.2f, %.2f, %.2f) after %u puts; taken away until it is moved",
              record->item, off, at[0], at[1], at[2], record->unsettled);
    if (Remove(record)) {
      record->handle = 0;
      record->spawner = 0;
      record->placed = false;
      record->stuck = true;
      record->hold_note.clear();
      record->note = "the game threw it " + std::to_string(off) +
                     " m off its place again and again. Taken away: move it, or Make it again, to try once more";
    }
    return;
  }
  record->next_put = now + VehiclePutPause(record->unsettled);
  if (record->unsettled == kVehicleUnsettledPuts) {
    log::Line("vehicles: item %d: %u puts without settling at (%.2f, %.2f, %.2f), now (%.2f, %.2f, %.2f); "
              "put back once a second", record->item, record->unsettled, record->position[0], record->position[1],
              record->position[2], at[0], at[1], at[2]);
  }
  ++record->unsettled;
  // Its motion machine works only while the world's clock moves (world_time.h).
  if (world_time::Get().frozen) world_time::Breathe(400);
  float place[4];
  if (!xhook::memory::ReadSafe(slot, place, sizeof(place))) return;
  place[0] = record->position[0];
  place[1] = record->position[1];
  place[2] = record->position[2];
  if (!StoreSlot(slot, place, wanted)) return;
  ++record->puts;
  ++g_puts;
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

// Followers that took a vehicle of the film's anyway are paused too.
void HoldFollowers() {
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

void Pass(const std::vector<Wish>& wishes) {
  const double now = Now();
  std::set<int> wished;
  for (const Wish& wish : wishes) wished.insert(wish.item);
  // Those the film let go of, or that are to be another kind now, are taken away.
  for (auto it = g_records.begin(); it != g_records.end();) {
    Record& record = it->second;
    bool keep = wished.count(it->first) != 0;
    for (const Wish& wish : wishes) {
      if (wish.item == it->first && (wish.kind != record.kind || wish.take != record.take)) keep = false;
    }
    if (keep) {
      ++it;
      continue;
    }
    if (Remove(&record)) {
      it = g_records.erase(it);
    } else {
      ++it;   // asked again next pass
    }
  }
  bool made_one = false;
  for (const Wish& wish : wishes) {
    Record& record = g_records[wish.item];
    if (record.item == 0) {
      record.item = wish.item;
      record.kind = wish.kind;
      record.take = wish.take;
    }
    if (record.kind != wish.kind || record.take != wish.take) continue;   // the old one is still being taken away
    bool moved = record.heading != wish.heading;
    for (int i = 0; i < 3; ++i) {
      moved = moved || record.position[i] != wish.position[i];
      record.position[i] = wish.position[i];
    }
    record.heading = wish.heading;
    if (moved) {
      // A new wish: put at once, and a fight lost at the old place is forgotten.
      record.unsettled = 0;
      record.next_put = 0;
      record.ground = NAN;   // asked again for the new place when it is needed
      record.settles = 0;
      record.up = false;     // to be seen at the new place before a drop from it counts as a fall
      if (record.stuck) {
        record.stuck = false;
        record.note.clear();
        record.next_try = 0;
      }
    }
    if (record.stuck) continue;   // nothing made until the film moves it
    if (record.handle && !VehicleOf(record.handle)) {
      // Gone (taken by the level, or destroyed): made again.
      log::Line("vehicles: item %d: its vehicle is gone; made again", record.item);
      record.handle = 0;
    }
    if (!record.handle) {
      record.hold_note.clear();   // nothing held to tell of
      if (!made_one && now >= record.next_try) {
        made_one = true;   // one at a time: each waits on the game's server thread
        Make(&record, now);
      }
      continue;
    }
    Hold(&record, now);
    Uncrew(&record, now);
  }
  HoldFollowers();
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
    held.heading = record.heading;
    held.placed = record.placed;
    held.puts = record.puts;
    held.crew = record.crew;
    held.failed = record.failed;
    held.stuck = record.stuck;
    held.note = record.note.empty() ? record.hold_note : record.note;
    shown.push_back(held);
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  g_shown = std::move(shown);
  g_busy = !g_records.empty() || !g_held_followers.empty();
}

void KeeperThread() {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  std::unique_lock<std::mutex> lock(g_mutex);
  uint64_t seen = ~0ull;
  while (!g_stop) {
    // Twenty looks a second while anything is made or asked (the level or physics may move a vehicle),
    // else only when wishes come.
    if (g_busy || !g_wishes.empty()) {
      g_wake.wait_for(lock, std::chrono::milliseconds(50), [&] { return g_stop || g_serial != seen; });
    } else {
      g_wake.wait(lock, [&] { return g_stop || g_serial != seen; });
    }
    if (g_stop) break;
    const std::vector<Wish> wishes = g_wishes;
    const uint64_t serial = g_serial;
    lock.unlock();
    Pass(wishes);
    lock.lock();
    seen = serial;
    g_kept = serial;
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

void Init(bool supported_build) { g_supported = supported_build; }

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

uint64_t Keep(std::vector<Wish> wishes) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_supported) return g_serial;
  if (SameVehicleWishes(wishes, g_wishes) && g_running) return g_serial;
  if (wishes.empty() && g_wishes.empty() && !g_busy && !g_running) return g_serial;
  g_wishes = std::move(wishes);
  ++g_serial;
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
  if (!IsA(follower, kFollowerTable)) {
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

void Shutdown() {
  if (!GiveBackAll(6000)) log::Line("vehicles: not every vehicle could be taken away before unloading");
  std::thread thread;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_stop = true;
    thread = std::move(g_thread);
    g_wake.notify_all();
  }
  if (thread.joinable()) thread.join();
  std::lock_guard<std::mutex> lock(g_mutex);
  g_running = false;
  g_records.clear();
  g_held_followers.clear();
  g_crew_asked.clear();
  g_wishes.clear();
  g_shown.clear();
  g_busy = false;
}

}  // namespace bf6d::vehicles
