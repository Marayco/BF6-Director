#pragma once

// The animation clips loaded in the level, for the editor's animation browser and for the stage,
// which plays them on actors (stage.h, PlayClip). Read only: nothing here plays or changes a clip.
//
// Each clip the game can play has a ClipControllerAsset (Ant, the engine's animation system): three
// tables at +0x00, +0x20 and +0x28 (0x14854C688, 0x14854C670, 0x14854C650), its path name at +0x18
// (for example "Animations/.../Parachute_01_Idle"), its RigAsset at +0x38, its animation at +0x40,
// its time scale at +0x50 and its frame rate at +0x54 (60; cinematics 30). The animation (a child
// of AnimationAsset, one class for each codec, its ClassInfo at +0x08) keeps its length at +0x34,
// its DofSetList at +0x48 and its sample data behind +0x58 (0 while it is not streamed in). The
// engine's own length of the clip is round(+0x34 / +0x50), in 60ths of a second
// (core/clip_table.h). Where the clips are found: the engine's table of every asset it has loaded
// (core/clip_table.h), read under its own lock, shared, as the game's readers take it. Every clip
// of every loaded partition is there, whether the game's working set holds its pages or not. Only
// when that table cannot be read does the library fall back to the scan of 0.11.0: committed
// private read-write pages in the game's working set, searched for the clip's table (5 GB in about
// 14 s, and only part of the clips: 587 to 756 of them in three readings). A reading runs on a
// thread of its own at low priority and is kept until the next one.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/clip_table.h"

namespace bf6d::anim_library {

struct Clip {
  uintptr_t asset = 0;   // the ClipControllerAsset
  std::string name;      // its path
  float frames = 0;      // the animation's length (+0x34); 0 when not known
  float fps = 0;         // the clip's frame rate (+0x54); 0 when not known
  uint64_t key = 0;      // its key in the engine's table of assets; 0 when the scan found it
  uintptr_t rig = 0;     // its RigAsset
  uintptr_t animation = 0;
  uintptr_t dofs = 0;    // the animation's DofSetList
  float scale = 0;       // its time scale (+0x50), as it stands now
  int sixtieths = 0;     // the engine's own length, 60ths of a second; 0 when not known
  ClipCodec codec = ClipCodec::Unknown;
  bool loaded = false;   // it has an animation whose sample data is in: it can be played
};

struct Status {
  bool supported = false;
  bool scanning = false;
  bool done = false;           // a reading has finished and its clips are kept
  float progress = 0;          // 0..1 while scanning
  size_t clips = 0;            // clips kept
  uint64_t read_bytes = 0;     // of the game's memory, read by the last reading
  double seconds = 0;          // the last reading took
  uint64_t generation = 0;     // readings whose clips were kept: what Find lists changes only with it
  bool from_table = false;     // the last reading came from the engine's table (else the scan)
  size_t table_entries = 0;    // entries of the engine's table then, of every class
  std::string error;           // why the table could not be read, when it could not
};

// What the last reading of the table found, for `anim table`.
struct Census {
  size_t entries = 0;          // of every class
  size_t clips = 0;            // ClipControllerAssets, with or without a name
  size_t named = 0;            // of those, with a name the browser lists
  size_t loaded = 0;           // of those, that can be played
  size_t partitions = 0;       // the partitions they come from
  size_t by_codec[8] = {};     // by ClipCodec
  uint16_t first_class = 0;    // the clip class's ids
  uint16_t last_class = 0;
};

void Init(bool supported_build);
// Starts a reading unless one runs. False, with a reason, when there is nothing to read.
bool Scan(std::string* error);
Status Get();
Census TableCensus();
// The clips whose names match `filter` (core/anim_names.h ClipMatches), in name order, at most
// `most` of them; `matching` counts all that match.
std::vector<Clip> Find(const std::string& filter, size_t most, size_t* matching);
// The clip of that path, or of that asset, as the last reading found it, read again now: false when
// there is none or what stands there is not that clip any more.
bool Lookup(const std::string& name, Clip* out);
bool LookupAsset(uintptr_t asset, Clip* out);
// A clip read where it stands now (the reading's facts of one clip); false when it is not a named clip.
bool ReadClip(uintptr_t asset, Clip* out);
// Whether `key` still names `asset` in the engine's table: a partition that unloads takes its keys
// out, and a clip of it is freed. Unknown when the table cannot be read now (its lock is held).
enum class Still { Yes, No, Unknown };
Still StillThere(uint64_t key, uintptr_t asset);
// Stops a running reading and waits for its thread.
void Shutdown();

}  // namespace bf6d::anim_library
