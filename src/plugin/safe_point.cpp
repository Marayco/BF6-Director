#include "plugin/safe_point.h"

#include <windows.h>

#include <atomic>
#include <memory>
#include <mutex>

#include "core/call_queue.h"
#include "plugin/log.h"
#include "kinhook/core/memory.hpp"
#include "kinhook/hooks/mid_hook.hpp"

namespace bf6d::safe_point {
namespace {

constexpr size_t kMaxProbes = 8;

struct Probe {
  kinhook::hooks::MidHook hook;
  uintptr_t address = 0;
  std::atomic<uint64_t> hits{0};
  std::atomic<uint32_t> thread{0};
  std::atomic<uint64_t> rcx{0};
  std::atomic<uint64_t> rdx{0};
  std::atomic<bool> wanted{false};   // a call is waiting: only then does a pass take the lock
  std::atomic<uint32_t> call_thread{0};
  CallQueue queue;
};

// Probes live in fixed slots for the life of the plugin: the hook hands the slot's address
// to every pass, so a slot is never freed while a hook could still name it.
std::mutex g_mutex;
std::unique_ptr<Probe> g_probes[kMaxProbes];

void OnPass(kinhook::hooks::MidHookContext& context, void* user) {
  auto* probe = static_cast<Probe*>(user);
  probe->hits.fetch_add(1, std::memory_order_relaxed);
  probe->thread.store(GetCurrentThreadId(), std::memory_order_relaxed);
  probe->rcx.store(context.rcx, std::memory_order_relaxed);
  probe->rdx.store(context.rdx, std::memory_order_relaxed);
  if (!probe->wanted.load(std::memory_order_acquire)) return;
  probe->queue.Drain([probe](const CallQueue::Call& call, uint64_t* value, uint32_t* fault) {
    probe->call_thread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    return GuardedCall(call.function, call.args, value, fault);
  });
}

Probe* Find(uintptr_t address) {
  for (auto& probe : g_probes) {
    if (probe && probe->address == address && probe->hook.installed()) return probe.get();
  }
  return nullptr;
}

}  // namespace

// On its own, so the structured exception handling has no C++ objects to unwind around it.
bool GuardedCall(uint64_t function, const uint64_t* args, uint64_t* value, uint32_t* fault) {
  using Function = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t);
  __try {
    *value = reinterpret_cast<Function>(function)(args[0], args[1], args[2], args[3]);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    *fault = GetExceptionCode();
    return false;
  }
}

bool IsCode(uintptr_t address) {
  MEMORY_BASIC_INFORMATION mbi{};
  if (!VirtualQuery(reinterpret_cast<LPCVOID>(address), &mbi, sizeof(mbi))) return false;
  if (mbi.State != MEM_COMMIT) return false;
  const DWORD protect = mbi.Protect & 0xFF;
  return protect == PAGE_EXECUTE || protect == PAGE_EXECUTE_READ || protect == PAGE_EXECUTE_READWRITE ||
         protect == PAGE_EXECUTE_WRITECOPY;
}

bool Add(uintptr_t address, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (Find(address)) {
    *error = "there is already a probe at that address";
    return false;
  }
  if (!IsCode(address)) {
    *error = "that address is not code";
    return false;
  }
  std::unique_ptr<Probe>* slot = nullptr;
  for (auto& probe : g_probes) {
    if (!probe || !probe->hook.installed()) {
      slot = &probe;
      break;
    }
  }
  if (!slot) {
    *error = "all probe slots are in use";
    return false;
  }
  // A used slot is replaced, not reused: a pass still on its way out of the old hook keeps
  // a valid object until the old hook's own removal has drained it.
  auto probe = std::make_unique<Probe>();
  probe->address = address;
  kinhook::hooks::MidHookConfig config;
  config.name = "probe " + kinhook::HexAddress(address);
  config.target = address;
  config.callback = &OnPass;
  config.user_data = probe.get();
  const kinhook::Status status = probe->hook.Install(config);
  if (!status) {
    *error = std::string("cannot hook: ") + kinhook::StatusCodeName(status.code) +
             (status.detail.empty() ? "" : " (" + status.detail + ")");
    return false;
  }
  log::Line("probe installed at %s", kinhook::HexAddress(address).c_str());
  *slot = std::move(probe);
  return true;
}

bool Remove(uintptr_t address, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Probe* probe = Find(address);
  if (!probe) {
    *error = "no probe at that address";
    return false;
  }
  const kinhook::Status status = probe->hook.Remove();
  if (!status) {
    *error = std::string("cannot remove: ") + kinhook::StatusCodeName(status.code) +
             (status.detail.empty() ? "" : " (" + status.detail + ")");
    return false;
  }
  log::Line("probe removed from %s", kinhook::HexAddress(address).c_str());
  return true;
}

std::vector<ProbeInfo> List() {
  std::lock_guard<std::mutex> lock(g_mutex);
  std::vector<ProbeInfo> out;
  for (auto& probe : g_probes) {
    if (!probe || !probe->hook.installed()) continue;
    ProbeInfo info;
    info.address = probe->address;
    info.hits = probe->hits.load();
    info.thread = probe->thread.load();
    info.rcx = probe->rcx.load();
    info.rdx = probe->rdx.load();
    out.push_back(info);
  }
  return out;
}

bool RemoveAll() {
  std::lock_guard<std::mutex> lock(g_mutex);
  bool clean = true;
  for (auto& probe : g_probes) {
    if (!probe || !probe->hook.installed()) continue;
    const kinhook::Status status = probe->hook.Remove();
    if (!status) {
      clean = false;
      log::Line("probe at %s could not be removed: %s", kinhook::HexAddress(probe->address).c_str(),
                kinhook::StatusCodeName(status.code));
    }
  }
  return clean;
}

CallStatus Call(uintptr_t probe_address, uintptr_t function, const uint64_t args[4], uint32_t timeout_ms,
                uint64_t* value, uint32_t* fault, uint32_t* thread) {
  Probe* probe = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    probe = Find(probe_address);
  }
  if (!probe) return CallStatus::NoProbe;

  CallQueue::Call call;
  call.function = function;
  for (int i = 0; i < 4; ++i) call.args[i] = args[i];
  probe->wanted.store(true, std::memory_order_release);
  const CallQueue::Result result = probe->queue.Submit(call, timeout_ms);
  probe->wanted.store(false, std::memory_order_release);

  *thread = probe->call_thread.load();
  switch (result.outcome) {
    case CallQueue::Outcome::Done:
      *value = result.value;
      return CallStatus::Done;
    case CallQueue::Outcome::Faulted:
      *fault = result.fault;
      return CallStatus::Faulted;
    case CallQueue::Outcome::TimedOut:
      break;
  }
  return CallStatus::TimedOut;
}

}  // namespace bf6d::safe_point
