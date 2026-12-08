#include "core/clip_table.h"

#include <cmath>

namespace bf6d {
namespace {

constexpr uint64_t kLowest = 0x10000;
constexpr uint64_t kUserEnd = 0x0000800000000000ull;
constexpr float kLongest = 60.0f * 60.0f * 60.0f;   // 60ths: an hour

bool Pointer(uint64_t value) { return value >= kLowest && value < kUserEnd && (value & 7) == 0; }

}  // namespace

std::vector<AssetEntry> EntriesOfClass(const uint64_t* words, size_t entries, uint16_t first, uint16_t last) {
  std::vector<AssetEntry> out;
  if (!words || first == 0 || last < first) return out;
  for (size_t i = 0; i < entries; ++i) {
    const uint64_t key = words[2 * i];
    const uint64_t asset = words[2 * i + 1];
    const uint16_t id = AssetClassId(key);
    if (id < first || id > last || !Pointer(asset)) continue;
    out.push_back({key, asset});
  }
  return out;
}

uint64_t AssetOfKey(size_t entries, const EntryReader& read, uint64_t key) {
  if (!read) return 0;
  size_t low = 0, high = entries;   // the key, if there, is in [low, high)
  while (low < high) {
    const size_t middle = low + (high - low) / 2;
    AssetEntry entry;
    if (!read(middle, &entry)) return 0;
    if (entry.key == key) return entry.asset;
    if (entry.key < key) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return 0;
}

int ClipSixtieths(float animation_length, float time_scale) {
  if (!std::isfinite(animation_length) || !std::isfinite(time_scale) || !(animation_length > 0) || !(time_scale > 0)) {
    return 0;
  }
  const float length = std::round(animation_length / time_scale);
  if (!std::isfinite(length) || length < 1.0f || length > kLongest) return 0;
  return static_cast<int>(length);
}

ClipCodec CodecOfClass(uint64_t class_info) {
  switch (class_info) {
    case 0x149218990: return ClipCodec::Dct;
    case 0x149219940: return ClipCodec::Vbr;
    case 0x149219840: return ClipCodec::Raw;
    case 0x149218200: return ClipCodec::Eclipse;
    case 0x149214D70: return ClipCodec::Stream;
    case 0x149220DA0: return ClipCodec::Curve;
    case 0x14921E110: return ClipCodec::Frame;
    default: return ClipCodec::Unknown;
  }
}

const char* CodecName(ClipCodec codec) {
  switch (codec) {
    case ClipCodec::Dct: return "dct";
    case ClipCodec::Vbr: return "vbr";
    case ClipCodec::Raw: return "raw";
    case ClipCodec::Eclipse: return "eclipse";
    case ClipCodec::Stream: return "stream";
    case ClipCodec::Curve: return "curve";
    case ClipCodec::Frame: return "frame";
    case ClipCodec::Unknown: break;
  }
  return "unknown";
}

}  // namespace bf6d
