#include "plugin/vtable_probe.h"

#include <windows.h>

#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <vector>

#include "core/call_queue.h"
#include "core/pass_thunk.h"
#include "plugin/log.h"
#include "kinhook/core/memory.hpp"
#include "kinhook/hooks/vtable_hook.hpp"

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
  kinhook::hooks::ShadowVTableHook hook;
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
// Uses a shared_mutex so hot-path TableOf() readers never contend with each other, and heavy
// VirtualQuery / thunk setup in Add() plus grace sleeps in Remove() happen outside the lock.
std::shared_mutex g_mutex;
std::vector<std::unique_ptr<Probe>> g_probes;
std::atomic<int> g_inside{0};

// Caches the last executable MEMORY_BASIC_INFORMATION region so scanning a 675-slot vtable inside
// bf6.exe's .text section does ~1 VirtualQuery instead of 675 kernel transitions.
struct CodeRegionCache {
  uintptr_t base = 0;
  uintptr_t end = 0;
  bool IsCode(uintptr_t address) {
    if (address >= base && address < end) return true;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT) return false;
    const DWORD protect = mbi.Protect & 0xFF;
    const bool exec = protect == PAGE_EXECUTE || protect == PAGE_EXECUTE_READ ||
                      protect == PAGE_EXECUTE_READWRITE || protect == PAGE_EXECUTE_WRITECOPY;
    if (!exec) return false;
    base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    end = base + mbi.RegionSize;
    return true;
  }
};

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
  return !kinhook::memory::ReadValue(probe.object, &current) || current != probe.hook.shadow_vtable();
}

// Lets go of stale probes without touching their objects.
void DropStale() {
  for (auto& probe : g_probes) {
    if (probe->active && Stale(*probe)) {
      probe->hook.AbandonInstance();
      probe->active = false;
      log::Line("table probe on %s was stale and has been dropped", kinhook::HexAddress(probe->object).c_str());
    }
  }
}

Probe* Find(uintptr_t object) {
  for (auto& probe : g_probes) {
    if (probe->active && probe->object == object) return probe.get();
  }
  return nullptr;
}

// Puts the object's own table back if it still carries ours and marks inactive. Caller sleeps
// kGraceMs outside g_mutex before calling Detach() (or Detach() leaves storage alive until unload).
void BeginReleaseLocked(Probe* probe) {
  void** current = nullptr;
  if (kinhook::memory::ReadValue(probe->object, &current) && current == probe->hook.shadow_vtable()) {
    kinhook::memory::WriteValue(probe->object, probe->hook.original_vtable());
  }
  probe->active = false;
}

}  // namespace

bool Add(uintptr_t object, uint32_t slots, std::string* error, uint32_t* watched) {
  {
    std::unique_lock<std::shared_mutex> lock(g_mutex);
    DropStale();
    if (Find(object)) {
      *error = "there is already a table probe on that object";
      return false;
    }
  }
  uintptr_t table = 0;
  if (!kinhook::memory::ReadValue(object, &table) || !table) {
    *error = "cannot read a function table pointer there";
    return false;
  }
  if (slots > kMaxSlots) slots = kMaxSlots;
  // Scan the entire vtable OUTSIDE g_mutex using batched reads and cached code-region lookups so
  // TableOf() on the render/flight/glide threads never stalls behind a 675-slot setup.
  std::vector<uintptr_t> functions;
  functions.reserve(256);
  CodeRegionCache code_cache;
  uint32_t count = 0;
  constexpr uint32_t kChunk = 64;
  uintptr_t chunk[kChunk];
  while (count < kMaxSlots) {
    const uint32_t want = (kMaxSlots - count) < kChunk ? (kMaxSlots - count) : kChunk;
    uint32_t got = want;
    if (!kinhook::memory::ReadSafe(table + count * sizeof(void*), chunk, want * sizeof(void*))) {
      // Page boundary: read one word at a time for the tail.
      got = 0;
      for (; got < want; ++got) {
        if (!kinhook::memory::ReadValue(table + (count + got) * sizeof(void*), &chunk[got])) break;
      }
    }
    bool ended = false;
    for (uint32_t i = 0; i < got; ++i) {
      if (!code_cache.IsCode(chunk[i])) {
        ended = true;
        break;
      }
      functions.push_back(chunk[i]);
      ++count;
    }
    if (ended || got < want) break;
  }
  if (count == kMaxSlots) {
    uintptr_t next = 0;
    if (kinhook::memory::ReadValue(table + count * sizeof(void*), &next) && code_cache.IsCode(next)) {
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
              kinhook::HexAddress(object).c_str(), slots, count);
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

  // Brief unique lock only to publish the shadow vtable pointer and register the probe.
  {
    std::unique_lock<std::shared_mutex> lock(g_mutex);
    DropStale();
    if (Find(object)) {
      VirtualFree(probe->code, 0, MEM_RELEASE);
      *error = "there is already a table probe on that object";
      return false;
    }
    uintptr_t current_table = 0;
    if (!kinhook::memory::ReadValue(object, &current_table) || current_table != table) {
      VirtualFree(probe->code, 0, MEM_RELEASE);
      *error = "the object's function table changed before the probe attached";
      return false;
    }
    const kinhook::Status attached =
        probe->hook.Attach(reinterpret_cast<void*>(object), count, 1, "table probe " + kinhook::HexAddress(object));
    if (!attached) {
      *error = std::string("cannot attach: ") + kinhook::StatusCodeName(attached.code) +
               (attached.detail.empty() ? "" : " (" + attached.detail + ")");
      VirtualFree(probe->code, 0, MEM_RELEASE);
      return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
      probe->hook.HookSlot(i, probe->code + static_cast<size_t>(i) * kPassThunkSize, nullptr);
    }
    probe->active = true;
    g_probes.push_back(std::move(probe));
  }
  log::Line("table probe on %s: table %s, %u slots", kinhook::HexAddress(object).c_str(),
            kinhook::HexAddress(table).c_str(), count);
  *watched = count;
  return true;
}

bool Remove(uintptr_t object, std::string* error) {
  Probe* probe = nullptr;
  {
    std::unique_lock<std::shared_mutex> lock(g_mutex);
    probe = Find(object);
    if (!probe) {
      *error = "no table probe on that object";
      return false;
    }
    BeginReleaseLocked(probe);
  }
  // Grace wait runs outside g_mutex so hot-path TableOf() readers never stall for 40 ms.
  Sleep(kGraceMs);
  {
    std::unique_lock<std::shared_mutex> lock(g_mutex);
    probe->hook.Detach();
  }
  log::Line("table probe taken off %s", kinhook::HexAddress(object).c_str());
  return true;
}

bool Redirect(uintptr_t object, uint32_t slot, uintptr_t function, std::string* error) {
  std::unique_lock<std::shared_mutex> lock(g_mutex);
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
  log::Line("table probe on %s: slot %u now leads to %s", kinhook::HexAddress(object).c_str(), slot,
            kinhook::HexAddress(function).c_str());
  return true;
}

bool Restore(uintptr_t object, uint32_t slot, std::string* error) {
  std::unique_lock<std::shared_mutex> lock(g_mutex);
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
    log::Line("table probe on %s: slot %u leads to its own function again", kinhook::HexAddress(object).c_str(), slot);
  }
  return true;
}

Inside::Inside() { g_inside.fetch_add(1, std::memory_order_acq_rel); }
Inside::~Inside() { g_inside.fetch_sub(1, std::memory_order_acq_rel); }

bool Has(uintptr_t object) {
  std::shared_lock<std::shared_mutex> lock(g_mutex);
  const Probe* probe = Find(object);
  return probe != nullptr && !Stale(*probe);
}

uintptr_t TableOf(uintptr_t object) {
  {
    std::shared_lock<std::shared_mutex> lock(g_mutex);
    if (const Probe* probe = Find(object); probe && !Stale(*probe)) return probe->table;
  }
  uintptr_t table = 0;
  return kinhook::memory::ReadValue(object, &table) ? table : 0;
}

std::vector<ProbeInfo> List() {
  std::unique_lock<std::shared_mutex> lock(g_mutex);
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
  std::vector<Probe*> releasing;
  {
    std::unique_lock<std::shared_mutex> lock(g_mutex);
    for (auto& probe : g_probes) {
      if (!probe->active) continue;
      BeginReleaseLocked(probe.get());
      releasing.push_back(probe.get());
    }
  }
  if (!releasing.empty()) {
    Sleep(kGraceMs);
    std::unique_lock<std::shared_mutex> lock(g_mutex);
    for (Probe* probe : releasing) probe->hook.Detach();
  }
  if (releasing.empty()) {
    std::shared_lock<std::shared_mutex> lock(g_mutex);
    if (g_probes.empty()) return true;
  }
  // Wait for calls that were already on their way through a thunk.
  for (int waited = 0; waited < 2000; waited += 10) {
    if (g_inside.load(std::memory_order_acquire) == 0) break;
    Sleep(10);
  }
  if (!releasing.empty()) Sleep(kGraceMs);
  const bool clean = g_inside.load(std::memory_order_acquire) == 0;
  if (!clean) log::Line("a call is still inside a table probe");
  return clean;
}

safe_point::CallStatus Call(uintptr_t object, uint32_t slot_index, uintptr_t function, const uint64_t args[4],
                            uint32_t timeout_ms, uint64_t* value, uint32_t* fault, uint32_t* thread) {
  Slot* slot = nullptr;
  {
    std::shared_lock<std::shared_mutex> lock(g_mutex);
    Probe* probe = Find(object);
    if (probe && !Stale(*probe) && slot_index < probe->count) slot = &probe->slots[slot_index];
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
