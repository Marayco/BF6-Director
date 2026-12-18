#include "plugin/physics_guard.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "core/fault_skip.h"
#include "core/update_gate.h"
#include "plugin/log.h"
#include "plugin/vehicles.h"
#include "plugin/vtable_probe.h"
#include "kinhook/core/memory.hpp"

namespace bf6d::physics_guard {
namespace {

// Build 1.0.387.51411.
constexpr uintptr_t kSetTransformFault = 0x142F064B6;   // mov r10,[rax+28h], rax = [rcx] = the world
constexpr uintptr_t kSetPlaceFault = 0x142F072A1;       // mov r8,[rsi+28h], rsi = [rdi] = the world
constexpr uintptr_t kBodyFault = 0x140DBCA94;           // mov eax,[r8+220h], r8 = [rcx+100h] = the body
// MotionMachineBody::slot14 (IsActive, 0x143C2CC50, vtable 0x1488B3528 + 0x70): concurrent reads on a
// vehicle being unspawned take the state_index < 0 fallback and deref null proxy/world/bitset links
// (crashes in bf6.exe.20344.dmp & bf6.exe.2740.dmp at 0x143C2CCFD).
constexpr uintptr_t kMmBodySlot14 = 0x1488B3598;        // 0x1488B3528 + 14 * 8 (.rdata)
constexpr uintptr_t kMmBodyIsActive = 0x143C2CC50;
constexpr uintptr_t kMmBodyFaultBegin = 0x143C2CCF9;    // mov rax,[rdx+30h] .. movzx eax,[rax+r8]
constexpr uintptr_t kMmBodyFaultEnd = 0x143C2CD1C;
constexpr uintptr_t kResumeMmVehicle = 0x140E2DFDE;     // 0x140E2DFDB call [rdx+70h] (20344.dmp)
constexpr uintptr_t kResumeMmEval = 0x143C27914;        // 0x143C27911 call [rax+70h] (2740.dmp)
// After the calls of 0x140DBCA70 (the skeleton follows its owner's activity entry).
constexpr uintptr_t kResumeServer = 0x140DEF4F7;        // 0x140DEF490, the server component's update
constexpr uintptr_t kResumeOther = 0x140D54A49;         // 0x140D548D0
constexpr uintptr_t kResumeThird = 0x140D61877;         // 0x140D61810
constexpr uintptr_t kOwnerAt = 0x18;                    // component: [[+0x18]] = its entity
// The component type's update descriptor (.rdata): its first word is the update. The constructor
// (0x140DE9FA0) copies the descriptor into the component (+0x530) and into the record it registers
// for its update (0x140DF0890); the update loop (0x1439E8310) calls the record's copy.
constexpr uintptr_t kUpdateSlot = 0x1485CC910;
constexpr uintptr_t kUpdate = 0x140DEF490;
constexpr uint32_t kBodyAt = 0x100;                     // component: its body record (0 after its deinit)
constexpr uint32_t kWorldIndexAt = 0x220;               // body record: -1 out of its physics world

// The body's world handle the faulting function was given, a local of 0x140DBCA70: {world 0,
// index -1} is a body without a physics world (0x140DBAD00 or the record's construction).
bool NoWorld(uint64_t handle) {
  if (handle < 0x10000) return false;
  const uint64_t world = *reinterpret_cast<const uint64_t*>(handle);
  const int32_t index = *reinterpret_cast<const int32_t*>(handle + 8);
  return world == 0 && index == -1;
}

// The handle sits in the caller's frame, just above the faulting function's.
bool OnStack(const CONTEXT& fault, uint64_t handle) {
  return handle >= fault.Rsp && handle < fault.Rsp + 0x400 && (handle & 7) == 0;
}

bool TransformWithoutWorld(const CONTEXT& fault, const CONTEXT&) {
  return fault.Rax == 0 && OnStack(fault, fault.Rcx) && NoWorld(fault.Rcx);
}

bool PlaceWithoutWorld(const CONTEXT& fault, const CONTEXT&) {
  return fault.Rsi == 0 && OnStack(fault, fault.Rdi) && NoWorld(fault.Rdi);
}

bool Plausible(uint64_t pointer) { return pointer >= 0x10000 && pointer < 0x7FFFFFFF0000ull && (pointer & 7) == 0; }

// 0x140DBCA70 has just read the component's body (r8) and found none; the component is in rcx and
// r14 both, nothing written yet.
bool BodyGone(const CONTEXT& fault, const CONTEXT&) {
  return fault.R8 == 0 && fault.Rcx == fault.R14 && Plausible(fault.Rcx);
}

// 0x143C2CC50's fallback path (state_index < 0) reads [rdx+30h] -> [rax+28h] -> [rcx+0C68h] and
// [rdx+38h] -> [rax] -> [rax+r8] with zero side effects; a null link during concurrent vehicle
// unspawn faults on one of those reads.
bool MmBodyTeardown(const CONTEXT& fault, const CONTEXT&) {
  return fault.Rdx == 0 || fault.Rax == 0 || fault.Rcx == 0 || fault.R8 == 0;
}

std::vector<fault_skip::Rule> Rules() {
  fault_skip::Rule transform;
  transform.rip_begin = kSetTransformFault;
  transform.rip_end = kSetTransformFault + 1;
  transform.frames = 2;
  transform.resume[0] = kResumeServer;
  transform.resume[1] = kResumeOther;
  transform.resume[2] = kResumeThird;
  transform.accept = &TransformWithoutWorld;
  fault_skip::Rule place = transform;
  place.rip_begin = kSetPlaceFault;
  place.rip_end = kSetPlaceFault + 1;
  place.accept = &PlaceWithoutWorld;
  fault_skip::Rule body = transform;
  body.rip_begin = kBodyFault;
  body.rip_end = kBodyFault + 1;
  body.frames = 1;
  body.accept = &BodyGone;
  fault_skip::Rule mm_body;
  mm_body.rip_begin = kMmBodyFaultBegin;
  mm_body.rip_end = kMmBodyFaultEnd;
  mm_body.frames = 1;
  mm_body.resume[0] = kResumeMmVehicle;
  mm_body.resume[1] = kResumeMmEval;
  mm_body.accept = &MmBodyTeardown;
  return {transform, place, body, mm_body};
}

uintptr_t Word(uintptr_t address) {
  uintptr_t value = 0;
  return address > 0x10000 && kinhook::memory::ReadValue(address, &value) ? value : 0;
}

// --- the gate ---------------------------------------------------------------------------------

struct Gate {
  bool gated = false;
  bool adopted = false;
  uintptr_t code = 0;
  UpdateGateCounters* counters = nullptr;
  std::string note;
  int version = 0;          // its layout: a gate of version 1 counts only `skipped` and `last`
  uintptr_t replaced = 0;   // an older plugin's gate this one was put in front of
};
Gate g_gate;               // under g_mutex
uint64_t g_gate_logged = 0;
Gate g_body_gate;          // MotionMachineBody::slot14 gate, under g_mutex
uint64_t g_body_gate_logged = 0;

uint64_t ReadCount(const volatile uint64_t* at) {
  uint64_t value = 0;
  return kinhook::memory::ReadValue(reinterpret_cast<uintptr_t>(at), &value) ? value : 0;
}

std::string Hex(uintptr_t value) {
  char text[32];
  std::snprintf(text, sizeof(text), "0x%llX", static_cast<unsigned long long>(value));
  return text;
}

// One aligned 8-byte exchange in the image's read-only data: the word gets `to` only if it still
// holds `from`.
bool SwapWord(uintptr_t address, uintptr_t from, uintptr_t to) {
  DWORD old = 0;
  if (!VirtualProtect(reinterpret_cast<void*>(address), sizeof(uintptr_t), PAGE_READWRITE, &old)) return false;
  const LONG64 was = InterlockedCompareExchange64(reinterpret_cast<volatile LONG64*>(address),
                                                  static_cast<LONG64>(to), static_cast<LONG64>(from));
  DWORD unused = 0;
  VirtualProtect(reinterpret_cast<void*>(address), sizeof(uintptr_t), old, &unused);
  return static_cast<uintptr_t>(was) == from;
}

// A gate a plugin before this one put in (same update, same offsets), with its counters and layout.
bool OurGate(uintptr_t code, UpdateGateCounters** counters, int* version) {
  uint8_t copy[kUpdateGateSize] = {};
  uint64_t original = 0;
  uint32_t body_at = 0, index_at = 0;
  if (!Plausible(code & ~uintptr_t{7}) || !kinhook::memory::ReadSafe(code, copy, sizeof(copy))) return false;
  if (!ReadUpdateGate(copy, sizeof(copy), &original, counters, &body_at, &index_at, version)) return false;
  // A gate of version 1 owns two words of counters, a newer one all of them.
  const size_t owned = *version >= 2 ? sizeof(UpdateGateCounters) : 2 * sizeof(uint64_t);
  return original == kUpdate && body_at == kBodyAt && index_at == kWorldIndexAt && *counters &&
         kinhook::memory::ReadSafe(reinterpret_cast<uintptr_t>(*counters), copy, owned);
}

void PutGateLocked() {
  const uintptr_t now = Word(kUpdateSlot);
  UpdateGateCounters* counters = nullptr;
  int version = 0;
  uintptr_t older = 0;   // an older plugin's gate, of an older layout: this one's goes in front of it
  UpdateGateCounters* older_counters = nullptr;
  int older_version = 0;
  if (now != kUpdate) {
    if (!OurGate(now, &counters, &version)) {
      g_gate.note = "the update descriptor holds " + Hex(now) + ", neither the update nor a gate: left alone";
      log::Line("physics guard: %s", g_gate.note.c_str());
      return;
    }
    if (version >= kUpdateGateVersion) {
      g_gate = Gate{true, true, now, counters, {}, version, 0};
      g_gate_logged = ReadCount(&counters->skipped);
      log::Line("physics guard: the skeleton's update is gated (the gate at %p, put in before; %llu skipped so far)",
                reinterpret_cast<void*>(now), static_cast<unsigned long long>(g_gate_logged));
      return;
    }
    // Skeletons made under the older gate keep calling it (it stays, as every gate does); those made
    // from now on copy this one's, which also tells who asked for a skipped update.
    older = now;
    older_counters = counters;
    older_version = version;
    log::Line("physics guard: the update descriptor holds a gate of version %d at %p (%llu skipped): a gate of "
              "version %d goes in its place",
              version, reinterpret_cast<void*>(now), static_cast<unsigned long long>(ReadCount(&counters->skipped)),
              kUpdateGateVersion);
  }
  // Both blocks are kept for good: components made while the gate is in call it for as long as
  // they live, plugin or not.
  counters = static_cast<UpdateGateCounters*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  auto* code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  DWORD old = 0;
  if (!counters || !code) {
    g_gate.note = "no memory for the gate";
  } else {
    std::memset(code, 0xCC, 4096);
    WriteUpdateGate(code, kUpdate, kBodyAt, kWorldIndexAt, counters);
    if (!VirtualProtect(code, 4096, PAGE_EXECUTE_READ, &old)) {
      g_gate.note = "the gate could not be made executable";
    } else {
      FlushInstructionCache(GetCurrentProcess(), code, 4096);
      if (SwapWord(kUpdateSlot, older ? older : kUpdate, reinterpret_cast<uintptr_t>(code))) {
        g_gate = Gate{true, false, reinterpret_cast<uintptr_t>(code), counters, {}, kUpdateGateVersion, older};
        g_gate_logged = 0;
        log::Line("physics guard: the skeleton's update is gated (the gate at %p; it stays when the plugin goes)",
                  static_cast<void*>(code));
        return;
      }
      g_gate.note = "the update descriptor could not be written";
    }
  }
  if (code) VirtualFree(code, 0, MEM_RELEASE);
  if (counters) VirtualFree(counters, 0, MEM_RELEASE);
  if (older) {
    // The older gate still skips; it is kept, only without the caller.
    const std::string note = g_gate.note;
    g_gate = Gate{true, true, older, older_counters, "", older_version, 0};
    g_gate_logged = ReadCount(&older_counters->skipped);
    log::Line("physics guard: the gate of version %d at %p stays (%s)", older_version, reinterpret_cast<void*>(older),
              note.c_str());
    return;
  }
  log::Line("physics guard: no gate (%s)", g_gate.note.c_str());
}

bool OurBodyGate(uintptr_t code, UpdateGateCounters** counters) {
  uint8_t copy[kBodyGateSize] = {};
  uint64_t original = 0;
  if (!Plausible(code & ~uintptr_t{7}) || !kinhook::memory::ReadSafe(code, copy, sizeof(copy))) return false;
  if (!ReadBodyActiveGate(copy, sizeof(copy), &original, counters)) return false;
  return original == kMmBodyIsActive && *counters &&
         kinhook::memory::ReadSafe(reinterpret_cast<uintptr_t>(*counters), copy, sizeof(UpdateGateCounters));
}

void PutBodyGateLocked() {
  const uintptr_t now = Word(kMmBodySlot14);
  UpdateGateCounters* counters = nullptr;
  if (now != kMmBodyIsActive) {
    if (!OurBodyGate(now, &counters)) {
      g_body_gate.note = "MotionMachineBody::slot14 holds " + Hex(now) + ", neither IsActive nor a gate: left alone";
      log::Line("physics guard: %s", g_body_gate.note.c_str());
      return;
    }
    g_body_gate = Gate{true, true, now, counters, {}, kUpdateGateVersion, 0};
    g_body_gate_logged = ReadCount(&counters->skipped);
    log::Line("physics guard: MotionMachineBody::IsActive is gated (the gate at %p, put in before; %llu skipped so far)",
              reinterpret_cast<void*>(now), static_cast<unsigned long long>(g_body_gate_logged));
    return;
  }
  counters = static_cast<UpdateGateCounters*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  auto* code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  DWORD old = 0;
  if (!counters || !code) {
    g_body_gate.note = "no memory for the body gate";
  } else {
    std::memset(code, 0xCC, 4096);
    WriteBodyActiveGate(code, kMmBodyIsActive, counters);
    if (!VirtualProtect(code, 4096, PAGE_EXECUTE_READ, &old)) {
      g_body_gate.note = "the body gate could not be made executable";
    } else {
      FlushInstructionCache(GetCurrentProcess(), code, 4096);
      if (SwapWord(kMmBodySlot14, kMmBodyIsActive, reinterpret_cast<uintptr_t>(code))) {
        g_body_gate = Gate{true, false, reinterpret_cast<uintptr_t>(code), counters, {}, kUpdateGateVersion, 0};
        g_body_gate_logged = 0;
        log::Line("physics guard: MotionMachineBody::IsActive is gated (the gate at %p; it stays when the plugin goes)",
                  static_cast<void*>(code));
        return;
      }
      g_body_gate.note = "MotionMachineBody::slot14 could not be written";
    }
  }
  if (code) VirtualFree(code, 0, MEM_RELEASE);
  if (counters) VirtualFree(counters, 0, MEM_RELEASE);
  log::Line("physics guard: no body gate (%s)", g_body_gate.note.c_str());
}

std::mutex g_mutex;
std::condition_variable g_wake;
std::thread g_thread;
bool g_stop = false;
bool g_on = false;
std::map<uint64_t, uint64_t> g_logged;   // component -> count when last logged

// The entity of a skeleton component, read safely (the component may be half taken apart).
void OwnerOf(Saved* saved) {
  saved->owner = Word(Word(saved->component + kOwnerAt));
  saved->owner_table = saved->owner ? vtable_probe::TableOf(saved->owner) : 0;
  for (const vehicles::Held& held : vehicles::Get().held) {
    if (held.vehicle && held.vehicle == saved->owner) saved->item = held.item;
  }
}

Saved Describe(const fault_skip::Trip& trip) {
  Saved saved;
  saved.component = static_cast<uintptr_t>(trip.rbx);
  saved.resumed_at = trip.resumed_at;
  saved.count = trip.count;
  // Only the server component's update keeps the component in rbx at the return.
  if (trip.resumed_at == kResumeServer) OwnerOf(&saved);
  return saved;
}

void Report() {
  const fault_skip::State state = fault_skip::Get();
  for (const fault_skip::Trip& trip : state.trips) {
    auto it = g_logged.find(trip.rbx);
    if (it != g_logged.end() && (trip.count < it->second * 10 || trip.count == it->second)) continue;
    const Saved saved = Describe(trip);
    log::Line("physics guard: stepped over the game's fault in a skeleton's update %llu times "
              "(component %p, owner %p table %p%s, resumed at %p)",
              static_cast<unsigned long long>(saved.count), reinterpret_cast<void*>(saved.component),
              reinterpret_cast<void*>(saved.owner), reinterpret_cast<void*>(saved.owner_table),
              saved.item ? (", the film's vehicle item " + std::to_string(saved.item)).c_str() : "",
              reinterpret_cast<void*>(saved.resumed_at));
    g_logged[trip.rbx] = trip.count;
  }
  if (g_gate.counters) {
    const uint64_t skipped = ReadCount(&g_gate.counters->skipped);
    // Each rise while they are few (each tells who asked), then at ten times the last logged.
    if (skipped > g_gate_logged && (skipped <= 50 || skipped >= g_gate_logged * 10)) {
      Saved last;
      last.component = static_cast<uintptr_t>(ReadCount(&g_gate.counters->last));
      OwnerOf(&last);
      char asked[96] = "";
      if (g_gate.version >= 2) {
        std::snprintf(asked, sizeof(asked), ", asked by %p on thread %llu",
                      reinterpret_cast<void*>(ReadCount(&g_gate.counters->caller)),
                      static_cast<unsigned long long>(ReadCount(&g_gate.counters->thread)));
      }
      log::Line("physics guard: the gate skipped %llu updates of a skeleton without its body (last component %p, "
                "owner %p table %p%s%s)",
                static_cast<unsigned long long>(skipped), reinterpret_cast<void*>(last.component),
                reinterpret_cast<void*>(last.owner), reinterpret_cast<void*>(last.owner_table),
                last.item ? (", the film's vehicle item " + std::to_string(last.item)).c_str() : "", asked);
      g_gate_logged = skipped;
    }
  }
  if (g_body_gate.counters) {
    const uint64_t skipped = ReadCount(&g_body_gate.counters->skipped);
    if (skipped > g_body_gate_logged && (skipped <= 50 || skipped >= g_body_gate_logged * 10)) {
      log::Line("physics guard: the body gate skipped %llu IsActive calls on a torn-down MotionMachineBody "
                "(last body %p, asked by %p on thread %llu)",
                static_cast<unsigned long long>(skipped),
                reinterpret_cast<void*>(ReadCount(&g_body_gate.counters->last)),
                reinterpret_cast<void*>(ReadCount(&g_body_gate.counters->caller)),
                static_cast<unsigned long long>(ReadCount(&g_body_gate.counters->thread)));
      g_body_gate_logged = skipped;
    }
  }
}

void ReporterThread() {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  std::unique_lock<std::mutex> lock(g_mutex);
  while (!g_stop) {
    g_wake.wait_for(lock, std::chrono::milliseconds(500), [] { return g_stop; });
    if (g_stop) break;
    Report();
  }
}

}  // namespace

void Init(bool supported_build) {
  if (!supported_build) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_on) return;
  if (!g_gate.gated) PutGateLocked();
  if (!g_body_gate.gated) PutBodyGateLocked();
  if (!fault_skip::Install(Rules())) {
    log::Line("physics guard: the handler could not be put in");
    return;
  }
  g_on = true;
  g_stop = false;
  g_thread = std::thread(ReporterThread);
  log::Line("physics guard: on (a skeleton's update without its body or a physics world is stepped over)");
}

void Shutdown() {
  std::thread thread;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_on) return;
    g_stop = true;
    thread = std::move(g_thread);
  }
  g_wake.notify_all();
  if (thread.joinable()) thread.join();
  std::lock_guard<std::mutex> lock(g_mutex);
  Report();
  fault_skip::Uninstall();
  g_on = false;
  // The gate stays in, and in the descriptor: skeletons made meanwhile call it for as long as they
  // live, and the next plugin adopts it.
  if (g_gate.gated) log::Line("physics guard: off; the gate at %p stays", reinterpret_cast<void*>(g_gate.code));
  if (g_body_gate.gated)
    log::Line("physics guard: the body gate at %p stays", reinterpret_cast<void*>(g_body_gate.code));
}

State Get() {
  State state;
  const fault_skip::State skip = fault_skip::Get();
  state.on = skip.on;
  state.stepped = skip.stepped;
  state.refused = skip.refused;
  state.handler_gate = skip.gate;
  state.handler_gate_open = skip.gate_open;
  state.handler_reached = skip.reached;
  for (const fault_skip::Trip& trip : skip.trips) state.saved.push_back(Describe(trip));
  std::lock_guard<std::mutex> lock(g_mutex);
  state.gated = g_gate.gated && Word(kUpdateSlot) == g_gate.code;
  state.adopted = g_gate.adopted;
  state.gate = g_gate.code;
  state.gate_note = g_gate.note;
  state.gate_version = g_gate.version;
  state.gate_replaced = g_gate.replaced;
  if (g_gate.counters) {
    state.gate_skipped = ReadCount(&g_gate.counters->skipped);
    state.gate_last = static_cast<uintptr_t>(ReadCount(&g_gate.counters->last));
    if (g_gate.version >= 2) {
      state.gate_caller = static_cast<uintptr_t>(ReadCount(&g_gate.counters->caller));
      state.gate_thread = ReadCount(&g_gate.counters->thread);
      state.gate_tsc = ReadCount(&g_gate.counters->tsc);
    }
  }
  state.body_gated = g_body_gate.gated && Word(kMmBodySlot14) == g_body_gate.code;
  state.body_adopted = g_body_gate.adopted;
  state.body_gate = g_body_gate.code;
  state.body_gate_note = g_body_gate.note;
  if (g_body_gate.counters) {
    state.body_gate_skipped = ReadCount(&g_body_gate.counters->skipped);
    state.body_gate_last = static_cast<uintptr_t>(ReadCount(&g_body_gate.counters->last));
    state.body_gate_caller = static_cast<uintptr_t>(ReadCount(&g_body_gate.counters->caller));
    state.body_gate_thread = ReadCount(&g_body_gate.counters->thread);
    state.body_gate_tsc = ReadCount(&g_body_gate.counters->tsc);
  }
  return state;
}

}  // namespace bf6d::physics_guard
