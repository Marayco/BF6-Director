#pragma once

// Which clips fit an actor's body.
//
// The engine does not compare a clip's rig with the soldier's when it plays one: it maps the
// animation's channels onto the body's degrees of freedom by name on every evaluation (the sampler
// binding 0x14089FC20). A clip made for another rig then drives some joints or none: a wrong pose,
// not a fault. So the browser sorts clips by what they were made for, against the clips the actor's
// own cues play: the RigAsset (ClipControllerAsset +0x38) and the DofSetList the animation drives
// (AnimationAsset +0x48; the cues use Soldier.Fullbody.NoWepParts). Measured live 2026-12-08: the rig
// is empty on the clips read, so a clip without one is told by its DofSetList alone (an arms clip of
// first person is then "partial", not "other rig").

#include <cstdint>
#include <string>
#include <vector>

namespace bf6d {

enum class ClipFit {
  Unknown,    // no actor, or nothing of his cues' clips was read: nothing can be said
  Fits,       // his rig, and the whole body his cues drive
  Partial,    // his rig, part of the body only (upper body, weapon parts)
  OtherRig,   // made for another rig: first-person arms, weapons, props, vehicles, faces
  NotLoaded,  // its animation or its sample data is not streamed in: it cannot be played
  Additive,   // changes to lay over a pose (Adtv_ and the like): played as a pose, it bends the body
};

// What a clip was made for.
struct ClipBody {
  uint64_t rig = 0;      // its RigAsset, 0 for none
  uint64_t dofs = 0;     // its animation's DofSetList, 0 when not read
  bool loaded = false;   // it has an animation whose sample data is in
  // Its path. The DofSetList of an additive clip or a first-person one is the full body's (read live
  // 2026-12-08), so only the name tells them: an additive's short name begins Adtv_, TAdtv_, CAdtv_,
  // LAdtv_, PAdtv_ or PAdd_; a first-person clip is in a 1P folder or has 1P as a word (other rig).
  std::string name;
};

// What an actor's own cues play: their clips' rigs and DofSetLists.
struct ActorRig {
  std::vector<uint64_t> rigs;
  std::vector<uint64_t> dofs;
};

ClipFit FitOf(const ClipBody& clip, const ActorRig& actor);
const char* FitLabel(ClipFit fit);
// Whether the browser lists a clip of that fit: what fits (or cannot be told) always, partial clips
// with `partial`, every clip that plays with `every_rig`, and one that is not loaded never.
bool FitShown(ClipFit fit, bool partial, bool every_rig);

}  // namespace bf6d
