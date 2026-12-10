#pragma once

// What the vehicle keeper (plugin/vehicles.cpp) counts of each of the film's vehicles, and when what it
// says of one stops being true; apart from the game, so that it can be tried.

#include <cstdint>
#include <string>

#include "core/vehicle_spawner.h"

namespace bf6d {

// --- vehicles on a drive (core/drive_plan.h) ---

// The film's clock as the keeper's thread reads it between two of the director's ticks: at `wall_ns` (a
// steady clock, nanoseconds) the film was at `frame` and went on at `rate` frames a second (0 while it
// stands: stopped, paused, held). `epoch` is a new number each time the director sets it by hand (a
// video export's frame), so that the keeper can say when it has placed every mover for it.
struct VehicleClock {
  double frame = 0;
  double rate = 0;
  int64_t wall_ns = 0;
  uint64_t epoch = 0;
};
// The frame the film is at `now_ns`: on from the clock at its rate, but never more than kClockReachNs past
// it (a director that stops ticking, as in record mode, leaves its movers at rest rather than running
// off), and never before it.
inline constexpr int64_t kClockReachNs = 250'000'000;
double ClockFrame(const VehicleClock& clock, int64_t now_ns);

// How the keeper holds a vehicle that has a track: Moving, placed at its track's pose every few
// milliseconds and spared the rules of a vehicle at rest; Still, held as one on its mark is, at its
// track's pose. Moving while the film's clock runs, or the pose it is held at changed less than
// kSettlesAfterNs ago (a scrub, a frame stepped). A flight's track (DriveTrack::flies) is Moving all
// along: a helicopter or jet that was moved sinks as soon as the writes stop, so standing is no rest for it.
enum class HoldWay { Still, Moving };
inline constexpr int64_t kSettlesAfterNs = 300'000'000;
HoldWay HoldWayOf(bool has_track, double rate, int64_t ns_since_pose_change, bool flies = false);

// Whether a vehicle the game holds at `place` turned by `turn` (x y z w) stands where it was put
// (`wanted`, `wanted_turn`): within `metres` and `radians` of a turn (q and -q alike). What a video export
// waits for before it takes a frame.
inline constexpr float kPosedMetres = 0.05f;
inline constexpr float kPosedRadians = 0.0087266f;   // half a degree
bool VehiclePosedWithin(const float wanted[3], const float wanted_turn[4], const float place[3], const float turn[4],
                        float metres = kPosedMetres, float radians = kPosedRadians);

// A vehicle's fight to stay where the film has it (vehicles.cpp Hold; core/vehicle_kinds.h
// VehiclePutPause, VehicleUnsettledAfter, VehicleStuck, VehicleAirborne).
struct VehicleFight {
  double lift_at = 0;         // made or set on the ground under its place in the air: lifted then (0: not settling)
  unsigned settles = 0;       // times it fell from its place in the air and was set on the ground again
  bool up = false;            // seen at its place in the air since it was last lifted: a fall from there is one
  unsigned unsettled = 0;     // puts in a row since it last stood where the film has it
  double placed_since = -1;   // when it last came to stand there; -1 while it is off
  double next_put = 0;
};
// A vehicle just made starts its fight afresh: nothing of the one before it (destroyed, or taken by the
// level) carries over. `lift_at` as VehicleFight's.
void BeginVehicleFight(VehicleFight* fight, double lift_at);

// Whether the note the keeper left of making a vehicle or taking it away no longer tells of anything:
// the film still wishes it (`wished`, the same kind and take) and it stands (`stands`). Notes of making
// one come only while it has none; those of a removal (it waits, it failed) while it stands, and one the
// film wishes again is not being taken away.
bool VehicleNoteOutlived(bool wished, bool stands);

// How taking a vehicle away ended (vehicles.cpp Remove).
enum class VehicleRemoval {
  kTakenAway,     // the game took it away
  kGoneAlready,   // there was none left to take away
  kWaits,         // too young to go (VehicleMayGo): asked again at a later pass
  kTryAgain,      // its call into the game did not run: asked again at a later pass
  kNoSpawner,     // no vehicle spawner left to take it away with: it stays in the level
  kFaulted,       // the game's code faulted part-way: it may stay in the level, and is never asked again
};
// A removal whose call into the game ended so (core/vehicle_spawner.h RemoveOnLentSpawner).
VehicleRemoval VehicleRemovalAfter(SpawnerCallEnd end);
// Whether the keeper is done with it: never asked again, and its record may go.
bool VehicleRemovalOver(VehicleRemoval how);
// Whether it is out of the level for sure.
bool VehicleRemovalClean(VehicleRemoval how);
// The note the stuck rule (vehicles.cpp Hold) leaves of a vehicle the game threw `off` metres from its place
// again and again and that it gave up: taken away only when it was, else that it could not be taken away
// cleanly and why (`why`, the removal's own reason).
std::string VehicleStuckNote(VehicleRemoval how, int off, const std::string& why);

}  // namespace bf6d
