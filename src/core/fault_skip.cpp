#include "core/fault_skip.h"

#include <atomic>
#include <mutex>

namespace bf6d::fault_skip {
namespace {

constexpr size_t kMostRules = 8;
constexpr size_t kMostTrips = 32;
constexpr uint32_t kMostFrames = 8;

// The rules are read by the handler without a lock: Install writes them only while the handler
// is out (count 0 and no call in flight), then publishes the count.
Rule g_rules[kMostRules];
std::atomic<size_t> g_rule_count{0};

std::mutex g_mutex;                 // Install, Uninstall, Get
PVOID g_handler = nullptr;
std::atomic<uint32_t> g_in_flight{0};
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

LONG CALLBACK Handler(EXCEPTION_POINTERS* info) {
  if (info->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
  g_in_flight.fetch_add(1, std::memory_order_acq_rel);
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
  g_in_flight.fetch_sub(1, std::memory_order_acq_rel);
  return answer;
}

bool Sound(const Rule& rule) {
  if (rule.rip_end <= rule.rip_begin || rule.frames == 0 || rule.frames > kMostFrames) return false;
  for (uintptr_t at : rule.resume) {
    if (at != 0) return true;
  }
  return false;
}

void TakeOutLocked() {
  g_rule_count.store(0, std::memory_order_release);
  if (g_handler) {
    RemoveVectoredExceptionHandler(g_handler);
    g_handler = nullptr;
  }
  // A thread may have entered the handler before it came out: let it leave our code.
  for (int i = 0; i < 200 && g_in_flight.load(std::memory_order_acquire) != 0; ++i) Sleep(1);
  Sleep(5);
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
  for (size_t i = 0; i < rules.size(); ++i) g_rules[i] = rules[i];
  for (Slot& slot : g_slots) {
    slot.ready.store(false);
    slot.count.store(0);
    slot.first = Trip();
    slot.key_rbx.store(0);
    slot.key_rule.store(0);
  }
  g_stepped.store(0);
  g_refused.store(0);
  g_rule_count.store(rules.size(), std::memory_order_release);
  // First in the chain: before any handler of the host's that might end the process.
  g_handler = AddVectoredExceptionHandler(1, Handler);
  if (!g_handler) {
    g_rule_count.store(0);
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
