#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Research: which code of the game writes a given address. A hardware data breakpoint (the
// thread's debug registers) on every thread of the game; a vectored handler (behind a gate of
// core/handler_gate, closed and waited on at Stop) notes the instruction after each write and
// lets the thread go on. Nothing in the game is changed, only the threads' debug registers, and
// Stop clears them. Threads started after Start are not watched. One watch at a time, up to 4
// addresses of 1, 2, 4 or 8 bytes, each aligned to its size.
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
};

bool Start(const std::vector<uintptr_t>& addresses, uint32_t size, std::string* error);
void Stop();
State Get();

}  // namespace bf6d::data_watch
