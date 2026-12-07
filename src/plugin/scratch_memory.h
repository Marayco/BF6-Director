#pragma once

// Memory the plugin hands out on request, for structs that are built by hand and passed into the
// game: an event, a request, a string. A block is never freed behind the operator's back. The
// game may hold on to what it was given, so blocks still out when the plugin leaves stay where
// they are (the log names them).

#include <cstddef>
#include <cstdint>
#include <vector>

namespace bf6d::scratch_memory {

inline constexpr size_t kMaxBlock = size_t{1} << 20;

struct Block {
  uintptr_t address{0};
  size_t size{0};
};

// A zeroed, read-write block of at least `size` bytes (1..kMaxBlock). Returns 0 when there is
// none; `granted` receives the size actually reserved (whole pages).
uintptr_t Alloc(size_t size, size_t* granted);

// Frees a block this copy of the plugin gave out. False for any other address.
bool Free(uintptr_t address);

std::vector<Block> List();

// Called once when the plugin leaves: logs the blocks left in place.
void Shutdown();

}  // namespace bf6d::scratch_memory
