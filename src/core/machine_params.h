#pragma once

// The named parameters of a motion machine: what the game's own systems read and write to drive one
// (live 2026-12-10). A vehicle's lists, among others, "RPM" (a helicopter's rotors turn at it),
// "LinearVelocity" and "AngularVelocity" (its physics rolls the wheels and tracks by them),
// "DriverOccupied" (its engine runs up to its own speed while it moves).
//
// The layout, as the game reads it (stage.cpp RotationSlot finds the transform the same way):
//   - the body's root [body+0x17B0]; four frame buffers from root+0x6178, 0x1830 apart, the current one
//     the int at root+0xAC88; or, while the byte at body+0x13A5 is set, one fixed buffer at +0x4890 past
//     them (the client's);
//   - a frame's first word is the machine's layout object: from +0x3C8 (store 0), +0x5D8 (store 1) and
//     +0x1B8 (store 2), ten words, each a list of parameter objects of one type, ended by an object of
//     another type. A parameter object: its type's table (+0x00), its name [+0x18], its store (int +0x20)
//     and slot (u32 +0x28);
//   - a frame's stores at +0x10, +0x18, +0x20; a store keeps each kind's values at [+0x10 + 0x10 * kind]
//     (bools a bit each, ints and floats 4 bytes, vectors 16, transforms 32) and which are set at
//     [+0x60 + 0x10 * kind], a bit each.

#include <cstddef>
#include <cstdint>

namespace bf6d {

inline constexpr uintptr_t kMachineRoot = 0x17B0;
inline constexpr uintptr_t kMachineFixedFlag = 0x13A5;
inline constexpr uintptr_t kMachineFrameIndex = 0xAC88;
inline constexpr uintptr_t kMachineFrames = 0x6178;
inline constexpr uintptr_t kMachineFrameSize = 0x1830;
inline constexpr uintptr_t kMachineFixedFrame = 0x4890;
// The tables of the parameter objects' types.
inline constexpr uint64_t kMachineBoolTable = 0x1488BA330;
inline constexpr uint64_t kMachineIntTable = 0x1488BA2F0;
inline constexpr uint64_t kMachineFloatTable = 0x1488BA310;
inline constexpr uint64_t kMachineVectorTable = 0x1488BA2B0;
inline constexpr uint64_t kMachineTransformTable = 0x1488BA2D0;

// Its kind is its place in the store's lists.
enum class MachineParamKind : uint8_t { Bool = 0, Int = 1, Float = 2, Vector = 3, Transform = 4 };

struct MachineParam {
  int store = -1;   // 0, 1 or 2; -1 for none found
  MachineParamKind kind = MachineParamKind::Bool;
  uint32_t slot = 0;
  bool found() const { return store >= 0; }
};

// Reads `size` bytes at `address`: false when they do not read (the plugin's kinhook::memory::ReadSafe; a
// test's own). As core/vehicle_spawner.h has it.
using MachineRead = bool (*)(uintptr_t address, void* out, size_t size);

// The frame buffers of the machine of `body`: four, or the fixed one. Their number; 0 when the body does
// not read as one.
// A client presents the fixed frame, but its interpolator still reads the history frames.
int MachineFrameContexts(uintptr_t body, MachineRead read, uintptr_t out[4], bool include_history = false);
// The frame the game evaluates now: the one a write must go to for the game to take it. 0 for none.
uintptr_t MachineFrameNow(uintptr_t body, MachineRead read);
// The parameter named `name` (the whole name, case kept) of the machine of `body`, from its layout. Every
// frame shares it, so it is found once for a body.
bool FindMachineParam(uintptr_t body, const char* name, MachineRead read, MachineParam* out);

// Where a parameter's value is in one frame (`context`, of MachineFrameContexts), and its set bit: the
// byte at `bits` and the bit `bit` in it. A bool's value is that bit of the byte at `value`.
struct MachineParamPlace {
  uintptr_t value = 0;
  uintptr_t bits = 0;
  int bit = 0;
};
bool MachineParamPlaceIn(uintptr_t context, const MachineParam& param, MachineRead read, MachineParamPlace* out);

}  // namespace bf6d
