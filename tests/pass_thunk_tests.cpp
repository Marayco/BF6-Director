#include <windows.h>

#include <intrin.h>

#include <cstdint>
#include <cstring>

#include "check.h"
#include "core/pass_thunk.h"

using namespace bf6d;

namespace {

struct Seen {
  int calls = 0;
  void* context = nullptr;
  void* first = nullptr;
  uintptr_t stack = 0;
};

Seen g_seen;

// Something for the callback to do that uses the registers arguments travel in.
__declspec(noinline) double Churn(double a, double b, double c, double d, uint64_t e, uint64_t f) {
  return a * 3.5 + b * 7.25 + c * 11.125 + d * 13.0625 + static_cast<double>(e * 31 + f * 17);
}

volatile double g_sink = 0;

void OnPass(void* context, void* first) {
  ++g_seen.calls;
  g_seen.context = context;
  g_seen.first = first;
  g_seen.stack = reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
  g_sink = Churn(9.5, 8.5, 7.5, 6.5, 0xDEAD, 0xBEEF);
}

// Integers and floating-point values in every register position, and two on the stack.
__declspec(noinline) uint64_t Mixed(uint64_t a, double b, uint64_t c, double d, uint64_t e, double f) {
  return a * 1000003 + static_cast<uint64_t>(b * 4) * 10007 + c * 101 + static_cast<uint64_t>(d * 8) * 13 + e * 7 +
         static_cast<uint64_t>(f * 16);
}

__declspec(noinline) double Floats(double a, double b, double c, double d) { return a + b * 10 + c * 100 + d * 1000; }

__declspec(noinline) uint64_t Ints(uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
  return a ^ (b << 8) ^ (c << 16) ^ (d << 24);
}

// The thunk as it would sit in front of `original`, in executable memory.
void* Place(PassCallback callback, void* context, void* original) {
  auto* page = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
  if (!page) return nullptr;
  std::memset(page, 0xCC, 4096);
  const size_t size = WritePassThunk(page, callback, context, reinterpret_cast<uint64_t>(original));
  CHECK(size > 0 && size <= kPassThunkSize);
  FlushInstructionCache(GetCurrentProcess(), page, 4096);
  return page;
}

void TestTheCallbackIsToldWhoPassed() {
  g_seen = Seen{};
  int context = 0;
  auto thunk = reinterpret_cast<uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t)>(Place(&OnPass, &context, &Ints));
  thunk(0x1111, 2, 3, 4);
  CHECK(g_seen.calls == 1);
  CHECK(g_seen.context == &context);
  CHECK(g_seen.first == reinterpret_cast<void*>(0x1111));
  thunk(0x2222, 2, 3, 4);
  CHECK(g_seen.calls == 2);
  CHECK(g_seen.first == reinterpret_cast<void*>(0x2222));
}

void TestIntegerArgumentsAndResultPassThrough() {
  g_seen = Seen{};
  auto thunk = reinterpret_cast<uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t)>(Place(&OnPass, nullptr, &Ints));
  CHECK(thunk(0xA1, 0xB2, 0xC3, 0xD4) == Ints(0xA1, 0xB2, 0xC3, 0xD4));
  CHECK(g_seen.calls == 1);
}

void TestFloatingPointArgumentsAndResultPassThrough() {
  g_seen = Seen{};
  auto thunk = reinterpret_cast<double (*)(double, double, double, double)>(Place(&OnPass, nullptr, &Floats));
  CHECK(thunk(1.5, 2.5, 3.5, 4.5) == Floats(1.5, 2.5, 3.5, 4.5));
  CHECK(g_seen.calls == 1);
}

void TestMixedAndStackArgumentsPassThrough() {
  g_seen = Seen{};
  auto thunk =
      reinterpret_cast<uint64_t (*)(uint64_t, double, uint64_t, double, uint64_t, double)>(Place(&OnPass, nullptr, &Mixed));
  CHECK(thunk(7, 2.25, 9, 4.125, 11, 6.5) == Mixed(7, 2.25, 9, 4.125, 11, 6.5));
  CHECK(g_seen.calls == 1);
}

void TestTheCallbackRunsOnAnAlignedStack() {
  // The callback is ordinary compiled code: it may use aligned stores, so the stack it is
  // entered on has to be where a call would have left it.
  g_seen = Seen{};
  auto thunk = reinterpret_cast<uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t)>(Place(&OnPass, nullptr, &Ints));
  thunk(1, 2, 3, 4);
  CHECK(g_seen.calls == 1);
  CHECK((g_seen.stack & 0xF) == 8);
}

void TestItFitsItsSlot() {
  uint8_t buffer[kPassThunkSize + 16];
  std::memset(buffer, 0xEE, sizeof(buffer));
  const size_t size = WritePassThunk(buffer, &OnPass, nullptr, 0x1122334455667788ull);
  CHECK(size > 0 && size <= kPassThunkSize);
  bool untouched = true;
  for (size_t i = kPassThunkSize; i < sizeof(buffer); ++i) untouched = untouched && buffer[i] == 0xEE;
  CHECK(untouched);
}

}  // namespace

int main() {
  TestTheCallbackIsToldWhoPassed();
  TestIntegerArgumentsAndResultPassThrough();
  TestFloatingPointArgumentsAndResultPassThrough();
  TestMixedAndStackArgumentsPassThrough();
  TestTheCallbackRunsOnAnAlignedStack();
  TestItFitsItsSlot();
  return test::Finish("pass_thunk_tests");
}
