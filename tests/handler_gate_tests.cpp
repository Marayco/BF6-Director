#include "core/handler_gate.h"

#include <windows.h>
#include <intrin.h>

#include <atomic>
#include <cstdint>
#include <cstring>

#include "check.h"
#include "core/fault_skip.h"

using namespace bf6d;

// The gate written into executable memory of the test's own, with its function entry registered as
// the plugin registers it, and called in-process: directly, and by Windows as a vectored handler.
namespace {

struct Gate {
  uint8_t* code = nullptr;
  size_t length = 0;
  HandlerGateWords words{};
  bool unwinds = false;

  Gate() {
    code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!code) return;
    std::memset(code, 0xCC, 4096);
    length = WriteHandlerGate(code, &words);
    DWORD old = 0;
    VirtualProtect(code, 4096, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), code, 4096);
    if (Usable()) {
      unwinds = RtlAddFunctionTable(reinterpret_cast<PRUNTIME_FUNCTION>(code + kHandlerGateFunctionAt), 1,
                                    reinterpret_cast<DWORD64>(code)) != FALSE;
    }
  }
  ~Gate() {
    if (unwinds) RtlDeleteFunctionTable(reinterpret_cast<PRUNTIME_FUNCTION>(code + kHandlerGateFunctionAt));
    if (code) VirtualFree(code, 0, MEM_RELEASE);
  }
  Gate(const Gate&) = delete;
  Gate& operator=(const Gate&) = delete;

  bool Usable() const { return code && length > 0 && length <= kHandlerGateSize; }
  PVECTORED_EXCEPTION_HANDLER Entry() const { return reinterpret_cast<PVECTORED_EXCEPTION_HANDLER>(code); }
  void Open(PVECTORED_EXCEPTION_HANDLER handler) { words.handler = reinterpret_cast<uint64_t>(handler); }
  void Close() { words.handler = 0; }
};

// What the handler behind the gate saw.
struct Seen {
  int calls = 0;
  EXCEPTION_POINTERS* info = nullptr;
  DWORD code = 0;
  uint64_t in_flight = 0;      // the gate's count while the handler ran
  uintptr_t return_slot = 0;   // where its return address sat
  bool unwound = false;
  DWORD64 two_up = 0;          // two frames up from the handler: through the gate into its caller
  LONG answer = EXCEPTION_CONTINUE_SEARCH;
};
Seen g_seen;
const HandlerGateWords* g_words = nullptr;

__declspec(noinline) LONG CALLBACK Handler(EXCEPTION_POINTERS* info) {
  ++g_seen.calls;
  g_seen.info = info;
  g_seen.code = info && info->ExceptionRecord ? info->ExceptionRecord->ExceptionCode : 0;
  g_seen.in_flight = g_words ? g_words->in_flight : 0;
  g_seen.return_slot = reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
  CONTEXT context{};
  RtlCaptureContext(&context);
  g_seen.unwound = fault_skip::Unwind(&context, 2);
  g_seen.two_up = context.Rip;
  return g_seen.answer;
}

uint64_t Address(const void* p) { return reinterpret_cast<uint64_t>(p); }

// Where a function's code starts, past an incremental-link jump thunk.
uint64_t CodeOf(const void* function) {
  const auto* at = static_cast<const uint8_t*>(function);
  if (at[0] == 0xE9) {
    int32_t to = 0;
    std::memcpy(&to, at + 1, sizeof(to));
    return Address(at) + 5 + static_cast<int64_t>(to);
  }
  return Address(at);
}

volatile int g_after = 0;

// Calls the gate from code of its own, with work after the call (no tail call), so the return
// address the gate is left for lies inside it.
__declspec(noinline) LONG CallThroughGate(const Gate& gate, EXCEPTION_POINTERS* info) {
  const LONG answer = gate.Entry()(info);
  g_after = g_after + 1;
  return answer;
}

struct Fault {
  EXCEPTION_RECORD record{};
  CONTEXT context{};
  EXCEPTION_POINTERS info{};
  Fault() {
    record.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
    info.ExceptionRecord = &record;
    info.ContextRecord = &context;
  }
};

void Begin(const Gate& gate, LONG answer) {
  g_seen = Seen();
  g_seen.answer = answer;
  g_words = &gate.words;
}

// Closed, it answers "not mine" and calls nothing: what a thread finds that Windows sent to it just
// as the plugin's handler came out.
void AClosedGateAnswersWithoutCalling() {
  Gate gate;
  CHECK(gate.Usable());
  if (!gate.Usable()) return;
  Begin(gate, EXCEPTION_CONTINUE_EXECUTION);
  Fault fault;
  CHECK(gate.Entry()(&fault.info) == EXCEPTION_CONTINUE_SEARCH);
  CHECK(g_seen.calls == 0);
  CHECK(gate.words.in_flight == 0);
}

// Open, it calls the handler with the same pointers, counted in while it runs, with the stack
// 16-byte aligned at the call, and gives back its answer, all 32 bits of it.
void AnOpenGateCallsTheHandlerAndGivesItsAnswer() {
  Gate gate;
  CHECK(gate.Usable());
  if (!gate.Usable()) return;
  Begin(gate, EXCEPTION_CONTINUE_EXECUTION);
  gate.Open(&Handler);
  Fault fault;
  CHECK(CallThroughGate(gate, &fault.info) == EXCEPTION_CONTINUE_EXECUTION);
  CHECK(g_seen.calls == 1);
  CHECK(g_seen.info == &fault.info);
  CHECK(g_seen.code == EXCEPTION_ACCESS_VIOLATION);
  CHECK(g_seen.in_flight == 1);
  CHECK((g_seen.return_slot & 15) == 8);
  CHECK(gate.words.in_flight == 0);
  g_seen.answer = 0x5A5A1234;
  CHECK(gate.Entry()(&fault.info) == 0x5A5A1234);
  CHECK(g_seen.calls == 2);
  CHECK(gate.words.in_flight == 0);
  // Closed again: not called.
  gate.Close();
  CHECK(gate.Entry()(&fault.info) == EXCEPTION_CONTINUE_SEARCH);
  CHECK(g_seen.calls == 2);
  CHECK(gate.words.in_flight == 0);
}

// A stack walk from inside the handler goes through the gate to the code that called it (a fault
// in the handler, a crash dump): the gate's unwind data is found and right.
void AStackWalkGoesThroughTheGate() {
  Gate gate;
  CHECK(gate.Usable());
  if (!gate.Usable()) return;
  CHECK(gate.unwinds);
  DWORD64 base = 0;
  const PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(Address(gate.code) + 20, &base, nullptr);
  CHECK(function != nullptr && base == Address(gate.code));
  if (function) CHECK(function->BeginAddress == 0 && function->EndAddress > 20);
  Begin(gate, EXCEPTION_CONTINUE_SEARCH);
  gate.Open(&Handler);
  Fault fault;
  CallThroughGate(gate, &fault.info);
  CHECK(g_seen.calls == 1);
  CHECK(g_seen.unwound);
  const uint64_t caller = CodeOf(reinterpret_cast<const void*>(&CallThroughGate));
  CHECK(g_seen.two_up > caller && g_seen.two_up < caller + 0x100);
}

// The gate touches no non-volatile register and nothing of its caller's stack: values the caller
// keeps across the call are there after it, open or closed.
volatile int g_salt = 3;

uint64_t Mixed(uint64_t r, int k) {
  const uint64_t salt = static_cast<uint64_t>(g_salt);
  const uint64_t n = static_cast<uint64_t>(k);
  const uint64_t a = n * 3 + salt, b = (n * 5) ^ salt, c = n * 9 - salt, d = n * 21 + (salt << 1),
                 e = n * 33 - (salt << 2), f = (n * 7) ^ (salt << 3);
  return (r ^ a) * 3 + (r + b) * c - (r ^ d) + (r & e) + (r | f);
}

__declspec(noinline) uint64_t KeepAcross(const Gate& gate, EXCEPTION_POINTERS* info, int k) {
  const uint64_t salt = static_cast<uint64_t>(g_salt);
  const uint64_t n = static_cast<uint64_t>(k);
  const uint64_t a = n * 3 + salt, b = (n * 5) ^ salt, c = n * 9 - salt, d = n * 21 + (salt << 1),
                 e = n * 33 - (salt << 2), f = (n * 7) ^ (salt << 3);
  const uint64_t r = static_cast<uint32_t>(gate.Entry()(info));
  return (r ^ a) * 3 + (r + b) * c - (r ^ d) + (r & e) + (r | f);
}

void TheCallersValuesSurvive() {
  Gate gate;
  CHECK(gate.Usable());
  if (!gate.Usable()) return;
  Fault fault;
  Begin(gate, 0x1234);
  CHECK(KeepAcross(gate, &fault.info, 11) == Mixed(0, 11));
  gate.Open(&Handler);
  CHECK(KeepAcross(gate, &fault.info, 13) == Mixed(0x1234, 13));
  CHECK(g_seen.calls == 1);
}

// Raised for real: Windows calls the gate as a vectored handler with the exception's own pointers.
constexpr DWORD kOwnCode = 0xE0B6D001;

bool Raised(DWORD code = kOwnCode) {
  __try {
    RaiseException(code, 0, 0, nullptr);
    return false;
  } __except (GetExceptionCode() == code ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
    return true;
  }
}

void WindowsCallsItAsAVectoredHandler() {
  Gate gate;
  CHECK(gate.Usable());
  if (!gate.Usable()) return;
  Begin(gate, EXCEPTION_CONTINUE_SEARCH);
  gate.Open(&Handler);
  const PVOID registered = AddVectoredExceptionHandler(1, gate.Entry());
  CHECK(registered != nullptr);
  if (!registered) return;
  CHECK(Raised());
  CHECK(g_seen.calls == 1);
  CHECK(g_seen.code == kOwnCode);
  CHECK(g_seen.in_flight == 1);
  CHECK(gate.words.in_flight == 0);
  gate.Close();
  CHECK(Raised());
  CHECK(g_seen.calls == 1);
  CHECK(gate.words.in_flight == 0);
  RemoveVectoredExceptionHandler(registered);
}

// A gate of one's own (VectoredGate), as fault_skip and data_watch keep theirs. The handler behind it
// counts every call it gets and holds a call of kHoldCode until let go.
constexpr DWORD kHoldCode = 0xE0B6D002;
std::atomic<int> g_counted{0};
HANDLE g_held = nullptr;      // set when a call is held
HANDLE g_let_go = nullptr;

LONG CALLBACK Counting(EXCEPTION_POINTERS* info) {
  g_counted.fetch_add(1);
  if (info->ExceptionRecord->ExceptionCode == kHoldCode) {
    SetEvent(g_held);
    WaitForSingleObject(g_let_go, INFINITE);
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

bool OutsideEveryModule(uintptr_t address) {
  HMODULE module = nullptr;
  return !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                             reinterpret_cast<LPCWSTR>(address), &module);
}

bool StillCode(uintptr_t address) {
  MEMORY_BASIC_INFORMATION memory{};
  return VirtualQuery(reinterpret_cast<const void*>(address), &memory, sizeof(memory)) == sizeof(memory) &&
         memory.State == MEM_COMMIT && memory.Protect == PAGE_EXECUTE_READ;
}

// Made at the first Install outside every module, in the chain and open while in; out and closed
// after Uninstall, its code still there, and a thread late into it does not reach the handler; in
// again with the same code.
void AGateOfOnesOwnIsClosedOnceOut() {
  VectoredGate gate;
  CHECK(!gate.in_chain() && !gate.open() && gate.code() == 0);
  g_counted = 0;
  CHECK(gate.Install(&Counting, true));
  const uintptr_t code = gate.code();
  CHECK(code != 0);
  CHECK(gate.in_chain() && gate.open());
  CHECK(OutsideEveryModule(code));
  CHECK(Raised());
  CHECK(g_counted == 1);
  CHECK(gate.in_flight() == 0);
  gate.Uninstall();
  CHECK(!gate.in_chain() && !gate.open());
  CHECK(gate.code() == code);
  CHECK(StillCode(code));
  CHECK(Raised());
  CHECK(g_counted == 1);
  Fault fault;
  CHECK(reinterpret_cast<PVECTORED_EXCEPTION_HANDLER>(code)(&fault.info) == EXCEPTION_CONTINUE_SEARCH);
  CHECK(g_counted == 1);
  CHECK(gate.Install(&Counting, true));
  CHECK(gate.code() == code && gate.in_chain() && gate.open());
  CHECK(Raised());
  CHECK(g_counted == 2);
  gate.Uninstall();
  CHECK(!gate.in_chain() && !gate.open());
}

DWORD WINAPI RaiseAndBeHeld(void*) {
  Raised(kHoldCode);
  return 0;
}

DWORD WINAPI UninstallTheGate(void* gate) {
  static_cast<VectoredGate*>(gate)->Uninstall();
  return 0;
}

// Uninstall closes the gate first and then waits, with no time limit, for a call that found it
// open: while it waits the gate reads closed and a thread Windows sends to it does not get in.
void UninstallClosesThenWaitsForACallInTheHandler() {
  g_held = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  g_let_go = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  VectoredGate gate;
  g_counted = 0;
  CHECK(gate.Install(&Counting, true));
  const HANDLE raising = CreateThread(nullptr, 0, RaiseAndBeHeld, nullptr, 0, nullptr);
  CHECK(raising != nullptr);
  CHECK(WaitForSingleObject(g_held, 10000) == WAIT_OBJECT_0);
  CHECK(gate.in_flight() == 1);
  const HANDLE uninstalling = CreateThread(nullptr, 0, UninstallTheGate, &gate, 0, nullptr);
  CHECK(uninstalling != nullptr);
  CHECK(WaitForSingleObject(uninstalling, 2000) == WAIT_TIMEOUT);
  CHECK(!gate.open());
  Fault fault;
  CHECK(reinterpret_cast<PVECTORED_EXCEPTION_HANDLER>(gate.code())(&fault.info) == EXCEPTION_CONTINUE_SEARCH);
  CHECK(g_counted == 1);
  SetEvent(g_let_go);
  CHECK(WaitForSingleObject(uninstalling, 10000) == WAIT_OBJECT_0);
  CHECK(WaitForSingleObject(raising, 10000) == WAIT_OBJECT_0);
  CHECK(gate.in_flight() == 0 && !gate.open() && !gate.in_chain());
  CHECK(g_counted == 1);
  if (uninstalling) CloseHandle(uninstalling);
  if (raising) CloseHandle(raising);
  CloseHandle(g_let_go);
  CloseHandle(g_held);
}

// Two gates of their own (fault_skip's and data_watch's) do not share their state.
void TwoGatesAreTwo() {
  VectoredGate first, second;
  g_counted = 0;
  CHECK(first.Install(&Counting, true));
  CHECK(second.Install(&Counting, false));
  CHECK(first.code() != 0 && second.code() != 0 && first.code() != second.code());
  CHECK(Raised());
  CHECK(g_counted == 2);
  first.Uninstall();
  CHECK(!first.open() && second.open() && second.in_chain());
  CHECK(Raised());
  CHECK(g_counted == 3);
  second.Uninstall();
  CHECK(!second.open() && !second.in_chain());
  CHECK(Raised());
  CHECK(g_counted == 3);
}

}  // namespace

int main() {
  AClosedGateAnswersWithoutCalling();
  AnOpenGateCallsTheHandlerAndGivesItsAnswer();
  AStackWalkGoesThroughTheGate();
  TheCallersValuesSurvive();
  WindowsCallsItAsAVectoredHandler();
  AGateOfOnesOwnIsClosedOnceOut();
  TwoGatesAreTwo();
  UninstallClosesThenWaitsForACallInTheHandler();
  return test::Finish("handler_gate_tests");
}
