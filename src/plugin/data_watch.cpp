#include "plugin/data_watch.h"

#include <windows.h>
#include <tlhelp32.h>

#include <atomic>
#include <cstring>
#include <mutex>

#include "core/handler_gate.h"
#include "core/watch_registers.h"

namespace bf6d::data_watch {
namespace {

constexpr size_t kMaxHits = 64;   // distinct instructions kept
// How long Stop leaves the handler in after each clearing of the registers, for a thread on its way
// through a trap (a few microseconds, unless it is kept waiting) to reach it.
constexpr DWORD kSettleMs = 50;

std::mutex g_mutex;               // Start/Stop/Get; the handler takes no lock
std::atomic<bool> g_on{false};
// Windows calls the handler through a gate of its own (core/handler_gate) in memory that is never
// freed: Stop closes it and waits for a call still in the handler, so a thread Windows sent to it as
// it came out (and that runs only after the plugin is unmapped) finds it closed, not unmapped code.
VectoredGate g_gate;
std::vector<uintptr_t> g_addresses;
uint32_t g_threads = 0;

// Filled by the handler without a lock: a slot is claimed by compare-exchange on its rip.
struct Slot {
  std::atomic<uintptr_t> rip{0};
  std::atomic<uint64_t> count{0};
  Hit first;
  std::atomic<bool> ready{false};
};
Slot g_slots[kMaxHits];
std::atomic<uint64_t> g_total{0};
// Every call the gate let through, single step or not: a call into a closed gate, or one out of the
// chain, never gets this far, and `watch state` shows it.
std::atomic<uint64_t> g_reached{0};

void Note(const CONTEXT* context, uint32_t which) {
  g_total.fetch_add(1, std::memory_order_relaxed);
  const uintptr_t rip = static_cast<uintptr_t>(context->Rip);
  for (Slot& slot : g_slots) {
    uintptr_t seen = slot.rip.load(std::memory_order_acquire);
    if (seen == rip) {
      slot.count.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    if (seen == 0) {
      uintptr_t expected = 0;
      if (slot.rip.compare_exchange_strong(expected, rip)) {
        Hit& hit = slot.first;
        hit.rip = rip;
        hit.thread = GetCurrentThreadId();
        hit.slot = which;
        const DWORD64 regs[8] = {context->Rax, context->Rcx, context->Rdx, context->Rbx,
                                 context->Rsp, context->Rbp, context->Rsi, context->Rdi};
        for (int i = 0; i < 8; ++i) hit.regs[i] = regs[i];
        // The stack is the faulting thread's own: readable.
        std::memcpy(hit.stack, reinterpret_cast<const void*>(context->Rsp), sizeof(hit.stack));
        slot.count.fetch_add(1, std::memory_order_relaxed);
        slot.ready.store(true, std::memory_order_release);
        return;
      }
      if (expected == rip) {
        slot.count.fetch_add(1, std::memory_order_relaxed);
        return;
      }
    }
  }
}

LONG CALLBACK Handler(EXCEPTION_POINTERS* info) {
  g_reached.fetch_add(1, std::memory_order_relaxed);
  if (info->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
  CONTEXT* context = info->ContextRecord;
  const DWORD64 dr6 = context->Dr6;
  if ((dr6 & 0xF) == 0) return EXCEPTION_CONTINUE_SEARCH;   // not one of ours (a trap flag step)
  if (g_on.load(std::memory_order_acquire)) {
    for (uint32_t i = 0; i < 4; ++i) {
      if (dr6 & (1ull << i)) Note(context, i);
    }
  }
  // The thread goes back with the registers this context holds, whatever Stop set meanwhile: a watch
  // that is off by now (read again, after the hit was noted) sends it back with none of its slots.
  WatchRegisters registers;
  registers.dr[0] = context->Dr0;
  registers.dr[1] = context->Dr1;
  registers.dr[2] = context->Dr2;
  registers.dr[3] = context->Dr3;
  registers.dr6 = dr6;
  registers.dr7 = context->Dr7;
  AfterWatchTrap(g_on.load(std::memory_order_acquire), &registers);
  context->Dr0 = registers.dr[0];
  context->Dr1 = registers.dr[1];
  context->Dr2 = registers.dr[2];
  context->Dr3 = registers.dr[3];
  context->Dr6 = registers.dr6;
  context->Dr7 = registers.dr7;
  return EXCEPTION_CONTINUE_EXECUTION;
}

// Sets (or clears, with no addresses) the debug registers of every other thread of the process.
uint32_t Apply(const std::vector<uintptr_t>& addresses, uint32_t size) {
  const DWORD self = GetCurrentThreadId();
  const DWORD process = GetCurrentProcessId();
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snapshot == INVALID_HANDLE_VALUE) return 0;
  uint32_t done = 0;
  THREADENTRY32 entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
    if (entry.th32OwnerProcessID != process || entry.th32ThreadID == self) continue;
    HANDLE thread = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, entry.th32ThreadID);
    if (!thread) continue;
    if (SuspendThread(thread) != static_cast<DWORD>(-1)) {
      CONTEXT context{};
      context.ContextFlags = CONTEXT_DEBUG_REGISTERS;
      if (GetThreadContext(thread, &context)) {
        context.Dr0 = addresses.size() > 0 ? addresses[0] : 0;
        context.Dr1 = addresses.size() > 1 ? addresses[1] : 0;
        context.Dr2 = addresses.size() > 2 ? addresses[2] : 0;
        context.Dr3 = addresses.size() > 3 ? addresses[3] : 0;
        context.Dr6 = 0;
        context.Dr7 = WatchDr7(addresses.size(), size);
        if (SetThreadContext(thread, &context)) ++done;
      }
      ResumeThread(thread);
    }
    CloseHandle(thread);
  }
  CloseHandle(snapshot);
  return done;
}

}  // namespace

bool Start(const std::vector<uintptr_t>& addresses, uint32_t size, std::string* error) {
  if (addresses.empty() || addresses.size() > 4) {
    *error = "one to four addresses";
    return false;
  }
  if (size != 1 && size != 2 && size != 4 && size != 8) {
    *error = "a size of 1, 2, 4 or 8";
    return false;
  }
  for (uintptr_t address : addresses) {
    if (address % size) {
      *error = "an address must be aligned to the size";
      return false;
    }
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_on) {
    *error = "a watch is on: watch stop first";
    return false;
  }
  for (Slot& slot : g_slots) {
    slot.ready = false;
    slot.count = 0;
    slot.first = Hit();
    slot.rip = 0;
  }
  g_total = 0;
  g_reached = 0;
  if (!g_gate.in_chain() && !g_gate.Install(&Handler, true)) {
    *error = "no exception handler";
    return false;
  }
  g_addresses = addresses;
  g_on = true;
  g_threads = Apply(addresses, size);
  return true;
}

void Stop() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_on && !g_gate.in_chain()) return;
  // Off first: from here the handler sends every thread it meets back with no breakpoint of ours.
  // Windows gives a thread that trapped the registers its exception record holds, not those Apply
  // set while it was on its way, so clearing the threads' registers alone let one in the middle of a
  // trap go back armed, and its next write, after the handler was gone, was an exception nobody
  // handled (2026-12-09 review; the loop test's busy stand-in died of it at once).
  g_on = false;
  Apply({}, 4);
  // A thread already in the handler when g_on fell may have read it on, and goes back armed: once it
  // is out, Apply again. The handler stays in meanwhile for a thread on its way through a trap, and
  // for a while after, for one that trapped again before the second Apply reached it.
  Sleep(kSettleMs);
  Apply({}, 4);
  Sleep(kSettleMs);
  // The gate is closed and taken out, and a call that found it open is waited for, however long it
  // takes.
  g_gate.Uninstall();
}

State Get() {
  std::lock_guard<std::mutex> lock(g_mutex);
  State state;
  state.on = g_on;
  state.addresses = g_addresses;
  state.threads = g_threads;
  state.total = g_total;
  state.gate = g_gate.code();
  state.gate_open = g_gate.open();
  state.gate_in_chain = g_gate.in_chain();
  state.reached = g_reached.load();
  for (const Slot& slot : g_slots) {
    if (!slot.ready.load(std::memory_order_acquire)) continue;
    Hit hit = slot.first;
    hit.count = slot.count.load();
    state.hits.push_back(hit);
  }
  return state;
}

}  // namespace bf6d::data_watch
