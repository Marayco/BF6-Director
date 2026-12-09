#include "core/keymap.h"

#include <algorithm>
#include <cstddef>

namespace bf6d {
namespace {

// Virtual-key codes, as Windows numbers them (winuser.h). A letter or a digit is its own ASCII
// code: 'A' is 0x41, '0' is 0x30. The punctuation keys are named as on a US keyboard.
constexpr int kVkLeftMouse = 0x01;
constexpr int kVkRightMouse = 0x02;
constexpr int kVkMiddleMouse = 0x04;
constexpr int kVkMouse4 = 0x05;          // VK_XBUTTON1
constexpr int kVkMouse5 = 0x06;          // VK_XBUTTON2
constexpr int kVkBackspace = 0x08;
constexpr int kVkTab = 0x09;
constexpr int kVkEnter = 0x0D;
constexpr int kVkShift = 0x10;
constexpr int kVkControl = 0x11;
constexpr int kVkAlt = 0x12;             // VK_MENU
constexpr int kVkEscape = 0x1B;
constexpr int kVkSpace = 0x20;
constexpr int kVkPageUp = 0x21;
constexpr int kVkPageDown = 0x22;
constexpr int kVkEnd = 0x23;
constexpr int kVkHome = 0x24;
constexpr int kVkLeft = 0x25;
constexpr int kVkUp = 0x26;
constexpr int kVkRight = 0x27;
constexpr int kVkDown = 0x28;
constexpr int kVkInsert = 0x2D;
constexpr int kVkDelete = 0x2E;
constexpr int kVkLeftWin = 0x5B;
constexpr int kVkRightWin = 0x5C;
constexpr int kVkNumpad0 = 0x60;
constexpr int kVkNumpad9 = 0x69;
constexpr int kVkMultiply = 0x6A;
constexpr int kVkAdd = 0x6B;
constexpr int kVkSubtract = 0x6D;
constexpr int kVkDecimal = 0x6E;
constexpr int kVkDivide = 0x6F;
constexpr int kVkF1 = 0x70;
constexpr int kVkF2 = 0x71;
constexpr int kVkF3 = 0x72;
constexpr int kVkF4 = 0x73;
constexpr int kVkF6 = 0x75;
constexpr int kVkF7 = 0x76;
constexpr int kVkF8 = 0x77;
constexpr int kVkF11 = 0x7A;
constexpr int kVkF24 = 0x87;
constexpr int kVkLeftShift = 0xA0;
constexpr int kVkRightShift = 0xA1;
constexpr int kVkLeftControl = 0xA2;
constexpr int kVkRightControl = 0xA3;
constexpr int kVkLeftAlt = 0xA4;
constexpr int kVkRightAlt = 0xA5;
constexpr int kVkSemicolon = 0xBA;       // VK_OEM_1
constexpr int kVkPlus = 0xBB;            // VK_OEM_PLUS: the = key, + with Shift
constexpr int kVkComma = 0xBC;           // VK_OEM_COMMA
constexpr int kVkMinus = 0xBD;           // VK_OEM_MINUS
constexpr int kVkPeriod = 0xBE;          // VK_OEM_PERIOD
constexpr int kVkSlash = 0xBF;           // VK_OEM_2
constexpr int kVkBacktick = 0xC0;        // VK_OEM_3
constexpr int kVkOpenBracket = 0xDB;     // VK_OEM_4
constexpr int kVkBackslash = 0xDC;       // VK_OEM_5
constexpr int kVkCloseBracket = 0xDD;    // VK_OEM_6
constexpr int kVkQuote = 0xDE;           // VK_OEM_7
constexpr int kMaxKey = 0xFF;            // a virtual-key code is one byte

constexpr char kHexDigits[] = "0123456789ABCDEF";

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool IsSpace(char c) { return c == ' ' || c == '\t'; }

std::string_view Trimmed(std::string_view text) {
  size_t first = 0;
  while (first < text.size() && IsSpace(text[first])) ++first;
  size_t last = text.size();
  while (last > first && IsSpace(text[last - 1])) --last;
  return text.substr(first, last - first);
}

// A name as names are compared: in lower case and without spaces, so that "page UP" and
// "Num+" are "Page up" and "Num +".
std::string Squeezed(std::string_view text) {
  std::string squeezed;
  squeezed.reserve(text.size());
  for (const char c : text) {
    if (!IsSpace(c)) squeezed.push_back(Lower(c));
  }
  return squeezed;
}

// How much of `text` is `word` (given in lower case, read in any case) and the "+" after it,
// spaces before the "+" included; 0 when `text` does not start so.
size_t ModifierLength(std::string_view text, std::string_view word) {
  if (text.size() < word.size()) return 0;
  for (size_t i = 0; i < word.size(); ++i) {
    if (Lower(text[i]) != word[i]) return 0;
  }
  size_t at = word.size();
  while (at < text.size() && IsSpace(text[at])) ++at;
  return at < text.size() && text[at] == '+' ? at + 1 : 0;
}

// Reads one modifier and its "+" ("Ctrl+", "shift +") off the front of `rest` into `chord`,
// and the spaces after it. False, with `rest` as it was, when `rest` does not start with one:
// "Ctrl" on its own is the Ctrl key, and "+" on its own the + key.
bool TakeModifier(std::string_view* rest, Chord* chord) {
  const size_t ctrl_length = ModifierLength(*rest, "ctrl");
  const size_t shift_length = ModifierLength(*rest, "shift");
  const size_t alt_length = ModifierLength(*rest, "alt");
  size_t length = 0;
  if (ctrl_length != 0) {
    chord->ctrl = true;
    length = ctrl_length;
  } else if (shift_length != 0) {
    chord->shift = true;
    length = shift_length;
  } else if (alt_length != 0) {
    chord->alt = true;
    length = alt_length;
  } else {
    return false;
  }
  *rest = Trimmed(rest->substr(length));
  return true;
}

int HexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// The names of the keys that are not a letter, a digit, a numpad digit or a function key.
const char* FixedName(int key) {
  switch (key) {
    case kVkMiddleMouse:
      return "Middle mouse";
    case kVkMouse4:
      return "Mouse 4";
    case kVkMouse5:
      return "Mouse 5";
    case kVkBackspace:
      return "Backspace";
    case kVkTab:
      return "Tab";
    case kVkEnter:
      return "Enter";
    case kVkShift:
      return "Shift";
    case kVkControl:
      return "Ctrl";
    case kVkAlt:
      return "Alt";
    case kVkSpace:
      return "Space";
    case kVkPageUp:
      return "Page up";
    case kVkPageDown:
      return "Page down";
    case kVkEnd:
      return "End";
    case kVkHome:
      return "Home";
    case kVkLeft:
      return "Left";
    case kVkUp:
      return "Up";
    case kVkRight:
      return "Right";
    case kVkDown:
      return "Down";
    case kVkInsert:
      return "Insert";
    case kVkDelete:
      return "Del";
    case kVkMultiply:
      return "Num *";
    case kVkAdd:
      return "Num +";
    case kVkSubtract:
      return "Num -";
    case kVkDecimal:
      return "Num .";
    case kVkDivide:
      return "Num /";
    case kVkSemicolon:
      return ";";
    case kVkPlus:
      return "+";
    case kVkComma:
      return ",";
    case kVkMinus:
      return "-";
    case kVkPeriod:
      return ".";
    case kVkSlash:
      return "/";
    case kVkBacktick:
      return "`";
    case kVkOpenBracket:
      return "[";
    case kVkBackslash:
      return "\\";
    case kVkCloseBracket:
      return "]";
    case kVkQuote:
      return "'";
    default:
      return nullptr;
  }
}

// A key's own name, or "" for a code that has none.
std::string KeyName(int key) {
  if ((key >= '0' && key <= '9') || (key >= 'A' && key <= 'Z')) return std::string(1, static_cast<char>(key));
  if (key >= kVkNumpad0 && key <= kVkNumpad9) return "Num " + std::string(1, static_cast<char>('0' + key - kVkNumpad0));
  if (key >= kVkF1 && key <= kVkF24) return "F" + std::to_string(key - kVkF1 + 1);
  const char* name = FixedName(key);
  return name != nullptr ? std::string(name) : std::string();
}

// The key `name` names, by its own name or as "Key 0xNN"; 0 for none.
int KeyNamed(std::string_view name) {
  const std::string wanted = Squeezed(name);
  const std::string_view number = "key0x";
  if (wanted.size() > number.size() && std::string_view(wanted).substr(0, number.size()) == number) {
    const std::string_view digits = std::string_view(wanted).substr(number.size());
    if (digits.size() > 2) return 0;
    int code = 0;
    for (const char c : digits) {
      const int digit = HexDigit(c);
      if (digit < 0) return 0;
      code = code * 16 + digit;
    }
    return code;   // 0 for "Key 0x00": no key has that code
  }
  for (int key = 1; key <= kMaxKey; ++key) {
    const std::string own = KeyName(key);
    if (!own.empty() && Squeezed(own) == wanted) return key;
  }
  return 0;
}

// The key without its side: the left and right Shift, Ctrl and Alt keys are Shift, Ctrl and
// Alt.
int PlainKey(int key) {
  switch (key) {
    case kVkLeftShift:
    case kVkRightShift:
      return kVkShift;
    case kVkLeftControl:
    case kVkRightControl:
      return kVkControl;
    case kVkLeftAlt:
    case kVkRightAlt:
      return kVkAlt;
    default:
      return key;
  }
}

bool IsModifierKey(int key) {
  const int plain = PlainKey(key);
  return plain == kVkShift || plain == kVkControl || plain == kVkAlt;
}

// A modifier key's own flag says nothing: Windows reports Shift down while the Shift key is,
// so a press of Shift alone may come with the shift flag set.
Chord WithoutOwnFlag(Chord chord) {
  const int plain = PlainKey(chord.key);
  if (plain == kVkShift) chord.shift = false;
  if (plain == kVkControl) chord.ctrl = false;
  if (plain == kVkAlt) chord.alt = false;
  return chord;
}

// A chord as a binding holds it: a modifier key as the generic key, without its own flag.
Chord Normalized(const Chord& chord) {
  Chord normal = WithoutOwnFlag(chord);
  normal.key = PlainKey(normal.key);
  return normal;
}

size_t IndexOf(const std::vector<KeyBinding>& all, std::string_view id) {
  for (size_t i = 0; i < all.size(); ++i) {
    if (std::string_view(all[i].id) == id) return i;
  }
  return all.size();
}

// Takes `chord` away from every binding but the one at `index` whose scope meets that one's.
// The first binding to lose it is named in *taken_from, when that is given. True when any did.
bool TakeChord(std::vector<KeyBinding>& all, size_t index, const Chord& chord, std::string* taken_from) {
  if (chord.key == 0) return false;
  bool taken = false;
  for (size_t i = 0; i < all.size(); ++i) {
    if (i == index || !ScopesMeet(all[i].scope, all[index].scope)) continue;
    for (Chord& theirs : all[i].chords) {
      if (theirs != chord) continue;
      theirs = Chord();
      if (!taken && taken_from != nullptr) *taken_from = all[i].id;
      taken = true;
    }
  }
  return taken;
}

Chord KeyOnly(int key) {
  Chord chord;
  chord.key = key;
  return chord;
}

Chord WithCtrl(int key) {
  Chord chord = KeyOnly(key);
  chord.ctrl = true;
  return chord;
}

Chord WithShift(int key) {
  Chord chord = KeyOnly(key);
  chord.shift = true;
  return chord;
}

Chord WithCtrlShift(int key) {
  Chord chord = WithCtrl(key);
  chord.shift = true;
  return chord;
}

KeyBinding Bind(const char* id, const char* title, KeyScope scope, bool held, const Chord& first,
                const Chord& second) {
  KeyBinding binding;
  binding.id = id;
  binding.title = title;
  binding.scope = scope;
  binding.held = held;
  binding.chords[0] = first;
  binding.chords[1] = second;
  return binding;
}

KeyBinding DirectorKey(const char* id, const char* title, const Chord& first, const Chord& second = Chord()) {
  return Bind(id, title, KeyScope::Director, false, first, second);
}

KeyBinding HeldFlightKey(const char* id, const char* title, const Chord& first, const Chord& second = Chord()) {
  return Bind(id, title, KeyScope::Flight, true, first, second);
}

KeyBinding FlightKey(const char* id, const char* title, const Chord& first, const Chord& second = Chord()) {
  return Bind(id, title, KeyScope::Flight, false, first, second);
}

KeyBinding EditorKey(const char* id, const char* title, const Chord& first, const Chord& second = Chord()) {
  return Bind(id, title, KeyScope::Editor, false, first, second);
}

// MGSV Director's binds (its src/plugin/replay.cpp), this project's F7, and the editor's keys.
// No two bindings whose scopes meet share a chord (keymap_tests checks it).
std::vector<KeyBinding> MakeDefaults() {
  return {
      // The director's: anywhere while the free camera is on.
      DirectorKey("free-camera", "Free camera and editor", KeyOnly(kVkF8), KeyOnly(kVkF2)),
      // N plays and pauses the timeline. Freezing the world keeps a binding with no key, for the
      // person to give one.
      DirectorKey("pause", "Play or pause the timeline", KeyOnly('N')),
      DirectorKey("freeze", "Freeze or unfreeze the world", Chord()),
      DirectorKey("cinematic", "Play cinematic", KeyOnly(kVkF3)),
      DirectorKey("stop", "Stop playing", KeyOnly(kVkF4)),
      DirectorKey("eyes", "Whose eyes the game uses for the player's", KeyOnly(kVkF7)),
      DirectorKey("record", "Record a take in first person, or end it", KeyOnly(kVkF6)),
      // Flying, held. Ctrl here is the Ctrl key itself, not a modifier.
      HeldFlightKey("fly-forward", "Fly forward", KeyOnly('W')),
      HeldFlightKey("fly-back", "Fly back", KeyOnly('S')),
      HeldFlightKey("fly-left", "Fly left", KeyOnly('A')),
      HeldFlightKey("fly-right", "Fly right", KeyOnly('D')),
      HeldFlightKey("fly-up", "Fly up", KeyOnly(kVkSpace), KeyOnly('E')),
      HeldFlightKey("fly-down", "Fly down", KeyOnly(kVkControl), KeyOnly('Q')),
      HeldFlightKey("roll-left", "Roll left", KeyOnly('Z')),
      HeldFlightKey("roll-right", "Roll right", KeyOnly('C')),
      HeldFlightKey("fly-fast", "Fly four times faster (held)", KeyOnly(kVkShift)),
      HeldFlightKey("fly-slow", "Fly four times slower (held)", KeyOnly(kVkAlt)),
      // Flying, once a press.
      FlightKey("level", "Level the camera", KeyOnly('R')),
      FlightKey("speed-up", "Faster flight", KeyOnly(kVkPlus), KeyOnly(kVkAdd)),
      FlightKey("speed-down", "Slower flight", KeyOnly(kVkMinus), KeyOnly(kVkSubtract)),
      FlightKey("place-key", "Place a camera key", KeyOnly(kVkMiddleMouse)),
      FlightKey("remove-key", "Take the last camera key away", KeyOnly('L')),
      FlightKey("time-slower", "Slow time down", KeyOnly(kVkLeft)),
      FlightKey("time-faster", "Speed time up", KeyOnly(kVkRight)),
      // The editor's, while it has the keyboard.
      EditorKey("play", "Play or pause", KeyOnly(kVkSpace)),
      EditorKey("step-back", "Step back one frame", KeyOnly(kVkLeft)),
      EditorKey("step-forward", "Step forward one frame", KeyOnly(kVkRight)),
      EditorKey("to-start", "Go to the start", KeyOnly(kVkHome)),
      EditorKey("to-end", "Go to the end", KeyOnly(kVkEnd)),
      EditorKey("prev-key", "Go to the previous key", KeyOnly(kVkOpenBracket)),
      EditorKey("next-key", "Go to the next key", KeyOnly(kVkCloseBracket)),
      EditorKey("key", "Key the camera at the playhead", KeyOnly('K')),
      EditorKey("camera-view", "Look through the film's camera, or fly your own", KeyOnly('V')),
      EditorKey("unkey", "Remove the key at the playhead", KeyOnly(kVkDelete)),
      EditorKey("rotate-actors", "Move or turn the picked actors in the picture", KeyOnly('R')),
      EditorKey("undo", "Undo", WithCtrl('Z')),
      EditorKey("redo", "Redo", WithCtrl('Y')),
      // An actor copied beside himself, and the picked performances copied and put on an actor at
      // the playhead: the keys every editor has for them. While a field takes text, Ctrl+C and
      // Ctrl+V are the field's (ui/director_ui.cpp HandleShortcuts).
      EditorKey("duplicate-actor", "Duplicate the picked actor beside him", WithCtrl('D')),
      EditorKey("copy-performances", "Copy the picked performances", WithCtrl('C')),
      EditorKey("paste-performances", "Paste performances on the actor at the playhead", WithCtrl('V')),
      EditorKey("new-film", "New film", WithCtrl('N')),
      EditorKey("open-film", "Open a film", WithCtrl('O')),
      EditorKey("save-film", "Save the film", WithCtrl('S')),
      EditorKey("save-film-as", "Save the film as", WithCtrlShift('S')),
      EditorKey("settings", "Settings", WithCtrl(kVkComma)),
      EditorKey("toggle-left", "Show or hide the outliner", WithCtrl('1')),
      EditorKey("toggle-timeline", "Show or hide the timeline", WithCtrl('2')),
      EditorKey("toggle-right", "Show or hide the properties", WithCtrl('3')),
      EditorKey("guides", "Show or hide framing guides", KeyOnly('G')),
      EditorKey("aspect", "Next aspect gate", WithShift('G')),
      EditorKey("palette", "Search actions", WithCtrl('K')),
      EditorKey("shortcuts", "Show keyboard shortcuts", KeyOnly(kVkF1)),
      EditorKey("full-screen", "Full screen on or off", KeyOnly(kVkF11)),
  };
}

}  // namespace

bool operator==(const Chord& a, const Chord& b) {
  return a.key == b.key && a.ctrl == b.ctrl && a.shift == b.shift && a.alt == b.alt;
}

bool operator!=(const Chord& a, const Chord& b) { return !(a == b); }

std::string ChordText(const Chord& chord) {
  if (chord.key <= 0 || chord.key > kMaxKey) return std::string();
  const Chord shown = WithoutOwnFlag(chord);
  std::string text;
  if (shown.ctrl) text += "Ctrl+";
  if (shown.shift) text += "Shift+";
  if (shown.alt) text += "Alt+";
  const std::string name = KeyName(chord.key);
  if (!name.empty()) {
    text += name;
  } else {
    text += "Key 0x";
    text += kHexDigits[(chord.key >> 4) & 0xF];
    text += kHexDigits[chord.key & 0xF];
  }
  return text;
}

bool ParseChord(std::string_view text, Chord* out) {
  Chord chord;
  std::string_view rest = Trimmed(text);
  if (!rest.empty()) {
    while (TakeModifier(&rest, &chord)) {
      if (rest.empty()) return false;   // "Ctrl+" and nothing after it
    }
    chord.key = KeyNamed(rest);
    if (chord.key == 0) return false;
  }
  if (out != nullptr) *out = chord;
  return true;
}

bool ScopesMeet(KeyScope a, KeyScope b) { return a == b || a == KeyScope::Director || b == KeyScope::Director; }

bool FieldKeepsChord(const Chord& chord) {
  if (!chord.ctrl && !chord.alt) return true;
  if (!chord.ctrl || chord.alt) return false;
  switch (chord.key) {
    case 'A':
    case 'C':
    case 'V':
    case 'X':
    case 'Z':
    case 'Y':
    case kVkLeft:
    case kVkRight:
    case kVkHome:
    case kVkEnd:
    case kVkBackspace:
    case kVkDelete:
      return true;
    default:
      return false;
  }
}

bool CanBind(const KeyBinding& binding, const Chord& chord) {
  const Chord wanted = Normalized(chord);
  const int key = wanted.key;
  if (key <= 0 || key > kMaxKey) return false;
  if (key == kVkEscape || key == kVkLeftMouse || key == kVkRightMouse || key == kVkLeftWin || key == kVkRightWin) {
    return false;
  }
  // Tab moves the keyboard between the editor's text fields and reaches the editor for nothing
  // else.
  if (key == kVkTab && binding.scope == KeyScope::Editor) return false;
  const bool modifiers = wanted.ctrl || wanted.shift || wanted.alt;
  if (binding.held) return !modifiers;
  if (IsModifierKey(key)) return false;
  const bool mouse = key >= kVkMiddleMouse && key <= kVkMouse5;
  return !(mouse && modifiers);
}

Keymap::Keymap() : bindings_(DefaultBindings()) {}

const KeyBinding* Keymap::Find(std::string_view id) const {
  const size_t index = IndexOf(bindings_, id);
  return index < bindings_.size() ? &bindings_[index] : nullptr;
}

Chord Keymap::Get(std::string_view id, int slot) const {
  const KeyBinding* binding = Find(id);
  if (binding == nullptr || slot < 0 || slot > 1) return Chord();
  return binding->chords[slot];
}

bool Keymap::Matches(std::string_view id, const Chord& pressed) const {
  const KeyBinding* binding = Find(id);
  const Chord press = Normalized(pressed);
  if (binding == nullptr || press.key <= 0 || press.key > kMaxKey) return false;
  for (const Chord& chord : binding->chords) {
    if (chord.key != press.key) continue;
    if (binding->held) return true;
    if (chord.ctrl == press.ctrl && chord.shift == press.shift && chord.alt == press.alt) return true;
  }
  return false;
}

bool Keymap::Set(std::string_view id, int slot, const Chord& chord, std::string* taken_from) {
  if (taken_from != nullptr) taken_from->clear();
  const size_t index = IndexOf(bindings_, id);
  if (index >= bindings_.size() || slot < 0 || slot > 1) return false;
  const Chord wanted = Normalized(chord);
  if (!CanBind(bindings_[index], wanted)) return false;
  bool changed = TakeChord(bindings_, index, wanted, taken_from);
  KeyBinding& binding = bindings_[index];
  Chord& other = binding.chords[1 - slot];
  if (other == wanted) {
    other = Chord();
    changed = true;
  }
  if (binding.chords[slot] != wanted) {
    binding.chords[slot] = wanted;
    changed = true;
  }
  if (changed) ++revision_;
  return true;
}

void Keymap::Clear(std::string_view id, int slot) {
  const size_t index = IndexOf(bindings_, id);
  if (index >= bindings_.size() || slot < 0 || slot > 1) return;
  Chord& chord = bindings_[index].chords[slot];
  if (chord == Chord()) return;
  chord = Chord();
  ++revision_;
}

void Keymap::Reset(std::string_view id) {
  const size_t index = IndexOf(bindings_, id);
  const std::vector<KeyBinding>& defaults = DefaultBindings();
  if (index >= bindings_.size() || index >= defaults.size()) return;
  bool changed = false;
  for (int slot = 0; slot < 2; ++slot) {
    const Chord& wanted = defaults[index].chords[slot];
    if (TakeChord(bindings_, index, wanted, nullptr)) changed = true;
    if (bindings_[index].chords[slot] != wanted) {
      bindings_[index].chords[slot] = wanted;
      changed = true;
    }
  }
  if (changed) ++revision_;
}

void Keymap::ResetAll() {
  // Chord by chord, so that pointers from Find stay good. The defaults never clash, so nothing
  // has to be taken from anyone.
  const std::vector<KeyBinding>& defaults = DefaultBindings();
  bool changed = false;
  for (size_t i = 0; i < bindings_.size() && i < defaults.size(); ++i) {
    for (int slot = 0; slot < 2; ++slot) {
      if (bindings_[i].chords[slot] == defaults[i].chords[slot]) continue;
      bindings_[i].chords[slot] = defaults[i].chords[slot];
      changed = true;
    }
  }
  if (changed) ++revision_;
}

bool Keymap::IsDefault(std::string_view id) const {
  const size_t index = IndexOf(bindings_, id);
  const std::vector<KeyBinding>& defaults = DefaultBindings();
  if (index >= bindings_.size() || index >= defaults.size()) return false;
  return bindings_[index].chords[0] == defaults[index].chords[0] &&
         bindings_[index].chords[1] == defaults[index].chords[1];
}

std::vector<int> Keymap::PressedKeys() const {
  std::vector<int> keys;
  for (const KeyBinding& binding : bindings_) {
    const bool polled = binding.scope == KeyScope::Director || (binding.scope == KeyScope::Flight && !binding.held);
    if (!polled) continue;
    for (const Chord& chord : binding.chords) {
      if (chord.key != 0 && std::find(keys.begin(), keys.end(), chord.key) == keys.end()) keys.push_back(chord.key);
    }
  }
  return keys;
}

const std::vector<KeyBinding>& DefaultBindings() {
  static const std::vector<KeyBinding> defaults = MakeDefaults();
  return defaults;
}

}  // namespace bf6d
