#pragma once

// A gate in front of a vectored exception handler: x64 machine code that Windows calls in the
// handler's place. It counts itself in, calls the handler only while the gate is open (with the
// same EXCEPTION_POINTERS, and returns its answer), and counts itself out after the handler has
// returned; closed, it answers EXCEPTION_CONTINUE_SEARCH (0) without calling anything.
//
// It is for a handler in a plugin that may be unmapped: Windows can send a thread to a vectored
// handler just as it is taken out, and that thread may not run its first instruction until later.
// The gate lives in memory of its own that is never freed, so that thread still finds code there.
// To take the handler out: close the gate (an interlocked write of 0, a full barrier), then wait
// for the count to fall to 0. A call counted in before the close is waited for; one counted in
// after it reads the gate closed (the count goes up with a locked instruction, also a full
// barrier, before the handler is read) and never reaches the handler.
//
// The gate keeps the stack 16-byte aligned at the call, with 32 bytes of home space, and touches
// no non-volatile register. Its unwind data and a function entry naming it follow the code, for
// RtlAddFunctionTable, so a stack walk through the gate (a fault in the handler, a crash dump)
// finds its caller.
//
// Every vectored handler of the plugin goes into the chain through a VectoredGate (below), never
// directly (tests/vectored_handlers_tests.py checks the sources for it).

#include <windows.h>

#include <cstddef>
#include <cstdint>

namespace bf6d {

// The gate's two words, in writable memory that is never freed either.
struct HandlerGateWords {
  volatile uint64_t handler;     // the handler it calls; 0: closed
  volatile uint64_t in_flight;   // calls inside the gate now
};

// Room to keep for one gate (code, unwind data and function entry).
constexpr size_t kHandlerGateSize = 96;

// Where the gate's function entry (a RUNTIME_FUNCTION, addresses relative to the gate's start)
// sits in it: pass `gate + kHandlerGateFunctionAt`, 1 and the gate's start to RtlAddFunctionTable.
constexpr size_t kHandlerGateFunctionAt = 64;

// Writes the gate to `out` (at least kHandlerGateSize bytes, 4-byte aligned) and returns its
// length; the memory has to be executable before anything calls it. `words` is where the gate
// reads the handler and keeps its count.
size_t WriteHandlerGate(uint8_t* out, HandlerGateWords* words);

// A gate of one's own in front of a vectored handler of the plugin's, as fault_skip and data_watch
// keep theirs: made at the first Install in memory that is never freed (a page of code, its unwind
// data registered for good, and a page for its words), and put in the chain of vectored handlers in
// the handler's place. Its owner calls Install and Uninstall under a lock of its own. The object may
// live in the plugin: the gate's code reads only its words, never the object.
class VectoredGate {
 public:
  // Takes the gate out if it is in, then opens it on `handler` and puts it in the chain (first when
  // `first`, else last). False when the gate could not be made or put in: it is then closed and out.
  bool Install(PVECTORED_EXCEPTION_HANDLER handler, bool first);
  // Closes the gate (an interlocked write, a full barrier), takes it out of the chain and then waits,
  // with no time limit, until no call that found it open is left in the handler. A call that comes into
  // the gate after the close finds it closed and never reaches the handler: once this returns, the
  // handler's code may go.
  void Uninstall();

  bool in_chain() const { return registration_ != nullptr; }
  // A call coming into the gate now would reach the handler.
  bool open() const { return words_ && words_->handler != 0; }
  // The code Windows calls: 0 until the first Install, then the same for good.
  uintptr_t code() const { return reinterpret_cast<uintptr_t>(code_); }
  // Calls inside the gate now.
  uint64_t in_flight() const { return words_ ? words_->in_flight : 0; }

 private:
  bool Make();

  uint8_t* code_ = nullptr;
  HandlerGateWords* words_ = nullptr;
  PVOID registration_ = nullptr;   // the gate's place in the chain
};

}  // namespace bf6d
