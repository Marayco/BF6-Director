#include "core/camera_track.h"

#include <algorithm>
#include <cmath>

namespace bf6d {

CameraView ViewOf(const FlyPose& pose, float fov) {
  CameraView view;
  for (int i = 0; i < 3; ++i) view.position[i] = pose.position[i];
  view.yaw = pose.yaw;
  view.pitch = pose.pitch;
  view.roll = pose.roll;
  view.fov = fov;
  return view;
}

FlyPose PoseOf(const CameraView& view) {
  FlyPose pose;
  for (int i = 0; i < 3; ++i) pose.position[i] = view.position[i];
  pose.yaw = view.yaw;
  pose.pitch = view.pitch;
  pose.roll = view.roll;
  return pose;
}

CameraPath PathOf(const Item& camera, int fps) {
  CameraPath path;
  if (camera.kind != ItemKind::Camera) return path;
  const float rate = static_cast<float>(std::max(1, fps));
  const size_t count = std::min(camera.keys.size(), camera.views.size());
  for (size_t i = 0; i < count; ++i) {
    path.Set(static_cast<float>(camera.keys[i]) / rate, PoseOf(camera.views[i]), camera.views[i].fov, camera.views[i].ease);
  }
  return path;
}

int FlightKeyFrame(const Item& camera, int playhead, int fps, float step_seconds) {
  if (fps <= 0 || !std::binary_search(camera.keys.begin(), camera.keys.end(), playhead)) return playhead;
  return camera.keys.back() + static_cast<int>(std::lround(step_seconds * static_cast<float>(fps)));
}

}  // namespace bf6d
