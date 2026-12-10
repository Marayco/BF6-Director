#pragma once

// A cue on a film vehicle's timeline. An Explode cue wrecks the vehicle at its frame: the game's
// own Destroy event, so the explosion plays as the game plays it. From that frame on the vehicle is
// a wreck; with the playhead back before the frame it is whole again, made afresh (no reverse of
// the explosion: the wreck goes and a new vehicle stands where it was).

#include <cstdint>
#include <vector>

namespace bf6d {

enum class VehicleCueKind { Explode };

struct VehicleCue {
  int frame = 0;
  VehicleCueKind kind = VehicleCueKind::Explode;
  bool operator==(const VehicleCue& other) const { return frame == other.frame && kind == other.kind; }
};

const char* VehicleCueName(VehicleCueKind kind);   // "explode": as a film saves it
bool VehicleCueFromName(const char* name, VehicleCueKind* out);

// In the order of their frames, none before frame 0, one of a kind at a frame (a second at the same
// frame is the same cue said twice).
void SettleVehicleCues(std::vector<VehicleCue>* cues);

// Whether the vehicle is a wreck at `frame`: an Explode cue at or before it.
bool WreckedAt(const std::vector<VehicleCue>& cues, double frame);

// How long the playhead has to rest on one side of a cue before a film that stands acts on it: not
// while it is dragged across the cue, where the vehicle would be wrecked and made again at every pixel.
inline constexpr int64_t kCueRestNs = 150'000'000;

// Whether the vehicle is to be a wreck now, given whether it was wished one. A film that plays (or a
// video being made, which steps it) wrecks it at the cue's frame and not before; one that stands, or is
// scrubbed, changes it only once the playhead rested kCueRestNs on the cue's other side.
bool WreckWanted(const std::vector<VehicleCue>& cues, double frame, bool playing, bool was_wrecked, int64_t rested_ns);

}  // namespace bf6d
