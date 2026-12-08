#include "core/director_keys.h"

#include <initializer_list>

namespace bf6d {
namespace {

struct Named {
  const char* id;
  DirectorAction action;
};

// The bindings of core/keymap.h the watcher acts on.
constexpr Named kActions[] = {
    {"free-camera", DirectorAction::ToggleFreeCamera},
    {"pause", DirectorAction::PlayPause},
    {"freeze", DirectorAction::FreezeWorld},
    {"cinematic", DirectorAction::PlayPath},
    {"stop", DirectorAction::StopPath},
    {"eyes", DirectorAction::ToggleEyes},
    {"record", DirectorAction::Record},
    {"place-key", DirectorAction::PlaceKey},
    {"remove-key", DirectorAction::RemoveKey},
    {"time-slower", DirectorAction::Slower},
    {"time-faster", DirectorAction::Faster},
};

}  // namespace

DirectorAction DirectorActionForBinding(std::string_view id) {
  for (const Named& named : kActions) {
    if (id == named.id) return named.action;
  }
  return DirectorAction::None;
}

const KeyBinding* BindingForPress(const Keymap& keys, const Chord& pressed, bool flying, bool editor) {
  const auto live = [&](const KeyBinding& binding) {
    if (binding.held) return false;
    switch (binding.scope) {
      case KeyScope::Director:
        return true;
      case KeyScope::Flight:
        return flying || !editor;
      case KeyScope::Editor:
        return editor && !flying;
    }
    return false;
  };
  // The chord as it was pressed, then its key alone.
  Chord bare;
  bare.key = pressed.key;
  for (const Chord& chord : {pressed, bare}) {
    for (const KeyBinding& binding : keys.bindings()) {
      if (live(binding) && keys.Matches(binding.id, chord)) return &binding;
    }
  }
  return nullptr;
}

DirectorAction DirectorActionForChord(const Keymap& keys, const Chord& pressed, bool flying, bool editor) {
  const KeyBinding* binding = BindingForPress(keys, pressed, flying, editor);
  return binding ? DirectorActionForBinding(binding->id) : DirectorAction::None;
}

bool DirectorKeyActs(DirectorAction action, bool editor, bool typing, bool right_held) {
  switch (action) {
    case DirectorAction::None:
      return false;
    case DirectorAction::PlaceKey:
      return right_held;
    case DirectorAction::PlayPause:
    case DirectorAction::FreezeWorld:
      return !(editor && typing);   // N types an n in a text field
    case DirectorAction::Slower:
    case DirectorAction::Faster:
    case DirectorAction::RemoveKey:
      return !editor || right_held;
    default:
      return true;
  }
}

bool TextFieldKey(int key) {
  if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return true;
  if (key >= 0x60 && key <= 0x6F) return true;                        // the number pad
  if ((key >= 0xBA && key <= 0xC0) || (key >= 0xDB && key <= 0xDF) || key == 0xE2) return true;   // marks
  switch (key) {
    case 0x08:   // Backspace
    case 0x09:   // Tab
    case 0x0D:   // Enter
    case 0x20:   // Space
    case 0x21:   // Page Up
    case 0x22:   // Page Down
    case 0x23:   // End
    case 0x24:   // Home
    case 0x25:   // the arrows
    case 0x26:
    case 0x27:
    case 0x28:
    case 0x2D:   // Insert
    case 0x2E:   // Delete
      return true;
    default:
      return false;
  }
}

}  // namespace bf6d
