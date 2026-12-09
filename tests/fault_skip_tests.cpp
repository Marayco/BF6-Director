#include "core/fault_skip.h"

#include <intrin.h>
#include <windows.h>

#include <cstdint>

#include "check.h"

using namespace bf6d;

// Three functions as the host's crash had them: the innermost reads through a null pointer, the
// one above keeps values of its own in the registers the caller's values were saved from, and
// the outermost keeps values across the call. A right unwind gives the outermost its own values
// back; a wrong one leaves it the middle one's.
namespace {

volatile int g_salt = 3;
uintptr_t g_resume = 0;   // the return address in Outer after its call of Middle

__declspec(noinline) int Inner(volatile int* p) { return *p + 1; }
__declspec(noinline) int OtherInner(volatile int* p) { return *p * 2 + 5; }

__declspec(noinline) int Middle(volatile int* p, int k) {
  g_resume = reinterpret_cast<uintptr_t>(_ReturnAddress());
  const int salt = g_salt;
  const int a = k * 3 + salt, b = (k * 5) ^ salt, c = k * 9 - salt, d = k * 21 + (salt << 1);
  const int r = Inner(p);
  return r * a + b * c + d;
}

__declspec(noinline) int Outer(volatile int* p, int k) {
  const int salt = g_salt;
  const int x = k * 7 + salt, y = (k * 11) ^ salt, z = k * 13 - salt, w = k * 17 + (salt << 2);
  const int r = Middle(p, k + 1);
  return r + x + y + z + w;
}

int OuterWithoutMiddle(int k) {
  const int salt = g_salt;
  return k * 7 + salt + ((k * 11) ^ salt) + k * 13 - salt + k * 17 + (salt << 2);
}

// The fault reaches the host's own handling: false. No C++ objects here (__try).
bool Survives(int (*f)(volatile int*, int), volatile int* p, int k, int* out) {
  __try {
    *out = f(p, k);
    return true;
  } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                               : EXCEPTION_CONTINUE_SEARCH) {
    return false;
  }
}

bool SurvivesOther(volatile int* p, int* out) {
  __try {
    *out = OtherInner(p);
    return true;
  } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                               : EXCEPTION_CONTINUE_SEARCH) {
    return false;
  }
}

fault_skip::Rule InnerRule() {
  fault_skip::Rule rule;
  rule.rip_begin = reinterpret_cast<uintptr_t>(&Inner);
  rule.rip_end = rule.rip_begin + 16;
  rule.frames = 2;
  rule.resume[0] = g_resume;
  return rule;
}

bool Refuse(const CONTEXT&, const CONTEXT&) { return false; }
bool AcceptAZeroInRax(const CONTEXT& fault, const CONTEXT&) { return fault.Rcx == 0; }

// Learns Outer's return address with a good pointer first.
void Learn() {
  volatile int value = 4;
  CHECK(Outer(&value, 5) == (4 + 1) * (6 * 3 + g_salt) + ((6 * 5) ^ g_salt) * (6 * 9 - g_salt) +
                                6 * 21 + (g_salt << 1) + OuterWithoutMiddle(5));
  CHECK(g_resume != 0);
}

// The case of the host: the thread goes on in the caller of the function that read through
// null, which gets 0 back and keeps the values it held across the call.
void TheCallerGoesOnWithItsOwnValues() {
  CHECK(fault_skip::Install({InnerRule()}));
  int result = -1;
  CHECK(Survives(&Outer, nullptr, 9, &result));
  CHECK(result == OuterWithoutMiddle(9));
  const fault_skip::State state = fault_skip::Get();
  CHECK(state.on);
  CHECK(state.stepped == 1);
  CHECK(state.refused == 0);
  CHECK(state.trips.size() == 1);
  if (state.trips.size() == 1) {
    CHECK(state.trips[0].count == 1);
    CHECK(state.trips[0].resumed_at == g_resume);
    CHECK(state.trips[0].thread == GetCurrentThreadId());
  }
  // Again: the same trip, counted.
  CHECK(Survives(&Outer, nullptr, 2, &result));
  CHECK(result == OuterWithoutMiddle(2));
  CHECK(fault_skip::Get().stepped == 2);
  fault_skip::Uninstall();
}

// A fault at another instruction is the host's own business.
void AFaultElsewhereIsNotStepped() {
  CHECK(fault_skip::Install({InnerRule()}));
  int result = 0;
  CHECK(!SurvivesOther(nullptr, &result));
  CHECK(fault_skip::Get().stepped == 0);
  CHECK(fault_skip::Get().refused == 0);
  fault_skip::Uninstall();
}

// An unwind that does not land on the rule's return address is not trusted.
void ALandingElsewhereIsRefused() {
  fault_skip::Rule rule = InnerRule();
  rule.resume[0] = g_resume + 1;
  CHECK(fault_skip::Install({rule}));
  int result = 0;
  CHECK(!Survives(&Outer, nullptr, 9, &result));
  CHECK(fault_skip::Get().stepped == 0);
  CHECK(fault_skip::Get().refused == 1);
  fault_skip::Uninstall();
}

// Too few frames lands inside Middle, not on Outer's return address.
void TooFewFramesAreRefused() {
  fault_skip::Rule rule = InnerRule();
  rule.frames = 1;
  CHECK(fault_skip::Install({rule}));
  int result = 0;
  CHECK(!Survives(&Outer, nullptr, 9, &result));
  CHECK(fault_skip::Get().refused == 1);
  fault_skip::Uninstall();
}

// A rule's own test decides last.
void ARulesTestCanSayNo() {
  fault_skip::Rule rule = InnerRule();
  rule.accept = &Refuse;
  CHECK(fault_skip::Install({rule}));
  int result = 0;
  CHECK(!Survives(&Outer, nullptr, 9, &result));
  CHECK(fault_skip::Get().refused == 1);
  rule.accept = &AcceptAZeroInRax;   // Inner's pointer arrives in rcx
  CHECK(fault_skip::Install({rule}));
  CHECK(Survives(&Outer, nullptr, 9, &result));
  CHECK(result == OuterWithoutMiddle(9));
  fault_skip::Uninstall();
}

// Out again, the fault is the host's.
void AfterUninstallTheFaultIsTheHosts() {
  CHECK(fault_skip::Install({InnerRule()}));
  fault_skip::Uninstall();
  CHECK(!fault_skip::Get().on);
  int result = 0;
  CHECK(!Survives(&Outer, nullptr, 9, &result));
}

// The unwind runs while the frame is still there (as in a fault): after a return its stack is
// someone else's.
__declspec(noinline) bool CaptureAndUnwind(uintptr_t* back, DWORD64* landed) {
  *back = reinterpret_cast<uintptr_t>(_ReturnAddress());
  CONTEXT context{};
  RtlCaptureContext(&context);
  const bool ok = fault_skip::Unwind(&context, 1);
  *landed = context.Rip;
  return ok;
}

// Unwinding alone: one frame up from inside a function lands where it was called from.
void OneFrameUpIsTheReturnAddress() {
  uintptr_t back = 0;
  DWORD64 landed = 0;
  CHECK(CaptureAndUnwind(&back, &landed));
  CHECK(landed == back);
}

// Rules that cannot work are refused whole.
void BadRulesAreRefused() {
  fault_skip::Rule none = InnerRule();
  none.frames = 0;
  CHECK(!fault_skip::Install({none}));
  fault_skip::Rule empty = InnerRule();
  empty.rip_end = empty.rip_begin;
  CHECK(!fault_skip::Install({empty}));
  fault_skip::Rule nowhere = InnerRule();
  nowhere.resume[0] = 0;
  CHECK(!fault_skip::Install({nowhere}));
  CHECK(!fault_skip::Get().on);
}

// The code Windows calls is not the plugin's: it lies outside every module and is still there,
// executable, after Uninstall. Windows may send a thread to the handler just as it comes out, and
// that thread may run its first instruction only after the plugin is unmapped: it finds code there,
// which answers "not mine" without reaching the plugin, even for a fault at a rule's instruction.
// Uninstall empties the rules too, so the handler itself would answer "not mine" as well: only the
// gate's own state and its count of calls let through show that the gate was closed.
void TheCodeWindowsCallsOutlivesThePlugin() {
  CHECK(fault_skip::Install({InnerRule()}));
  const uintptr_t gate = fault_skip::Get().gate;
  CHECK(gate != 0);
  CHECK(fault_skip::Get().gate_open);
  HMODULE module = nullptr;
  CHECK(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(gate), &module));
  fault_skip::Uninstall();
  CHECK(!fault_skip::Get().gate_open);
  MEMORY_BASIC_INFORMATION memory{};
  CHECK(VirtualQuery(reinterpret_cast<const void*>(gate), &memory, sizeof(memory)) == sizeof(memory));
  CHECK(memory.State == MEM_COMMIT && memory.Protect == PAGE_EXECUTE_READ);
  CHECK(fault_skip::Get().gate == gate);
  // A thread late into it: an access violation at the rule's instruction.
  const uint64_t reached = fault_skip::Get().reached;
  EXCEPTION_RECORD record{};
  record.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
  CONTEXT context{};
  context.Rip = InnerRule().rip_begin;
  EXCEPTION_POINTERS info{&record, &context};
  CHECK(reinterpret_cast<PVECTORED_EXCEPTION_HANDLER>(gate)(&info) == EXCEPTION_CONTINUE_SEARCH);
  CHECK(context.Rip == InnerRule().rip_begin);
  CHECK(fault_skip::Get().stepped == 0 && fault_skip::Get().refused == 0);
  CHECK(fault_skip::Get().reached == reached);   // closed: the call never reached the handler
  // In again: the same code, open again, and a fault is let through to the handler (and counted).
  CHECK(fault_skip::Install({InnerRule()}));
  CHECK(fault_skip::Get().gate == gate);
  CHECK(fault_skip::Get().gate_open);
  int result = -1;
  CHECK(Survives(&Outer, nullptr, 9, &result));
  CHECK(result == OuterWithoutMiddle(9));
  CHECK(fault_skip::Get().reached == 1);
  fault_skip::Uninstall();
}

// A rule's test that holds the faulting thread until told: Uninstall must not return meanwhile.
HANDLE g_entered = nullptr;
HANDLE g_release = nullptr;

bool HoldThenAccept(const CONTEXT&, const CONTEXT&) {
  SetEvent(g_entered);
  WaitForSingleObject(g_release, INFINITE);
  return true;
}

struct Faulted {
  bool survived = false;
  int result = 0;
};

DWORD WINAPI FaultOnAThreadOfItsOwn(void* parameter) {
  auto* faulted = static_cast<Faulted*>(parameter);
  faulted->survived = Survives(&Outer, nullptr, 9, &faulted->result);
  return 0;
}

DWORD WINAPI UninstallOnAThreadOfItsOwn(void*) {
  fault_skip::Uninstall();
  return 0;
}

// Uninstall waits for a call in the handler however long it lasts: the plugin's code (the handler
// and a rule's test) must not be unmapped under a thread still in it. 4 s is longer than the wait
// that gave up after 200 sleeps of 1 ms (a 15.6 ms tick each: 3.1 s) could last. And it closes the
// gate before it waits, not after: a thread Windows sends to the gate meanwhile does not get in.
void UninstallWaitsForACallInFlightHoweverLongItLasts() {
  g_entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  g_release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  fault_skip::Rule rule = InnerRule();
  rule.accept = &HoldThenAccept;
  CHECK(fault_skip::Install({rule}));
  const uintptr_t gate = fault_skip::Get().gate;   // Get waits for Uninstall's lock: read it now
  Faulted faulted;
  const HANDLE faulting = CreateThread(nullptr, 0, FaultOnAThreadOfItsOwn, &faulted, 0, nullptr);
  CHECK(faulting != nullptr);
  CHECK(WaitForSingleObject(g_entered, 10000) == WAIT_OBJECT_0);
  const HANDLE uninstalling = CreateThread(nullptr, 0, UninstallOnAThreadOfItsOwn, nullptr, 0, nullptr);
  CHECK(uninstalling != nullptr);
  CHECK(WaitForSingleObject(uninstalling, 4000) == WAIT_TIMEOUT);
  // Uninstall is waiting now. A thread late into the gate: an access violation at the rule's instruction.
  EXCEPTION_RECORD record{};
  record.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
  CONTEXT context{};
  context.Rip = rule.rip_begin;
  EXCEPTION_POINTERS info{&record, &context};
  CHECK(reinterpret_cast<PVECTORED_EXCEPTION_HANDLER>(gate)(&info) == EXCEPTION_CONTINUE_SEARCH);
  SetEvent(g_release);
  CHECK(WaitForSingleObject(uninstalling, 10000) == WAIT_OBJECT_0);
  CHECK(WaitForSingleObject(faulting, 10000) == WAIT_OBJECT_0);
  CHECK(faulted.survived);
  CHECK(faulted.result == OuterWithoutMiddle(9));
  CHECK(!fault_skip::Get().on);
  CHECK(!fault_skip::Get().gate_open);
  CHECK(fault_skip::Get().reached == 1);   // the held call only: the late one found the gate closed
  CloseHandle(uninstalling);
  CloseHandle(faulting);
  CloseHandle(g_release);
  CloseHandle(g_entered);
}

}  // namespace

int main() {
  Learn();
  TheCallerGoesOnWithItsOwnValues();
  AFaultElsewhereIsNotStepped();
  ALandingElsewhereIsRefused();
  TooFewFramesAreRefused();
  ARulesTestCanSayNo();
  AfterUninstallTheFaultIsTheHosts();
  OneFrameUpIsTheReturnAddress();
  BadRulesAreRefused();
  TheCodeWindowsCallsOutlivesThePlugin();
  // Last: a wait that never ended would hold every later Install.
  UninstallWaitsForACallInFlightHoweverLongItLasts();
  return test::Finish("fault_skip_tests");
}
