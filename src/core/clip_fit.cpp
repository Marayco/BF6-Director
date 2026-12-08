#include "core/clip_fit.h"

#include <algorithm>

namespace bf6d {

ClipFit FitOf(const ClipBody& clip, const ActorRig& actor) {
  if (!clip.loaded) return ClipFit::NotLoaded;
  if (actor.rigs.empty() && actor.dofs.empty()) return ClipFit::Unknown;
  // A rig is set against his only where both are known.
  if (clip.rig && !actor.rigs.empty() && std::find(actor.rigs.begin(), actor.rigs.end(), clip.rig) == actor.rigs.end()) {
    return ClipFit::OtherRig;
  }
  if (clip.dofs && std::find(actor.dofs.begin(), actor.dofs.end(), clip.dofs) != actor.dofs.end()) return ClipFit::Fits;
  return ClipFit::Partial;
}

const char* FitLabel(ClipFit fit) {
  switch (fit) {
    case ClipFit::Fits: return "fits";
    case ClipFit::Partial: return "partial";
    case ClipFit::OtherRig: return "other rig";
    case ClipFit::NotLoaded: return "not loaded";
    case ClipFit::Unknown: break;
  }
  return "unknown";
}

bool FitShown(ClipFit fit, bool partial, bool every_rig) {
  switch (fit) {
    case ClipFit::Fits:
    case ClipFit::Unknown: return true;
    case ClipFit::Partial: return partial || every_rig;
    case ClipFit::OtherRig: return every_rig;
    case ClipFit::NotLoaded: return false;
  }
  return false;
}

}  // namespace bf6d
