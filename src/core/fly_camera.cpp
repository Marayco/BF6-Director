#include "core/fly_camera.h"

#include <algorithm>
#include <cmath>

namespace bf6d {
namespace {

struct Axes {
  float right[3];
  float up[3];
  float back[3];
};

constexpr float kTurn = 6.28318530718f;
constexpr float kSlowest = 0.1f;        // metres a second
constexpr float kFastest = 400.0f;
constexpr float kFaster = 1.25f;        // one press of the faster key
constexpr float kLongestLens = 5.0f;    // degrees
constexpr float kWidestLens = 150.0f;
constexpr float kDegreesPerNotch = 2.0f;
constexpr float kUsualFov = 55.0f;

// The axes of a view with no roll: the right axis is level.
Axes LevelAxesOf(const FlyPose& pose) {
  const float sy = std::sin(pose.yaw), cy = std::cos(pose.yaw);
  const float sp = std::sin(pose.pitch), cp = std::cos(pose.pitch);
  Axes a;
  // The view is -back, so looking up (positive pitch) tips the back axis down.
  a.back[0] = sy * cp;
  a.back[1] = -sp;
  a.back[2] = cy * cp;
  a.right[0] = cy;
  a.right[1] = 0;
  a.right[2] = -sy;
  // up = back x right, which keeps right x up = back.
  a.up[0] = a.back[1] * a.right[2] - a.back[2] * a.right[1];
  a.up[1] = a.back[2] * a.right[0] - a.back[0] * a.right[2];
  a.up[2] = a.back[0] * a.right[1] - a.back[1] * a.right[0];
  return a;
}

// The axes of the view as it is drawn: the level axes turned about the view by the roll.
Axes AxesOf(const FlyPose& pose) {
  const Axes level = LevelAxesOf(pose);
  if (pose.roll == 0) return level;
  const float s = std::sin(pose.roll), c = std::cos(pose.roll);
  Axes a = level;
  for (int i = 0; i < 3; ++i) {
    a.right[i] = c * level.right[i] - s * level.up[i];
    a.up[i] = s * level.right[i] + c * level.up[i];
  }
  return a;
}

}  // namespace

FlyPose ReadFlyMatrix(const float matrix[16]) {
  FlyPose pose;
  pose.position[0] = matrix[12];
  pose.position[1] = matrix[13];
  pose.position[2] = matrix[14];
  const float bx = matrix[8], by = matrix[9], bz = matrix[10];
  const float length = std::sqrt(bx * bx + by * by + bz * bz);
  if (length > 1e-6f) {
    pose.pitch = -std::asin(std::max(-1.0f, std::min(1.0f, by / length)));
    // Looking straight up or down leaves no heading in the back axis; take it from the
    // right axis, which is level by construction.
    if (std::fabs(bx) + std::fabs(bz) > 1e-4f * length) {
      pose.yaw = std::atan2(bx, bz);
    } else {
      pose.yaw = std::atan2(-matrix[2], matrix[0]);
    }
    // The roll is how far the right axis has turned away from level, about the view.
    const Axes level = LevelAxesOf(pose);
    const float along_right = matrix[0] * level.right[0] + matrix[1] * level.right[1] + matrix[2] * level.right[2];
    const float along_up = matrix[0] * level.up[0] + matrix[1] * level.up[1] + matrix[2] * level.up[2];
    if (std::fabs(along_right) + std::fabs(along_up) > 1e-4f) pose.roll = std::atan2(-along_up, along_right);
  }
  return pose;
}

void WriteFlyMatrix(const FlyPose& pose, float matrix[16]) {
  const Axes a = AxesOf(pose);
  for (int i = 0; i < 3; ++i) {
    matrix[i] = a.right[i];
    matrix[4 + i] = a.up[i];
    matrix[8 + i] = a.back[i];
    matrix[12 + i] = pose.position[i];
  }
}

FlyPose StepFly(const FlyPose& pose, const FlyInput& input, float seconds, const FlyTuning& tuning) {
  FlyPose next = pose;
  next.yaw -= input.turn * tuning.radians_per_count;
  next.pitch += input.look_up * tuning.radians_per_count;
  next.pitch = std::max(-tuning.pitch_limit, std::min(tuning.pitch_limit, next.pitch));
  // Keep the heading in one turn, so hours of flying do not wear its precision down.
  if (next.yaw > kTurn || next.yaw < -kTurn) next.yaw = std::fmod(next.yaw, kTurn);
  if (input.level) {
    next.roll = 0;
  } else if (input.roll != 0) {
    next.roll = std::remainder(next.roll + input.roll * tuning.roll_rate * seconds, kTurn);
  }

  float forward = input.forward, right = input.right, up = input.up;
  const float length = std::sqrt(forward * forward + right * right + up * up);
  if (length > 1.0f) {
    forward /= length;
    right /= length;
    up /= length;
  }
  if (forward != 0 || right != 0 || up != 0) {
    // Move along the axes of the view as it is after this step's turn. Rolling the camera
    // does not change where the keys take it: sideways stays level, up stays up.
    const Axes a = LevelAxesOf(next);
    const float distance = tuning.speed * input.speed_scale * seconds;
    for (int i = 0; i < 3; ++i) {
      next.position[i] += (right * a.right[i] - forward * a.back[i]) * distance;
    }
    next.position[1] += up * distance;
  }
  return next;
}

float StepFlySpeed(float metres_per_second, int steps) {
  const float stepped = metres_per_second * std::pow(kFaster, static_cast<float>(steps));
  return std::max(kSlowest, std::min(kFastest, stepped));
}

float StepFlyFov(float degrees, float notches) {
  return std::max(kLongestLens, std::min(kWidestLens, degrees - notches * kDegreesPerNotch));
}

float FlyLookScale(float degrees) {
  return std::max(kLongestLens / kUsualFov, std::min(1.0f, degrees / kUsualFov));
}

FlyRoute RouteFlyInput(bool in_front, bool right_held, bool editor) {
  FlyRoute route;
  if (!in_front) return route;
  route.steer = right_held;
  route.lens = right_held || !editor;
  return route;
}

FlyTaken TakeAsked(const FlyPose& pose, const FlyAsked& asked) {
  FlyTaken out;
  out.pose = pose;
  const auto place = [&] {
    out.pose = asked.place_pose;
    out.placed = true;
    out.fov = asked.place_fov;
  };
  const bool place_first = asked.place && asked.move && asked.place_order < asked.move_order;
  if (place_first) place();
  if (asked.move) {
    for (int i = 0; i < 3; ++i) out.pose.position[i] = asked.move_pose.position[i];
    if (asked.move_angles) {
      out.pose.yaw = asked.move_pose.yaw;
      out.pose.pitch = asked.move_pose.pitch;
      out.pose.roll = asked.move_pose.roll;
    }
  }
  if (asked.place && !place_first) place();
  return out;
}

}  // namespace bf6d
