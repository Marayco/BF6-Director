#pragma once

// A gate in front of a component's update: x64 machine code that skips the update while the
// component has no part to update, and otherwise continues in the update (a jump, not a call)
// with the argument registers (rcx, rdx, r8, r9, xmm0-3), every non-volatile register and the
// stack as they arrived; only rax and the flags change on the way.
//
// It is for a component the game keeps updating after its entity was taken away: the vehicle's
// skeleton (ServerDiceSkeletonPhysicsComponent) is updated for seconds after its body was let go
// of, and its update then reads through the missing body or its missing physics world. Skipped, it
// does nothing, as an update of a part that is gone should.
//
// The gate is left in memory for good: a component made while it was in place keeps calling it
// after the plugin that wrote it is gone, so it must not live in the plugin's own image.

#include <cstddef>
#include <cstdint>

namespace bf6d {

// What the gate writes as it skips: how many updates it skipped, and of the last one skipped the
// component, the return address of the call (the game's code that asked for the update), the thread
// and the time stamp counter. A gate of version 1 (an older plugin's) writes only the first two.
struct UpdateGateCounters {
  volatile uint64_t skipped;
  volatile uint64_t last;
  volatile uint64_t caller;
  volatile uint64_t thread;
  volatile uint64_t tsc;
};

// Room to keep for one gate.
constexpr size_t kUpdateGateSize = 128;
constexpr size_t kBodyGateSize = 192;

// The layout WriteUpdateGate writes. 1: skipped and last only (plugins before 2026-12-09 14:30).
constexpr int kUpdateGateVersion = 2;

// The component's part is the pointer at `part_at` in the component (the first integer argument
// of the update); the part is out of its world when the 32-bit value at `index_at` in it reads -1.
// The update is skipped when the part is null or out of its world. Writes the gate to `out` (at
// least kUpdateGateSize bytes) and returns its length; the memory has to be executable before
// anything calls it.
size_t WriteUpdateGate(uint8_t* out, uint64_t original, uint32_t part_at, uint32_t index_at,
                       UpdateGateCounters* counters);

// Reads back a gate WriteUpdateGate wrote, this version's or an older one's: the update it continues
// in, its counters, its two offsets and its layout version (any out pointer may be null). False when
// the code is not such a gate (or `size` is too short to hold one).
bool ReadUpdateGate(const uint8_t* code, size_t size, uint64_t* original, UpdateGateCounters** counters,
                    uint32_t* part_at = nullptr, uint32_t* index_at = nullptr, int* version = nullptr);

// A gate in front of MotionMachineBody::slot14 (IsActive, 0x143C2CC50, table 0x1488B3528 + 0x70):
// when a vehicle is being unspawned, its state index (+0x1E68) is negative and its physics proxy's
// world holder ([[this+0x12C0]+0x30]) can be null, crashing concurrent physics/server readers at
// 0x143C2CCFD (dumps bf6.exe.20344.dmp & bf6.exe.2740.dmp). This gate validates the active path
// (+0x17B0, +0x1E58) and the detached fallback chain (+0x12C0 -> +0x30 -> +0x28 -> +0xC68, and +0x38)
// before jumping to `original`, returning false (0) and counting a skip whenever any link is null.
// Writes to `out` (at least kBodyGateSize bytes) and returns its length.
size_t WriteBodyActiveGate(uint8_t* out, uint64_t original, UpdateGateCounters* counters);

// Reads back a gate WriteBodyActiveGate wrote.
bool ReadBodyActiveGate(const uint8_t* code, size_t size, uint64_t* original, UpdateGateCounters** counters);

}  // namespace bf6d
