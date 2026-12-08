#pragma once

// The director's keys: what a press does while the free camera is on. Which key is which is
// the person's to choose (Settings > Keys, core/keymap.h). The defaults are MGSV Director's: N
// plays and pauses the timeline (the world is frozen by a binding of its own, with no key until the
// person gives it one), Left and Right change the speed of time while flying, the middle mouse
// button with the right one held places a camera-path key, L takes the last one away, F3
// plays the cinematic, F4 stops it, F2 (and F8) starts the free camera if it is not on already
// (there is no going back to first person for now). F7 is this project's own: it switches
// whose eyes the game takes for the player's (plugin/free_camera.h).
//
// The keys held to fly (W A S D and the rest) and the flight's own presses (level, speed) are
// read by the flight (plugin/fly.cpp); the editor's keys by the editor.

#include <string_view>

#include "core/keymap.h"

namespace bf6d {

enum class DirectorAction {
  None = 0,
  ToggleFreeCamera,
  PlayPause,      // the film plays, or pauses where it is; the world is left as it is
  Slower,
  Faster,
  PlaceKey,
  RemoveKey,
  PlayPath,
  StopPath,
  ToggleEyes,
  ToggleEditor,   // no key has it (Tab did until 0.9.1)
  Record,         // a take in first person starts, or ends back in the free camera
  FreezeWorld,    // the world freezes, or runs again (no default key)
};

// What a binding of the keymap does for the watcher of the director's keys; None for one the
// watcher does not act on (the flight's own, the editor's).
DirectorAction DirectorActionForBinding(std::string_view id);

// Whose a press is: the binding it matches among those live where it was pressed (Director
// bindings anywhere; Flight ones while `flying`, the right mouse button held, or with no
// `editor` up; Editor ones over the editor when not flying). A binding with exactly the
// modifiers held comes first; failing that, one without modifiers whose key it is, so that a
// modifier held to fly (Ctrl down, Shift faster, Alt slower) does not stop a key from acting.
// The keys held to fly are never a press's. Null when the press is no one's.
const KeyBinding* BindingForPress(const Keymap& keys, const Chord& pressed, bool flying, bool editor);

// What a press does for the watcher of the director's keys: the action of BindingForPress's
// binding, None when that is not one of the watcher's.
DirectorAction DirectorActionForChord(const Keymap& keys, const Chord& pressed, bool flying, bool editor);

// Whether a press acts now. `editor`: the editor is up; `typing`: one of its text fields has
// the keyboard; `right_held`: the right mouse button is down, flying the camera. Over the
// editor the flight's presses wait for the right button: the editor's own keys (the arrows
// step the playhead) are the editor's.
bool DirectorKeyActs(DirectorAction action, bool editor, bool typing, bool right_held);

// Whether a text field reads the key: a letter, a digit, a mark, Space, the number pad, or a key
// that moves in or edits the text (Backspace, Delete, Enter, Tab, the arrows, Home, End, Page Up
// and Down, Insert). While one of the editor's text fields has the keyboard, a press of such a
// key is the field's whatever it is bound to and whatever modifiers are held (Ctrl+A, Ctrl+Z and
// Ctrl+Left are the field's too).
bool TextFieldKey(int key);

}  // namespace bf6d
