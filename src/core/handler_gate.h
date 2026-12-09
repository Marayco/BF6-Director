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

}  // namespace bf6d
