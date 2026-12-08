#pragma once

// The game's own path follower is asked to walk a soldier with a move request (requestMove
// 0x14243C2F0(follower, request)). The request is 0x80 bytes; the game copies it (0x1424212F0) at
// once, reading +0x00/+0x08 (a shared object: none here), +0x10/+0x18 (the waypoints' begin and
// end, 16 bytes a point: x, y, z, 0) and the scalars from +0x50 to +0x79; requestMove itself reads
// +0x74 (0: a new walk, 1: after the one going), +0x77 and +0x78. The scalars are the game's own
// defaults (its requestMove's local request), but for the speed (+0x68 a scale, +0x6C the gait as
// DesiredMoveSpeed) and the arrival radius (+0x70). Checked against the decompiled copy before the
// first call (2026-12-08). Nothing here knows the game: the bytes are built for the address they
// will be written to.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/walk.h"

namespace bf6d {

inline constexpr size_t kMoveRequestSize = 0x80;
inline constexpr size_t kMostMovePoints = 200;

// The bytes to write at `at`: the request, and after it the waypoints when there is more than one
// (one goes in the request's own room at +0x40, as the game puts it). Empty for no points, or more
// than kMostMovePoints.
std::vector<uint8_t> PackMoveRequest(uint64_t at, const std::vector<WalkPoint>& points, int move_speed, float radius,
                                     float scale);

// What the follower says of a request (status 0x14243C560(follower, id): its low byte only).
enum class MoveStatus {
  None,      // not known (over a while ago, cancelled, never sent)
  Waiting,   // queued behind another
  Going,
  Over,      // arrived (3), for about three updates
  NoPath,    // no path for him (4: unreachable, as off the navmesh; 5: one it could not follow), as long
             // as Over
};
MoveStatus MoveStatusOf(uint64_t value);

}  // namespace bf6d
