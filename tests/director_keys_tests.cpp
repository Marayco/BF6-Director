#include <initializer_list>

#include "check.h"
#include "core/director_keys.h"
#include "core/keymap.h"

using namespace bf6d;

namespace {

// Virtual-key codes, as Windows numbers them.
constexpr int kMiddleMouse = 0x04, kTab = 0x09, kLeft = 0x25, kRight = 0x27, kF2 = 0x71, kF3 = 0x72, kF4 = 0x73,
              kF6 = 0x75, kF7 = 0x76, kF8 = 0x77;

// Where a key is pressed: with the editor down (as the director's keys were first made), over
// the editor, or flying the camera with the right mouse button held.
enum class Where { NoEditor, Editor, Flying };

Chord Of(int key, bool ctrl = false, bool shift = false, bool alt = false) {
  Chord chord;
  chord.key = key;
  chord.ctrl = ctrl;
  chord.shift = shift;
  chord.alt = alt;
  return chord;
}

DirectorAction At(Where where, const Keymap& keys, const Chord& chord) {
  return DirectorActionForChord(keys, chord, where == Where::Flying, where != Where::NoEditor);
}

DirectorAction Press(const Keymap& keys, int key, bool ctrl = false, bool shift = false, bool alt = false) {
  return At(Where::NoEditor, keys, Of(key, ctrl, shift, alt));
}

// N plays and pauses the timeline, and leaves the world as it is. Freezing the world has a binding
// of its own, with no key until the person gives it one (the World page has the switch).
void TestNPausesAndUnpauses() { CHECK(Press(Keymap(), 'N') == DirectorAction::PlayPause); }

void TestFreezingTheWorldHasNoKeyUntilGivenOne() {
  Keymap keys;
  CHECK(DirectorActionForBinding("freeze") == DirectorAction::FreezeWorld);
  CHECK(keys.Get("freeze", 0) == Chord() && keys.Get("freeze", 1) == Chord());
  CHECK(keys.Set("freeze", 0, Chord{'P', false, false, false}));
  CHECK(Press(keys, 'P') == DirectorAction::FreezeWorld);
  CHECK(Press(keys, 'N') == DirectorAction::PlayPause);
  CHECK(DirectorKeyActs(DirectorAction::FreezeWorld, true, false, false));
  CHECK(!DirectorKeyActs(DirectorAction::FreezeWorld, true, true, false));   // P types a p in a text field
}

void TestTheArrowsChangeTheSpeedOfTime() {
  CHECK(Press(Keymap(), kLeft) == DirectorAction::Slower);
  CHECK(Press(Keymap(), kRight) == DirectorAction::Faster);
}

void TestTheCameraPathKeys() {
  const Keymap keys;
  CHECK(Press(keys, kMiddleMouse) == DirectorAction::PlaceKey);
  CHECK(Press(keys, 'L') == DirectorAction::RemoveKey);
  CHECK(Press(keys, kF3) == DirectorAction::PlayPath);
  CHECK(Press(keys, kF4) == DirectorAction::StopPath);
}

void TestTheFreeCameraHasTwoKeys() {
  CHECK(Press(Keymap(), kF8) == DirectorAction::ToggleFreeCamera);
  CHECK(Press(Keymap(), kF2) == DirectorAction::ToggleFreeCamera);
}

void TestF7SwitchesWhoseEyesTheGameTakesForThePlayers() { CHECK(Press(Keymap(), kF7) == DirectorAction::ToggleEyes); }

// Record mode: F6 starts a take in first person, and ends it, back in the free camera.
void TestF6StartsAndStopsATake() {
  CHECK(Press(Keymap(), kF6) == DirectorAction::Record);
  CHECK(At(Where::Editor, Keymap(), Of(kF6)) == DirectorAction::Record);
  CHECK(At(Where::Flying, Keymap(), Of(kF6)) == DirectorAction::Record);
  CHECK(DirectorActionForBinding("record") == DirectorAction::Record);
  CHECK(DirectorKeyActs(DirectorAction::Record, true, true, false));
  CHECK(DirectorKeyActs(DirectorAction::Record, false, false, false));
}

// The editor is always up with the free camera: Tab is the editor's own key again.
void TestTabDoesNothing() { CHECK(Press(Keymap(), kTab) == DirectorAction::None); }

// The keys held to fly, and the flight's own presses (level, speed), are the flight's; the
// editor's keys are the editor's.
void TestTheFlightAndEditorKeysAreNotDirectorKeys() {
  const Keymap keys;
  const int flight[] = {'W', 'A', 'S', 'D', 'E', 'Q', 'Z', 'C', 'R', 0x20 /* Space */, 0x11 /* Ctrl */,
                        0x10 /* Shift */, 0x12 /* Alt */, 0xBB /* plus */, 0xBD /* minus */, 'K', 0x2E /* Del */};
  for (const int key : flight) CHECK(Press(keys, key) == DirectorAction::None);
  CHECK(Press(keys, 'S', true) == DirectorAction::None);   // Ctrl+S saves the film
  CHECK(Press(keys, 0) == DirectorAction::None);
  CHECK(Press(keys, -1) == DirectorAction::None);
  CHECK(Press(keys, 4096) == DirectorAction::None);
}

void TestEveryActionHasADefaultKey() {
  // Each action must be on at least one of the default keys, but the editor's toggle, which no
  // key has now, and freezing the world, whose binding has none until the person gives it one.
  constexpr int kActions = static_cast<int>(DirectorAction::FreezeWorld) + 1;
  bool seen[kActions] = {};
  bool keyed[kActions] = {};
  for (const KeyBinding& binding : DefaultBindings()) {
    const DirectorAction action = DirectorActionForBinding(binding.id);
    seen[static_cast<int>(action)] = true;
    keyed[static_cast<int>(action)] = keyed[static_cast<int>(action)] || binding.chords[0].key != 0;
  }
  for (int action = 1; action < kActions; ++action) {
    if (action == static_cast<int>(DirectorAction::ToggleEditor)) continue;
    CHECK(seen[action]);
    if (action != static_cast<int>(DirectorAction::FreezeWorld)) CHECK(keyed[action]);
  }
  CHECK(!seen[static_cast<int>(DirectorAction::ToggleEditor)]);
  CHECK(!keyed[static_cast<int>(DirectorAction::FreezeWorld)]);
}

void TestEveryDirectorKeyIsPolled() {
  // The watcher polls the keymap's pressed keys: each default key of an action is among them.
  const Keymap keys;
  const std::vector<int> polled = keys.PressedKeys();
  for (const KeyBinding& binding : keys.bindings()) {
    if (DirectorActionForBinding(binding.id) == DirectorAction::None) continue;
    for (const Chord& chord : binding.chords) {
      if (chord.key == 0) continue;
      bool found = false;
      for (const int key : polled) found = found || key == chord.key;
      CHECK(found);
    }
  }
}

// A key moved in Settings acts from its new place, and no longer from its old one.
void TestAChangedKeyActs() {
  Keymap keys;
  CHECK(keys.Set("pause", 0, Chord{'P', false, false, false}));
  CHECK(Press(keys, 'P') == DirectorAction::PlayPause);
  CHECK(Press(keys, 'N') == DirectorAction::None);
  CHECK(keys.Set("cinematic", 1, Chord{'P', true, false, false}));
  CHECK(Press(keys, 'P', true) == DirectorAction::PlayPath);
  CHECK(Press(keys, 'P') == DirectorAction::PlayPause);
}

// A modifier held to fly (Ctrl down, Shift faster, Alt slower) does not stop a key from acting;
// a chord with exactly the modifiers held comes first.
void TestAHeldModifierStillLetsAKeyAct() {
  Keymap keys;
  CHECK(Press(keys, kMiddleMouse, true) == DirectorAction::PlaceKey);
  CHECK(Press(keys, 'N', false, true) == DirectorAction::PlayPause);
  CHECK(Press(keys, 'L', false, false, true) == DirectorAction::RemoveKey);
  CHECK(keys.Set("stop", 1, Chord{kF3, false, true, false}));
  CHECK(Press(keys, kF3, false, true) == DirectorAction::StopPath);
  CHECK(Press(keys, kF3) == DirectorAction::PlayPath);
}

// A press is the binding's whose scope is live where it is pressed: over the editor its own
// keys, flying the flight's, the director's anywhere.
void TestWhereAKeyIsPressedDecidesWhoseItIs() {
  const Keymap keys;
  CHECK(At(Where::Editor, keys, Of(kLeft)) == DirectorAction::None);   // the editor steps the playhead
  CHECK(At(Where::Flying, keys, Of(kLeft)) == DirectorAction::Slower);
  CHECK(At(Where::Editor, keys, Of(kMiddleMouse)) == DirectorAction::None);
  CHECK(At(Where::Flying, keys, Of(kMiddleMouse)) == DirectorAction::PlaceKey);
  CHECK(At(Where::Flying, keys, Of('L')) == DirectorAction::RemoveKey);
  for (const Where where : {Where::NoEditor, Where::Editor, Where::Flying}) {
    CHECK(At(where, keys, Of('N')) == DirectorAction::PlayPause);
    CHECK(At(where, keys, Of(kF3)) == DirectorAction::PlayPath);
    CHECK(At(where, keys, Of(kF8)) == DirectorAction::ToggleFreeCamera);
  }
}

// A chord that a binding has exactly is that binding's, even where the key alone would be the
// director's: Shift+N given to an editor action no longer plays or pauses over the editor.
void TestAnExactChordComesBeforeTheKeyAlone() {
  Keymap keys;
  CHECK(keys.Set("guides", 0, Of('N', false, true)));
  CHECK(At(Where::Editor, keys, Of('N', false, true)) == DirectorAction::None);
  CHECK(At(Where::Editor, keys, Of('N')) == DirectorAction::PlayPause);
  // Flying, the editor's keys are not live: Shift held to fly faster, N still plays or pauses.
  CHECK(At(Where::Flying, keys, Of('N', false, true)) == DirectorAction::PlayPause);
}

void TestTheBindingsOfTheWatcher() {
  CHECK(DirectorActionForBinding("free-camera") == DirectorAction::ToggleFreeCamera);
  CHECK(DirectorActionForBinding("pause") == DirectorAction::PlayPause);
  CHECK(DirectorActionForBinding("freeze") == DirectorAction::FreezeWorld);
  CHECK(DirectorActionForBinding("cinematic") == DirectorAction::PlayPath);
  CHECK(DirectorActionForBinding("stop") == DirectorAction::StopPath);
  CHECK(DirectorActionForBinding("eyes") == DirectorAction::ToggleEyes);
  CHECK(DirectorActionForBinding("place-key") == DirectorAction::PlaceKey);
  CHECK(DirectorActionForBinding("remove-key") == DirectorAction::RemoveKey);
  CHECK(DirectorActionForBinding("time-slower") == DirectorAction::Slower);
  CHECK(DirectorActionForBinding("time-faster") == DirectorAction::Faster);
  CHECK(DirectorActionForBinding("level") == DirectorAction::None);
  CHECK(DirectorActionForBinding("play") == DirectorAction::None);
  CHECK(DirectorActionForBinding("") == DirectorAction::None);
}

// Over the editor a key is placed only with the right mouse button held, as in MGSV Director.
void TestTheMiddleMouseButtonKeysOnlyWithTheRightOneHeld() {
  CHECK(!DirectorKeyActs(DirectorAction::PlaceKey, false, false, false));
  CHECK(DirectorKeyActs(DirectorAction::PlaceKey, false, false, true));
  CHECK(!DirectorKeyActs(DirectorAction::PlaceKey, true, false, false));
  CHECK(DirectorKeyActs(DirectorAction::PlaceKey, true, false, true));
}

void TestTheSwitchesActOverTheEditor() {
  const DirectorAction always[] = {DirectorAction::ToggleFreeCamera, DirectorAction::ToggleEditor,
                                   DirectorAction::ToggleEyes, DirectorAction::PlayPath, DirectorAction::StopPath};
  for (const DirectorAction action : always) {
    CHECK(DirectorKeyActs(action, false, false, false));
    CHECK(DirectorKeyActs(action, true, false, false));
    CHECK(DirectorKeyActs(action, true, true, false));
  }
}

void TestNPausesOverTheEditorUnlessAFieldIsTyped() {
  CHECK(DirectorKeyActs(DirectorAction::PlayPause, false, false, false));
  CHECK(DirectorKeyActs(DirectorAction::PlayPause, true, false, false));
  CHECK(!DirectorKeyActs(DirectorAction::PlayPause, true, true, false));
}

// The flight's presses (time slower and faster, the last key away) act while the right mouse
// button flies the camera, and with the editor down; over the editor its own keys (the arrows
// step the playhead) are its own.
void TestTheFlightsPressesActWhileFlying() {
  const DirectorAction flight[] = {DirectorAction::Slower, DirectorAction::Faster, DirectorAction::RemoveKey};
  for (const DirectorAction action : flight) {
    CHECK(DirectorKeyActs(action, false, false, false));
    CHECK(!DirectorKeyActs(action, true, false, false));
    CHECK(DirectorKeyActs(action, true, false, true));
    CHECK(DirectorKeyActs(action, false, false, true));
  }
}

void TestNoActionNeverActs() { CHECK(!DirectorKeyActs(DirectorAction::None, false, false, true)); }

// While a text field of the editor has the keyboard, a key it reads is its own, whatever the
// key is bound to: a person who gave a director action a letter can still type that letter.
void TestTheKeysATextFieldReads() {
  for (int key = 'A'; key <= 'Z'; ++key) CHECK(TextFieldKey(key));
  for (int key = '0'; key <= '9'; ++key) CHECK(TextFieldKey(key));
  CHECK(TextFieldKey(0x20));   // Space
  CHECK(TextFieldKey(0xBD));   // minus
  CHECK(TextFieldKey(0xBB));   // plus
  CHECK(TextFieldKey(0xDB));   // [
  CHECK(TextFieldKey(0x6B));   // the number pad's plus
  CHECK(TextFieldKey(0x65));   // the number pad's 5
  CHECK(TextFieldKey(0x08));   // Backspace
  CHECK(TextFieldKey(0x2E));   // Delete
  CHECK(TextFieldKey(0x0D));   // Enter
  CHECK(TextFieldKey(0x09));   // Tab
  CHECK(TextFieldKey(0x25));   // Left
  CHECK(TextFieldKey(0x27));   // Right
  CHECK(TextFieldKey(0x24));   // Home
  CHECK(TextFieldKey(0x23));   // End
  CHECK(!TextFieldKey(0x72));  // F3
  CHECK(!TextFieldKey(0x77));  // F8
  CHECK(!TextFieldKey(0x04));  // the middle mouse button
  CHECK(!TextFieldKey(0x1B));  // Esc
  CHECK(!TextFieldKey(0x13));  // Pause
  CHECK(!TextFieldKey(0x11));  // Ctrl alone
  CHECK(!TextFieldKey(0));
  CHECK(!TextFieldKey(300));
}

}  // namespace

int main() {
  TestNPausesAndUnpauses();
  TestFreezingTheWorldHasNoKeyUntilGivenOne();
  TestTheArrowsChangeTheSpeedOfTime();
  TestTheCameraPathKeys();
  TestTheFreeCameraHasTwoKeys();
  TestF7SwitchesWhoseEyesTheGameTakesForThePlayers();
  TestF6StartsAndStopsATake();
  TestTabDoesNothing();
  TestTheFlightAndEditorKeysAreNotDirectorKeys();
  TestEveryActionHasADefaultKey();
  TestEveryDirectorKeyIsPolled();
  TestAChangedKeyActs();
  TestAHeldModifierStillLetsAKeyAct();
  TestWhereAKeyIsPressedDecidesWhoseItIs();
  TestAnExactChordComesBeforeTheKeyAlone();
  TestTheBindingsOfTheWatcher();
  TestTheMiddleMouseButtonKeysOnlyWithTheRightOneHeld();
  TestTheSwitchesActOverTheEditor();
  TestNPausesOverTheEditorUnlessAFieldIsTyped();
  TestTheFlightsPressesActWhileFlying();
  TestNoActionNeverActs();
  TestTheKeysATextFieldReads();
  return test::Finish("director_keys_tests");
}
