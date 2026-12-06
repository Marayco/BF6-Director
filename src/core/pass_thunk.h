#pragma once

// A pass-through thunk: machine code (x64) that can stand in a function's place. On entry it
// tells a callback who passed, then continues in the original function with every argument
// exactly as it arrived (integer and floating-point registers and the stack), so the caller
// gets the original's result as if nothing sat in between.
//
// It is what lets a slot of an object's function table be watched without patching the
// game's code: the slot points at a thunk, the thunk points at the function.

#include <cstddef>
#include <cstdint>

namespace bf6d {

// `context` is whatever the thunk was built with; `first` is the first integer argument of
// the call that passed (the object, for a member function).
using PassCallback = void (*)(void* context, void* first);

// Room to keep for one thunk.
constexpr size_t kPassThunkSize = 112;

// Writes the thunk to `out` (at least kPassThunkSize bytes) and returns its length. The
// memory has to be executable before anything calls it.
size_t WritePassThunk(uint8_t* out, PassCallback callback, void* context, uint64_t original);

}  // namespace bf6d
