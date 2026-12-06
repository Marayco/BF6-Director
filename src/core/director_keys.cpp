#include "core/director_keys.h"

namespace bf6d {

DirectorAction DirectorActionForKey(int virtual_key) {
  switch (virtual_key) {
    case 0x77:   // F8
    case 0x71:   // F2
      return DirectorAction::ToggleFreeCamera;
    case 'N':
      return DirectorAction::TogglePause;
    case 0x25:   // Left
      return DirectorAction::Slower;
    case 0x27:   // Right
      return DirectorAction::Faster;
    case 0x04:   // middle mouse button
      return DirectorAction::PlaceKey;
    case 'L':
      return DirectorAction::RemoveKey;
    case 0x72:   // F3
      return DirectorAction::PlayPath;
    case 0x73:   // F4
      return DirectorAction::StopPath;
    case 0x76:   // F7
      return DirectorAction::ToggleEyes;
    case 0x09:   // Tab
      return DirectorAction::ToggleEditor;
    default:
      return DirectorAction::None;
  }
}

}  // namespace bf6d
