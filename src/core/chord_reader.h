#pragma once

// Reads a chord from the keyboard the way Settings > Keys waits for one: a key pressed with the
// modifiers held at that moment, or a modifier pressed and let go on its own (the keys held to
// fly can be Ctrl, Shift or Alt alone). The host reads the keyboard; this only compares one
// reading with the one before.

#include "core/keymap.h"

namespace bf6d {

class ChordReader {
 public:
  // Forgets what it saw: the next reading only learns which keys are down.
  void Reset();

  // One reading of the keys, by Windows virtual-key code. The left and right mouse buttons
  // (0x01, 0x02) are never read, nor the left and right forms of the modifiers (0xA0 to 0xA5):
  // the generic Shift, Ctrl and Alt (0x10 to 0x12) are. A mouse button makes a chord without
  // modifiers. True, with the chord in *out, when one was made since the last reading; at most
  // one a reading.
  bool Feed(const bool down[256], Chord* out);

 private:
  bool primed_ = false;
  bool was_[256] = {};
  int lone_ = 0;   // a modifier pressed while nothing else was down, until something else is
};

}  // namespace bf6d
