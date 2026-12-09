#pragma once

// The keys a person can change, as the editor's Settings > Keys lists them, each with its
// default. The defaults are MGSV Director's binds (the ones core/director_keys.h and
// core/fly_camera.h hold) and the editor's own.
//
// A key is a Windows virtual-key code, kept as a plain number so that nothing here needs
// windows.h. Nothing here reads the keyboard either: a watcher polls PressedKeys() and asks
// Matches() which binding a press is; the editor shows the bindings and changes them.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bf6d {

// A key and the modifiers held with it. `key` is a Windows virtual-key code, the mouse's
// middle and side buttons included (0x04, 0x05, 0x06); 0 is no key.
struct Chord {
  int key = 0;
  bool ctrl = false;
  bool shift = false;
  bool alt = false;
};

bool operator==(const Chord& a, const Chord& b);
bool operator!=(const Chord& a, const Chord& b);

// How a chord is shown and saved: "Ctrl+Shift+S", "F3", "Space", "Middle mouse", "Mouse 4",
// "Mouse 5", "Left", "Right", "Up", "Down", "Home", "End", "Page up", "Page down", "Insert",
// "Del", "Backspace", "Enter", "Tab", "[", "]", ";", "'", ",", ".", "/", "\" (one backslash),
// "`", "-", "+" (VK_OEM_PLUS 0xBB, the = key), "Num 0".."Num 9", "Num +", "Num -", "Num *",
// "Num /", "Num .", "A".."Z", "0".."9", "F1".."F24", and "Ctrl", "Shift", "Alt" for a
// modifier key on its own (VK_CONTROL 0x11, VK_SHIFT 0x10, VK_MENU 0x12; such a chord has no
// modifier flags, and a modifier key's own flag, which Windows reports down while the key is,
// is not written twice). Any other code is "Key 0xNN", two hex digits in upper case.
// Modifiers come first, in the order Ctrl+Shift+Alt+. "" for no key, and for a number that is
// no key code (outside 1..0xFF).
std::string ChordText(const Chord& chord);

// The reverse of ChordText: true, with the chord in *out, when `text` names one. Names compare
// without regard to case, spaces around "+" are allowed ("ctrl + k"), and modifiers may come in
// any order. "Ctrl+" followed by nothing, or a name it does not know, is false, and *out stays
// as it was. "+" alone is the + key; "Ctrl++" is Ctrl with the + key. Empty text is no key, as
// ChordText writes it. `out` may be null, to check the text only.
bool ParseChord(std::string_view text, Chord* out);

// Where a key acts. Director: anywhere while the free camera is on. Flight: only while the
// right mouse button is held to fly. Editor: while the editor has the keyboard (not flying).
enum class KeyScope { Director, Flight, Editor };

// Whether two scopes can see the same press: Director meets every scope; Flight and Editor do
// not meet each other; a scope meets itself.
bool ScopesMeet(KeyScope a, KeyScope b);

// Whether a chord is a text field's own while it takes text, and no action of the editor's then:
// any key without Ctrl or Alt (letters are letters), and the Ctrl chords a field edits with (all,
// copy, cut, paste, undo, redo, and a word along or away: Ctrl with an arrow, Home, End, Backspace
// or Delete). Regression, 2026-12-09: Ctrl+C in the browser's search would have copied the picked
// performances, and Ctrl+Z there undid the film's last edit along with the field's.
bool FieldKeepsChord(const Chord& chord);

struct KeyBinding {
  std::string id;
  std::string title;      // what it does, as Settings lists it
  KeyScope scope = KeyScope::Editor;
  bool held = false;      // a flight key that acts while held (W A S D...), rather than once per press
  Chord chords[2];        // the binding and a second one; key 0 is none
};

// Whether `chord` can be given to `binding`: never Esc (0x1B), the left or right mouse button
// (0x01, 0x02), which the editor and the flight take, the Windows keys (0x5B, 0x5C), key 0, or
// a number that is no key code; not Tab for an Editor binding (it moves the keyboard between the
// editor's text fields and reaches the editor for nothing else). A modifier key on its own (Ctrl, Shift, Alt, and their
// left/right forms 0xA0-0xA5, which are stored as the generic 0x10, 0x11, 0x12) only for a held
// binding; a held binding takes no modifier flags. Mouse buttons (0x04-0x06) take no modifier
// flags. A modifier key's own flag goes with the key and does not count: Shift pressed alone is
// Shift, whether or not the shift flag came with it.
bool CanBind(const KeyBinding& binding, const Chord& chord);

// The bindings a person has. One press does one thing: Set and Reset take a chord away from
// any other binding that could see the same press. Not locked: the caller keeps one thread
// from changing it while another reads it.
class Keymap {
 public:
  Keymap();                                              // every binding at its default
  const std::vector<KeyBinding>& bindings() const { return bindings_; }   // in the order of DefaultBindings()
  // Null for an unknown id. Bindings are never added or removed, so the pointer stays good.
  const KeyBinding* Find(std::string_view id) const;
  Chord Get(std::string_view id, int slot = 0) const;    // none for an unknown id or slot
  // Whether `pressed` is one of the binding's chords: same key, and the same Ctrl, Shift and
  // Alt (a held binding matches on the key alone). The left and right forms of a modifier key
  // count as the modifier key. False for an unknown id and for no key.
  bool Matches(std::string_view id, const Chord& pressed) const;
  // Gives a binding a chord in slot 0 or 1. The left/right forms of modifiers (0xA0-0xA5) are
  // stored as the generic key. Any other binding whose scope meets this one's and that has an
  // equal chord loses that chord (its slot becomes none), and the first such id is put in
  // *taken_from (empty when none, as after a refusal). Setting a chord the binding already has
  // in the other slot moves it. False, and nothing changes, for an unknown id, a slot other
  // than 0 or 1, or a chord CanBind refuses.
  bool Set(std::string_view id, int slot, const Chord& chord, std::string* taken_from = nullptr);
  void Clear(std::string_view id, int slot);             // the slot becomes none
  // To its default (both slots). Another binding whose scope meets this one's and that has one
  // of those chords now loses it, as with Set.
  void Reset(std::string_view id);
  void ResetAll();
  bool IsDefault(std::string_view id) const;             // false for an unknown id
  // The keys of every Director binding and of every Flight binding that is not held, without
  // repeats, for a watcher that polls them once a press.
  std::vector<int> PressedKeys() const;
  // Goes up by one on every change that changes something.
  uint64_t revision() const { return revision_; }

 private:
  std::vector<KeyBinding> bindings_;
  uint64_t revision_ = 0;
};

// The defaults, one KeyBinding each, for Settings' "Reset" and for tests.
const std::vector<KeyBinding>& DefaultBindings();

}  // namespace bf6d
