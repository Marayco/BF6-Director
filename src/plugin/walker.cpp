#include "plugin/walker.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#include "core/walk_plan.h"
#include "plugin/actors.h"
#include "plugin/log.h"
#include "plugin/scratch_memory.h"
#include "plugin/stage.h"
#include "kinhook/core/memory.hpp"

namespace bf6d::walker {
namespace {

// Campaign build 1.0.387.51411 (no ASLR: static addresses hold).
constexpr uintptr_t kAiSystems = 0x14A02BF10;
constexpr uintptr_t kFollowerTable = 0x1487436A8;
constexpr uintptr_t kBodyTable = 0x148740B30;
constexpr uintptr_t kRequestMove = 0x14243C2F0;
constexpr uintptr_t kCancel = 0x14243C500;
constexpr uintptr_t kSlotHolder = 0x1700;    // server soldier: [+0x1700] + 0x50 is his AI slot
constexpr uintptr_t kSlotInHolder = 0x50;
constexpr size_t kFollowerStride = 0x12D0;
constexpr size_t kRecordStride = 0x2A0;
constexpr size_t kOutputStride = 0x180;
constexpr size_t kWaypointStride = 0x170;
constexpr size_t kQueueEntry = 0xA0;
constexpr int kMostSlots = 4096;
// Metres from the last point he counts as there (the request's +0x70; the game's own default is 0).
// Measured 2026-12-08 (W4): at 0.5 he stopped 0.4 to 0.58 m short, beyond the keeper's kStray, so
// that he would be put back at the end; at 0.1, 0.15 m walking and 0.23 m running.
constexpr float kArrivalRadius = 0.1f;
// The game's code and read-only data (no ASLR), to tell a table pointer.
constexpr uintptr_t kReadOnlyFrom = 0x147ABD000, kReadOnlyTo = 0x1491D2514;
constexpr int kMostOrders = 64;

template <typename T>
bool Peek(uintptr_t address, T* out) {
  return address && kinhook::memory::ReadSafe(address, out, sizeof(T));
}

uintptr_t Word(uintptr_t address) {
  uint64_t value = 0;
  return Peek(address, &value) ? static_cast<uintptr_t>(value) : 0;
}

struct Walker {
  int slot = -1;
  uintptr_t follower = 0;
  uintptr_t body = 0;
  uintptr_t record = 0;
  uintptr_t output = 0;
  uintptr_t waypoints = 0;
};

// His slot's path follower and the rest, each checked by its table.
bool Locate(uintptr_t server, Walker* out, std::string* error) {
  const uintptr_t systems = Word(kAiSystems);
  if (!systems) {
    *error = "the game's AI system is not there";
    return false;
  }
  int32_t slot = -1;
  if (!Peek(Word(server + kSlotHolder) + kSlotInHolder, &slot) || slot < 0 || slot >= kMostSlots) {
    *error = "he has no AI slot";
    return false;
  }
  const uintptr_t followers = Word(systems + 0xC91E0);
  const uintptr_t follower = followers ? followers + static_cast<uintptr_t>(slot) * kFollowerStride : 0;
  int32_t again = -1;
  if (!follower || Word(follower) != kFollowerTable || !Peek(follower + 0x10, &again) || again != slot) {
    *error = "his AI slot has no path follower";
    return false;
  }
  out->slot = slot;
  out->follower = follower;
  out->body = Word(follower + 0x420);
  if (out->body && Word(out->body) != kBodyTable) out->body = 0;
  const uintptr_t records = Word(systems + 0xC9150);
  const uintptr_t outputs = Word(systems + 0xC9210);
  const uintptr_t waypoints = Word(systems + 0xC9840);
  out->record = records ? records + static_cast<uintptr_t>(slot) * kRecordStride : 0;
  out->output = outputs ? outputs + static_cast<uintptr_t>(slot) * kOutputStride : 0;
  out->waypoints = waypoints ? waypoints + static_cast<uintptr_t>(slot) * kWaypointStride : 0;
  return true;
}

// Where request `id` stands in his follower, from its memory: following it, waiting in its queue, or
// among the finished (the status byte of the entry).
MoveStatus StatusOf(uintptr_t follower, uint32_t id) {
  if (!id) return MoveStatus::None;
  uint32_t active = 0;
  if (Peek(follower + 0x30, &active) && active == id) return MoveStatus::Going;
  const uintptr_t begin = Word(follower + 0xE0), end = Word(follower + 0xE8);
  if (begin && end > begin && (end - begin) / kQueueEntry <= 64) {
    for (uintptr_t entry = begin; entry < end; entry += kQueueEntry) {
      uint32_t queued = 0;
      if (Peek(entry, &queued) && queued == id) return MoveStatus::Waiting;
    }
  }
  const uintptr_t done = Word(follower + 0x380), done_end = Word(follower + 0x388);
  if (done && done_end > done && (done_end - done) / 8 <= 64) {
    for (uintptr_t entry = done; entry < done_end; entry += 8) {
      uint32_t finished = 0;
      uint8_t status = 0;
      if (Peek(entry, &finished) && finished == id && Peek(entry + 4, &status)) return MoveStatusOf(status);
    }
  }
  return MoveStatus::None;
}

// The gait he walks at is not the request's while his AI goes by an order that names one: every
// update, 0x142438D80 fills his speed override [S+0xC9930] + slot * 0x1C ({scale, DesiredMoveSpeed},
// flag at +8) from that order, and the follower takes the override over the request (0x14243BB77).
// The order is the object of the last live shared pointer in [A+0x58, A+0x60) (16-byte entries), else
// [[A+0x48]], with A = [S+0xC9900] + slot * 0x80; its speed entry is [order+0x20] + [A+0x28] * 0x78,
// used when its byte +0x23 is set, the pair at +0x10. Measured 2026-12-08: a made soldier's order
// held Patrol (2), and every gait asked walked at 1.67 m/s; with the entry set to the gait he walked
// at 2.16, ran at 3.05 and sprinted at 4.67 m/s. Writing the override itself does not hold (it is
// filled again on the next update). The address of the DesiredMoveSpeed, 0 for no such order.
uintptr_t OrderSpeed(uintptr_t systems, int slot) {
  const uintptr_t orders = Word(systems + 0xC9900);
  if (!orders) return 0;
  const uintptr_t a = orders + static_cast<uintptr_t>(slot) * 0x80;
  const uintptr_t begin = Word(a + 0x58), end = Word(a + 0x60);
  uintptr_t order = 0;
  if (begin && end > begin && (end - begin) / 16 <= kMostOrders && (end - begin) % 16 == 0) {
    for (uintptr_t entry = end; entry > begin && !order; entry -= 16) {
      const uintptr_t pointer = Word(entry - 16);
      if (pointer && Word(pointer)) order = Word(pointer);
    }
  }
  if (!order) {
    const uintptr_t holder = Word(a + 0x48);
    if (holder) order = Word(holder);
  }
  const uintptr_t table = Word(order);
  if (!order || table < kReadOnlyFrom || table >= kReadOnlyTo) return 0;
  int32_t index = -1;
  if (!Peek(a + 0x28, &index) || index < 0 || index >= kMostOrders) return 0;
  const uintptr_t entries = Word(order + 0x20);
  if (!entries) return 0;
  const uintptr_t entry = entries + static_cast<uintptr_t>(index) * 0x78;
  uint8_t named = 0;
  uint32_t speed = 0;
  if (!Peek(entry + 0x23, &named) || named != 1 || !Peek(entry + 0x14, &speed) || speed > 6) return 0;
  return entry + 0x14;
}

// What the walker sent each soldier (by his client half).
struct Sent {
  uintptr_t server = 0;
  uintptr_t follower = 0;
  uint32_t id = 0;
  std::chrono::steady_clock::time_point at{};
  uintptr_t speed = 0;      // his order's DesiredMoveSpeed, set to the gait (0: none)
  uint32_t speed_was = 0;   // and what it was, put back when he is halted
  uint32_t speed_set = 0;
  float scale_was = 1.0f;   // and its speed scale, set to the walk's pace (walk_plan.h PacedTiming)
  float scale_set = 1.0f;
  bool no_path = false;     // the game gave the walk up (latched: the follower forgets in 3 updates)
};
std::mutex g_mutex;
std::map<uintptr_t, Sent> g_sent;
std::set<uintptr_t> g_refused;   // the last Go of these was refused
Counts g_counts;

// His order's speed put back as it was, if it is still the one set (and the order still his).
void PutSpeedBack(const Sent& sent, uintptr_t systems, int slot) {
  if (!sent.speed || !systems || slot < 0 || OrderSpeed(systems, slot) != sent.speed) return;
  uint32_t now = 0;
  if (Peek(sent.speed, &now) && now == sent.speed_set) kinhook::memory::WriteSafe(sent.speed, &sent.speed_was, sizeof(sent.speed_was));
  float scale = 0;
  if (Peek(sent.speed - 4, &scale) && scale == sent.scale_set) kinhook::memory::WriteSafe(sent.speed - 4, &sent.scale_was, sizeof(sent.scale_was));
}

void Failed(const std::string& error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  ++g_counts.failed;
  g_counts.error = error;
}

// The thread that carries out what the film asks.
struct Order {
  bool go = false;
  std::vector<WalkPoint> points;
  Gait gait = Gait::Walk;
  float pace = 1.0f;
  WalkPoint from{};
  float heading = 0;
};

// A soldier about to be sent off part-way into a walk is put where the plan has him first.
void PutFirst(uintptr_t soldier, const Order& order) {
  actors::Actor actor;
  if (!actors::Find(soldier, &actor)) return;
  if (std::hypot(actor.position[0] - order.from[0], actor.position[2] - order.from[2]) <= kPutFirst) return;
  const float lifted[3] = {order.from[0], order.from[1] + 0.05f, order.from[2]};
  std::string error;
  if (!stage::MarkFacing(soldier, lifted, order.heading, &error)) {
    log::Line("walker: %p could not be put where his walk has him: %s", reinterpret_cast<void*>(soldier), error.c_str());
  }
}
std::mutex g_queue_mutex;
std::condition_variable g_queue_wake;
std::map<uintptr_t, Order> g_waiting;
std::deque<uintptr_t> g_order;   // soldiers in the order they were asked of
std::thread g_worker;
bool g_stop = false;
bool g_busy = false;             // the worker is carrying an order out
uintptr_t g_busy_with = 0;       // for this soldier

void WorkLoop() {
  for (;;) {
    uintptr_t soldier = 0;
    Order order;
    {
      std::unique_lock<std::mutex> lock(g_queue_mutex);
      g_busy = false;
      g_busy_with = 0;
      g_queue_wake.notify_all();   // Shutdown waits for the queue to be done
      g_queue_wake.wait(lock, [] { return g_stop || !g_order.empty(); });
      if (g_stop) return;
      soldier = g_order.front();
      g_order.pop_front();
      const auto found = g_waiting.find(soldier);
      if (found == g_waiting.end()) continue;
      order = std::move(found->second);
      g_waiting.erase(found);
      g_busy = true;
      g_busy_with = soldier;
    }
    std::string error;
    if (order.go) {
      PutFirst(soldier, order);
      if (!Go(soldier, order.points, order.gait, &error, order.pace)) {
        log::Line("walker: %p could not be sent off: %s", reinterpret_cast<void*>(soldier), error.c_str());
      }
    } else if (!Halt(soldier, &error)) {
      log::Line("walker: %p could not be stopped: %s", reinterpret_cast<void*>(soldier), error.c_str());
    }
  }
}

void Ask(uintptr_t soldier, Order order) {
  if (!soldier) return;
  std::lock_guard<std::mutex> lock(g_queue_mutex);
  if (g_stop) return;
  if (!g_waiting.count(soldier)) g_order.push_back(soldier);
  g_waiting[soldier] = std::move(order);
  if (!g_worker.joinable()) g_worker = std::thread(WorkLoop);
  g_queue_wake.notify_all();   // Shutdown may be waiting on it too
}

}  // namespace

State Read(uintptr_t client_soldier) {
  State state;
  const stage::Parts parts = stage::PartsOf(client_soldier);
  state.server = parts.soldier;
  if (!parts.soldier) {
    state.error = "no server soldier stands where he does (stage refresh first, or he is not an AI soldier)";
    return state;
  }
  Walker w;
  if (!Locate(parts.soldier, &w, &state.error)) return state;
  state.found = true;
  state.slot = w.slot;
  state.follower = w.follower;
  state.body = w.body;
  Peek(w.follower + 0x28, &state.state);
  Peek(w.follower + 0x2C, &state.last_id);
  Peek(w.follower + 0x30, &state.active);
  const uintptr_t begin = Word(w.follower + 0xE0), end = Word(w.follower + 0xE8);
  state.queued = begin && end > begin ? (end - begin) / kQueueEntry : 0;
  uint8_t byte = 0;
  state.enabled = Peek(w.follower + 0x3BA, &byte) && byte != 0;
  state.in_state = Peek(w.record + 0x279, &byte) && byte != 0;
  state.following = Peek(w.output + 9, &byte) && byte != 0;
  Peek(w.record + 0x294, &state.top_speed);
  if (w.body) {
    Peek(w.body + 0x328, &state.scale);
    Peek(w.body + 0x32C, &state.move_speed);
    Peek(w.body + 0x190, &state.arrival_radius);
    const uintptr_t tuning = Word(w.body + 0x340);
    float f[6] = {};
    if (tuning && kinhook::memory::ReadSafe(tuning + 0x48, f, sizeof(f))) {
      state.slow_walk = f[0];
      state.investigate_run = f[1];
      state.run = f[2];
      state.walk = f[3];
      state.investigate_walk = f[4];
      state.patrol = f[5];
      Peek(tuning + 0x64, &state.arrival_factor);
      Peek(tuning + 0x68, &state.arrival_distance);
    }
  }
  Peek(w.waypoints + 0x38, &state.path);
  Peek(w.waypoints + 0xA4, &state.path_flags);
  if (const uintptr_t speed = OrderSpeed(Word(kAiSystems), w.slot)) {
    uint32_t value = 0;
    if (Peek(speed, &value)) state.order_speed = static_cast<int>(value);
  }
  float place[3];
  if (kinhook::memory::ReadSafe(parts.soldier + 0x240, place, sizeof(place))) {
    for (int i = 0; i < 3; ++i) state.position[i] = place[i];
  }
  actors::Actor actor;
  if (actors::Find(client_soldier, &actor)) state.heading = actor.heading;
  std::lock_guard<std::mutex> lock(g_mutex);
  const auto sent = g_sent.find(client_soldier);
  if (sent != g_sent.end() && sent->second.follower == w.follower) {
    state.sent = sent->second.id;
    state.sent_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - sent->second.at).count();
    state.status = StatusOf(w.follower, sent->second.id);
  }
  return state;
}

uint32_t Go(uintptr_t client_soldier, const std::vector<WalkPoint>& points, Gait gait, std::string* error, float pace) {
  pace = ClampedPace(pace);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_refused.erase(client_soldier);
  }
  const auto refuse = [&](const std::string& why) {
    *error = why;
    Failed(why);
    std::lock_guard<std::mutex> lock(g_mutex);
    g_refused.insert(client_soldier);
    return 0u;
  };
  if (points.empty()) return refuse("a walk needs a point to go to");
  if (points.size() > kMostMovePoints) return refuse("a walk has at most " + std::to_string(kMostMovePoints) + " points");
  const stage::Parts parts = stage::PartsOf(client_soldier);
  if (!parts.soldier) return refuse("no server soldier stands where he does");
  Walker w;
  std::string why;
  if (!Locate(parts.soldier, &w, &why)) return refuse(why);
  uint8_t enabled = 0;
  if (!Peek(w.follower + 0x3BA, &enabled) || !enabled) {
    return refuse("his AI has him in a state (something lies in his mailbox): the game takes no walk now");
  }
  // A walk of the walker's still going: it ends, and this one takes its place.
  uint32_t before = 0;
  Sent earlier;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto sent = g_sent.find(client_soldier);
    if (sent != g_sent.end() && sent->second.follower == w.follower) {
      earlier = sent->second;
      before = earlier.id;
    }
  }
  if (before) {
    const MoveStatus status = StatusOf(w.follower, before);
    if (status == MoveStatus::Going || status == MoveStatus::Waiting) {
      const uint64_t args[4] = {w.follower, before, 0, 0};
      if (!stage::CallOnBrain(client_soldier, kCancel, args, nullptr, &why)) return refuse("the walk going could not be ended: " + why);
    }
  }
  size_t granted = 0;
  const uintptr_t block = scratch_memory::Alloc(kMoveRequestSize + points.size() * 16, &granted);
  if (!block) return refuse("no memory");
  const std::vector<uint8_t> bytes = PackMoveRequest(block, points, GaitMoveSpeed(gait), kArrivalRadius, pace);
  if (bytes.empty() || !kinhook::memory::WriteSafe(block, bytes.data(), bytes.size())) {
    scratch_memory::Free(block);
    return refuse("the request could not be written");
  }
  // The gait, where his AI's order names one (it outranks the request's).
  Sent sent{parts.soldier, w.follower, 0, std::chrono::steady_clock::now()};
  const uintptr_t systems = Word(kAiSystems);
  sent.speed = OrderSpeed(systems, w.slot);
  if (sent.speed) {
    // What it was before the walker set it (a walk in place of another keeps the first value).
    if (earlier.speed == sent.speed) {
      sent.speed_was = earlier.speed_was;
      sent.scale_was = earlier.scale_was;
    } else if (!Peek(sent.speed, &sent.speed_was) || !Peek(sent.speed - 4, &sent.scale_was)) {
      sent.speed = 0;
    }
  }
  if (sent.speed) {
    sent.speed_set = static_cast<uint32_t>(GaitMoveSpeed(gait));
    if (!kinhook::memory::WriteSafe(sent.speed, &sent.speed_set, sizeof(sent.speed_set))) sent.speed = 0;
  }
  // Its speed scale (the float before the gait, {scale, DesiredMoveSpeed}) is the walk's pace too: it
  // outranks the request's as the gait does. Only a scale that reads as one is written.
  if (sent.speed && sent.scale_was > 0.0f && sent.scale_was <= 4.0f) {
    sent.scale_set = pace;
    if (!kinhook::memory::WriteSafe(sent.speed - 4, &sent.scale_set, sizeof(sent.scale_set))) sent.scale_set = sent.scale_was;
  } else {
    sent.scale_set = sent.scale_was;
  }
  uint64_t value = 0;
  const uint64_t args[4] = {w.follower, block, 0, 0};
  const bool called = stage::CallOnBrain(client_soldier, kRequestMove, args, &value, &why);
  // The game copied the request (and its points) before it returned.
  scratch_memory::Free(block);
  const uint32_t id = called ? static_cast<uint32_t>(value) : 0;
  if (!id) {
    PutSpeedBack(sent, systems, w.slot);
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_sent.erase(client_soldier);
    }
    return refuse(called ? "the game did not take the walk (its follower gave no id)" : why);
  }
  sent.id = id;
  std::lock_guard<std::mutex> lock(g_mutex);
  g_sent[client_soldier] = sent;
  ++g_counts.sent;
  return id;
}

bool GaveUp(uintptr_t client_soldier) {
  {
    // Still to be sent (or being sent): not known yet; what is latched is of the walk before.
    std::lock_guard<std::mutex> lock(g_queue_mutex);
    if (g_waiting.count(client_soldier) || g_busy_with == client_soldier) return false;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_refused.count(client_soldier)) return true;
  const auto found = g_sent.find(client_soldier);
  if (found == g_sent.end()) return false;
  Sent& sent = found->second;
  if (!sent.no_path && StatusOf(sent.follower, sent.id) == MoveStatus::NoPath) {
    sent.no_path = true;
    ++g_counts.no_path;
  }
  return sent.no_path;
}

bool Halt(uintptr_t client_soldier, std::string* error) {
  Sent sent;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_refused.erase(client_soldier);
    const auto found = g_sent.find(client_soldier);
    if (found == g_sent.end()) return true;
    sent = found->second;
    g_sent.erase(found);
  }
  const stage::Parts parts = stage::PartsOf(client_soldier);
  Walker w;
  std::string why;
  // Another soldier now, or he is gone: nothing of the walker's goes on.
  if (!parts.soldier || parts.soldier != sent.server || !Locate(parts.soldier, &w, &why) || w.follower != sent.follower) return true;
  // His order goes at its own gait again.
  PutSpeedBack(sent, Word(kAiSystems), w.slot);
  const MoveStatus status = StatusOf(w.follower, sent.id);
  if (status != MoveStatus::Going && status != MoveStatus::Waiting) return true;
  const uint64_t args[4] = {w.follower, sent.id, 0, 0};
  if (!stage::CallOnBrain(client_soldier, kCancel, args, nullptr, error)) {
    Failed(*error);
    return false;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  ++g_counts.halted;
  return true;
}

void GoLater(uintptr_t client_soldier, std::vector<WalkPoint> points, Gait gait, const WalkPoint& from, float heading, float pace) {
  Order order;
  order.go = true;
  order.pace = pace;
  order.points = std::move(points);
  order.gait = gait;
  order.from = from;
  order.heading = heading;
  Ask(client_soldier, std::move(order));
}

void HaltLater(uintptr_t client_soldier) { Ask(client_soldier, Order{}); }

Counts Get() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_counts;
}

void Shutdown() {
  {
    std::unique_lock<std::mutex> lock(g_queue_mutex);
    // What the film asked last (the halts as it lets its actors go) is carried out first, for two
    // seconds at most: a soldier left walking would walk on to the end of his path.
    if (g_worker.joinable()) {
      g_queue_wake.wait_for(lock, std::chrono::seconds(2), [] { return g_order.empty() && !g_busy; });
    }
    g_stop = true;
    g_waiting.clear();
    g_order.clear();
  }
  g_queue_wake.notify_all();
  if (g_worker.joinable()) g_worker.join();
}

}  // namespace bf6d::walker
