#pragma once

// The debug registers of a data watch (plugin/data_watch.h), apart from Windows: what arms a thread,
// and what a thread that trapped on one of the watch's breakpoints goes back with.

#include <cstddef>
#include <cstdint>

namespace bf6d {

struct WatchRegisters {
  uint64_t dr[4] = {0, 0, 0, 0};
  uint64_t dr6 = 0;
  uint64_t dr7 = 0;
};

// Dr7 that arms the first `count` (0 to 4) slots as breakpoints on writes of `size` bytes (1, 2, 4 or
// 8), each enabled for the thread only (local).
uint64_t WatchDr7(size_t count, uint32_t size);

// What a thread that trapped on one of the watch's breakpoints goes back with. Windows restores the
// registers from the thread's exception record, not from what Stop set meanwhile, so while the watch
// is off (or going off) every slot comes out of them here: no address, no enable, no kind or length.
// Dr6 is cleared either way; the rest of Dr7 stays.
void AfterWatchTrap(bool watching, WatchRegisters* registers);

}  // namespace bf6d
