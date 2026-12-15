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
inline constexpr int64_t kCueRestNs = 85'000'000;

// Whether the vehicle is to be a wreck now, given whether it was wished one. A film that plays (or a
// video being made, which steps it) wrecks it at the cue's frame and not before; one that stands wrecks
// it once the playhead rested past the cue (at once under a drag of the ruler) and makes it whole again
// only after the longer rest before it, never in the middle of a drag (kCueRewindRestNs).
bool WreckWanted(const std::vector<VehicleCue>& cues, double frame, bool playing, bool was_wrecked,
                 int64_t rested_ns, bool dragging = false);

// How long the playhead rests before a film that stands takes a blast BACK (a wreck is a vehicle
// again, or a blast is at an earlier moment of itself). Either costs seconds: the wreck is taken
// away, the vehicle made again and blown up anew. So a row of steps backwards is one of them.
inline constexpr int64_t kCueRewindRestNs = 350'000'000;

// The moment of its blast (seconds since the cue) a wreck is held at, given the one it was held at
// (`settled`, -1 when none yet) and the playhead's (`age`). Forwards the game only has to run on:
// at once under a drag of the ruler, after kCueRestNs otherwise. Backwards only once the playhead
// rested kCueRewindRestNs with no drag.
double SettledBlastAge(double settled, double age, bool playing, bool dragging, int64_t rested_ns);

// Minimum detonation age before freezing a paused explosion (seconds) so the initial fireball spawns.
inline constexpr double kMinExplosionFreezeSeconds = 0.05;
// Maximum detonation age sought when scrubbing past an explosion while paused (seconds).
inline constexpr double kMaxExplosionSeekSeconds = 8.0;

// The frame of the first Explode cue in `cues`, or -1 when there is none.
int FirstExplodeFrame(const std::vector<VehicleCue>& cues);

// Native effects fall behind when the world runs faster than real time.
// The film continues at its chosen speed throughout this simulation window.
bool ExplosionPlaybackWindow(const std::vector<VehicleCue>& cues, double frame, int fps, float speed);

// Seconds elapsed since the first Explode cue at `frame` (`fps` frames per second), or -1.0 when `frame`
// is before the first Explode cue (or there is none).
double ExplosionAgeSeconds(const std::vector<VehicleCue>& cues, double frame, int fps);

// What the vehicle keeper should do for a wrecked vehicle's detonation timing:
//   None         — playing or exporting: let the explosion run freely.
//   Hold         — paused at the requested age: freeze simulation and emitters dead still.
//   Forward      — paused further into the blast than `current_age`: run simulation until it catches up.
//   ResetAndSeek — paused earlier in the blast than `current_age`: respawn intact, re-detonate, and seek.
enum class ExplosionSeek { None, Hold, Forward, ResetAndSeek };

ExplosionSeek PlanExplosionSeek(bool wrecked, double target_age, double current_age, bool playing,
                                double tolerance = 0.04);

// A shared simulation clock can advance an earlier blast while a second catches up.
// Only a backwards timeline request can authorize recreating a wreck.
struct ExplosionCursor {
  double last_target = -1.0;
  // Native playback and the editor need not advance at the same rate.
  // After a pause, use the visible effect as the origin for further steps.
  bool rolling = false;
  double offset = 0;
  double Elapsed(double native_age) const { return native_age + offset; }
  ExplosionSeek Follow(double target_age, double current_age, bool playing, bool hold_live = false);
};

// All the explosions share one simulation clock. On a paused seek, age the
// earliest burst first, then start each following one at its own offset.
struct ExplosionPreroll {
  double remaining = 0;
  void Include(double target_age, double elapsed);
  bool Due(double target_age) const;
  float SeekScale() const;

 private:
  double next_burst = -1;
  bool igniting = false;
};

struct ExplosionProgress {
  double last = 0;
  uint64_t presented = 0;
  double Step(double now, uint64_t frames, bool seeking);
};

// Ground fire outlives its wreck. Count simulation time, with a real-time
// ceiling for a level that stops ticking or a deliberately frozen world.
struct ExplosionTail {
  static constexpr double kSettle = 0.60;
  double remaining = 0;
  double deadline = 0;
  double last = 0;
  float fast = 4.0f;
  void Begin(double now, bool airborne);
  bool Advance(double now, float scale);
  float SeekScale() const { return remaining > kSettle ? fast : 1.0f; }
  bool ReadyToRestore(float applied_scale) const {
    return remaining <= kSettle && applied_scale > 0 && applied_scale <= 1.0f;
  }
};

}  // namespace bf6d
