#include "core/fault_skip.h"

#include <atomic>
#include <cstring>
#include <mutex>

#include "core/handler_gate.h"

namespace bf6d::fault_skip {
namespace {

constexpr size_t kMostRules = 8;
constexpr size_t kMostTrips = 32;
constexpr uint32_t kMostFrames = 8;

// The rules are read by the handler without a lock: Install writes them only while the handler
// is out (the gate closed and no call in it), then publishes the count.
Rule g_rules[kMostRules];
std::atomic<size_t> g_rule_count{0};

std::mutex g_mutex;                 // Install, Uninstall, Get
PVOID g_handler = nullptr;          // the gate's place in the chain of vectored handlers
// The gate Windows calls (core/handler_gate), in front of Handler: made once, never freed, so a
// thread Windows sent to it as the handler came out finds code there after the plugin is gone.
uint8_t* g_gate = nullptr;
HandlerGateWords* g_gate_words = nullptr;
std::atomic<uint64_t> g_reached{0};
std::atomic<uint64_t> g_stepped{0};
std::atomic<uint64_t> g_refused{0};

// A trip slot is claimed by compare-exchange on its key (rule + 1, rbx).
struct Slot {
  std::atomic<uint64_t> key_rule{0};
  std::atomic<uint64_t> key_rbx{0};
  std::atomic<bool> ready{false};
  std::atomic<uint64_t> count{0};
  Trip first;
};
Slot g_slots[kMostTrips];

void Note(size_t rule, const CONTEXT& fault, const CONTEXT& resumed) {
  for (Slot& slot : g_slots) {
    uint64_t seen = slot.key_rule.load(std::memory_order_acquire);
    if (seen == 0) {
      uint64_t expected = 0;
      if (slot.key_rule.compare_exchange_strong(expected, rule + 1)) {
        slot.key_rbx.store(resumed.Rbx, std::memory_order_relaxed);
        slot.first.rule = rule;
        slot.first.rip = static_cast<uintptr_t>(fault.Rip);
        slot.first.resumed_at = static_cast<uintptr_t>(resumed.Rip);
        slot.first.rbx = resumed.Rbx;
        slot.first.thread = GetCurrentThreadId();
        slot.count.fetch_add(1, std::memory_order_relaxed);
        slot.ready.store(true, std::memory_order_release);
        return;
      }
      seen = expected;
    }
    if (seen == rule + 1 && slot.ready.load(std::memory_order_acquire) &&
        slot.key_rbx.load(std::memory_order_relaxed) == resumed.Rbx) {
      slot.count.fetch_add(1, std::memory_order_relaxed);
      return;
    }
  }
  // Every slot taken by other trips: counted in g_stepped only.
}

bool Lands(const Rule& rule, uintptr_t rip) {
  for (uintptr_t at : rule.resume) {
    if (at != 0 && at == rip) return true;
  }
  return false;
}

// Called only through the gate while it is open; the gate counts each call in and out. Every call is
// counted here too, so a test can see that a call into a closed gate never got this far.
LONG CALLBACK Handler(EXCEPTION_POINTERS* info) {
  g_reached.fetch_add(1, std::memory_order_relaxed);
  if (info->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
  LONG answer = EXCEPTION_CONTINUE_SEARCH;
  CONTEXT* context = info->ContextRecord;
  const uintptr_t rip = static_cast<uintptr_t>(context->Rip);
  const size_t count = g_rule_count.load(std::memory_order_acquire);
  for (size_t i = 0; i < count; ++i) {
    const Rule& rule = g_rules[i];
    if (rip < rule.rip_begin || rip >= rule.rip_end) continue;
    CONTEXT resumed = *context;
    if (!Unwind(&resumed, rule.frames) || !Lands(rule, static_cast<uintptr_t>(resumed.Rip)) ||
        (rule.accept && !rule.accept(*context, resumed))) {
      g_refused.fetch_add(1, std::memory_order_relaxed);
      break;
    }
    resumed.Rax = 0;
    Note(i, *context, resumed);
    g_stepped.fetch_add(1, std::memory_order_relaxed);
    // Only what the unwind gives back: the integer and XMM registers and rip. The rest of the
    // record (its flags, the extended state behind it) stays the thread's.
    resumed.ContextFlags = context->ContextFlags;
    *context = resumed;
    answer = EXCEPTION_CONTINUE_EXECUTION;
    break;
  }
  return answer;
}

bool Sound(const Rule& rule) {
  if (rule.rip_end <= rule.rip_begin || rule.frames == 0 || rule.frames > kMostFrames) return false;
  for (uintptr_t at : rule.resume) {
    if (at != 0) return true;
  }
  return false;
}

// One page of code and one of words, both kept for good. The gate's unwind data is registered for
// good too, so a stack walk through it (a fault in a rule's test, a crash dump) finds its caller.
bool MakeGateLocked() {
  if (g_gate) return true;
  auto* block = static_cast<uint8_t*>(VirtualAlloc(nullptr, 2 * 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!block) return false;
  std::memset(block, 0xCC, 4096);
  auto* words = reinterpret_cast<HandlerGateWords*>(block + 4096);
  WriteHandlerGate(block, words);
  DWORD old = 0;
  if (!VirtualProtect(block, 4096, PAGE_EXECUTE_READ, &old)) {
    VirtualFree(block, 0, MEM_RELEASE);   // never called: nothing can be in it
    return false;
  }
  FlushInstructionCache(GetCurrentProcess(), block, 4096);
  RtlAddFunctionTable(reinterpret_cast<PRUNTIME_FUNCTION>(block + kHandlerGateFunctionAt), 1,
                      reinterpret_cast<DWORD64>(block));
  g_gate = block;
  g_gate_words = words;
  return true;
}

void TakeOutLocked() {
  g_rule_count.store(0, std::memory_order_release);
  if (!g_gate_words) return;
  // Closed (a full barrier): a call that comes into the gate from now on reads it closed and leaves
  // without reaching Handler.
  InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&g_gate_words->handler), 0);
  if (g_handler) {
    RemoveVectoredExceptionHandler(g_handler);
    g_handler = nullptr;
  }
  // A call counted in before the close may be in Handler or a rule's test: wait for it, however long
  // it takes. Once the count reads 0 no thread is in the plugin's code by this way, and one still on
  // its way into the gate finds it closed.
  while (g_gate_words->in_flight != 0) Sleep(1);
}

}  // namespace

bool Unwind(CONTEXT* context, uint32_t frames) {
  for (uint32_t i = 0; i < frames; ++i) {
    DWORD64 image_base = 0;
    PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context->Rip, &image_base, nullptr);
    if (!function) {
      // A leaf without unwind data: the return address is on top of the stack.
      context->Rip = *reinterpret_cast<const DWORD64*>(context->Rsp);
      context->Rsp += 8;
    } else {
      PVOID handler_data = nullptr;
      DWORD64 establisher = 0;
      RtlVirtualUnwind(UNW_FLAG_NHANDLER, image_base, context->Rip, function, context, &handler_data,
                       &establisher, nullptr);
    }
    if (context->Rip == 0) return false;
  }
  return true;
}

bool Install(const std::vector<Rule>& rules) {
  if (rules.empty() || rules.size() > kMostRules) return false;
  for (const Rule& rule : rules) {
    if (!Sound(rule)) return false;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  TakeOutLocked();
  if (!MakeGateLocked()) return false;
  for (size_t i = 0; i < rules.size(); ++i) g_rules[i] = rules[i];
  for (Slot& slot : g_slots) {
    slot.ready.store(false);
    slot.count.store(0);
    slot.first = Trip();
    slot.key_rbx.store(0);
    slot.key_rule.store(0);
  }
  g_reached.store(0);
  g_stepped.store(0);
  g_refused.store(0);
  g_rule_count.store(rules.size(), std::memory_order_release);
  InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&g_gate_words->handler),
                        static_cast<LONG64>(reinterpret_cast<uintptr_t>(&Handler)));
  // First in the chain: before any handler of the host's that might end the process.
  g_handler = AddVectoredExceptionHandler(1, reinterpret_cast<PVECTORED_EXCEPTION_HANDLER>(g_gate));
  if (!g_handler) {
    TakeOutLocked();
    return false;
  }
  return true;
}

void Uninstall() {
  std::lock_guard<std::mutex> lock(g_mutex);
  TakeOutLocked();
}

State Get() {
  std::lock_guard<std::mutex> lock(g_mutex);
  State state;
  state.on = g_handler != nullptr;
  state.gate = reinterpret_cast<uintptr_t>(g_gate);
  state.gate_open = g_gate_words && g_gate_words->handler != 0;
  state.reached = g_reached.load();
  state.stepped = g_stepped.load();
  state.refused = g_refused.load();
  for (const Slot& slot : g_slots) {
    if (!slot.ready.load(std::memory_order_acquire)) continue;
    Trip trip = slot.first;
    trip.count = slot.count.load();
    state.trips.push_back(trip);
  }
  return state;
}

}  // namespace bf6d::fault_skip
