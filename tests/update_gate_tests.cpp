#include "core/update_gate.h"

#include <windows.h>
#include <intrin.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "check.h"

using namespace bf6d;

// A component and its part laid out as the game's skeleton has them: the part pointer at 0x100 of
// the component, the part's world index at 0x220 of the part (-1: out of its world).
namespace {

constexpr uint32_t kPartAt = 0x100;
constexpr uint32_t kIndexAt = 0x220;

struct Part {
  uint8_t before[kIndexAt];
  int32_t index;
};

struct Component {
  uint8_t before[kPartAt];
  Part* part;
};

static_assert(offsetof(Part, index) == kIndexAt, "the part's index sits where the game keeps it");
static_assert(offsetof(Component, part) == kPartAt, "the component's part sits where the game keeps it");

int g_calls = 0;
uint64_t g_args[6] = {};

// The update the gate stands in front of. Six arguments: the last two come on the stack, so a gate
// that touched the stack would hand over the wrong ones.
__declspec(noinline) uint64_t Update(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
  ++g_calls;
  g_args[0] = a;
  g_args[1] = b;
  g_args[2] = c;
  g_args[3] = d;
  g_args[4] = e;
  g_args[5] = f;
  return a ^ 0x5151;
}

// Floating-point arguments pass through too (the gate touches only rax and the flags).
double g_float_seen = 0;
__declspec(noinline) uint64_t FloatUpdate(uint64_t a, double x, uint64_t c, double y) {
  ++g_calls;
  g_float_seen = x * 1000 + y;
  return a + c;
}

using Update6 = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
using UpdateF = uint64_t (*)(uint64_t, double, uint64_t, double);

struct Gate {
  uint8_t* code = nullptr;
  size_t length = 0;
  UpdateGateCounters counters{};

  Gate(uint64_t original) {
    code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!code) return;
    std::memset(code, 0xCC, 4096);
    length = WriteUpdateGate(code, original, kPartAt, kIndexAt, &counters);
    DWORD old = 0;
    VirtualProtect(code, 4096, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), code, 4096);
  }
  ~Gate() {
    if (code) VirtualFree(code, 0, MEM_RELEASE);
  }
  bool Usable() const { return code && length > 0 && length <= kUpdateGateSize; }
};

uint64_t Address(const void* p) { return reinterpret_cast<uint64_t>(p); }

void ALivePartIsUpdated() {
  Gate gate(Address(reinterpret_cast<const void*>(&Update)));
  CHECK(gate.Usable());
  if (!gate.Usable()) return;
  Part part{};
  part.index = 7;
  Component component{};
  component.part = &part;
  g_calls = 0;
  const uint64_t result = reinterpret_cast<Update6>(gate.code)(Address(&component), 2, 3, 4, 5, 6);
  CHECK(g_calls == 1);
  CHECK(result == (Address(&component) ^ 0x5151));
  CHECK(g_args[0] == Address(&component));
  CHECK(g_args[1] == 2 && g_args[2] == 3 && g_args[3] == 4);
  CHECK(g_args[4] == 5 && g_args[5] == 6);
  CHECK(gate.counters.skipped == 0);
  CHECK(gate.counters.last == 0);
}

void APartIndexOfZeroIsAlive() {
  Gate gate(Address(reinterpret_cast<const void*>(&Update)));
  if (!gate.Usable()) return;
  Part part{};
  part.index = 0;
  Component component{};
  component.part = &part;
  g_calls = 0;
  reinterpret_cast<Update6>(gate.code)(Address(&component), 0, 0, 0, 0, 0);
  CHECK(g_calls == 1);
  CHECK(gate.counters.skipped == 0);
}

void AMissingPartIsSkipped() {
  Gate gate(Address(reinterpret_cast<const void*>(&Update)));
  CHECK(gate.Usable());
  if (!gate.Usable()) return;
  Component component{};
  component.part = nullptr;
  g_calls = 0;
  const uint64_t result = reinterpret_cast<Update6>(gate.code)(Address(&component), 2, 3, 4, 5, 6);
  CHECK(g_calls == 0);
  CHECK(result == 0);
  CHECK(gate.counters.skipped == 1);
  CHECK(gate.counters.last == Address(&component));
}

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

// Calls the gate from code of its own, so the return address the gate sees lies inside it.
__declspec(noinline) uint64_t CallGate(const uint8_t* gate, uint64_t component) {
  return reinterpret_cast<Update6>(gate)(component, 0, 0, 0, 0, 0) + 1;
}

// A skip tells who asked for the update (the return address), on which thread and when: to find the
// game's code that updates a component after its entity is gone.
void ASkipTellsWhoCalledWhenAndWhere() {
  Gate gate(Address(reinterpret_cast<const void*>(&Update)));
  if (!gate.Usable()) return;
  Component component{};
  component.part = nullptr;
  const uint64_t from = __rdtsc();
  CallGate(gate.code, Address(&component));
  const uint64_t to = __rdtsc();
  const uint64_t caller = CodeOf(reinterpret_cast<const void*>(&CallGate));
  CHECK(gate.counters.skipped == 1);
  CHECK(gate.counters.caller > caller && gate.counters.caller < caller + 0x100);
  CHECK(gate.counters.thread == GetCurrentThreadId());
  CHECK(gate.counters.tsc >= from && gate.counters.tsc <= to);
  // A live part tells nothing.
  Part part{};
  part.index = 2;
  Component live{};
  live.part = &part;
  const uint64_t tsc = gate.counters.tsc;
  CallGate(gate.code, Address(&live));
  CHECK(gate.counters.skipped == 1 && gate.counters.tsc == tsc && gate.counters.last == Address(&component));
}

// A gate an older plugin left in the game (54 bytes: counters of two words, no caller) still reads back,
// as version 1, so a newer plugin can tell it is one and put its own in front of the same update.
void AnOlderGateReadsBackAsVersion1() {
  uint8_t old[kUpdateGateSize] = {
      0x48, 0x8B, 0x81, 0x00, 0x01, 0x00, 0x00,                    // mov rax, [rcx + 0x100]
      0x48, 0x85, 0xC0, 0x74, 0x15,                                // test rax, rax; jz skip
      0x83, 0xB8, 0x20, 0x02, 0x00, 0x00, 0xFF, 0x74, 0x0C,        // cmp dword [rax + 0x220], -1; je skip
      0x48, 0xB8, 0x90, 0xF4, 0xDE, 0x40, 0x01, 0x00, 0x00, 0x00,  // mov rax, 0x140DEF490
      0xFF, 0xE0,                                                  // jmp rax
      0x48, 0xB8, 0x00, 0x10, 0x32, 0x54, 0x0D, 0x00, 0x00, 0x00,  // skip: mov rax, 0xD54321000
      0xF0, 0x48, 0xFF, 0x00, 0x48, 0x89, 0x48, 0x08, 0x31, 0xC0, 0xC3};
  uint64_t original = 0;
  UpdateGateCounters* counters = nullptr;
  uint32_t part_at = 0, index_at = 0;
  int version = 0;
  CHECK(ReadUpdateGate(old, sizeof(old), &original, &counters, &part_at, &index_at, &version));
  CHECK(version == 1);
  CHECK(original == 0x140DEF490);
  CHECK(Address(counters) == 0xD54321000);
  CHECK(part_at == 0x100 && index_at == 0x220);
  // This plugin's own reads as the newest.
  uint8_t now[kUpdateGateSize] = {};
  UpdateGateCounters own{};
  WriteUpdateGate(now, 0x140DEF490, 0x100, 0x220, &own);
  CHECK(ReadUpdateGate(now, sizeof(now), &original, &counters, nullptr, nullptr, &version));
  CHECK(version == kUpdateGateVersion && version > 1);
  CHECK(counters == &own);
}

void APartOutOfItsWorldIsSkipped() {
  Gate gate(Address(reinterpret_cast<const void*>(&Update)));
  if (!gate.Usable()) return;
  Part part{};
  part.index = -1;
  Component first{}, second{};
  first.part = &part;
  second.part = &part;
  g_calls = 0;
  reinterpret_cast<Update6>(gate.code)(Address(&first), 0, 0, 0, 0, 0);
  reinterpret_cast<Update6>(gate.code)(Address(&second), 0, 0, 0, 0, 0);
  CHECK(g_calls == 0);
  CHECK(gate.counters.skipped == 2);
  CHECK(gate.counters.last == Address(&second));
  // Back in its world, it is updated again.
  part.index = 3;
  reinterpret_cast<Update6>(gate.code)(Address(&first), 0, 0, 0, 0, 0);
  CHECK(g_calls == 1);
  CHECK(gate.counters.skipped == 2);
}

void FloatsPassThrough() {
  Gate gate(Address(reinterpret_cast<const void*>(&FloatUpdate)));
  if (!gate.Usable()) return;
  Part part{};
  part.index = 1;
  Component component{};
  component.part = &part;
  g_calls = 0;
  g_float_seen = 0;
  const uint64_t result = reinterpret_cast<UpdateF>(gate.code)(Address(&component), 1.5, 40, 0.25);
  CHECK(g_calls == 1);
  CHECK(g_float_seen == 1500.25);
  CHECK(result == Address(&component) + 40);
}

// The gate changes only rax and the flags on its way to the update, and only volatile registers on
// the skip: values its caller keeps across the call (in non-volatile registers or on its stack) are
// there after it, on both paths.
volatile int g_salt = 3;

uint64_t Mixed(uint64_t r, int k) {
  const uint64_t salt = static_cast<uint64_t>(g_salt);
  const uint64_t n = static_cast<uint64_t>(k);
  const uint64_t a = n * 3 + salt, b = (n * 5) ^ salt, c = n * 9 - salt, d = n * 21 + (salt << 1),
                 e = n * 33 - (salt << 2), f = (n * 7) ^ (salt << 3);
  return (r ^ a) * 3 + (r + b) * c - (r ^ d) + (r & e) + (r | f);
}

__declspec(noinline) uint64_t KeepAcrossGate(const uint8_t* gate, uint64_t component, int k) {
  const uint64_t salt = static_cast<uint64_t>(g_salt);
  const uint64_t n = static_cast<uint64_t>(k);
  const uint64_t a = n * 3 + salt, b = (n * 5) ^ salt, c = n * 9 - salt, d = n * 21 + (salt << 1),
                 e = n * 33 - (salt << 2), f = (n * 7) ^ (salt << 3);
  const uint64_t r = reinterpret_cast<Update6>(gate)(component, 0, 0, 0, 0, 0);
  return (r ^ a) * 3 + (r + b) * c - (r ^ d) + (r & e) + (r | f);
}

void TheCallersValuesSurviveBothPaths() {
  Gate gate(Address(reinterpret_cast<const void*>(&Update)));
  CHECK(gate.Usable());
  if (!gate.Usable()) return;
  Part part{};
  part.index = 5;
  Component live{};
  live.part = &part;
  g_calls = 0;
  CHECK(KeepAcrossGate(gate.code, Address(&live), 11) == Mixed(Address(&live) ^ 0x5151, 11));
  CHECK(g_calls == 1);
  Component gone{};
  gone.part = nullptr;
  CHECK(KeepAcrossGate(gate.code, Address(&gone), 13) == Mixed(0, 13));
  CHECK(g_calls == 1);
  CHECK(gate.counters.skipped == 1);
}

void AGateReadsBack() {
  Gate gate(Address(reinterpret_cast<const void*>(&Update)));
  if (!gate.Usable()) return;
  uint64_t original = 0;
  UpdateGateCounters* counters = nullptr;
  CHECK(ReadUpdateGate(gate.code, gate.length, &original, &counters));
  CHECK(original == Address(reinterpret_cast<const void*>(&Update)));
  CHECK(counters == &gate.counters);
  // Too short, or code that is not a gate.
  CHECK(!ReadUpdateGate(gate.code, gate.length - 1, &original, &counters));
  const uint8_t other[kUpdateGateSize] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x55};
  CHECK(!ReadUpdateGate(other, sizeof(other), &original, &counters));
  // A gate for other offsets reads back with its own, so a reader can tell it from this one.
  uint8_t elsewhere[kUpdateGateSize] = {};
  UpdateGateCounters own{};
  const size_t length = WriteUpdateGate(elsewhere, 0x140DEF490, 0x108, 0x2A4, &own);
  CHECK(length == gate.length);
  uint32_t part_at = 0, index_at = 0;
  CHECK(ReadUpdateGate(elsewhere, length, &original, &counters, &part_at, &index_at));
  CHECK(original == 0x140DEF490);
  CHECK(counters == &own);
  CHECK(part_at == 0x108 && index_at == 0x2A4);
  CHECK(ReadUpdateGate(gate.code, gate.length, nullptr, nullptr, &part_at, &index_at));
  CHECK(part_at == kPartAt && index_at == kIndexAt);
}

void AFarOriginalIsReached() {
  // The original may sit anywhere in the address space (the game's image is 4 GB away from a
  // block the gate is written to): the gate jumps through a 64-bit address.
  uint8_t code[kUpdateGateSize] = {};
  UpdateGateCounters counters{};
  const size_t length = WriteUpdateGate(code, 0x140DEF490, kPartAt, kIndexAt, &counters);
  CHECK(length > 0 && length <= kUpdateGateSize);
  bool found = false;
  for (size_t i = 0; i + 8 <= length; ++i) {
    uint64_t value = 0;
    std::memcpy(&value, code + i, 8);
    if (value == 0x140DEF490) found = true;
  }
  CHECK(found);
}

// Mock layout of Frostbite's MotionMachineBody and its fallback physics chain for 0x143C2CC50:
//   body + 0x12C0 = proxy*
//   body + 0x17B0 = root*
//   body + 0x1E58 = map*
//   body + 0x1E68 = int32 state_index
//   proxy + 0x30  = holder*  (holder + 0x28 = world*, world + 0x0C68 = bitset*)
//   proxy + 0x38  = index*
struct MockWorld {
  uint8_t pad[0x0C68];
  void* bitset;
};
struct MockHolder {
  uint8_t pad[0x28];
  MockWorld* world;
};
struct MockProxy {
  uint8_t pad[0x30];
  MockHolder* holder;
  uint32_t* index_ptr;
};
struct MockBody {
  uint8_t pad0[0x12C0];
  MockProxy* proxy;
  uint8_t pad1[0x17B0 - 0x12C8];
  void* root;
  uint8_t pad2[0x1E58 - 0x17B8];
  void* map;
  uint8_t pad3[0x1E68 - 0x1E60];
  int32_t state_index;
};
static_assert(offsetof(MockWorld, bitset) == 0x0C68, "world bitset offset");
static_assert(offsetof(MockHolder, world) == 0x28, "holder world offset");
static_assert(offsetof(MockProxy, holder) == 0x30, "proxy holder offset");
static_assert(offsetof(MockProxy, index_ptr) == 0x38, "proxy index_ptr offset");
static_assert(offsetof(MockBody, proxy) == 0x12C0, "body proxy offset");
static_assert(offsetof(MockBody, root) == 0x17B0, "body root offset");
static_assert(offsetof(MockBody, map) == 0x1E58, "body map offset");
static_assert(offsetof(MockBody, state_index) == 0x1E68, "body state_index offset");

int g_body_calls = 0;
uint64_t g_body_seen = 0;
__declspec(noinline) uint8_t MockBodyIsActive(uint64_t body) {
  ++g_body_calls;
  g_body_seen = body;
  return 1;
}
using BodyIsActiveFn = uint8_t (*)(uint64_t);

__declspec(noinline) uint8_t CallBodyGate(const uint8_t* gate, uint64_t body) {
  volatile uint8_t r = reinterpret_cast<BodyIsActiveFn>(gate)(body);
  return r;
}

void BodyActiveGateGuardsTeardownAndPassesLiveBodies() {
  auto* code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  CHECK(code != nullptr);
  if (!code) return;
  std::memset(code, 0xCC, 4096);
  UpdateGateCounters counters{};
  const uint64_t orig = Address(reinterpret_cast<const void*>(&MockBodyIsActive));
  const size_t length = WriteBodyActiveGate(code, orig, &counters);
  CHECK(length > 0 && length <= kBodyGateSize);
  DWORD old = 0;
  VirtualProtect(code, 4096, PAGE_EXECUTE_READ, &old);
  FlushInstructionCache(GetCurrentProcess(), code, 4096);

  // Round-trip decoder.
  uint64_t read_orig = 0;
  UpdateGateCounters* read_counters = nullptr;
  CHECK(ReadBodyActiveGate(code, length, &read_orig, &read_counters));
  CHECK(read_orig == orig && read_counters == &counters);
  CHECK(!ReadBodyActiveGate(code, length - 1, &read_orig, &read_counters));

  int dummy = 1;
  uint32_t idx = 0;
  MockWorld world{};
  world.bitset = &dummy;
  MockHolder holder{};
  holder.world = &world;
  MockProxy proxy{};
  proxy.holder = &holder;
  proxy.index_ptr = &idx;
  auto* body = new MockBody{};

  // Null body -> skipped cleanly.
  g_body_calls = 0;
  CHECK(CallBodyGate(code, 0) == 0);
  CHECK(g_body_calls == 0 && counters.skipped == 1 && counters.last == 0);

  // Active path (state_index >= 0): missing root or map skips; both present passes through.
  body->state_index = 0;
  body->root = nullptr;
  body->map = &dummy;
  CHECK(CallBodyGate(code, Address(body)) == 0);
  CHECK(g_body_calls == 0 && counters.skipped == 2);
  body->root = &dummy;
  body->map = nullptr;
  CHECK(CallBodyGate(code, Address(body)) == 0);
  CHECK(g_body_calls == 0 && counters.skipped == 3);
  body->map = &dummy;
  CHECK(CallBodyGate(code, Address(body)) == 1);
  CHECK(g_body_calls == 1 && g_body_seen == Address(body) && counters.skipped == 3);

  // Fallback path (state_index < 0): every null link skips, intact chain passes through.
  body->state_index = -1;
  body->proxy = nullptr;
  CHECK(CallBodyGate(code, Address(body)) == 0);
  CHECK(g_body_calls == 1 && counters.skipped == 4);

  body->proxy = &proxy;
  proxy.holder = nullptr;  // exact 20344.dmp & 2740.dmp crash at 0x143C2CCFD!
  const uint64_t from = __rdtsc();
  CHECK(CallBodyGate(code, Address(body)) == 0);
  const uint64_t to = __rdtsc();
  const uint64_t caller = CodeOf(reinterpret_cast<const void*>(&CallBodyGate));
  CHECK(g_body_calls == 1 && counters.skipped == 5 && counters.last == Address(body));
  CHECK(counters.caller > caller && counters.caller < caller + 0x100);
  CHECK(counters.thread == GetCurrentThreadId());
  CHECK(counters.tsc >= from && counters.tsc <= to);

  proxy.holder = &holder;
  holder.world = nullptr;
  CHECK(CallBodyGate(code, Address(body)) == 0);
  CHECK(g_body_calls == 1 && counters.skipped == 6);

  holder.world = &world;
  world.bitset = nullptr;
  CHECK(CallBodyGate(code, Address(body)) == 0);
  CHECK(g_body_calls == 1 && counters.skipped == 7);

  world.bitset = &dummy;
  proxy.index_ptr = nullptr;
  CHECK(CallBodyGate(code, Address(body)) == 0);
  CHECK(g_body_calls == 1 && counters.skipped == 8);

  // All links intact -> calls original.
  proxy.index_ptr = &idx;
  CHECK(CallBodyGate(code, Address(body)) == 1);
  CHECK(g_body_calls == 2 && g_body_seen == Address(body) && counters.skipped == 8);

  delete body;
  VirtualFree(code, 0, MEM_RELEASE);
}

}  // namespace

int main() {
  ALivePartIsUpdated();
  APartIndexOfZeroIsAlive();
  AMissingPartIsSkipped();
  ASkipTellsWhoCalledWhenAndWhere();
  AnOlderGateReadsBackAsVersion1();
  APartOutOfItsWorldIsSkipped();
  FloatsPassThrough();
  TheCallersValuesSurviveBothPaths();
  AGateReadsBack();
  AFarOriginalIsReached();
  BodyActiveGateGuardsTeardownAndPassesLiveBodies();
  return test::Finish("update_gate_tests");
}
