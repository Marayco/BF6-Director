#include "core/chord_reader.h"

#include <algorithm>
#include <iterator>

namespace bf6d {
namespace {

constexpr int kShift = 0x10, kCtrl = 0x11, kAlt = 0x12;

bool Read(int key) { return key > 0x02 && key < 0xFF && !(key >= 0xA0 && key <= 0xA5); }
bool Modifier(int key) { return key == kShift || key == kCtrl || key == kAlt; }
bool MouseButton(int key) { return key >= 0x04 && key <= 0x06; }

}  // namespace

void ChordReader::Reset() {
  primed_ = false;
  lone_ = 0;
  std::fill(std::begin(was_), std::end(was_), false);
}

bool ChordReader::Feed(const bool down[256], Chord* out) {
  bool now[256] = {};
  for (int key = 0; key < 256; ++key) now[key] = Read(key) && down[key];
  if (!primed_) {
    std::copy(std::begin(now), std::end(now), std::begin(was_));
    primed_ = true;
    lone_ = 0;
    return false;
  }
  bool made = false;
  for (int key = 0; key < 256; ++key) {
    if (now[key] == was_[key]) continue;
    if (now[key]) {
      // Pressed. Anything pressed ends a modifier's being alone.
      lone_ = 0;
      if (made) continue;
      if (Modifier(key)) {
        bool others = false;
        for (int other = 0; other < 256; ++other) others = others || (other != key && now[other]);
        if (!others) lone_ = key;
      } else {
        Chord chord;
        chord.key = key;
        if (!MouseButton(key)) {
          chord.ctrl = now[kCtrl];
          chord.shift = now[kShift];
          chord.alt = now[kAlt];
        }
        *out = chord;
        made = true;
      }
    } else if (key == lone_) {
      // A modifier let go with nothing pressed while it was down.
      lone_ = 0;
      if (!made) {
        Chord chord;
        chord.key = key;
        *out = chord;
        made = true;
      }
    }
  }
  std::copy(std::begin(now), std::end(now), std::begin(was_));
  return made;
}

}  // namespace bf6d
