#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <limits>

namespace bf6d {

// One GPU sheet holds about 21 seconds of 15 Hz camera-path footage. Never
// substitute an unrelated active camera, a different edit, or a stale tile.
struct PathPreview {
  static constexpr int columns = 16, rows = 20, width = 256, height = 144;
  struct Sample {
    uint64_t doc = 0, revision = 0;
    int shot = -1, camera = 0, frame = -1;
  };
  std::array<Sample, columns * rows> samples{};
  int cursor = 0;
  int pending = -1;

  int Find(Sample key, int tolerance, int first = 0, int last = std::numeric_limits<int>::max()) const {
    int nearest = -1;
    for (int i = 0; i < columns * rows; ++i) {
      const auto& s = samples[i];
      if (s.doc != key.doc || s.revision != key.revision || s.shot != key.shot ||
          s.camera != key.camera || s.frame < first || s.frame > last) continue;
      const int distance = std::abs(s.frame - key.frame);
      if (distance > tolerance) continue;
      tolerance = distance - 1;
      nearest = i;
      if (!distance) break;
    }
    return nearest;
  }

  void Request(Sample key, int fps, bool playing, bool full_rate = false) {
    const int gap = full_rate ? 1 : std::max(1, fps / 15);
    const int slot = Find(key, playing ? gap - 1 : 0);
    if (playing && slot >= 0) return;
    pending = slot >= 0 ? slot : cursor;
    if (slot < 0) cursor = (cursor + 1) % (columns * rows);
    samples[pending] = key;
  }
};

}  // namespace bf6d
