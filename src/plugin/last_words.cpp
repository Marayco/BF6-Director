#include "plugin/last_words.h"

#include <windows.h>

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "core/last_words.h"
#include "plugin/log.h"

namespace bf6d::last_words {
namespace {

using SignalHandler = void(__cdecl*)(int);

SignalHandler g_before = SIG_DFL;
std::atomic<bool> g_in{false};
std::atomic<bool> g_spoken{false};

constexpr ULONG kMostFrames = 48;

void __cdecl OnAbort(int) {
  // Once: a second abort on another thread meanwhile only waits for the process to end.
  if (g_spoken.exchange(true)) return;
  char head[160];
  std::snprintf(head, sizeof(head),
                "fatal: abort on thread %lu (std::terminate: an exception nobody caught, a thread let go while "
                "joinable, or a lock taken twice); the stack, innermost first, names bf6director.map:",
                GetCurrentThreadId());
  log::Fatal(head);
  void* frames[kMostFrames] = {};
  const USHORT count = RtlCaptureStackBackTrace(0, kMostFrames, frames, nullptr);
  for (USHORT i = 0; i < count; ++i) {
    const auto address = reinterpret_cast<uintptr_t>(frames[i]);
    HMODULE module = nullptr;
    char path[MAX_PATH] = {};
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(frames[i]), &module) &&
        module) {
      GetModuleFileNameA(module, path, MAX_PATH);
    }
    log::Fatal(StackFrameLine(i, address, path, reinterpret_cast<uintptr_t>(module)).c_str());
  }
  // Back to abort, which ends the process.
}

}  // namespace

void Install() {
  if (g_in.exchange(true)) return;
  g_before = std::signal(SIGABRT, OnAbort);
  if (g_before == SIG_ERR) g_before = SIG_DFL;
}

void Uninstall() {
  if (!g_in.exchange(false)) return;
  std::signal(SIGABRT, g_before);
}

void DieForTest(bool terminate) {
  // The last words as in any abort, but then a plain exit (code 3) instead of a report to Windows: a
  // crash dump for every test run would push the game's own dumps out of the folder they share.
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
  if (terminate) {
    // A std::thread let go while joinable ends the process through std::terminate.
    std::thread left([] {});
  }
  std::abort();
}

}  // namespace bf6d::last_words
