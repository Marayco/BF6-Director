#pragma once

// The animation clips loaded in the level, found by reading the game's memory, for the
// editor's animation browser. Read only: nothing here plays or changes a clip.
//
// Each clip the game can play has a ClipControllerAsset (Ant, the engine's animation
// system): three tables at +0x00, +0x20 and +0x28 (0x14854C688, 0x14854C670, 0x14854C650),
// its path name at +0x18 (for example "Animations/.../Parachute_01_Idle"), its animation
// data at +0x40 and, it seems, its frame rate as a float at +0x54 (30). DCT-compressed data
// (table 0x14854EBE0, by far the most common kind) keeps its length in frames as a float at
// +0x34 (188 for a clip of 188 frames). Read in the running campaign, 2026-12-06. The level
// has thousands of clips (7,510 in an earlier count), most of them on the heap far above
// the executable.
//
// Nothing in the game lists them for us, so the scan reads the game's own memory: committed
// private read-write pages, and only the ones in the game's working set now, so that the
// scan never makes Windows bring back pages it had put aside. It runs once, on a thread of
// its own at low priority, and keeps what it found until it is run again.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bf6d::anim_library {

struct Clip {
  uintptr_t asset = 0;   // the ClipControllerAsset
  std::string name;      // its path
  float frames = 0;      // 0 when not known
  float fps = 0;         // 0 when not known
};

struct Status {
  bool supported = false;
  bool scanning = false;
  bool done = false;           // a scan has finished and its clips are kept
  float progress = 0;          // 0..1 while scanning
  size_t clips = 0;            // clips kept
  uint64_t read_bytes = 0;     // of the game's memory, read by the last scan
  double seconds = 0;          // the last scan took
  uint64_t generation = 0;     // scans whose clips were kept: what Find lists changes only with it
};

void Init(bool supported_build);
// Starts a scan unless one runs. False, with a reason, when there is nothing to scan.
bool Scan(std::string* error);
Status Get();
// The clips whose names match `filter` (core/anim_names.h ClipMatches), in name order, at
// most `most` of them; `matching` counts all that match.
std::vector<Clip> Find(const std::string& filter, size_t most, size_t* matching);
// Stops a running scan and waits for its thread.
void Shutdown();

}  // namespace bf6d::anim_library
