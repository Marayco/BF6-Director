#pragma once

// The fence of a mission area, and how to make it wide.
//
// A campaign level keeps the person inside an area: a flat polygon of corners (x and z, the height
// does not count). A soldier of the person's who stands outside it for a few seconds fails the
// mission ("You left the mission bounds"). The director moves that soldier wherever an actor's take
// needs him, so while it is at work the fence the person stands in is made wide: every corner is
// moved away from a point inside the fence, by one factor, which keeps the fence's shape and so
// everything that was inside it.

#include <vector>

namespace bf6d {

struct FencePoint {
  float x = 0;
  float z = 0;
};

// The most corners a fence may have to be taken for one: what is read from the game is checked
// against this before anything is written.
inline constexpr size_t kMostFenceCorners = 256;

// Whether a fence is one: 3 to kMostFenceCorners corners, every number finite and within a level's
// size, and not all in one spot.
bool IsFence(const std::vector<FencePoint>& fence);

// Whether a place is inside the fence. A place on the fence itself may be either.
bool InsideFence(const std::vector<FencePoint>& fence, float x, float z);

// How far a place is from the nearest side of the fence, in metres (inside or outside alike).
float FenceClearance(const std::vector<FencePoint>& fence, float x, float z);

// A point well inside the fence to widen it about: the middle of its corners when that is inside,
// else the place given (where the person stands). False when neither is inside.
bool FenceMiddle(const std::vector<FencePoint>& fence, FencePoint person, FencePoint* middle);

// The fence made wide about a point inside it, so that every place within `reach` metres of that
// point is inside the wide one. False (and nothing written) when the fence is not one, the point is
// not inside it or stands on it, or the reach is not a length.
bool WidenFence(const std::vector<FencePoint>& fence, FencePoint about, float reach, std::vector<FencePoint>* wide);

// Whether the level's own fence may go back in with the person where they stand: only when they
// are inside it with `room` metres to spare. Around a person outside it (a take in first person may
// end wherever the wide fence let them walk) the mission would fail six seconds later, so there the
// fence stays wide until the level comes anew.
bool MayPutFenceBack(const std::vector<FencePoint>& own, FencePoint person, float room);

// Whether the fence holds every place within `reach` metres of the person already: the work of a
// director before this one (a swap), which is left as found.
bool HoldsReach(const std::vector<FencePoint>& fence, FencePoint person, float reach);

}  // namespace bf6d
