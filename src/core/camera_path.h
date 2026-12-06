#pragma once

// A camera path: views keyed in time, and the smooth flight through them.
//
// A key sits at a time of its own (Set), or one segment after the last (Add). The path
// passes through every key and keeps its speed through them (a Catmull-Rom curve, with the
// speed at a key taken from the keys either side of it and the time between them), so a
// flight has no kinks. Heading and roll turn the short way round between keys. Before the
// first key and after the last the path holds its ends.

#include <cstddef>
#include <vector>

#include "core/fly_camera.h"

namespace bf6d {

struct PathKey {
  float time = 0;      // seconds
  FlyPose pose;
  float fov = 55.0f;   // degrees
};

class CameraPath {
 public:
  // Appends a key one segment after the last.
  void Add(const FlyPose& pose, float fov);
  // Puts a key at `time`, in its place among the others. A key already at that time (to the
  // millisecond) is replaced.
  void Set(float time, const FlyPose& pose, float fov);
  bool RemoveLast();
  void Clear();

  size_t size() const { return keys_.size(); }
  const std::vector<PathKey>& keys() const { return keys_; }
  // Seconds from the first key to the last.
  float duration() const;
  // The times of the first and of the last key; 0 without keys.
  float start() const;
  float end() const;

  // How long the flight from one key to the next takes. Retimes the keys already placed.
  void SetSegmentSeconds(float seconds);
  float segment_seconds() const { return segment_seconds_; }

  // The view at `time`. False when the path has no keys.
  bool Sample(float time, FlyPose* pose, float* fov) const;

 private:
  std::vector<PathKey> keys_;
  float segment_seconds_ = 3.0f;
};

}  // namespace bf6d
