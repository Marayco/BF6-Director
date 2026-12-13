#pragma once

// A crash of the game's own that taking the director's vehicles away brought on three times
// (2026-12-09, pids 3280, 5044 and 3808): the game goes on calling a vehicle's skeleton physics
// update (ServerDiceSkeletonPhysicsComponent, table 0x1485CD480, update 0x140DEF490) seconds after
// the vehicle was taken away and the component let go of its body. Two forms: the body is still
// there but out of its physics world (record +0x220 = -1: the controller let go of it), and the
// first body transform write reads through the null world (0x142F064B6, or 0x142F072A1 on the other
// path); or the component's own deinit already cleared its body pointer (+0x100 = 0) and the update
// reads through that (0x140DBCA94).
//
// Two layers:
//   - The gate (core/update_gate): the component type's update descriptor (0x1485CC910, read by the
//     component's constructor and copied into the record it registers for its update) points at a
//     gate that skips the update while the body is null or out of its world. Every skeleton made
//     after the plugin came in is gated, the film's vehicles among them. The gate lives in memory of
//     its own that is never freed, and the descriptor is left pointing at it when the plugin goes:
//     the components made meanwhile keep calling it, and the next plugin adopts it.
//   - The fault guard (core/fault_skip): steps over exactly those three faults, for components made
//     before the gate was in, and for a deinit that lands between the gate's look and the update.
// A reporter thread logs each component the guard saved and each rise of the gate's count.
// `guard state` shows both.

#include <cstdint>
#include <string>
#include <vector>

namespace bf6d::physics_guard {

void Init(bool supported_build);
void Shutdown();

struct Saved {
  uintptr_t component = 0;   // the skeleton physics component whose update faulted
  uintptr_t owner = 0;       // its entity
  uintptr_t owner_table = 0;
  int item = 0;              // the film's vehicle it is, or 0
  uintptr_t resumed_at = 0;
  uint64_t count = 0;
};

struct State {
  bool on = false;
  uint64_t stepped = 0;
  uint64_t refused = 0;
  std::vector<Saved> saved;
  // The fault guard's own gate (core/handler_gate, in front of core/fault_skip's handler): closed
  // once the guard is out, so an exception after the plugin is gone never reaches its code.
  uintptr_t handler_gate = 0;        // its code: 0 until the guard first went in
  bool handler_gate_open = false;    // a call coming into it now would reach the handler
  uint64_t handler_reached = 0;      // calls it let through to the handler since the guard went in
  bool gated = false;            // the descriptor points at the gate
  bool adopted = false;          // the gate was one a plugin before this one put in
  uintptr_t gate = 0;
  int gate_version = 0;          // the gate's layout (core/update_gate kUpdateGateVersion)
  uintptr_t gate_replaced = 0;   // an older plugin's gate this one put its own in front of, if any
  uint64_t gate_skipped = 0;     // updates of a skeleton without its body the gate skipped
  uintptr_t gate_last = 0;       // the last component it skipped
  uintptr_t gate_caller = 0;     // of that skip: the return address (the game's code that asked)
  uint64_t gate_thread = 0;      // the thread
  uint64_t gate_tsc = 0;         // the time stamp counter
  std::string gate_note;         // why there is no gate, when there is none
  // MotionMachineBody::slot14 (0x143C2CC50, table 0x1488B3528 + 0x70) gate against teardown null-proxy crashes.
  bool body_gated = false;
  bool body_adopted = false;
  uintptr_t body_gate = 0;
  uint64_t body_gate_skipped = 0;
  uintptr_t body_gate_last = 0;
  uintptr_t body_gate_caller = 0;
  uint64_t body_gate_thread = 0;
  uint64_t body_gate_tsc = 0;
  std::string body_gate_note;
};

State Get();

}  // namespace bf6d::physics_guard
