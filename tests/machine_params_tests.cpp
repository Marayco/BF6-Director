#include "core/machine_params.h"

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "check.h"

using namespace bf6d;

namespace {

// A fake of the game's memory: blocks at addresses of their own; anything else does not read.
std::map<uintptr_t, std::vector<uint8_t>> g_memory;

bool ReadFake(uintptr_t address, void* out, size_t size) {
  for (const auto& [base, bytes] : g_memory) {
    if (address >= base && address + size <= base + bytes.size()) {
      std::memcpy(out, bytes.data() + (address - base), size);
      return true;
    }
  }
  return false;
}

uintptr_t Block(uintptr_t base, size_t size) {
  g_memory[base] = std::vector<uint8_t>(size, 0);
  return base;
}

template <typename T>
void Put(uintptr_t address, T value) {
  for (auto& [base, bytes] : g_memory) {
    if (address >= base && address + sizeof(T) <= base + bytes.size()) {
      std::memcpy(bytes.data() + (address - base), &value, sizeof(T));
      return;
    }
  }
  CHECK(false);   // the test wrote outside its blocks
}

uintptr_t Text(uintptr_t base, const char* text) {
  Block(base, std::strlen(text) + 1);
  for (size_t i = 0; text[i]; ++i) Put<char>(base + i, text[i]);
  return base;
}

// A parameter object as the game keeps one: its type's table, its name, its store and slot.
uintptr_t Param(uintptr_t base, uint64_t table, const char* name, int32_t store, uint32_t slot) {
  Block(base, 0x30);
  Put<uint64_t>(base, table);
  Put<uint64_t>(base + 0x18, Text(base + 0x1000, name));
  Put<int32_t>(base + 0x20, store);
  Put<uint32_t>(base + 0x28, slot);
  return base;
}

// A body whose machine has four frame buffers (the current one `frame`), each holding the same layout
// object, which lists: store 0's floats (RPM at slot 2), store 0's vectors (AngularVelocity 0,
// LinearVelocity 1), store 1's bools (isDriving 80), store 0's bools (DriverOccupied 15); and, in each
// frame, stores whose float, vector and bool values and set bits live in blocks of their own.
struct FakeMachine {
  uintptr_t body = 0, root = 0, layout = 0;
  uintptr_t contexts[4] = {0, 0, 0, 0};
  uintptr_t floats[4] = {0, 0, 0, 0}, float_bits[4] = {0, 0, 0, 0};
  uintptr_t vectors[4] = {0, 0, 0, 0}, bools1[4] = {0, 0, 0, 0}, bool1_bits[4] = {0, 0, 0, 0};
};

FakeMachine MakeMachine(int frame, bool fixed) {
  g_memory.clear();
  FakeMachine m;
  m.body = Block(0x100000, 0x2000);
  m.root = Block(0x200000, 0xB000);
  Put<uint64_t>(m.body + kMachineRoot, m.root);
  Put<uint8_t>(m.body + kMachineFixedFlag, fixed ? 1 : 0);
  Put<int32_t>(m.root + kMachineFrameIndex, frame);
  m.layout = Block(0x300000, 0x800);
  // Store 0's tables from +0x3C8 (one per kind: bools, ints, floats, vectors, ... at 8 a kind's place in the
  // game's own order), store 1's from +0x5D8, store 2's from +0x1B8.
  const uintptr_t floats0 = Block(0x310000, 0x20), vectors0 = Block(0x311000, 0x20), bools1 = Block(0x312000, 0x20),
                  bools0 = Block(0x313000, 0x20);
  Put<uint64_t>(m.layout + 0x3C8 + 8 * 6, floats0);
  Put<uint64_t>(m.layout + 0x3C8 + 8 * 1, vectors0);
  Put<uint64_t>(m.layout + 0x5D8 + 8 * 0, bools1);
  Put<uint64_t>(m.layout + 0x3C8 + 8 * 0, bools0);
  Put<uint64_t>(floats0, Param(0x320000, kMachineFloatTable, "HZRedeployProgress", 0, 0));
  Put<uint64_t>(floats0 + 8, Param(0x322000, kMachineFloatTable, "RPM", 0, 2));
  Put<uint64_t>(floats0 + 16, 0x1488B9EE0);   // the table of something else: the list ends there
  Put<uint64_t>(vectors0, Param(0x324000, kMachineVectorTable, "AngularVelocity", 0, 0));
  Put<uint64_t>(vectors0 + 8, Param(0x326000, kMachineVectorTable, "LinearVelocity", 0, 1));
  Put<uint64_t>(bools1, Param(0x328000, kMachineBoolTable, "isDriving", 1, 80));
  Put<uint64_t>(bools0, Param(0x32A000, kMachineBoolTable, "DriverOccupied", 0, 15));
  for (int f = 0; f < 4; ++f) {
    m.contexts[f] = m.root + kMachineFrames + kMachineFrameSize * static_cast<uintptr_t>(f);
    Put<uint64_t>(m.contexts[f], m.layout);
    const uintptr_t store0 = Block(0x400000 + 0x10000 * f, 0xB0), store1 = Block(0x480000 + 0x10000 * f, 0xB0);
    Put<uint64_t>(m.contexts[f] + 0x10, store0);
    Put<uint64_t>(m.contexts[f] + 0x18, store1);
    m.floats[f] = Block(0x500000 + 0x1000 * f, 0x40);
    m.float_bits[f] = Block(0x510000 + 0x1000 * f, 0x10);
    m.vectors[f] = Block(0x520000 + 0x1000 * f, 0x40);
    m.bools1[f] = Block(0x530000 + 0x1000 * f, 0x20);
    m.bool1_bits[f] = Block(0x540000 + 0x1000 * f, 0x20);
    Put<uint64_t>(store0 + 0x10 + 0x10 * 2, m.floats[f]);
    Put<uint64_t>(store0 + 0x60 + 0x10 * 2, m.float_bits[f]);
    Put<uint64_t>(store0 + 0x10 + 0x10 * 3, m.vectors[f]);
    Put<uint64_t>(store0 + 0x60 + 0x10 * 3, Block(0x550000 + 0x1000 * f, 0x10));
    Put<uint64_t>(store1 + 0x10 + 0x10 * 0, m.bools1[f]);
    Put<uint64_t>(store1 + 0x60 + 0x10 * 0, m.bool1_bits[f]);
  }
  return m;
}

// A parameter is found by its name in whichever store and kind it is listed, with its slot. Fails if
// the walk stops at the first table, reads the kind from the wrong place, or keeps walking past an
// object of another type.
void FindsAParameterByItsName() {
  const FakeMachine m = MakeMachine(2, false);
  MachineParam rpm, velocity, driving, occupied, none;
  CHECK(FindMachineParam(m.body, "RPM", &ReadFake, &rpm));
  CHECK(rpm.store == 0 && rpm.kind == MachineParamKind::Float && rpm.slot == 2);
  CHECK(FindMachineParam(m.body, "LinearVelocity", &ReadFake, &velocity));
  CHECK(velocity.store == 0 && velocity.kind == MachineParamKind::Vector && velocity.slot == 1);
  CHECK(FindMachineParam(m.body, "isDriving", &ReadFake, &driving));
  CHECK(driving.store == 1 && driving.kind == MachineParamKind::Bool && driving.slot == 80);
  CHECK(FindMachineParam(m.body, "DriverOccupied", &ReadFake, &occupied));
  CHECK(occupied.store == 0 && occupied.slot == 15);
  CHECK(!FindMachineParam(m.body, "Rotor Speed", &ReadFake, &none));
  CHECK(!FindMachineParam(m.body, "RP", &ReadFake, &none));    // a name's beginning is not the name
  CHECK(!FindMachineParam(m.body, "RPMX", &ReadFake, &none));
  CHECK(!none.found());
}

// The frames values are kept in: four from root+0x6178, 0x1830 apart, the current one as the root says;
// or the one fixed buffer while the body says so. Fails if the current frame is not read from the root, or
// the fixed one is offset wrongly.
void TheFramesOfAMachine() {
  FakeMachine m = MakeMachine(2, false);
  uintptr_t all[4];
  CHECK(MachineFrameContexts(m.body, &ReadFake, all) == 4);
  for (int f = 0; f < 4; ++f) CHECK(all[f] == m.contexts[f]);
  CHECK(MachineFrameNow(m.body, &ReadFake) == m.contexts[2]);
  m = MakeMachine(0, true);
  CHECK(MachineFrameContexts(m.body, &ReadFake, all) == 1);
  CHECK(all[0] == m.root + kMachineFrames + kMachineFixedFrame);
  CHECK(MachineFrameNow(m.body, &ReadFake) == all[0]);
  CHECK(MachineFrameContexts(m.body, &ReadFake, all, true) == 4);
  for (int f = 0; f < 4; ++f) CHECK(all[f] == m.contexts[f]);
  m = MakeMachine(7, false);   // no such frame: nothing to write
  CHECK(MachineFrameNow(m.body, &ReadFake) == 0);
  CHECK(MachineFrameContexts(0x900000, &ReadFake, all) == 0);
}

// Where a value and its set bit are in a frame: a float 4 bytes a slot, a vector 16, a bool a bit; the
// set bit by the slot in the kind's own bits. Fails if the kinds' places in the store are mixed up.
void WhereAValueIs() {
  const FakeMachine m = MakeMachine(1, false);
  MachineParam rpm, velocity, driving;
  CHECK(FindMachineParam(m.body, "RPM", &ReadFake, &rpm));
  CHECK(FindMachineParam(m.body, "LinearVelocity", &ReadFake, &velocity));
  CHECK(FindMachineParam(m.body, "isDriving", &ReadFake, &driving));
  MachineParamPlace place;
  CHECK(MachineParamPlaceIn(m.contexts[3], rpm, &ReadFake, &place));
  CHECK(place.value == m.floats[3] + 8 && place.bits == m.float_bits[3] && place.bit == 2);
  CHECK(MachineParamPlaceIn(m.contexts[0], velocity, &ReadFake, &place));
  CHECK(place.value == m.vectors[0] + 16 && place.bit == 1);
  CHECK(MachineParamPlaceIn(m.contexts[1], driving, &ReadFake, &place));
  CHECK(place.value == m.bools1[1] + 10 && place.bits == m.bool1_bits[1] + 10 && place.bit == 0);
  MachineParam lost = rpm;
  lost.store = 2;   // that frame has no store 2
  CHECK(!MachineParamPlaceIn(m.contexts[0], lost, &ReadFake, &place));
  CHECK(!MachineParamPlaceIn(m.contexts[0], MachineParam{}, &ReadFake, &place));
}

}  // namespace

int main() {
  FindsAParameterByItsName();
  TheFramesOfAMachine();
  WhereAValueIs();
  return test::Finish("machine_params_tests");
}
