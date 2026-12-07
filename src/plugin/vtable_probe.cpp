#include "plugin/vtable_probe.h"

#include <windows.h>

#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>

#include "core/call_queue.h"
#include "core/pass_thunk.h"
#include "plugin/log.h"
#include "xhook/core/memory.hpp"
#include "xhook/hooks/vtable_hook.hpp"

namespace bf6d::vtable_probe {
namespace {

// Tables in the game run past 256 entries (an AI brain's does), and one table often follows
// another with nothing between, so the copy may take in a neighbour: harmless, never short.
constexpr uint32_t kMaxSlots = 2048;
constexpr DWORD kGraceMs = 40;   // for a thread that had read the table pointer just before it changed

struct Slot {
  uint32_t index = 0;
  uintptr_t function = 0;
  std::atomic<uint64_t> hits{0};
  std::atomic<uint32_t> thread{0};
  std::atomic<uintptr_t> redirect{0};   // not 0: the slot leads here, not through its thunk
  std::atomic<bool> wanted{false};   // a call is waiting: only then does a pass take the lock
  std::atomic<uint32_t> call_thread{0};
  CallQueue queue;
};

struct Probe {
  xhook::hooks::ShadowVTableHook hook;
  uintptr_t object = 0;
  uintptr_t table = 0;
  uint32_t count = 0;
  std::unique_ptr<Slot[]> slots;
  uint8_t* code = nullptr;   // the thunks, one per slot
  bool active = false;
};

// A probe that was taken off stays in this list, with its slots and its thunks, until the
// plugin leaves: a thread that fetched a thunk's address a moment before the table was put
// back can still run through it and must find everything where it was.
std::mutex g_mutex;
std::vector<std::unique_ptr<Probe>> g_probes;
std::atomic<int> g_inside{0};

void OnPass(void* context, void*) {
  g_inside.fetch_add(1, std::memory_order_acq_rel);
  auto* slot = static_cast<Slot*>(context);
  slot->hits.fetch_add(1, std::memory_order_relaxed);
  slot->thread.store(GetCurrentThreadId(), std::memory_order_relaxed);
  if (slot->wanted.load(std::memory_order_acquire)) {
    slot->queue.Drain([slot](const CallQueue::Call& call, uint64_t* value, uint32_t* fault) {
      slot->call_thread.store(GetCurrentThreadId(), std::memory_order_relaxed);
      return safe_point::GuardedCall(call.function, call.args, value, fault);
    });
  }
  g_inside.fetch_sub(1, std::memory_order_acq_rel);
}

// A probe is stale when its object no longer carries the probe's table: the host destroyed
// the object or rebuilt it in place, and so put the object's own table back by itself.
bool Stale(const Probe& probe) {
  void** current = nullptr;
  return !xhook::memory::ReadValue(probe.object, &current) || current != probe.hook.shadow_vtable();
}

// Lets go of stale probes without touching their objects.
void DropStale() {
  for (auto& probe : g_probes) {
    if (probe->active && Stale(*probe)) {
      probe->hook.AbandonInstance();
      probe->active = false;
      log::Line("table probe on %s was stale and has been dropped", xhook::HexAddress(probe->object).c_str());
    }
  }
}

Probe* Find(uintptr_t object) {
  for (auto& probe : g_probes) {
    if (probe->active && probe->object == object) return probe.get();
  }
  return nullptr;
}

// Puts the object's own table back if it still carries ours, then lets go of the copy.
void Release(Probe* probe) {
  void** current = nullptr;
  if (xhook::memory::ReadValue(probe->object, &current) && current == probe->hook.shadow_vtable()) {
    xhook::memory::WriteValue(probe->object, probe->hook.original_vtable());
  }
  Sleep(kGraceMs);
  probe->hook.Detach();
  probe->active = false;
}

}  // namespace

bool Add(uintptr_t object, uint32_t slots, std::string* error, uint32_t* watched) {
  std::lock_guard<std::mutex> lock(g_mutex);
  DropStale();
  if (Find(object)) {
    *error = "there is already a table probe on that object";
    return false;
  }
  uintptr_t table = 0;
  if (!xhook::memory::ReadValue(object, &table) || !table) {
    *error = "cannot read a function table pointer there";
    return false;
  }
  if (slots > kMaxSlots) slots = kMaxSlots;
  // The copy always covers the whole table: a shorter one hands the game a null for every slot
  // past its end (on 2026-12-07 `vprobe add <brain> 48` crashed the game at slot 62). A count
  // given is only a floor: a table with fewer entries than that is refused.
  uint32_t count = 0;
  static uintptr_t functions[kMaxSlots];  // under g_mutex
  for (; count < kMaxSlots; ++count) {
    uintptr_t function = 0;
    if (!xhook::memory::ReadValue(table + count * sizeof(void*), &function) || !safe_point::IsCode(function)) break;
    functions[count] = function;
  }
  if (count == kMaxSlots) {
    uintptr_t next = 0;
    if (xhook::memory::ReadValue(table + count * sizeof(void*), &next) && safe_point::IsCode(next)) {
      *error = "the table goes on past " + std::to_string(kMaxSlots) + " entries: a copy would cut it short";
      return false;
    }
  }
  if (count == 0 || count < slots) {
    *error = slots ? "the table has fewer entries that point at code than that"
                   : "that is not an object: its first field does not lead to a table of functions";
    return false;
  }
  if (slots && count > slots) {
    log::Line("table probe on %s: %u slots asked, the table has %u: copying all of them",
              xhook::HexAddress(object).c_str(), slots, count);
  }

  auto probe = std::make_unique<Probe>();
  probe->object = object;
  probe->table = table;
  probe->count = count;
  probe->slots = std::make_unique<Slot[]>(count);
  const size_t code_size = static_cast<size_t>(count) * kPassThunkSize;
  probe->code = static_cast<uint8_t*>(VirtualAlloc(nullptr, code_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!probe->code) {
    *error = "cannot allocate memory for the thunks (" + std::to_string(GetLastError()) + ")";
    return false;
  }
  std::memset(probe->code, 0xCC, code_size);
  for (uint32_t i = 0; i < count; ++i) {
    probe->slots[i].index = i;
    probe->slots[i].function = functions[i];
    WritePassThunk(probe->code + static_cast<size_t>(i) * kPassThunkSize, &OnPass, &probe->slots[i], functions[i]);
  }
  DWORD old = 0;
  if (!VirtualProtect(probe->code, code_size, PAGE_EXECUTE_READ, &old)) {
    *error = "cannot make the thunks executable (" + std::to_string(GetLastError()) + ")";
    VirtualFree(probe->code, 0, MEM_RELEASE);
    return false;
  }
  FlushInstructionCache(GetCurrentProcess(), probe->code, code_size);

  // Attach hands the object an exact copy of its table; the entries are then pointed at
  // the thunks one by one. Each of those writes is a single pointer, and the old and the
  // new value are both valid ways into the function, so a call in between goes right.
  const xhook::Status attached =
      probe->hook.Attach(reinterpret_cast<void*>(object), count, 1, "table probe " + xhook::HexAddress(object));
  if (!attached) {
    *error = std::string("cannot attach: ") + xhook::StatusCodeName(attached.code) +
             (attached.detail.empty() ? "" : " (" + attached.detail + ")");
    VirtualFree(probe->code, 0, MEM_RELEASE);
    return false;
  }
  for (uint32_t i = 0; i < count; ++i) {
    probe->hook.HookSlot(i, probe->code + static_cast<size_t>(i) * kPassThunkSize, nullptr);
  }
  probe->active = true;
  log::Line("table probe on %s: table %s, %u slots", xhook::HexAddress(object).c_str(),
            xhook::HexAddress(table).c_str(), count);
  *watched = count;
  g_probes.push_back(std::move(probe));
  return true;
}

bool Remove(uintptr_t object, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Probe* probe = Find(object);
  if (!probe) {
    *error = "no table probe on that object";
    return false;
  }
  Release(probe);
  log::Line("table probe taken off %s", xhook::HexAddress(object).c_str());
  return true;
}

bool Redirect(uintptr_t object, uint32_t slot, uintptr_t function, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  DropStale();
  Probe* probe = Find(object);
  if (!probe || slot >= probe->count) {
    *error = "no table probe on that object with that slot";
    return false;
  }
  if (!safe_point::IsCode(function)) {
    *error = "that address is not code";
    return false;
  }
  // One pointer changes: a call sees the old way in or the new one, never half of each.
  if (!probe->hook.HookSlot(slot, reinterpret_cast<void*>(function), nullptr)) {
    *error = "cannot point the slot there";
    return false;
  }
  probe->slots[slot].redirect.store(function);
  log::Line("table probe on %s: slot %u now leads to %s", xhook::HexAddress(object).c_str(), slot,
            xhook::HexAddress(function).c_str());
  return true;
}

bool Restore(uintptr_t object, uint32_t slot, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  DropStale();
  Probe* probe = Find(object);
  if (!probe || slot >= probe->count) {
    *error = "no table probe on that object with that slot";
    return false;
  }
  if (!probe->hook.HookSlot(slot, probe->code + static_cast<size_t>(slot) * kPassThunkSize, nullptr)) {
    *error = "cannot point the slot back";
    return false;
  }
  if (probe->slots[slot].redirect.exchange(0)) {
    log::Line("table probe on %s: slot %u leads to its own function again", xhook::HexAddress(object).c_str(), slot);
  }
  return true;
}

Inside::Inside() { g_inside.fetch_add(1, std::memory_order_acq_rel); }
Inside::~Inside() { g_inside.fetch_sub(1, std::memory_order_acq_rel); }

bool Has(uintptr_t object) {
  std::lock_guard<std::mutex> lock(g_mutex);
  DropStale();
  return Find(object) != nullptr;
}

uintptr_t TableOf(uintptr_t object) {
  std::lock_guard<std::mutex> lock(g_mutex);
  DropStale();
  if (const Probe* probe = Find(object)) return probe->table;
  uintptr_t table = 0;
  return xhook::memory::ReadValue(object, &table) ? table : 0;
}

std::vector<ProbeInfo> List() {
  std::lock_guard<std::mutex> lock(g_mutex);
  DropStale();
  std::vector<ProbeInfo> out;
  for (auto& probe : g_probes) {
    if (!probe->active) continue;
    ProbeInfo info;
    info.object = probe->object;
    info.table = probe->table;
    info.slots = probe->count;
    for (uint32_t i = 0; i < probe->count; ++i) {
      const Slot& slot = probe->slots[i];
      const uint64_t hits = slot.hits.load();
      const uintptr_t redirect = slot.redirect.load();
      if (!hits && !redirect) continue;
      SlotInfo passed;
      passed.slot = i;
      passed.function = slot.function;
      passed.hits = hits;
      passed.thread = slot.thread.load();
      passed.redirect = redirect;
      info.passed.push_back(passed);
    }
    out.push_back(std::move(info));
  }
  return out;
}

bool RemoveAll() {
  std::lock_guard<std::mutex> lock(g_mutex);
  bool any = false;
  for (auto& probe : g_probes) {
    if (!probe->active) continue;
    Release(probe.get());
    any = true;
  }
  if (g_probes.empty()) return true;
  // Wait for calls that were already on their way through a thunk.
  for (int waited = 0; waited < 2000; waited += 10) {
    if (g_inside.load(std::memory_order_acquire) == 0) break;
    Sleep(10);
  }
  if (any) Sleep(kGraceMs);
  const bool clean = g_inside.load(std::memory_order_acquire) == 0;
  if (!clean) log::Line("a call is still inside a table probe");
  return clean;
}

safe_point::CallStatus Call(uintptr_t object, uint32_t slot_index, uintptr_t function, const uint64_t args[4],
                            uint32_t timeout_ms, uint64_t* value, uint32_t* fault, uint32_t* thread) {
  Slot* slot = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    Probe* probe = Find(object);
    if (probe && slot_index < probe->count) slot = &probe->slots[slot_index];
  }
  if (!slot) return safe_point::CallStatus::NoProbe;

  CallQueue::Call call;
  call.function = function;
  for (int i = 0; i < 4; ++i) call.args[i] = args[i];
  slot->wanted.store(true, std::memory_order_release);
  const CallQueue::Result result = slot->queue.Submit(call, timeout_ms);
  slot->wanted.store(false, std::memory_order_release);

  *thread = slot->call_thread.load();
  switch (result.outcome) {
    case CallQueue::Outcome::Done:
      *value = result.value;
      return safe_point::CallStatus::Done;
    case CallQueue::Outcome::Faulted:
      *fault = result.fault;
      return safe_point::CallStatus::Faulted;
    case CallQueue::Outcome::TimedOut:
      break;
  }
  return safe_point::CallStatus::TimedOut;
}

}  // namespace bf6d::vtable_probe
