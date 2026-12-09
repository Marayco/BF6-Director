#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "check.h"
#include "core/keymap.h"

using namespace bf6d;

namespace {

// Virtual-key codes, as Windows numbers them.
constexpr int kLeftMouse = 0x01, kRightMouse = 0x02, kMiddleMouse = 0x04, kMouse4 = 0x05, kMouse5 = 0x06;
constexpr int kShift = 0x10, kCtrl = 0x11, kAlt = 0x12, kEsc = 0x1B, kSpace = 0x20, kHome = 0x24, kLeft = 0x25,
              kRight = 0x27, kDel = 0x2E, kLeftWin = 0x5B, kRightWin = 0x5C, kNumPlus = 0x6B, kNumMinus = 0x6D;
constexpr int kF2 = 0x71, kF3 = 0x72, kF4 = 0x73, kF6 = 0x75, kF7 = 0x76, kF8 = 0x77, kF9 = 0x78, kF11 = 0x7A;
constexpr int kPlus = 0xBB, kComma = 0xBC, kMinus = 0xBD;

Chord Key(int key, bool ctrl = false, bool shift = false, bool alt = false) {
  Chord chord;
  chord.key = key;
  chord.ctrl = ctrl;
  chord.shift = shift;
  chord.alt = alt;
  return chord;
}

// The chord `text` reads as; one with a key no press has (-1) when it reads as none.
Chord Parsed(std::string_view text) {
  Chord chord;
  return ParseChord(text, &chord) ? chord : Key(-1);
}

bool IsModifierKey(int key) { return key == kShift || key == kCtrl || key == kAlt || (key >= 0xA0 && key <= 0xA5); }

// True when the chord's text reads back as the chord.
bool ReadsBack(const Chord& chord) {
  const std::string text = ChordText(chord);
  Chord back = Key(-1);
  const bool same = ParseChord(text, &back) && back == chord;
  if (!same) std::printf("  key 0x%02X reads back wrong from \"%s\"\n", static_cast<unsigned>(chord.key), text.c_str());
  return same;
}

// True when the key is written as `name` and `name` reads as the key.
bool IsNamed(int key, const std::string& name) {
  Chord back = Key(-1);
  const bool same = ChordText(Key(key)) == name && ParseChord(name, &back) && back == Key(key);
  if (!same) std::printf("  key 0x%02X is not \"%s\"\n", static_cast<unsigned>(key), name.c_str());
  return same;
}

struct KeyAndName {
  int key;
  const char* name;
};

// Every named key but the letters, the digits, the numpad digits and the function keys.
const KeyAndName kNamedKeys[] = {
    {0x04, "Middle mouse"}, {0x05, "Mouse 4"}, {0x06, "Mouse 5"}, {0x08, "Backspace"}, {0x09, "Tab"},
    {0x0D, "Enter"},        {0x10, "Shift"},   {0x11, "Ctrl"},    {0x12, "Alt"},       {0x20, "Space"},
    {0x21, "Page up"},      {0x22, "Page down"}, {0x23, "End"},   {0x24, "Home"},      {0x25, "Left"},
    {0x26, "Up"},           {0x27, "Right"},   {0x28, "Down"},    {0x2D, "Insert"},    {0x2E, "Del"},
    {0x6A, "Num *"},        {0x6B, "Num +"},   {0x6D, "Num -"},   {0x6E, "Num ."},     {0x6F, "Num /"},
    {0xBA, ";"},            {0xBB, "+"},       {0xBC, ","},       {0xBD, "-"},         {0xBE, "."},
    {0xBF, "/"},            {0xC0, "`"},       {0xDB, "["},       {0xDC, "\\"},        {0xDD, "]"},
    {0xDE, "'"},
};

KeyBinding Binding(KeyScope scope, bool held) {
  KeyBinding binding;
  binding.id = "test";
  binding.title = "A binding to test with";
  binding.scope = scope;
  binding.held = held;
  return binding;
}

// Every chord of every binding, two a binding, in order.
std::vector<Chord> AllChords(const std::vector<KeyBinding>& bindings) {
  std::vector<Chord> chords;
  for (const KeyBinding& binding : bindings) {
    chords.push_back(binding.chords[0]);
    chords.push_back(binding.chords[1]);
  }
  return chords;
}

void TestChordsAreEqualWhenKeyAndModifiersAre() {
  CHECK(Key('S', true) == Key('S', true));
  CHECK(Key('S', true) != Key('S'));
  CHECK(Key('S') != Key('D'));
  CHECK(Key('S', false, true) != Key('S', false, false, true));
  CHECK(Chord() == Key(0));
}

void TestEveryNamedKeyIsWrittenAndReadByItsName() {
  for (const KeyAndName& named : kNamedKeys) CHECK(IsNamed(named.key, named.name));
  for (int i = 0; i < 26; ++i) CHECK(IsNamed('A' + i, std::string(1, static_cast<char>('A' + i))));
  for (int i = 0; i < 10; ++i) {
    CHECK(IsNamed('0' + i, std::string(1, static_cast<char>('0' + i))));
    CHECK(IsNamed(0x60 + i, "Num " + std::string(1, static_cast<char>('0' + i))));
  }
  for (int i = 0; i < 24; ++i) CHECK(IsNamed(0x70 + i, "F" + std::to_string(i + 1)));
  CHECK(ChordText(Key(0xDC)) == "\\");   // one backslash
}

void TestACodeWithoutANameIsWrittenAsANumber() {
  CHECK(ChordText(Key(kEsc)) == "Key 0x1B");
  CHECK(ChordText(Key(0x03)) == "Key 0x03");
  CHECK(ChordText(Key(0x6C)) == "Key 0x6C");
  CHECK(ChordText(Key(0xA2)) == "Key 0xA2");   // the left Ctrl key; a binding holds it as Ctrl
  CHECK(ChordText(Key(0xFF)) == "Key 0xFF");
  CHECK(ChordText(Key(0x2C, true)) == "Ctrl+Key 0x2C");
  CHECK(Parsed("Key 0x1B") == Key(kEsc));
  CHECK(Parsed("key 0xa2") == Key(0xA2));
  CHECK(Parsed("KEY 0X2c") == Key(0x2C));
  CHECK(Parsed("ctrl + Key 0x2C") == Key(0x2C, true));
  CHECK(Parsed("Key 0x41") == Key('A'));        // a code that has a name reads too
}

void TestEveryCodeReadsBackWithAndWithoutModifiers() {
  for (int key = 1; key <= 0xFF; ++key) {
    CHECK(ReadsBack(Key(key)));
    if (!IsModifierKey(key)) CHECK(ReadsBack(Key(key, true, true, true)));
  }
}

void TestModifiersAreWrittenFirstCtrlShiftAlt() {
  CHECK(ChordText(Key('S', true, true)) == "Ctrl+Shift+S");
  CHECK(ChordText(Key(kF3, true, false, true)) == "Ctrl+Alt+F3");
  CHECK(ChordText(Key('K', false, true, true)) == "Shift+Alt+K");
  CHECK(ChordText(Key(kSpace, true, true, true)) == "Ctrl+Shift+Alt+Space");
  CHECK(ChordText(Key(kComma, true)) == "Ctrl+,");
  CHECK(Parsed("Alt+Shift+Ctrl+S") == Key('S', true, true, true));   // read in any order
  CHECK(ChordText(Parsed("Shift+Ctrl+S")) == "Ctrl+Shift+S");
}

void TestNamesReadInAnyCaseAndWithSpacesAroundPlus() {
  CHECK(Parsed("ctrl + k") == Key('K', true));
  CHECK(Parsed("CTRL+SHIFT+s") == Key('S', true, true));
  CHECK(Parsed("  Alt +F4 ") == Key(kF4, false, false, true));
  CHECK(Parsed("page UP") == Key(0x21));
  CHECK(Parsed("MIDDLE mouse") == Key(kMiddleMouse));
  CHECK(Parsed("num -") == Key(kNumMinus));
  CHECK(Parsed("f11") == Key(kF11));
  CHECK(Parsed("del") == Key(kDel));
}

void TestThePlusKeyIsAKeyAsWellAsTheJoin() {
  CHECK(Parsed("+") == Key(kPlus));
  CHECK(Parsed("Ctrl++") == Key(kPlus, true));
  CHECK(Parsed("ctrl + +") == Key(kPlus, true));
  CHECK(Parsed("Ctrl+Shift++") == Key(kPlus, true, true));
  CHECK(ChordText(Key(kPlus, true)) == "Ctrl++");
  CHECK(Parsed("Num +") == Key(kNumPlus));
  CHECK(Parsed("Ctrl+Num +") == Key(kNumPlus, true));
  CHECK(ChordText(Key(kNumPlus, true)) == "Ctrl+Num +");
}

void TestTextThatNamesNoChordIsRefused() {
  const char* const wrong[] = {"Ctrl+",    "ctrl +",    "Ctrl+Shift+", "Shift+Alt+ ", "Hyper",  "Ctrl+Hyper",
                               "K+Ctrl",   "Ctrl+A+B",  "F0",          "F25",         "Num 10", "Key 0x",
                               "Key 0x00", "Key 0x100", "Key 0xG1",    "Key 1B",      "++",     "Ctrl+++"};
  for (const char* text : wrong) {
    Chord out = Key('Q');
    CHECK(!ParseChord(text, &out));
    CHECK(out == Key('Q'));   // a refusal leaves the chord as it was
  }
  CHECK(!ParseChord("Ctrl+", nullptr));
  CHECK(ParseChord("Ctrl+S", nullptr));   // the text only checked
}

void TestNoKeyIsNoText() {
  CHECK(ChordText(Chord()).empty());
  CHECK(ChordText(Key(0, true, true, true)).empty());   // modifiers without a key are no chord
  CHECK(ChordText(Key(0x100)).empty());                 // nor is a number that is no key code
  CHECK(ChordText(Key(-1)).empty());
  Chord out = Key('Q');
  CHECK(ParseChord("", &out) && out == Chord());
  out = Key('Q');
  CHECK(ParseChord("   ", &out) && out == Chord());
}

// Windows reports a modifier down while its key is, so Ctrl pressed alone may come with the
// ctrl flag set. The text says Ctrl once.
void TestAModifierKeyIsWrittenWithoutItsOwnFlag() {
  CHECK(ChordText(Key(kCtrl)) == "Ctrl");
  CHECK(ChordText(Key(kCtrl, true)) == "Ctrl");
  CHECK(ChordText(Key(kShift, false, true)) == "Shift");
  CHECK(ChordText(Key(kShift, true)) == "Ctrl+Shift");
  CHECK(ReadsBack(Key(kShift, true, false, true)));
  CHECK(ReadsBack(Key(kAlt, true, true)));
  CHECK(ReadsBack(Key(kCtrl, false, true, true)));
}

void TestWhichScopesMeet() {
  CHECK(ScopesMeet(KeyScope::Director, KeyScope::Director));
  CHECK(ScopesMeet(KeyScope::Director, KeyScope::Flight));
  CHECK(ScopesMeet(KeyScope::Flight, KeyScope::Director));
  CHECK(ScopesMeet(KeyScope::Director, KeyScope::Editor));
  CHECK(ScopesMeet(KeyScope::Editor, KeyScope::Director));
  CHECK(ScopesMeet(KeyScope::Flight, KeyScope::Flight));
  CHECK(ScopesMeet(KeyScope::Editor, KeyScope::Editor));
  CHECK(!ScopesMeet(KeyScope::Flight, KeyScope::Editor));   // flying, the editor does not have the keyboard
  CHECK(!ScopesMeet(KeyScope::Editor, KeyScope::Flight));
}

void TestSomeKeysAreNeverBound() {
  const KeyBinding pressed = Binding(KeyScope::Editor, false);
  const KeyBinding held = Binding(KeyScope::Flight, true);
  const int never[] = {kEsc, kLeftMouse, kRightMouse, kLeftWin, kRightWin, 0, -1, 0x100};
  for (const int key : never) {
    CHECK(!CanBind(pressed, Key(key)));
    CHECK(!CanBind(pressed, Key(key, true)));
    CHECK(!CanBind(held, Key(key)));
  }
}

void TestAModifierKeyAloneIsOnlyForAHeldBinding() {
  const int modifiers[] = {kShift, kCtrl, kAlt, 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5};
  for (const int key : modifiers) {
    CHECK(CanBind(Binding(KeyScope::Flight, true), Key(key)));
    CHECK(!CanBind(Binding(KeyScope::Flight, false), Key(key)));
    CHECK(!CanBind(Binding(KeyScope::Director, false), Key(key)));
    CHECK(!CanBind(Binding(KeyScope::Editor, false), Key(key)));
  }
}

void TestAHeldBindingTakesNoModifiers() {
  const KeyBinding held = Binding(KeyScope::Flight, true);
  CHECK(CanBind(held, Key('W')));
  CHECK(CanBind(held, Key(kMiddleMouse)));
  CHECK(!CanBind(held, Key('W', true)));
  CHECK(!CanBind(held, Key('W', false, true)));
  CHECK(!CanBind(held, Key('W', false, false, true)));
  CHECK(!CanBind(held, Key(kShift, true)));         // Ctrl and Shift together are not one key
  // A modifier key pressed alone, with its own flag set as Windows reports it: still that key.
  CHECK(CanBind(held, Key(kShift, false, true)));
  CHECK(CanBind(held, Key(0xA3, true)));            // the right Ctrl key
}

void TestMouseButtonsTakeNoModifiers() {
  const KeyBinding pressed = Binding(KeyScope::Editor, false);
  const int buttons[] = {kMiddleMouse, kMouse4, kMouse5};
  for (const int button : buttons) {
    CHECK(CanBind(pressed, Key(button)));
    CHECK(!CanBind(pressed, Key(button, true)));
    CHECK(!CanBind(pressed, Key(button, false, true)));
    CHECK(!CanBind(pressed, Key(button, false, false, true)));
  }
}

// Tab moves the keyboard between the editor's text fields and is given to the editor for
// nothing else (plugin/overlay.cpp), so it cannot be one of the editor's keys. The director's
// and the flight's keys are read from the keyboard itself, so they can have it.
void TestTabIsNoKeyOfTheEditors() {
  constexpr int kTab = 0x09;
  CHECK(!CanBind(Binding(KeyScope::Editor, false), Key(kTab)));
  CHECK(!CanBind(Binding(KeyScope::Editor, false), Key(kTab, true)));
  CHECK(!CanBind(Binding(KeyScope::Editor, false), Key(kTab, false, true)));
  CHECK(CanBind(Binding(KeyScope::Director, false), Key(kTab)));
  CHECK(CanBind(Binding(KeyScope::Flight, false), Key(kTab)));
  CHECK(CanBind(Binding(KeyScope::Flight, true), Key(kTab)));
}

void TestOtherKeysTakeAnyModifiers() {
  CHECK(CanBind(Binding(KeyScope::Editor, false), Key('S', true, true, true)));
  CHECK(CanBind(Binding(KeyScope::Director, false), Key(kF3, false, false, true)));
  CHECK(CanBind(Binding(KeyScope::Flight, false), Key(kPlus, true)));
  CHECK(CanBind(Binding(KeyScope::Editor, false), Key(0x2C)));   // a key without a name
}

void TestABindingIsFoundByItsId() {
  const Keymap keymap;
  const KeyBinding* pause = keymap.Find("pause");
  CHECK(pause != nullptr);
  if (pause != nullptr) {
    CHECK(pause->title == "Play or pause the timeline");
    CHECK(pause->scope == KeyScope::Director && !pause->held);
  }
  const KeyBinding* freeze = keymap.Find("freeze");
  CHECK(freeze != nullptr);
  if (freeze != nullptr) {
    CHECK(freeze->title == "Freeze or unfreeze the world");
    CHECK(freeze->scope == KeyScope::Director && !freeze->held);
    CHECK(freeze->chords[0] == Chord() && freeze->chords[1] == Chord());   // no key until given one
  }
  CHECK(keymap.Find("no-such-binding") == nullptr);
  CHECK(keymap.Get("free-camera") == Key(kF8));
  CHECK(keymap.Get("free-camera", 1) == Key(kF2));
  CHECK(keymap.Get("pause", 1) == Chord());           // no second chord
  CHECK(keymap.Get("free-camera", 2) == Chord());
  CHECK(keymap.Get("free-camera", -1) == Chord());
  CHECK(keymap.Get("no-such-binding") == Chord());
}

void TestAPressMatchesWithTheSameModifiers() {
  const Keymap keymap;
  CHECK(keymap.Matches("save-film", Key('S', true)));
  CHECK(!keymap.Matches("save-film", Key('S')));
  CHECK(!keymap.Matches("save-film", Key('S', true, true)));
  CHECK(keymap.Matches("save-film-as", Key('S', true, true)));
  CHECK(!keymap.Matches("save-film-as", Key('S', true, true, true)));
  CHECK(keymap.Matches("pause", Key('N')));
  CHECK(!keymap.Matches("pause", Key('N', true)));    // Ctrl+N is a new film
  CHECK(keymap.Matches("new-film", Key('N', true)));
  CHECK(keymap.Matches("free-camera", Key(kF8)));
  CHECK(keymap.Matches("free-camera", Key(kF2)));      // the second chord
  CHECK(!keymap.Matches("free-camera", Key(kF3)));
  CHECK(!keymap.Matches("no-such-binding", Key(kF8)));
  CHECK(!keymap.Matches("pause", Chord()));
}

void TestAHeldBindingMatchesOnTheKeyAlone() {
  const Keymap keymap;
  CHECK(keymap.Matches("fly-forward", Key('W')));
  CHECK(keymap.Matches("fly-forward", Key('W', false, true)));      // flying fast
  CHECK(keymap.Matches("fly-forward", Key('W', true, false, true)));
  CHECK(!keymap.Matches("fly-forward", Key('S')));
  CHECK(keymap.Matches("fly-up", Key('E', false, true)));           // the second chord
  CHECK(keymap.Matches("fly-fast", Key(kShift)));
  CHECK(keymap.Matches("fly-fast", Key(0xA0)));                     // the left Shift key is Shift
  CHECK(keymap.Matches("fly-down", Key(0xA3, true)));               // the right Ctrl key is Ctrl
  CHECK(keymap.Matches("level", Key('R')));
  CHECK(!keymap.Matches("level", Key('R', false, true)));           // level is pressed, not held
}

void TestRTurnsActorsInTheEditorAndLevelsTheCameraInFlight() {
  const Keymap keymap;
  CHECK(keymap.Get("rotate-actors") == Key('R'));
  const KeyBinding* rotate = keymap.Find("rotate-actors");
  CHECK(rotate != nullptr && rotate->scope == KeyScope::Editor && !rotate->held);
  CHECK(keymap.Get("level") == Key('R'));            // flying, R still levels the camera
}

void TestSetGivesASlotAChord() {
  Keymap keymap;
  std::string taken = "junk";
  CHECK(keymap.Set("guides", 1, Key('H'), &taken));
  CHECK(taken.empty());
  CHECK(keymap.Get("guides", 0) == Key('G') && keymap.Get("guides", 1) == Key('H'));
  CHECK(keymap.Matches("guides", Key('H')));
  CHECK(!keymap.IsDefault("guides"));
  CHECK(keymap.Set("guides", 0, Key('J')));                         // taken_from may be left out
  CHECK(keymap.Get("guides", 0) == Key('J') && keymap.Get("guides", 1) == Key('H'));
}

void TestSettingAChordTheOtherSlotHasMovesIt() {
  Keymap keymap;
  CHECK(keymap.Set("free-camera", 1, Key(kF8)));
  CHECK(keymap.Get("free-camera", 0) == Chord() && keymap.Get("free-camera", 1) == Key(kF8));
  CHECK(keymap.Set("free-camera", 0, Key(kF8)));
  CHECK(keymap.Get("free-camera", 0) == Key(kF8) && keymap.Get("free-camera", 1) == Chord());
  // Over the chord that was there: E moves to the first slot, and Space is gone.
  CHECK(keymap.Set("fly-up", 0, Key('E')));
  CHECK(keymap.Get("fly-up", 0) == Key('E') && keymap.Get("fly-up", 1) == Chord());
}

void TestSetTakesTheChordFromABindingItMeets() {
  Keymap keymap;
  std::string taken;
  CHECK(keymap.Set("guides", 0, Key('K'), &taken));     // an editor key from an editor key
  CHECK(taken == "key");
  CHECK(keymap.Get("key", 0) == Chord() && keymap.Get("guides", 0) == Key('K'));
  CHECK(keymap.Set("pause", 0, Key('W'), &taken));     // the director's keys act while flying
  CHECK(taken == "fly-forward");
  CHECK(keymap.Get("fly-forward", 0) == Chord() && keymap.Get("pause", 0) == Key('W'));
  CHECK(keymap.Set("eyes", 0, Key(kHome), &taken));     // and in the editor
  CHECK(taken == "to-start");
  CHECK(keymap.Get("to-start", 0) == Chord());
  CHECK(keymap.Set("level", 0, Key(kF4), &taken));      // and a flight key takes a director key
  CHECK(taken == "stop");
  CHECK(keymap.Get("stop", 0) == Chord());
}

void TestFlightAndEditorKeepTheirChordsFromEachOther() {
  Keymap keymap;
  std::string taken = "junk";
  CHECK(keymap.Set("level", 0, Key(kHome), &taken));
  CHECK(taken.empty());
  CHECK(keymap.Get("to-start", 0) == Key(kHome) && keymap.Get("level", 0) == Key(kHome));
  CHECK(keymap.Set("guides", 0, Key('W'), &taken));
  CHECK(taken.empty());
  CHECK(keymap.Get("fly-forward", 0) == Key('W') && keymap.Get("guides", 0) == Key('W'));
  // As the defaults do: Space plays in the editor and flies up while flying.
  CHECK(keymap.Get("play") == keymap.Get("fly-up"));
}

void TestADirectorChordIsTakenFromEveryScope() {
  Keymap keymap;
  std::string taken;
  CHECK(keymap.Set("pause", 0, Key(kSpace), &taken));
  CHECK(taken == "fly-up");                             // the first of the two that had it
  CHECK(keymap.Get("fly-up", 0) == Chord() && keymap.Get("fly-up", 1) == Key('E'));
  CHECK(keymap.Get("play", 0) == Chord());
}

void TestAChordIsTakenOnlyWithTheSameModifiers() {
  Keymap keymap;
  std::string taken;
  CHECK(keymap.Set("guides", 1, Key('K', true), &taken));
  CHECK(taken == "palette");
  CHECK(keymap.Get("palette", 0) == Chord());
  CHECK(keymap.Get("key", 0) == Key('K'));              // K alone is another chord
}

void TestLeftAndRightModifierKeysAreStoredAsTheModifier() {
  Keymap keymap;
  std::string taken;
  CHECK(keymap.Set("fly-fast", 1, Key(0xA2), &taken));  // the left Ctrl key
  CHECK(keymap.Get("fly-fast", 1) == Key(kCtrl));
  CHECK(taken == "fly-down");                           // which flew down with Ctrl
  CHECK(keymap.Get("fly-down", 0) == Chord() && keymap.Get("fly-down", 1) == Key('Q'));
  // The right Shift key, with the shift flag Windows reports for it: Shift.
  CHECK(keymap.Set("fly-slow", 1, Key(0xA1, false, true), &taken));
  CHECK(keymap.Get("fly-slow", 1) == Key(kShift) && keymap.Get("fly-slow", 0) == Key(kAlt));
  CHECK(taken == "fly-fast");
  CHECK(keymap.Get("fly-fast", 0) == Chord() && keymap.Get("fly-fast", 1) == Key(kCtrl));
}

void TestARefusedSetChangesNothing() {
  Keymap keymap;
  const std::vector<Chord> before = AllChords(keymap.bindings());
  const uint64_t at_start = keymap.revision();
  std::string taken = "junk";
  CHECK(!keymap.Set("no-such-binding", 0, Key('H'), &taken));
  CHECK(taken.empty());
  CHECK(!keymap.Set("guides", 2, Key('H')));
  CHECK(!keymap.Set("guides", -1, Key('H')));
  CHECK(!keymap.Set("guides", 0, Key(kEsc)));
  CHECK(!keymap.Set("guides", 0, Chord()));
  CHECK(!keymap.Set("play", 0, Key(kShift)));                 // a modifier key alone, once a press
  CHECK(!keymap.Set("pause", 0, Key(kShift)));               // nor taken from the flight for it
  CHECK(!keymap.Set("fly-forward", 0, Key('W', true)));       // a held binding with a modifier
  CHECK(!keymap.Set("place-key", 0, Key(kMiddleMouse, true)));
  CHECK(!keymap.Set("pause", 0, Key(kLeftMouse)));
  CHECK(AllChords(keymap.bindings()) == before);
  CHECK(keymap.revision() == at_start);
}

void TestClearEmptiesOneSlot() {
  Keymap keymap;
  const uint64_t at_start = keymap.revision();
  keymap.Clear("free-camera", 1);
  CHECK(keymap.Get("free-camera", 0) == Key(kF8) && keymap.Get("free-camera", 1) == Chord());
  CHECK(keymap.revision() == at_start + 1);
  CHECK(!keymap.IsDefault("free-camera"));
  keymap.Clear("free-camera", 1);                       // nothing left to clear
  keymap.Clear("free-camera", 2);
  keymap.Clear("no-such-binding", 0);
  CHECK(keymap.Get("free-camera", 0) == Key(kF8));
  CHECK(keymap.revision() == at_start + 1);
}

void TestResetPutsABindingBack() {
  Keymap keymap;
  CHECK(keymap.Set("guides", 0, Key('H')));
  CHECK(keymap.Set("guides", 1, Key('J')));
  CHECK(!keymap.IsDefault("guides"));
  keymap.Reset("guides");
  CHECK(keymap.IsDefault("guides"));
  CHECK(keymap.Get("guides", 0) == Key('G') && keymap.Get("guides", 1) == Chord());
}

// One press does one thing, after a reset too: a default the binding lost to another comes
// back from it.
void TestResetTakesItsDefaultsBack() {
  Keymap keymap;
  std::string taken;
  CHECK(keymap.Set("pause", 0, Key(kF8), &taken));
  CHECK(taken == "free-camera");
  keymap.Reset("free-camera");
  CHECK(keymap.Get("free-camera", 0) == Key(kF8) && keymap.Get("free-camera", 1) == Key(kF2));
  CHECK(keymap.Get("pause", 0) == Chord());
  CHECK(keymap.IsDefault("free-camera") && !keymap.IsDefault("pause"));
}

void TestResetAllPutsEveryBindingBack() {
  Keymap keymap;
  CHECK(keymap.Set("pause", 0, Key(kSpace)));
  CHECK(keymap.Set("fly-fast", 1, Key(kCtrl)));
  keymap.Clear("save-film", 0);
  const KeyBinding* freeze = keymap.Find("pause");
  keymap.ResetAll();
  for (const KeyBinding& binding : keymap.bindings()) CHECK(keymap.IsDefault(binding.id));
  CHECK(AllChords(keymap.bindings()) == AllChords(DefaultBindings()));
  // The pointer Find gave is still good, and sees the binding put back.
  CHECK(freeze != nullptr && freeze == keymap.Find("pause") && freeze->chords[0] == Key('N'));
  CHECK(!keymap.IsDefault("no-such-binding"));
}

void TestTheWatcherPollsTheDirectorKeysAndThePressedFlightKeys() {
  const Keymap keymap;
  const std::vector<int> expected = {kF8,  kF2,      'N',    kF3,       kF4,          kF7, kF6,  'R',
                                     kPlus, kNumPlus, kMinus, kNumMinus, kMiddleMouse, 'L', kLeft, kRight};
  const std::vector<int> keys = keymap.PressedKeys();
  CHECK(keys == expected);
  // The held flight keys are read while flying, not polled for presses.
  const int held[] = {'W', 'A', 'S', 'D', kSpace, 'E', 'Q', 'Z', 'C', kCtrl, kShift, kAlt};
  for (const int key : held) CHECK(std::find(keys.begin(), keys.end(), key) == keys.end());
}

void TestAKeyIsPolledOnceAndNotForTheEditor() {
  Keymap keymap;
  CHECK(keymap.Set("pause", 1, Key('N', true)));       // N and Ctrl+N: one key to poll
  std::vector<int> keys = keymap.PressedKeys();
  CHECK(std::count(keys.begin(), keys.end(), 'N') == 1);
  CHECK(keymap.Set("guides", 1, Key(kF9)));             // the editor reads its own keys
  keys = keymap.PressedKeys();
  CHECK(std::find(keys.begin(), keys.end(), kF9) == keys.end());
  CHECK(keymap.Set("level", 1, Key(kF9)));              // a flight key pressed once is polled
  keys = keymap.PressedKeys();
  CHECK(std::count(keys.begin(), keys.end(), kF9) == 1);
  CHECK(keymap.Get("guides", 1) == Key(kF9));           // and the editor keeps it too
}

void TestTheRevisionMovesOnlyWhenSomethingChanges() {
  Keymap keymap;
  const uint64_t at_start = keymap.revision();
  CHECK(keymap.Set("pause", 0, Key('N')));             // already so
  keymap.Reset("pause");
  keymap.ResetAll();
  keymap.Clear("pause", 1);
  CHECK(!keymap.Set("pause", 0, Key(kEsc)));
  CHECK(keymap.revision() == at_start);
  CHECK(keymap.Set("pause", 0, Key('M')));
  CHECK(keymap.revision() == at_start + 1);
  CHECK(keymap.Set("free-camera", 1, Key(kF8)));        // a move changes two slots: one step
  CHECK(keymap.revision() == at_start + 2);
  CHECK(keymap.Set("pause", 1, Key(kF3)));             // taken from another binding: one step
  CHECK(keymap.revision() == at_start + 3);
  keymap.ResetAll();                                    // three bindings back at once: one step
  CHECK(keymap.revision() == at_start + 4);
  keymap.ResetAll();
  CHECK(keymap.revision() == at_start + 4);
}

// While a field takes text, the keys it edits with are its own (regression, 2026-12-09: Ctrl+C in the
// browser's search would have copied the picked performances, and Ctrl+Z there undid the film's last
// edit along with the field's). Saving, settings and the panels stay the editor's.
void TestATextFieldKeepsTheKeysItEditsWith() {
  CHECK(FieldKeepsChord(Key('D')));                      // letters are letters
  CHECK(FieldKeepsChord(Key(kSpace)));
  CHECK(FieldKeepsChord(Key('C', true)) && FieldKeepsChord(Key('V', true)) && FieldKeepsChord(Key('X', true)));
  CHECK(FieldKeepsChord(Key('A', true)) && FieldKeepsChord(Key('Z', true)) && FieldKeepsChord(Key('Y', true)));
  CHECK(FieldKeepsChord(Key(kLeft, true)) && FieldKeepsChord(Key(kRight, true)));
  CHECK(!FieldKeepsChord(Key('S', true)));               // Ctrl+S saves the film even from a field
  CHECK(!FieldKeepsChord(Key('D', true)));               // and Ctrl+D duplicates the actor
  CHECK(!FieldKeepsChord(Key('K', true)));               // and Ctrl+K searches the actions
  CHECK(!FieldKeepsChord(Key('S', true, true)));
  CHECK(!FieldKeepsChord(Key('C', true, false, true)));  // Ctrl+Alt+C is no field's
  CHECK(!FieldKeepsChord(Key(kF3, false, false, true)));  // nor Alt+F3
  // Every default the editor's search or fields would leave alone is one a field does not keep.
  const Keymap keymap;
  CHECK(FieldKeepsChord(keymap.Get("copy-performances")) && FieldKeepsChord(keymap.Get("paste-performances")));
  CHECK(FieldKeepsChord(keymap.Get("undo")) && !FieldKeepsChord(keymap.Get("save-film")));
}

void TestTheDefaultsAreMgsvDirectorsBinds() {
  const std::vector<KeyBinding>& defaults = DefaultBindings();
  CHECK(defaults.size() == 53);
  if (defaults.empty()) return;
  CHECK(defaults.front().id == "free-camera" && defaults.back().id == "full-screen");
  const Keymap keymap;
  CHECK(keymap.bindings().size() == defaults.size());
  CHECK(keymap.Get("camera-view") == Key('V'));   // look through the film's camera, or fly your own
  CHECK(keymap.Get("pause") == Key('N') && keymap.Get("cinematic") == Key(kF3) && keymap.Get("stop") == Key(kF4));
  CHECK(keymap.Get("eyes") == Key(kF7));
  CHECK(keymap.Get("fly-down", 0) == Key(kCtrl) && keymap.Get("fly-down", 1) == Key('Q'));   // the key, no flag
  CHECK(keymap.Get("fly-up", 0) == Key(kSpace) && keymap.Get("fly-up", 1) == Key('E'));
  CHECK(keymap.Get("fly-fast") == Key(kShift) && keymap.Get("fly-slow") == Key(kAlt));
  CHECK(keymap.Get("speed-up", 0) == Key(kPlus) && keymap.Get("speed-up", 1) == Key(kNumPlus));
  CHECK(keymap.Get("speed-down", 0) == Key(kMinus) && keymap.Get("speed-down", 1) == Key(kNumMinus));
  CHECK(keymap.Get("place-key") == Key(kMiddleMouse));
  CHECK(keymap.Get("time-slower") == Key(kLeft) && keymap.Get("time-faster") == Key(kRight));
  CHECK(keymap.Get("save-film-as") == Key('S', true, true));
  CHECK(keymap.Get("settings") == Key(kComma, true));
  CHECK(keymap.Get("toggle-timeline") == Key('2', true));
  CHECK(keymap.Get("aspect") == Key('G', false, true));
  CHECK(keymap.Get("full-screen") == Key(kF11));
  // An actor copied, and performances copied and put on another: the keys every editor has for
  // them.
  CHECK(keymap.Get("duplicate-actor") == Key('D', true));
  CHECK(keymap.Get("copy-performances") == Key('C', true));
  CHECK(keymap.Get("paste-performances") == Key('V', true));
  const KeyBinding* duplicate = keymap.Find("duplicate-actor");
  CHECK(duplicate != nullptr && duplicate->scope == KeyScope::Editor);
  const KeyBinding* level = keymap.Find("level");
  CHECK(level != nullptr && level->scope == KeyScope::Flight && !level->held);   // pressed, not held
  const KeyBinding* fast = keymap.Find("fly-fast");
  CHECK(fast != nullptr && fast->held && fast->title == "Fly four times faster (held)");
  const KeyBinding* play = keymap.Find("play");
  CHECK(play != nullptr && play->scope == KeyScope::Editor && !play->held);
}

void TestEveryDefaultCanBeShownAndBound() {
  const std::vector<KeyBinding>& defaults = DefaultBindings();
  for (size_t i = 0; i < defaults.size(); ++i) {
    const KeyBinding& binding = defaults[i];
    CHECK(!binding.id.empty() && !binding.title.empty());
    CHECK(!binding.held || binding.scope == KeyScope::Flight);
    // Each has a key to begin with, but freezing the world (N plays and pauses the timeline; the
    // World page and a key of the person's own choosing freeze the world).
    CHECK(binding.id == "freeze" ? binding.chords[0].key == 0 : binding.chords[0].key != 0);
    for (const Chord& chord : binding.chords) {
      if (chord.key == 0) continue;
      CHECK(CanBind(binding, chord));
      CHECK(ReadsBack(chord));
    }
    for (size_t j = i + 1; j < defaults.size(); ++j) CHECK(binding.id != defaults[j].id);
  }
  const Keymap keymap;
  CHECK(AllChords(keymap.bindings()) == AllChords(defaults));
  for (const KeyBinding& binding : defaults) CHECK(keymap.IsDefault(binding.id));
}

// One press must do one thing: no two bindings that can see the same press share a chord, and
// a held binding, which acts on its key whatever modifiers are down, shares its key with none
// of them.
void TestTheDefaultsHaveNoClashWhereScopesMeet() {
  const std::vector<KeyBinding>& defaults = DefaultBindings();
  int clashes = 0;
  for (size_t i = 0; i < defaults.size(); ++i) {
    const KeyBinding& a = defaults[i];
    // Every binding has a key, but freezing the world, which waits for the person to give it one.
    if (a.chords[0].key == 0) {
      CHECK(a.id == "freeze" && a.chords[1].key == 0);
    } else {
      CHECK(a.chords[0] != a.chords[1]);
    }
    for (size_t j = i + 1; j < defaults.size(); ++j) {
      const KeyBinding& b = defaults[j];
      if (!ScopesMeet(a.scope, b.scope)) continue;
      for (const Chord& mine : a.chords) {
        for (const Chord& theirs : b.chords) {
          if (mine.key == 0 || theirs.key == 0) continue;
          const bool clash = mine == theirs || ((a.held || b.held) && mine.key == theirs.key);
          if (!clash) continue;
          std::printf("  %s and %s clash on %s\n", a.id.c_str(), b.id.c_str(), ChordText(mine).c_str());
          ++clashes;
        }
      }
    }
  }
  CHECK(clashes == 0);
  // And Set agrees: giving every binding its defaults again takes nothing from anyone.
  Keymap keymap;
  const uint64_t at_start = keymap.revision();
  for (const KeyBinding& binding : defaults) {
    for (int slot = 0; slot < 2; ++slot) {
      if (binding.chords[slot].key == 0) continue;
      std::string taken = "junk";
      CHECK(keymap.Set(binding.id, slot, binding.chords[slot], &taken) && taken.empty());
    }
  }
  CHECK(keymap.revision() == at_start);
}

}  // namespace

int main() {
  TestChordsAreEqualWhenKeyAndModifiersAre();
  TestEveryNamedKeyIsWrittenAndReadByItsName();
  TestACodeWithoutANameIsWrittenAsANumber();
  TestEveryCodeReadsBackWithAndWithoutModifiers();
  TestModifiersAreWrittenFirstCtrlShiftAlt();
  TestNamesReadInAnyCaseAndWithSpacesAroundPlus();
  TestThePlusKeyIsAKeyAsWellAsTheJoin();
  TestTextThatNamesNoChordIsRefused();
  TestNoKeyIsNoText();
  TestAModifierKeyIsWrittenWithoutItsOwnFlag();
  TestWhichScopesMeet();
  TestSomeKeysAreNeverBound();
  TestAModifierKeyAloneIsOnlyForAHeldBinding();
  TestAHeldBindingTakesNoModifiers();
  TestMouseButtonsTakeNoModifiers();
  TestTabIsNoKeyOfTheEditors();
  TestOtherKeysTakeAnyModifiers();
  TestABindingIsFoundByItsId();
  TestAPressMatchesWithTheSameModifiers();
  TestAHeldBindingMatchesOnTheKeyAlone();
  TestRTurnsActorsInTheEditorAndLevelsTheCameraInFlight();
  TestSetGivesASlotAChord();
  TestSettingAChordTheOtherSlotHasMovesIt();
  TestSetTakesTheChordFromABindingItMeets();
  TestFlightAndEditorKeepTheirChordsFromEachOther();
  TestADirectorChordIsTakenFromEveryScope();
  TestAChordIsTakenOnlyWithTheSameModifiers();
  TestLeftAndRightModifierKeysAreStoredAsTheModifier();
  TestARefusedSetChangesNothing();
  TestClearEmptiesOneSlot();
  TestResetPutsABindingBack();
  TestResetTakesItsDefaultsBack();
  TestResetAllPutsEveryBindingBack();
  TestTheWatcherPollsTheDirectorKeysAndThePressedFlightKeys();
  TestAKeyIsPolledOnceAndNotForTheEditor();
  TestTheRevisionMovesOnlyWhenSomethingChanges();
  TestTheDefaultsAreMgsvDirectorsBinds();
  TestATextFieldKeepsTheKeysItEditsWith();
  TestEveryDefaultCanBeShownAndBound();
  TestTheDefaultsHaveNoClashWhereScopesMeet();
  return test::Finish("keymap_tests");
}
