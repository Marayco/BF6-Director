#include "plugin/lights.h"

#include <windows.h>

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

#include "plugin/log.h"
#include "plugin/safe_point.h"
#include "plugin/vtable_probe.h"
#include "kinhook/core/memory.hpp"

namespace bf6d::lights {
namespace {

// Campaign build 1.0.387.51411 (no ASLR: static addresses are run-time ones). Measured live
// 2026-12-09.
constexpr uintptr_t kListHead = 0x78;              // in a ClassInfo: the link of its first instance
constexpr uintptr_t kRoot = 0x14986C4F8;           // [it]+0xB0: the game view
constexpr uintptr_t kGameViewOffset = 0xB0;
constexpr uintptr_t kGameViewTable = 0x1485B6628;
constexpr uint32_t kGameSlot = 28;                 // a slot of the game view's the game calls every frame
constexpr uintptr_t kEventTable = 0x148588E40;     // a plain entity event: {table, u32 id, u32 0}
constexpr size_t kMostInAList = 8192;
constexpr uint32_t kCallTimeoutMs = 1000;

struct Class {
  LightKind kind;
  uintptr_t class_info;
  uintptr_t table;
  uintptr_t handler;   // the table's slot 5: onEvent(entity, event)
  uintptr_t link;      // where an instance keeps its link in its class's list
};
constexpr Class kClasses[] = {
    {LightKind::Lamp, 0x149AC5E80, 0x148896750, 0x1439B41C0, 0x98},     // ClientLightFixtureEntity
    {LightKind::Spot, 0x149AF8100, 0x148A44F80, 0x145C60CA0, 0x40},     // spot light
    {LightKind::Sphere, 0x149AF7FE0, 0x148A45110, 0x145C619B0, 0x40},   // sphere light
    {LightKind::Panel, 0x149AF8340, 0x148A44D38, 0x145C5F270, 0x40},    // rectangle light
    {LightKind::Tube, 0x149AF8220, 0x148A44E80, 0x145C60020, 0x40},     // tube light
};

// A lamp.
constexpr uintptr_t kLampOn = 0x250;          // u8: 1 on
constexpr uintptr_t kLampFade = 0x270;        // its fade; 0 for a lamp that has none
constexpr uintptr_t kLampParts = 0x2C0;       // its components, in place: [+0] the lamp, u8 +9 parts, u8 +10 local transforms
// A light by itself.
constexpr uintptr_t kRawOn = 0x74;            // u8: 1 drawn
constexpr uintptr_t kRawPosition = 0xB0;      // the last row of its world transform (+0x80)
constexpr uintptr_t kRawOwner = 0x10;         // [it] - 0x10: the lamp it belongs to, when it does

// Events, by the djb2-xor of their names.
constexpr uint32_t kTurnOn = 0xBED9C939;
constexpr uint32_t kTurnOff = 0x9A12EF37;
constexpr uint32_t kForceTurnOn = 0xF6429244;
constexpr uint32_t kForceTurnOff = 0xBE94DBAA;
constexpr uint32_t kEnable = 0x8BA423E4;
constexpr uint32_t kDisable = 0xF90216B1;

std::atomic<bool> g_supported{false};

bool Plausible(uintptr_t pointer) { return pointer >= 0x10000 && pointer < 0x7FFFFFFF0000ull && (pointer & 7) == 0; }

template <typename T>
bool ReadAt(uintptr_t address, T* out) {
  return address > 0x10000 && kinhook::memory::ReadValue(address, out);
}

uintptr_t Word(uintptr_t address) {
  uintptr_t value = 0;
  return ReadAt(address, &value) ? value : 0;
}

const Class* ClassOf(LightKind kind) {
  for (const Class& c : kClasses) {
    if (c.kind == kind) return &c;
  }
  return nullptr;
}

// Every instance in one class's list, in its order. The walk stops at anything that does not link
// back, and at the list's head.
template <typename Visit>
void Walk(const Class& c, Visit visit) {
  const uintptr_t head = c.class_info + kListHead;
  uintptr_t back = head;
  uintptr_t link = Word(head);
  for (size_t n = 0; link && link != head && n < kMostInAList; ++n) {
    uintptr_t pair[2] = {};
    if (!Plausible(link) || !kinhook::memory::ReadSafe(link, pair, sizeof(pair))) return;
    if (pair[1] != back) return;   // not this list's link: the list changed under the walk
    visit(link - c.link);
    back = link;
    link = pair[0];
  }
}

bool IsOf(uintptr_t entity, const Class& c) {
  if (!Plausible(entity)) return false;
  const uintptr_t table = Word(entity);
  return table == c.table || (table && vtable_probe::TableOf(entity) == c.table);
}

bool Sane(const float* position) {
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(position[i]) || std::fabs(position[i]) > 1.0e6f) return false;
  }
  return true;
}

// Where a lamp is: the world transform its component collection keeps after its parts and its local
// transforms (every one of 259 lamps of the Prologue, 2026-12-09).
bool LampPosition(uintptr_t lamp, float out[3]) {
  if (Word(lamp + kLampParts) != lamp) return false;
  uint8_t counts[2] = {};
  if (!kinhook::memory::ReadSafe(lamp + kLampParts + 9, counts, sizeof(counts))) return false;
  const uintptr_t matrix = lamp + kLampParts + 0x10 + counts[0] * 0x20u + counts[1] * 0x40u;
  float row[3] = {};
  if (!kinhook::memory::ReadSafe(matrix + 0x30, row, sizeof(row)) || !Sane(row)) return false;
  for (int i = 0; i < 3; ++i) out[i] = row[i];
  return true;
}

// A light by itself that a lamp owns is the lamp's: switched with it, never on its own.
bool OwnedByALamp(uintptr_t light) {
  const uintptr_t owner = Word(light + kRawOwner);
  if (!Plausible(owner)) return false;
  return Word(owner - 0x10) == kClasses[0].table;
}

bool ReadOf(uintptr_t entity, const Class& c, Light* out) {
  if (!IsOf(entity, c)) return false;
  Light light;
  light.entity = entity;
  light.kind = c.kind;
  uint8_t on = 0;
  if (c.kind == LightKind::Lamp) {
    if (!LampPosition(entity, light.position) || !ReadAt(entity + kLampOn, &on)) return false;
    light.fades = Word(entity + kLampFade) != 0;
  } else {
    if (!kinhook::memory::ReadSafe(entity + kRawPosition, light.position, sizeof(light.position)) || !Sane(light.position) ||
        !ReadAt(entity + kRawOn, &on)) {
      return false;
    }
  }
  light.on = on != 0;
  *out = light;
  return true;
}

float Distance(const float* a, const float* b) {
  const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

bool InList(uintptr_t entity, const Class& c) {
  bool found = false;
  Walk(c, [&](uintptr_t candidate) { found = found || candidate == entity; });
  return found;
}

uintptr_t GameView() {
  const uintptr_t root = Word(kRoot);
  if (!Plausible(root)) return 0;
  const uintptr_t view = Word(root + kGameViewOffset);
  if (!Plausible(view)) return 0;
  const uintptr_t table = Word(view);
  return table == kGameViewTable || vtable_probe::Has(view) ? view : 0;
}

// --- switching, on the game's thread ----------------------------------------------------------

struct Event {
  uintptr_t table;
  uint32_t id;
  uint32_t zero;
};
static_assert(sizeof(Event) == 16, "an entity event is 16 bytes");

constexpr size_t kMostSends = 48;
struct Send {
  uintptr_t handler;
  uintptr_t entity;
  Event* event;
};
// The events 16-byte aligned, as the game's own on its stack are (it may copy them with aligned loads).
#pragma warning(push)
#pragma warning(disable : 4324)   // padded for that alignment: as meant
struct Batch {
  size_t count = 0;
  Send sends[kMostSends] = {};
  alignas(16) Event events[kMostSends] = {};
};
#pragma warning(pop)

// Runs every switch of a batch, in order, on the game's thread (vtable_probe::Call). Plain data only:
// a fault in the game's code is caught by the call's guard, which runs no destructors.
uint64_t RunBatch(uint64_t batch_address, uint64_t, uint64_t, uint64_t) {
  auto* batch = reinterpret_cast<Batch*>(batch_address);
  using Handler = void (*)(uintptr_t entity, Event* event, uint64_t, uint64_t);
  uint64_t ran = 0;
  for (size_t i = 0; i < batch->count; ++i) {
    reinterpret_cast<Handler>(batch->sends[i].handler)(batch->sends[i].entity, batch->sends[i].event, 0, 0);
    ++ran;
  }
  return ran;
}

uint32_t EventFor(LightKind kind, bool on, bool instant, bool fades) {
  if (kind != LightKind::Lamp) return on ? kEnable : kDisable;
  // A lamp without a fade of its own is switched at once either way.
  if (instant || !fades) return on ? kForceTurnOn : kForceTurnOff;
  return on ? kTurnOn : kTurnOff;
}

std::mutex g_call_mutex;   // one batch at a time, from the keeper or a command
bool g_faulted = false;    // under g_call_mutex: a switch faulted, and none is run again
std::atomic<uint64_t> g_switches{0}, g_give_backs{0}, g_batches{0}, g_failed{0}, g_lost{0};
std::mutex g_error_mutex;
std::string g_error;

void SetError(const std::string& error) {
  std::lock_guard<std::mutex> lock(g_error_mutex);
  g_error = error;
}

struct Order {
  uintptr_t entity = 0;
  LightKind kind = LightKind::Lamp;
  uint32_t event = 0;
};

// Runs the orders on the game's thread, in batches. Each light is checked to be in its class's list
// just before: one that has left the level is left out. `done[i]`: whether order i ran. False when a
// call did not run (all of it or the rest of it).
bool Run(const std::vector<Order>& orders, std::vector<uint8_t>* done, std::string* error) {
  done->assign(orders.size(), 0);
  if (orders.empty()) return true;
  std::lock_guard<std::mutex> lock(g_call_mutex);
  if (g_faulted) {
    *error = "a light's switch faulted before: lights are not switched again until the plugin is loaded anew";
    return false;
  }
  const uintptr_t view = GameView();
  if (!view) {
    *error = "no game view: not in a level";
    return false;
  }
  if (!vtable_probe::Has(view)) {
    uint32_t watched = 0;
    if (!vtable_probe::Add(view, 0, error, &watched)) return false;
  }
  // Which lights are still the level's, by class: a walk of each class asked about.
  std::map<LightKind, std::set<uintptr_t>> present;
  for (const Order& order : orders) {
    if (present.count(order.kind) != 0) continue;
    std::set<uintptr_t>& set = present[order.kind];
    if (const Class* c = ClassOf(order.kind)) Walk(*c, [&](uintptr_t entity) { set.insert(entity); });
  }
  size_t at = 0;
  while (at < orders.size()) {
    Batch batch;
    size_t which[kMostSends] = {};   // the order each send of the batch is
    for (; at < orders.size() && batch.count < kMostSends; ++at) {
      const Order& order = orders[at];
      const Class* c = ClassOf(order.kind);
      if (!c || present[order.kind].count(order.entity) == 0 || !IsOf(order.entity, *c)) {
        ++g_lost;
        continue;
      }
      const size_t n = batch.count++;
      which[n] = at;
      batch.events[n] = Event{kEventTable, order.event, 0};
      batch.sends[n] = Send{c->handler, order.entity, &batch.events[n]};
    }
    if (batch.count == 0) continue;
    const uint64_t args[4] = {reinterpret_cast<uint64_t>(&batch), 0, 0, 0};
    uint64_t value = 0;
    uint32_t fault = 0;
    uint32_t thread = 0;
    ++g_batches;
    const safe_point::CallStatus status =
        vtable_probe::Call(view, kGameSlot, reinterpret_cast<uintptr_t>(&RunBatch), args, kCallTimeoutMs, &value, &fault, &thread);
    // A faulted batch says nothing of how far it came: none of it counts as run. One that timed out
    // is asked again (a lamp switched twice to one state stays in it); after a fault nothing is.
    if (status == safe_point::CallStatus::Done) {
      for (size_t n = 0; n < batch.count && n < value; ++n) (*done)[which[n]] = 1;
      g_switches += std::min<uint64_t>(value, batch.count);
      continue;
    }
    ++g_failed;
    char text[128];
    if (status == safe_point::CallStatus::Faulted) {
      g_faulted = true;
      std::snprintf(text, sizeof(text), "a light's switch faulted in the game's code (0x%08X) and was stopped", fault);
    } else if (status == safe_point::CallStatus::TimedOut) {
      std::snprintf(text, sizeof(text), "the game did not pass its frame within %u ms (loading?)", kCallTimeoutMs);
    } else {
      std::snprintf(text, sizeof(text), "no call point on the game view");
    }
    *error = text;
    return false;
  }
  return true;
}

// --- the keeper ---------------------------------------------------------------------------------

struct Record {
  int item = 0;
  LightKind kind = LightKind::Lamp;
  float position[3] = {0, 0, 0};
  uintptr_t entity = 0;
  double next_find = 0;      // when a light not found is looked for again
  bool on = false;
  bool fades = false;
  bool shared = false;
  LightHeld held;
};

std::mutex g_mutex;          // the wishes handed over, and what Get shows
std::condition_variable g_wake;
std::condition_variable g_done;
std::vector<LightWish> g_wishes;
bool g_playing = false;
uint64_t g_serial = 0;       // wishes handed over
uint64_t g_kept = 0;         // wishes acted on
bool g_stop = false;
bool g_any_held = false;     // after the last pass
std::vector<Held> g_shown;   // after the last pass
std::thread g_thread;
bool g_running = false;

using Clock = std::chrono::steady_clock;
const Clock::time_point g_epoch = Clock::now();
double Now() { return std::chrono::duration<double>(Clock::now() - g_epoch).count(); }

// The keeper's own: touched by its thread alone (and by Shutdown once that has stopped).
std::map<int, Record> g_records;

// The light a record means: the one found before while it is still that light there, else the
// nearest of its kind within reach (looked for at most once a second while there is none).
bool Resolve(Record* record, double now) {
  const Class* c = ClassOf(record->kind);
  if (!c) return false;
  if (record->entity) {
    Light light;
    if (ReadOf(record->entity, *c, &light) && Distance(light.position, record->position) <= kFindReach) {
      record->on = light.on;
      record->fades = light.fades;
      return true;
    }
    record->entity = 0;
  }
  if (now < record->next_find) return false;
  Light found;
  if (!Find(record->kind, record->position, &found)) {
    record->next_find = now + 1.0;
    return false;
  }
  record->entity = found.entity;
  record->on = found.on;
  record->fades = found.fades;
  return true;
}

void Pass(const std::vector<LightWish>& wishes, bool playing) {
  const double now = Now();
  struct Pending {
    int item;
    LightHeld before;
    bool give_back;
    bool on;   // what the light is once the switch has run
  };
  std::vector<Order> orders;
  std::vector<Pending> pending;
  std::set<uintptr_t> claimed;
  std::set<int> wished;
  const auto act = [&](Record* record, const LightStep& step, const LightHeld& before) {
    if (step.act == LightAct::None) return;
    orders.push_back(Order{record->entity, record->kind, EventFor(record->kind, step.on, step.instant, record->fades)});
    pending.push_back(Pending{record->item, before, step.act == LightAct::GiveBack, step.on});
  };
  for (const LightWish& wish : wishes) {
    wished.insert(wish.item);
    Record& record = g_records[wish.item];
    const bool moved = record.item != 0 && (record.kind != wish.kind || Distance(record.position, wish.position) > 0.01f);
    if (moved && record.held.held && record.entity) {
      // The item names another light now: the one it held goes back first.
      const LightHeld before = record.held;
      act(&record, StepLight(kLightAsTheLevelHasIt, record.on, playing, now, &record.held), before);
    }
    if (record.item == 0 || moved) {
      if (moved) record.held = LightHeld{};
      record.item = wish.item;
      record.kind = wish.kind;
      for (int i = 0; i < 3; ++i) record.position[i] = wish.position[i];
      record.entity = 0;
      record.next_find = 0;
    }
    record.shared = false;
    if (!Resolve(&record, now)) continue;
    if (!claimed.insert(record.entity).second) {
      record.shared = true;   // the first item of the shot that has it holds it
      continue;
    }
    const LightHeld before = record.held;
    act(&record, StepLight(wish.wanted, record.on, playing, now, &record.held), before);
  }
  // Items the film no longer has, or no longer shows: their lights go back.
  for (auto it = g_records.begin(); it != g_records.end();) {
    Record& record = it->second;
    if (wished.count(it->first) != 0) {
      ++it;
      continue;
    }
    if (!record.held.held || !Resolve(&record, now) || claimed.count(record.entity) != 0) {
      it = g_records.erase(it);   // nothing to give back, or nothing left to give it back to
      continue;
    }
    const LightHeld before = record.held;
    act(&record, StepLight(kLightAsTheLevelHasIt, record.on, playing, now, &record.held), before);
    ++it;
  }
  std::vector<uint8_t> done;
  std::string error;
  if (!Run(orders, &done, &error)) {
    SetError(error);
    // The keeper asks again ten times a second: the log hears of a failure when it is new, and of one
    // that goes on every half minute.
    static std::string logged;
    static double logged_at = -1e9;
    if (error != logged || now - logged_at >= 30.0) {
      log::Line("lights: %s (%zu switches asked)", error.c_str(), orders.size());
      logged = error;
      logged_at = now;
    }
  }
  // What did not run is asked again next time: as it stood before this pass. A light that left the
  // level is looked for again.
  for (size_t i = 0; i < pending.size(); ++i) {
    auto found = g_records.find(pending[i].item);
    if (found == g_records.end()) continue;
    if (i < done.size() && done[i]) {
      if (pending[i].give_back) ++g_give_backs;
      found->second.on = pending[i].on;
      continue;
    }
    found->second.held = pending[i].before;
  }
  // Records let go with nothing more to give back are forgotten.
  for (auto it = g_records.begin(); it != g_records.end();) {
    if (wished.count(it->first) == 0 && !it->second.held.held) {
      it = g_records.erase(it);
    } else {
      ++it;
    }
  }
  std::vector<Held> shown;
  bool any_held = false;
  for (const auto& [item, record] : g_records) {
    Held held;
    held.item = item;
    held.kind = record.kind;
    for (int i = 0; i < 3; ++i) held.position[i] = record.position[i];
    held.entity = record.entity;
    held.on = record.on;
    held.wanted = record.held.held ? record.held.wanted : kLightAsTheLevelHasIt;
    for (const LightWish& wish : wishes) {
      if (wish.item == item) held.wanted = wish.wanted;
    }
    held.held = record.held.held;
    held.own = record.held.own;
    held.fights = record.held.fights;
    held.shared = record.shared;
    any_held = any_held || record.held.held;
    shown.push_back(held);
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  g_shown = std::move(shown);
  g_any_held = any_held;
}

void KeeperThread() {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  std::unique_lock<std::mutex> lock(g_mutex);
  uint64_t seen = ~0ull;
  while (!g_stop) {
    // A look at least ten times a second while anything is held or asked (the level may switch a
    // light back by itself), else only when wishes come.
    const bool busy = g_any_held || !g_wishes.empty();
    if (busy) {
      g_wake.wait_for(lock, std::chrono::milliseconds(100), [&] { return g_stop || g_serial != seen; });
    } else {
      g_wake.wait(lock, [&] { return g_stop || g_serial != seen; });
    }
    if (g_stop) break;
    const std::vector<LightWish> wishes = g_wishes;
    const bool playing = g_playing;
    const uint64_t serial = g_serial;
    lock.unlock();
    Pass(wishes, playing);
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

std::vector<Light> List() {
  std::vector<Light> out;
  if (!g_supported) return out;
  for (const Class& c : kClasses) {
    Walk(c, [&](uintptr_t entity) {
      if (c.kind != LightKind::Lamp && OwnedByALamp(entity)) return;
      Light light;
      if (ReadOf(entity, c, &light)) out.push_back(light);
    });
  }
  return out;
}

bool Find(LightKind kind, const float position[3], Light* out) {
  const Class* c = ClassOf(kind);
  if (!g_supported || !c) return false;
  float best = kFindReach;
  bool found = false;
  Walk(*c, [&](uintptr_t entity) {
    if (c->kind != LightKind::Lamp && OwnedByALamp(entity)) return;
    Light light;
    if (!ReadOf(entity, *c, &light)) return;
    const float distance = Distance(light.position, position);
    if (distance <= best) {
      best = distance;
      *out = light;
      found = true;
    }
  });
  return found;
}

bool Read(uintptr_t entity, Light* out) {
  if (!g_supported) return false;
  for (const Class& c : kClasses) {
    if (IsOf(entity, c)) return InList(entity, c) && ReadOf(entity, c, out);
  }
  return false;
}

uint64_t Keep(std::vector<LightWish> wishes, bool playing) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_supported) return g_serial;
  // Only a change wakes the keeper: the director hands its wishes over many times a second.
  bool same = wishes.size() == g_wishes.size() && playing == g_playing;
  for (size_t i = 0; same && i < wishes.size(); ++i) {
    const LightWish& a = wishes[i];
    const LightWish& b = g_wishes[i];
    same = a.item == b.item && a.kind == b.kind && a.wanted == b.wanted && a.position[0] == b.position[0] &&
           a.position[1] == b.position[1] && a.position[2] == b.position[2];
  }
  if (same && g_running) return g_serial;
  if (wishes.empty() && !g_any_held && g_wishes.empty() && !g_running) return g_serial;
  g_wishes = std::move(wishes);
  g_playing = playing;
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
  const uint64_t serial = Keep({}, false);
  const auto until = Clock::now() + std::chrono::milliseconds(std::max(0, ms));
  std::unique_lock<std::mutex> lock(g_mutex);
  if (!g_running) return true;
  while (true) {
    if (g_kept >= serial && !g_any_held) return true;
    if (g_done.wait_until(lock, until) == std::cv_status::timeout) return g_kept >= serial && !g_any_held;
  }
}

bool Switch(uintptr_t entity, bool on, bool instant, std::string* error) {
  Light light;
  if (!Read(entity, &light)) {
    *error = "that is no light of the level";
    return false;
  }
  std::vector<uint8_t> done;
  if (!Run({Order{entity, light.kind, EventFor(light.kind, on, instant, light.fades)}}, &done, error)) return false;
  if (done.empty() || !done[0]) {
    *error = "the light left the level before it could be switched";
    return false;
  }
  return true;
}

State Get() {
  State state;
  state.supported = g_supported;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    state.running = g_running;
    state.playing = g_playing;
    state.serial = g_serial;
    state.kept = g_kept;
    state.held = g_shown;
  }
  state.switches = g_switches;
  state.give_backs = g_give_backs;
  state.batches = g_batches;
  state.failed = g_failed;
  state.lost = g_lost;
  {
    std::lock_guard<std::mutex> lock(g_error_mutex);
    state.error = g_error;
  }
  return state;
}

void Shutdown() {
  if (!GiveBackAll(2500)) log::Line("lights: not every light could be given back to the level before unloading");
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
  g_wishes.clear();
  g_shown.clear();
  g_any_held = false;
}

}  // namespace bf6d::lights
