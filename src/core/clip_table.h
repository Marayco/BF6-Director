#pragma once

// The engine's table of every asset it has loaded, as the animation browser reads its clips from
// it. The table (decompiled from the insert routine 0x143DFAD80 and its readers): from
// [0x149ACF0A0] to [0x149ACF0A8], 16 bytes an asset, a key then the asset, sorted by the key;
// readers take the SRW lock at 0x149ACF140 shared, the insert routine takes it exclusive
// (InitializeSRWLock at 0x1403DD584). The key is
//   partition << 48 | class id << 32 | low 16 bits of a counter << 16 | (counter >> 16) & 0x7FFF
// and a class's ids are the range at its ClassInfo +0x38/+0x3A (the plugin finds the kits the same
// way, stage.cpp LoadedKits). Every clip of every partition that is loaded is there, whether the
// game's working set holds its pages or not: the scan of memory found only those.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace bf6d {

struct AssetEntry {
  uint64_t key = 0;
  uint64_t asset = 0;
};

inline uint16_t AssetClassId(uint64_t key) { return static_cast<uint16_t>(key >> 32); }
inline uint16_t AssetPartition(uint64_t key) { return static_cast<uint16_t>(key >> 48); }

// The entries of `entries` {key, asset} pairs (as the table holds them, `words` 2 a entry) whose class
// id lies in [first, last] and whose asset is a pointer into user space (8-aligned, above 64 KB). None
// when the range was not read (first 0) or is empty.
std::vector<AssetEntry> EntriesOfClass(const uint64_t* words, size_t entries, uint16_t first, uint16_t last);

// The asset under `key` in a table sorted by key, read one entry at a time through `read` (an entry
// that cannot be read ends the search): 0 when no entry has that key. How a clip's key is asked
// whether it still names the clip (a partition that unloads takes its keys out).
using EntryReader = std::function<bool(size_t index, AssetEntry* out)>;
uint64_t AssetOfKey(size_t entries, const EntryReader& read, uint64_t key);

// The engine's own length of a clip, in 60ths of a second, the unit of a cue's clock: its
// animation's length (AnimationAsset +0x34) over its time scale (ClipControllerAsset +0x50), rounded
// (decompiled, 0x143CE3260). 0 when that is not a length: a scale or length not above 0, not finite,
// or over an hour.
int ClipSixtieths(float animation_length, float time_scale);

// How a clip's animation is kept: its codec, named by the animation's class (its ClassInfo at +0x08;
// every codec is a child of AnimationAsset). Only DCT has a trajectory the director reads
// (core/root_motion.h).
enum class ClipCodec { Unknown, Dct, Vbr, Raw, Eclipse, Stream, Curve, Frame };
ClipCodec CodecOfClass(uint64_t class_info);
const char* CodecName(ClipCodec codec);

}  // namespace bf6d
