#include <algorithm>
#include <cmath>
#include <string_view>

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

// --- how a key is come to and left ------------------------------------------------------------

float X(const CameraPath& path, float time) {
  FlyPose pose;
  float fov = 0;
  path.Sample(time, &pose, &fov);
  return pose.position[0];
}

// Metres a second along x over the short stretch that ends, or starts, at `time`.
float SpeedInto(const CameraPath& path, float time) {
  const float h = 0.002f;
  return (X(path, time) - X(path, time - h)) / h;
}
float SpeedOutOf(const CameraPath& path, float time) {
  const float h = 0.002f;
  return (X(path, time + h) - X(path, time)) / h;
}

// Five keys two metres and one second apart along x, the middle one (4 m, 2 s) with `ease`.
CameraPath LineWith(KeyEase ease) {
  CameraPath path;
  for (int i = 0; i < 5; ++i) {
    path.Set(static_cast<float>(i), At(2.0f * static_cast<float>(i), 0, 0), 55.0f, i == 2 ? ease : KeyEase::Smooth);
  }
  return path;
}

void TestAKeyIsSmoothUnlessToldOtherwise() {
  CameraPath path;
  path.Add(At(0, 0, 0), 55.0f);
  path.Set(4.0f, At(1, 0, 0), 55.0f);
  CHECK(path.keys()[0].ease == KeyEase::Smooth && path.keys()[1].ease == KeyEase::Smooth);
  path.Set(4.0f, At(1, 0, 0), 55.0f, KeyEase::Hold);
  CHECK(path.size() == 2 && path.keys()[1].ease == KeyEase::Hold);
}

void TestAnEasedKeyIsReachedAtRest() {
  const CameraPath path = LineWith(KeyEase::Ease);
  CHECK(Near(X(path, 2.0f), 4.0f));                       // still passed through, on its time
  CHECK(Near(SpeedInto(path, 2.0f), 0.0f, 0.05f));        // the camera comes to rest on it...
  CHECK(Near(SpeedOutOf(path, 2.0f), 0.0f, 0.05f));       // ...and sets off from rest
  // The keys either side are passed at the speed they always were: no jump there.
  CHECK(Near(SpeedInto(path, 1.0f), 2.0f, 0.05f) && Near(SpeedOutOf(path, 1.0f), 2.0f, 0.05f));
  CHECK(Near(SpeedInto(path, 3.0f), 2.0f, 0.05f) && Near(SpeedOutOf(path, 3.0f), 2.0f, 0.05f));
  float before = X(path, 0.0f);
  for (float t = 0.02f; t <= 4.0f; t += 0.02f) {          // and it never backs up on the way
    const float now = X(path, t);
    CHECK(now >= before - 1e-4f);
    before = now;
  }
}

void TestEaseInStopsOnlyTheArrival() {
  const CameraPath path = LineWith(KeyEase::EaseIn);
  CHECK(Near(X(path, 2.0f), 4.0f));
  CHECK(Near(SpeedInto(path, 2.0f), 0.0f, 0.05f));
  CHECK(Near(SpeedOutOf(path, 2.0f), 2.0f, 0.05f));
}

void TestEaseOutStopsOnlyTheDeparture() {
  const CameraPath path = LineWith(KeyEase::EaseOut);
  CHECK(Near(X(path, 2.0f), 4.0f));
  CHECK(Near(SpeedInto(path, 2.0f), 2.0f, 0.05f));
  CHECK(Near(SpeedOutOf(path, 2.0f), 0.0f, 0.05f));
}

void TestEasingChangesWhenNotWhere() {
  // The same four keys round a corner, smooth and with the two middle keys eased.
  const FlyPose keys[] = {At(0, 0, 0, 0.0f), At(4, 0, 0, 0.4f), At(4, 0, -6, 1.0f), At(9, 3, -6, 1.2f)};
  const float fovs[] = {55.0f, 40.0f, 70.0f, 50.0f};
  CameraPath smooth, eased;
  for (int i = 0; i < 4; ++i) {
    smooth.Set(static_cast<float>(i), keys[i], fovs[i]);
    eased.Set(static_cast<float>(i), keys[i], fovs[i], i == 1 || i == 2 ? KeyEase::Ease : KeyEase::Smooth);
  }
  // Halfway in time between two eased keys is halfway along: the same view as the smooth path's.
  FlyPose a, b;
  float fov_a = 0, fov_b = 0;
  smooth.Sample(1.5f, &a, &fov_a);
  eased.Sample(1.5f, &b, &fov_b);
  for (int i = 0; i < 3; ++i) CHECK(Near(a.position[i], b.position[i]));
  CHECK(Near(a.yaw, b.yaw) && Near(fov_a, fov_b));
  // Elsewhere it is early or late, but never off the smooth path's line through space.
  for (float t : {1.1f, 1.25f, 1.8f}) {
    eased.Sample(t, &b, &fov_b);
    float nearest = 1e9f;
    for (int step = 0; step <= 2000; ++step) {
      smooth.Sample(1.0f + static_cast<float>(step) / 2000.0f, &a, &fov_a);
      float d = 0;
      for (int i = 0; i < 3; ++i) d += (a.position[i] - b.position[i]) * (a.position[i] - b.position[i]);
      nearest = std::min(nearest, std::sqrt(d));
    }
    CHECK(nearest < 0.01f);
  }
  eased.Sample(1.1f, &b, &fov_b);
  smooth.Sample(1.1f, &a, &fov_a);
  CHECK(b.position[2] > a.position[2] + 0.2f);            // just out of an eased key it has gone less far (z falls)
}

void TestLinearKeysMakeStraightLegsAtASteadySpeed() {
  CameraPath path;
  path.Set(0.0f, At(0, 0, 0), 55.0f, KeyEase::Linear);
  path.Set(1.0f, At(4, 0, 0), 40.0f, KeyEase::Linear);
  path.Set(2.0f, At(4, 0, -6), 70.0f, KeyEase::Linear);   // a right-angle corner at the second key
  FlyPose pose;
  float fov = 0;
  for (float t : {0.125f, 0.25f, 0.5f, 0.875f}) {         // steady from the first moment: no easing at the ends
    path.Sample(t, &pose, &fov);
    CHECK(Near(pose.position[0], 4.0f * t) && Near(pose.position[2], 0.0f) && Near(fov, 55.0f - 15.0f * t));
  }
  for (float t : {1.125f, 1.5f, 1.875f}) {                // and the second leg does not bulge round the corner
    path.Sample(t, &pose, &fov);
    CHECK(Near(pose.position[0], 4.0f) && Near(pose.position[2], -6.0f * (t - 1.0f)));
  }
}

void TestALinearKeyBetweenSmoothOnesIsACorner() {
  CameraPath path;
  path.Set(0.0f, At(0, 0, 0), 55.0f);
  path.Set(1.0f, At(2, 0, 0), 55.0f);
  path.Set(2.0f, At(4, 0, 0), 55.0f, KeyEase::Linear);
  path.Set(3.0f, At(4, 0, -2), 55.0f);
  path.Set(4.0f, At(4, 0, -4), 55.0f);
  FlyPose before, after;
  float fov = 0;
  const float h = 0.002f;
  path.Sample(2.0f - h, &before, &fov);
  path.Sample(2.0f + h, &after, &fov);
  CHECK(Near(before.position[2], 0.0f, 1e-4f));           // it comes in along x, dead straight...
  CHECK(Near(after.position[0], 4.0f, 1e-4f));            // ...and leaves along z
  CHECK(Near((4.0f - before.position[0]) / h, 2.0f, 0.05f) && Near(-after.position[2] / h, 2.0f, 0.05f));
}

void TestAHeldKeyHoldsItsViewUntilTheNext() {
  CameraPath path;
  path.Set(0.0f, At(0, 0, 0), 55.0f);
  path.Set(1.0f, At(4, 0, 0, 0.5f), 30.0f, KeyEase::Hold);
  path.Set(2.0f, At(9, 0, -3, -0.2f), 70.0f);
  path.Set(3.0f, At(12, 0, -3), 60.0f);
  FlyPose pose;
  float fov = 0;
  for (float t : {1.0f, 1.25f, 1.5f, 1.999f}) {
    CHECK(path.Sample(t, &pose, &fov));
    CHECK(Near(pose.position[0], 4.0f) && Near(pose.position[2], 0.0f) && Near(pose.yaw, 0.5f) && Near(fov, 30.0f));
  }
  path.Sample(2.0f, &pose, &fov);                         // on the next key's time: a cut to its view
  CHECK(Near(pose.position[0], 9.0f) && Near(pose.position[2], -3.0f) && Near(pose.yaw, -0.2f) && Near(fov, 70.0f));
  CHECK(Near(SpeedInto(path, 1.0f), 0.0f, 0.05f));        // the camera comes to rest on the key it holds
}

void TestAHeldKeyEndsOneFlightAndTheNextKeyStartsAnother() {
  CameraPath path;
  path.Set(0.0f, At(0, 0, 0), 55.0f);
  path.Set(1.0f, At(4, 0, 0), 55.0f, KeyEase::Hold);
  path.Set(2.0f, At(9, 0, -3), 55.0f);
  path.Set(3.0f, At(12, 4, -3), 55.0f);
  FlyPose pose;
  float fov = 0;
  // The way to the held key is not bent towards the view it cuts to afterwards.
  for (float t : {0.25f, 0.5f, 0.75f}) {
    path.Sample(t, &pose, &fov);
    CHECK(Near(pose.position[2], 0.0f, 1e-4f) && Near(pose.position[1], 0.0f, 1e-4f));
  }
  // And the flight on from the cut is the flight of those keys alone.
  CameraPath alone;
  alone.Set(2.0f, At(9, 0, -3), 55.0f);
  alone.Set(3.0f, At(12, 4, -3), 55.0f);
  for (float t : {2.25f, 2.5f, 2.75f}) {
    FlyPose expected;
    path.Sample(t, &pose, &fov);
    alone.Sample(t, &expected, &fov);
    for (int i = 0; i < 3; ++i) CHECK(Near(pose.position[i], expected.position[i]));
  }
}

void TestAnEaseHasAName() {
  const KeyEase all[] = {KeyEase::Smooth, KeyEase::Ease, KeyEase::EaseIn, KeyEase::EaseOut, KeyEase::Linear, KeyEase::Hold};
  CHECK(sizeof(all) / sizeof(all[0]) == static_cast<size_t>(kKeyEaseCount));
  for (KeyEase ease : all) {
    KeyEase back = ease == KeyEase::Smooth ? KeyEase::Hold : KeyEase::Smooth;
    CHECK(KeyEaseFromName(KeyEaseName(ease), &back) && back == ease);
  }
  CHECK(std::string_view(KeyEaseName(KeyEase::Smooth)) == "smooth" && std::string_view(KeyEaseName(KeyEase::EaseIn)) == "ease-in");
  KeyEase kept = KeyEase::Linear;
  CHECK(!KeyEaseFromName("bouncy", &kept) && kept == KeyEase::Linear);   // not an ease: left as it was
  CHECK(!KeyEaseFromName("", &kept) && kept == KeyEase::Linear);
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
  TestAKeyIsSmoothUnlessToldOtherwise();
  TestAnEasedKeyIsReachedAtRest();
  TestEaseInStopsOnlyTheArrival();
  TestEaseOutStopsOnlyTheDeparture();
  TestEasingChangesWhenNotWhere();
  TestLinearKeysMakeStraightLegsAtASteadySpeed();
  TestALinearKeyBetweenSmoothOnesIsACorner();
  TestAHeldKeyHoldsItsViewUntilTheNext();
  TestAHeldKeyEndsOneFlightAndTheNextKeyStartsAnother();
  TestAnEaseHasAName();
  return test::Finish("camera_path_tests");
}
