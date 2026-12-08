#include "core/camera_track.h"
#include "core/fly_camera.h"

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

bool ViewFromAxes(const float position[3], const float right[3], const float up[3], const float forward[3],
                  float fov_radians, CameraView* out) {
  if (!out || !(fov_radians > 0) || !std::isfinite(fov_radians) || fov_radians >= 3.14159265f) return false;
  float matrix[16] = {};
  float forward_length = 0;
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(position[i]) || !std::isfinite(right[i]) || !std::isfinite(up[i]) || !std::isfinite(forward[i])) {
      return false;
    }
    matrix[i] = right[i];
    matrix[4 + i] = up[i];
    matrix[8 + i] = -forward[i];   // the fly camera's third row points back, away from the view
    matrix[12 + i] = position[i];
    forward_length += forward[i] * forward[i];
  }
  if (forward_length < 1e-6f) return false;
  *out = ViewOf(ReadFlyMatrix(matrix), fov_radians * 180.0f / 3.14159265f);
  return true;
}

bool ViewFromDrawnCamera(const float position[3], const float right[3], const float up[3], const float forward[3],
                         float fov_radians, CameraView* out) {
  const float to_right[3] = {-right[0], -right[1], -right[2]};
  const float ahead[3] = {-forward[0], -forward[1], -forward[2]};
  return ViewFromAxes(position, to_right, up, ahead, fov_radians, out);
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
