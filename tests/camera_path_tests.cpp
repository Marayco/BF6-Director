#include <cmath>

#include "check.h"
#include "core/camera_path.h"

using namespace bf6d;

namespace {

bool Near(float a, float b, float tolerance = 1e-3f) { return std::fabs(a - b) <= tolerance; }

FlyPose At(float x, float y, float z, float yaw = 0, float pitch = 0, float roll = 0) {
  FlyPose pose;
  pose.position[0] = x;
  pose.position[1] = y;
  pose.position[2] = z;
  pose.yaw = yaw;
  pose.pitch = pitch;
  pose.roll = roll;
  return pose;
}

void TestAnEmptyPathHasNothingToShow() {
  CameraPath path;
  FlyPose pose;
  float fov = 0;
  CHECK(path.size() == 0 && path.duration() == 0.0f);
  CHECK(!path.Sample(0.0f, &pose, &fov));
}

void TestOneKeyIsAStillShot() {
  CameraPath path;
  path.Add(At(1, 2, 3, 0.5f, -0.2f, 0.1f), 40.0f);
  FlyPose pose;
  float fov = 0;
  CHECK(path.Sample(7.0f, &pose, &fov));
  CHECK(Near(pose.position[0], 1) && Near(pose.position[1], 2) && Near(pose.position[2], 3));
  CHECK(Near(pose.yaw, 0.5f) && Near(pose.pitch, -0.2f) && Near(pose.roll, 0.1f) && Near(fov, 40.0f));
  CHECK(path.duration() == 0.0f);
}

void TestKeysAreOneSegmentApart() {
  CameraPath path;
  path.SetSegmentSeconds(2.0f);
  for (int i = 0; i < 4; ++i) path.Add(At(static_cast<float>(i), 0, 0), 55.0f);
  CHECK(path.size() == 4 && Near(path.duration(), 6.0f));
  CHECK(Near(path.keys()[0].time, 0.0f) && Near(path.keys()[3].time, 6.0f));
  path.SetSegmentSeconds(0.5f);            // retimes the keys already there
  CHECK(Near(path.duration(), 1.5f) && Near(path.keys()[2].time, 1.0f));
  path.Add(At(4, 0, 0), 55.0f);
  CHECK(Near(path.duration(), 2.0f));
}

void TestThePathPassesThroughEveryKey() {
  CameraPath path;
  path.SetSegmentSeconds(1.0f);
  const FlyPose keys[] = {At(0, 0, 0, 0.1f, 0.0f, 0.0f), At(5, 1, -2, 0.6f, 0.3f, 0.2f), At(6, 4, -9, -0.4f, -0.5f, 0.0f),
                          At(-3, 2, -12, 1.2f, 0.1f, -0.3f)};
  const float fovs[] = {55.0f, 30.0f, 70.0f, 45.0f};
  for (int i = 0; i < 4; ++i) path.Add(keys[i], fovs[i]);
  for (int i = 0; i < 4; ++i) {
    FlyPose pose;
    float fov = 0;
    CHECK(path.Sample(static_cast<float>(i), &pose, &fov));
    CHECK(Near(pose.position[0], keys[i].position[0]) && Near(pose.position[1], keys[i].position[1]) &&
          Near(pose.position[2], keys[i].position[2]));
    CHECK(Near(pose.yaw, keys[i].yaw) && Near(pose.pitch, keys[i].pitch) && Near(pose.roll, keys[i].roll));
    CHECK(Near(fov, fovs[i]));
  }
}

void TestTimeOutsideThePathHoldsItsEnds() {
  CameraPath path;
  path.Add(At(0, 0, 0), 55.0f);
  path.Add(At(10, 0, 0), 35.0f);
  FlyPose pose;
  float fov = 0;
  CHECK(path.Sample(-5.0f, &pose, &fov) && Near(pose.position[0], 0) && Near(fov, 55.0f));
  CHECK(path.Sample(1e6f, &pose, &fov) && Near(pose.position[0], 10) && Near(fov, 35.0f));
}

void TestTwoKeysMeetInTheMiddle() {
  CameraPath path;
  path.SetSegmentSeconds(4.0f);
  path.Add(At(0, 0, 0, 0.0f), 60.0f);
  path.Add(At(8, 2, -4, 1.0f), 40.0f);
  FlyPose pose;
  float fov = 0;
  CHECK(path.Sample(2.0f, &pose, &fov));
  CHECK(Near(pose.position[0], 4) && Near(pose.position[1], 1) && Near(pose.position[2], -2));
  CHECK(Near(pose.yaw, 0.5f) && Near(fov, 50.0f));
}

void TestKeysInALineAreFlownAtASteadySpeed() {
  CameraPath path;
  path.SetSegmentSeconds(1.0f);
  for (int i = 0; i < 5; ++i) path.Add(At(2.0f * static_cast<float>(i), 0, 0), 55.0f);
  for (float t = 1.0f; t <= 3.0f; t += 0.125f) {   // away from the ends, where the path eases
    FlyPose pose;
    float fov = 0;
    path.Sample(t, &pose, &fov);
    CHECK(Near(pose.position[0], 2.0f * t, 2e-3f));
  }
}

void TestThePathIsSmoothThroughAKey() {
  CameraPath path;
  path.SetSegmentSeconds(1.0f);
  path.Add(At(0, 0, 0), 55.0f);
  path.Add(At(4, 0, 0), 55.0f);
  path.Add(At(4, 0, -6), 55.0f);     // a right-angle corner at the second key
  path.Add(At(9, 3, -6), 55.0f);
  const float h = 0.01f;
  FlyPose before, at, after;
  float fov = 0;
  path.Sample(1.0f - h, &before, &fov);
  path.Sample(1.0f, &at, &fov);
  path.Sample(1.0f + h, &after, &fov);
  for (int i = 0; i < 3; ++i) {
    const float in = (at.position[i] - before.position[i]) / h;
    const float out = (after.position[i] - at.position[i]) / h;
    CHECK(Near(in, out, 0.2f));      // the speed does not jump at the key: no visible kink
  }
}

void TestTheHeadingTurnsTheShortWayRound() {
  CameraPath path;
  path.SetSegmentSeconds(1.0f);
  path.Add(At(0, 0, 0, 3.0f), 55.0f);     // just short of facing backwards, one way...
  path.Add(At(0, 0, 0, -3.0f), 55.0f);    // ...and the other: 0.28 rad apart through pi
  FlyPose pose;
  float fov = 0;
  path.Sample(0.5f, &pose, &fov);
  CHECK(std::fabs(pose.yaw) > 3.0f);      // through pi, not all the way round through 0
  path.Sample(1.0f, &pose, &fov);
  CHECK(Near(std::cos(pose.yaw), std::cos(-3.0f)) && Near(std::sin(pose.yaw), std::sin(-3.0f)));
}

void TestTheRollTurnsTheShortWayRoundToo() {
  CameraPath path;
  path.Add(At(0, 0, 0, 0, 0, 3.0f), 55.0f);
  path.Add(At(0, 0, 0, 0, 0, -3.0f), 55.0f);
  FlyPose pose;
  float fov = 0;
  path.Sample(path.duration() * 0.5f, &pose, &fov);
  CHECK(std::fabs(pose.roll) > 3.0f);
}

void TestTheFieldOfViewNeverLeavesItsRange() {
  CameraPath path;
  path.SetSegmentSeconds(1.0f);
  const float fovs[] = {150.0f, 5.0f, 150.0f, 5.0f};
  for (float fov : fovs) path.Add(At(0, 0, 0), fov);
  for (float t = 0; t <= 3.0f; t += 0.05f) {
    FlyPose pose;
    float fov = 0;
    path.Sample(t, &pose, &fov);
    CHECK(fov >= 5.0f && fov <= 150.0f);   // a curve through extreme keys overshoots unless held
  }
}

void TestRemovingAndClearing() {
  CameraPath path;
  CHECK(!path.RemoveLast());
  path.Add(At(0, 0, 0), 55.0f);
  path.Add(At(1, 0, 0), 55.0f);
  path.Add(At(2, 0, 0), 55.0f);
  CHECK(path.RemoveLast() && path.size() == 2);
  FlyPose pose;
  float fov = 0;
  path.Sample(1e6f, &pose, &fov);
  CHECK(Near(pose.position[0], 1));
  path.Clear();
  CHECK(path.size() == 0 && !path.Sample(0, &pose, &fov));
}

void TestASegmentCannotBeInstant() {
  CameraPath path;
  path.SetSegmentSeconds(0.0f);
  CHECK(path.segment_seconds() >= 0.1f);
  path.SetSegmentSeconds(-4.0f);
  CHECK(path.segment_seconds() >= 0.1f);
}

void TestAKeyGoesInAtItsTime() {
  CameraPath path;
  path.Set(2.0f, At(2, 0, 0), 55.0f);
  path.Set(0.5f, At(1, 0, 0), 40.0f);      // earlier: it goes in front
  path.Set(5.0f, At(9, 0, 0), 70.0f);
  CHECK(path.size() == 3);
  CHECK(Near(path.keys()[0].time, 0.5f) && Near(path.keys()[1].time, 2.0f) && Near(path.keys()[2].time, 5.0f));
  CHECK(Near(path.start(), 0.5f) && Near(path.end(), 5.0f) && Near(path.duration(), 4.5f));
  path.Set(2.0f, At(3, 0, 0), 60.0f);      // a key already at that time is seen anew
  CHECK(path.size() == 3 && Near(path.keys()[1].pose.position[0], 3) && Near(path.keys()[1].fov, 60.0f));
  path.Add(At(10, 0, 0), 55.0f);           // appended keys still go one segment after the last
  CHECK(path.size() == 4 && Near(path.end(), 5.0f + path.segment_seconds()));
}

void TestUnevenKeysArePassedThroughToo() {
  CameraPath path;
  const float times[] = {0.5f, 2.0f, 2.25f, 7.0f};
  const FlyPose keys[] = {At(0, 0, 0, 0.1f), At(5, 1, -2, 0.6f, 0.3f, 0.2f), At(6, 4, -9, -0.4f, -0.5f),
                          At(-3, 2, -12, 1.2f, 0.1f, -0.3f)};
  const float fovs[] = {55.0f, 30.0f, 70.0f, 45.0f};
  for (int i = 0; i < 4; ++i) path.Set(times[i], keys[i], fovs[i]);
  for (int i = 0; i < 4; ++i) {
    FlyPose pose;
    float fov = 0;
    CHECK(path.Sample(times[i], &pose, &fov));
    CHECK(Near(pose.position[0], keys[i].position[0]) && Near(pose.position[1], keys[i].position[1]) &&
          Near(pose.position[2], keys[i].position[2]));
    CHECK(Near(pose.yaw, keys[i].yaw) && Near(pose.pitch, keys[i].pitch) && Near(pose.roll, keys[i].roll));
    CHECK(Near(fov, fovs[i]));
  }
  FlyPose pose;
  float fov = 0;
  CHECK(path.Sample(0.0f, &pose, &fov) && Near(pose.position[0], 0) && Near(fov, 55.0f));   // before the first key
  CHECK(path.Sample(9.0f, &pose, &fov) && Near(pose.position[0], -3) && Near(fov, 45.0f));  // after the last
}

void TestUnevenKeysInALineAreFlownAtASteadySpeed() {
  CameraPath path;
  const float times[] = {0.0f, 1.0f, 3.0f, 3.5f, 8.0f};
  for (float t : times) path.Set(t, At(2.0f * t, 0, 0), 55.0f);   // two metres a second, keyed unevenly
  for (float t = 1.0f; t <= 3.5f; t += 0.125f) {                   // away from the ends, where the path eases
    FlyPose pose;
    float fov = 0;
    path.Sample(t, &pose, &fov);
    CHECK(Near(pose.position[0], 2.0f * t, 2e-3f));
  }
}

void TestUnevenKeysKeepTheirSpeedThroughAKey() {
  CameraPath path;
  path.Set(0.0f, At(0, 0, 0), 55.0f);
  path.Set(1.0f, At(4, 0, 0), 55.0f);
  path.Set(4.0f, At(4, 0, -6), 55.0f);     // a corner at the second key, and a much longer way out of it
  path.Set(4.5f, At(9, 3, -6), 55.0f);
  // A real jump in speed stays as the step shrinks; the bend of a short segment does not.
  const float h = 0.0005f;
  for (float at_time : {1.0f, 4.0f}) {
    FlyPose before, at, after;
    float fov = 0;
    path.Sample(at_time - h, &before, &fov);
    path.Sample(at_time, &at, &fov);
    path.Sample(at_time + h, &after, &fov);
    for (int i = 0; i < 3; ++i) {
      const float in = (at.position[i] - before.position[i]) / h;
      const float out = (after.position[i] - at.position[i]) / h;
      CHECK(Near(in, out, 0.2f));          // metres a second: no jump in speed at the key
    }
  }
}

}  // namespace

int main() {
  TestAnEmptyPathHasNothingToShow();
  TestOneKeyIsAStillShot();
  TestKeysAreOneSegmentApart();
  TestThePathPassesThroughEveryKey();
  TestTimeOutsideThePathHoldsItsEnds();
  TestTwoKeysMeetInTheMiddle();
  TestKeysInALineAreFlownAtASteadySpeed();
  TestThePathIsSmoothThroughAKey();
  TestTheHeadingTurnsTheShortWayRound();
  TestTheRollTurnsTheShortWayRoundToo();
  TestTheFieldOfViewNeverLeavesItsRange();
  TestRemovingAndClearing();
  TestASegmentCannotBeInstant();
  TestAKeyGoesInAtItsTime();
  TestUnevenKeysArePassedThroughToo();
  TestUnevenKeysInALineAreFlownAtASteadySpeed();
  TestUnevenKeysKeepTheirSpeedThroughAKey();
  return test::Finish("camera_path_tests");
}
