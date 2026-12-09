#pragma once

// Stepping over a known fault of the host instead of letting it end the process.
//
// A rule names one faulting instruction and how far up the stack the thread goes on: the
// faulting function and its callers are unwound frame by frame with the host's own unwind data
// (as an exception would unwind them), and the thread resumes at the return address it lands
// on, with rax = 0, as if the outermost function left had returned 0. Only a landing on one of
// the rule's return addresses counts; anything else is left to the host's own handling. The
// functions left must not have changed anything the caller relies on before the fault.
//
// The handler is a vectored exception handler: it runs on the faulting thread, takes no lock
// and only reads the thread's own registers and stack, plus what a rule's own test reads.
// Windows does not call it directly but through a gate (core/handler_gate) in memory of its own
// that is never freed: the gate counts each call in and out and calls the handler only while it
// is open, so a thread Windows sent to the handler just as it came out (and that runs only after
// the plugin is unmapped) finds the gate closed and never reaches the plugin's code.

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace bf6d::fault_skip {

struct Rule {
  // The faulting instruction: rip_begin <= rip < rip_end (an exact one: rip_end = rip_begin + 1).
  uintptr_t rip_begin = 0;
  uintptr_t rip_end = 0;
  uint32_t frames = 0;              // frames unwound, 1..8
  uintptr_t resume[4] = {};         // return addresses the unwind may land on; 0 = unused
  // A further test, or null. `fault` is the thread at the fault, `resumed` after the unwind.
  // It runs inside the exception dispatch: read only the thread's registers and stack.
  bool (*accept)(const CONTEXT& fault, const CONTEXT& resumed) = nullptr;
};

// One kind of stepped-over fault: by rule and by the resumed frame's rbx (the object the
// caller was working on, in the host's case the component whose update faulted).
struct Trip {
  size_t rule = 0;
  uintptr_t rip = 0;
  uintptr_t resumed_at = 0;
  uint64_t rbx = 0;
  uint32_t thread = 0;              // of the first
  uint64_t count = 0;
};

struct State {
  bool on = false;
  uintptr_t gate = 0;               // the code Windows calls; kept for good once made
  bool gate_open = false;           // a call coming into the gate now would reach the handler
  uint64_t reached = 0;             // calls the gate let through to the handler since Install
  uint64_t stepped = 0;             // faults stepped over
  uint64_t refused = 0;             // faults at a rule's instruction that did not land right
  std::vector<Trip> trips;          // distinct (rule, rbx), first ones kept
};

// Puts the handler in (or replaces its rules). At most 8 rules.
bool Install(const std::vector<Rule>& rules);
// Closes the gate, takes it out of the chain and waits, with no time limit, until no call that
// found it open is left in the handler or a rule's test. A call that comes in later finds it
// closed: once this returns, the handler and the rules' tests are not run again until Install.
void Uninstall();
State Get();

// Unwinds `frames` frames of `context` in place with the unwind data of the code it is in. A
// function without unwind data is taken for a leaf (its return address on top of the stack).
// False when a frame lands nowhere.
bool Unwind(CONTEXT* context, uint32_t frames);

}  // namespace bf6d::fault_skip
