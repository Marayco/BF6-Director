#include "core/watch_registers.h"

namespace bf6d {

uint64_t WatchDr7(size_t count, uint32_t size) {
  const uint64_t len = size == 1 ? 0 : size == 2 ? 1 : size == 8 ? 2 : 3;
  uint64_t dr7 = 0;
  for (size_t i = 0; i < count && i < 4; ++i) {
    dr7 |= 1ull << (i * 2);          // local enable
    dr7 |= 1ull << (16 + i * 4);     // RW = 01: writes
    dr7 |= len << (18 + i * 4);
  }
  return dr7;
}

void AfterWatchTrap(bool watching, WatchRegisters* registers) {
  registers->dr6 = 0;
  if (watching) return;
  for (uint64_t& address : registers->dr) address = 0;
  // Bits 0-7: each slot's local and global enable; bits 16-31: each slot's kind and length.
  registers->dr7 &= ~(0xFFull | 0xFFFF0000ull);
}

}  // namespace bf6d
