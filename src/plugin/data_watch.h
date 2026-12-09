#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Research: which code of the game writes a given address. A hardware data breakpoint (the
// thread's debug registers) on every thread of the game; a vectored handler (behind a gate of
// core/handler_gate, closed and waited on at Stop) notes the instruction after each write and
// lets the thread go on. Nothing in the game is changed, only the threads' debug registers, and
// Stop clears them: in the threads, twice, and in what each thread that traps meanwhile goes back
// with (core/watch_registers.h AfterWatchTrap), so it takes about 100 ms. Threads started after
// Start are not watched. One watch at a time, up to 4 addresses of 1, 2, 4 or 8 bytes, each
// aligned to its size.
namespace bf6d::data_watch {

struct Hit {
  uintptr_t rip = 0;        // the instruction after the one that wrote
  uint64_t count = 0;
  uint32_t thread = 0;      // of the first hit
  uint32_t slot = 0;        // which address (0..3)
  uint64_t regs[8] = {};    // rax rcx rdx rbx rsp rbp rsi rdi at the first hit
  uint64_t stack[48] = {};  // the words at rsp at the first hit (return addresses among them)
};

struct State {
  bool on = false;
  std::vector<uintptr_t> addresses;
  uint32_t threads = 0;     // threads given the breakpoints
  uint64_t total = 0;       // writes seen
  std::vector<Hit> hits;    // by instruction
  // The gate Windows calls in the handler's place. Once Stop has returned it must read closed and
  // out of the chain: left open and in, the game's next exception after the plugin is unmapped
  // would be sent through it into code that is no longer there.
  uintptr_t gate = 0;          // its code: 0 until the first Start, then the same for good
  bool gate_open = false;      // a call coming into the gate now would reach the handler
  bool gate_in_chain = false;  // the gate is in the chain of vectored handlers
  uint64_t reached = 0;        // calls the gate let through to the handler since Start
};

bool Start(const std::vector<uintptr_t>& addresses, uint32_t size, std::string* error);
void Stop();
State Get();

}  // namespace bf6d::data_watch
