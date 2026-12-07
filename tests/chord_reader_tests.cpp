#include <initializer_list>

#include "check.h"
#include "core/chord_reader.h"

using namespace bf6d;

namespace {

constexpr int kShift = 0x10, kCtrl = 0x11, kAlt = 0x12, kLeftButton = 0x01, kRightButton = 0x02, kMiddle = 0x04,
              kLeftCtrl = 0xA2, kF3 = 0x72;

// One reading of the keyboard with these keys down.
struct Keys {
  bool down[256] = {};
  Keys(std::initializer_list<int> held) {
    for (const int key : held) down[key] = true;
  }
};

bool Feed(ChordReader* reader, std::initializer_list<int> held, Chord* out) { return reader->Feed(Keys(held).down, out); }

bool Is(const Chord& chord, int key, bool ctrl = false, bool shift = false, bool alt = false) {
  return chord.key == key && chord.ctrl == ctrl && chord.shift == shift && chord.alt == alt;
}

void TestAKeyPressedMakesAChord() {
  ChordReader reader;
  Chord chord;
  CHECK(!Feed(&reader, {}, &chord));
  CHECK(Feed(&reader, {'S'}, &chord));
  CHECK(Is(chord, 'S'));
  CHECK(!Feed(&reader, {'S'}, &chord));   // held: no second chord
  CHECK(!Feed(&reader, {}, &chord));
  CHECK(Feed(&reader, {kF3}, &chord));
  CHECK(Is(chord, kF3));
}

// What is down when the reading starts was pressed before the editor asked for a key.
void TestTheFirstReadingOnlyLearns() {
  ChordReader reader;
  Chord chord;
  CHECK(!Feed(&reader, {'S'}, &chord));
  CHECK(!Feed(&reader, {'S'}, &chord));
  CHECK(!Feed(&reader, {}, &chord));
  CHECK(Feed(&reader, {'S'}, &chord));
  reader.Reset();
  CHECK(!Feed(&reader, {}, &chord));
  CHECK(Feed(&reader, {'Q'}, &chord));
  CHECK(Is(chord, 'Q'));
}

void TestModifiersHeldGoWithTheKey() {
  ChordReader reader;
  Chord chord;
  Feed(&reader, {}, &chord);
  CHECK(!Feed(&reader, {kCtrl}, &chord));
  CHECK(!Feed(&reader, {kCtrl, kShift}, &chord));
  CHECK(Feed(&reader, {kCtrl, kShift, 'S'}, &chord));
  CHECK(Is(chord, 'S', true, true));
  // Letting the modifiers go afterwards makes nothing more.
  CHECK(!Feed(&reader, {kCtrl, kShift}, &chord));
  CHECK(!Feed(&reader, {kShift}, &chord));
  CHECK(!Feed(&reader, {}, &chord));
  CHECK(!Feed(&reader, {kAlt}, &chord));
  CHECK(Feed(&reader, {kAlt, 'K'}, &chord));
  CHECK(Is(chord, 'K', false, false, true));
}

// A modifier pressed and let go on its own is a chord of its own: the keys held to fly.
void TestAModifierAloneIsAChordWhenLetGo() {
  ChordReader reader;
  Chord chord;
  Feed(&reader, {}, &chord);
  CHECK(!Feed(&reader, {kCtrl}, &chord));
  CHECK(Feed(&reader, {}, &chord));
  CHECK(Is(chord, kCtrl));
  CHECK(!Feed(&reader, {kShift}, &chord));
  CHECK(!Feed(&reader, {kShift, kCtrl}, &chord));   // two modifiers: no longer alone
  CHECK(!Feed(&reader, {kShift}, &chord));
  CHECK(!Feed(&reader, {}, &chord));
}

void TestAKeyAndItsModifierInOneReading() {
  ChordReader reader;
  Chord chord;
  Feed(&reader, {}, &chord);
  CHECK(Feed(&reader, {kCtrl, 'S'}, &chord));
  CHECK(Is(chord, 'S', true));
  CHECK(!Feed(&reader, {}, &chord));
}

// The middle and side buttons are keys; the left and right ones are the editor's and the
// flight's and are never read. A mouse button takes no modifiers.
void TestTheMouseButtons() {
  ChordReader reader;
  Chord chord;
  Feed(&reader, {}, &chord);
  CHECK(!Feed(&reader, {kLeftButton}, &chord));
  CHECK(!Feed(&reader, {kLeftButton, kRightButton}, &chord));
  CHECK(!Feed(&reader, {}, &chord));
  CHECK(Feed(&reader, {kCtrl, kMiddle}, &chord));
  CHECK(Is(chord, kMiddle));
  CHECK(!Feed(&reader, {}, &chord));
  CHECK(Feed(&reader, {0x05}, &chord));
  CHECK(Is(chord, 0x05));
}

// Windows reports a modifier twice: as the generic key and as its left or right one. Only the
// generic one is read.
void TestTheSidedModifierCodesAreNotRead() {
  ChordReader reader;
  Chord chord;
  Feed(&reader, {}, &chord);
  CHECK(!Feed(&reader, {kLeftCtrl}, &chord));
  CHECK(!Feed(&reader, {}, &chord));
  CHECK(!Feed(&reader, {kCtrl, kLeftCtrl}, &chord));
  CHECK(Feed(&reader, {}, &chord));
  CHECK(Is(chord, kCtrl));
}

}  // namespace

int main() {
  TestAKeyPressedMakesAChord();
  TestTheFirstReadingOnlyLearns();
  TestModifiersHeldGoWithTheKey();
  TestAModifierAloneIsAChordWhenLetGo();
  TestAKeyAndItsModifierInOneReading();
  TestTheMouseButtons();
  TestTheSidedModifierCodesAreNotRead();
  return test::Finish("chord_reader_tests");
}
