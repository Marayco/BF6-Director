#include <cmath>

#include "check.h"
#include "core/camera_track.h"
#include "core/fly_camera.h"

using namespace bf6d;

namespace {

bool Near(float a, float b, float tolerance = 1e-4f) { return std::fabs(a - b) <= tolerance; }

CameraView Seen(float x, float y, float z, float yaw, float pitch, float roll, float fov) {
  CameraView view;
  view.position[0] = x;
  view.position[1] = y;
  view.position[2] = z;
  view.yaw = yaw;
  view.pitch = pitch;
  view.roll = roll;
  view.fov = fov;
  return view;
}

Item Camera() {
  Item camera;
  camera.id = 7;
  camera.kind = ItemKind::Camera;
  return camera;
}

void TestAViewIsAPoseAndALens() {
  FlyPose pose;
  pose.position[0] = 1;
  pose.position[1] = 2;
  pose.position[2] = 3;
  pose.yaw = 0.5f;
  pose.pitch = -0.25f;
  pose.roll = 0.125f;
  const CameraView view = ViewOf(pose, 42.0f);
  CHECK(view.position[0] == 1 && view.position[1] == 2 && view.position[2] == 3);
  CHECK(view.yaw == 0.5f && view.pitch == -0.25f && view.roll == 0.125f && view.fov == 42.0f);
  const FlyPose back = PoseOf(view);
  CHECK(back.position[0] == 1 && back.position[1] == 2 && back.position[2] == 3);
  CHECK(back.yaw == 0.5f && back.pitch == -0.25f && back.roll == 0.125f);
}

void TestTheKeysOfACameraAreItsPath() {
  Item camera = Camera();
  camera.keys = {30, 90, 240};
  camera.views = {Seen(0, 0, 0, 0.1f, 0, 0, 55), Seen(4, 1, 0, 0.3f, 0.1f, 0, 40), Seen(8, 1, -6, 0.6f, 0, 0.2f, 70)};
  const CameraPath path = PathOf(camera, 60);
  CHECK(path.size() == 3);
  CHECK(Near(path.keys()[0].time, 0.5f) && Near(path.keys()[1].time, 1.5f) && Near(path.keys()[2].time, 4.0f));
  FlyPose pose;
  float fov = 0;
  CHECK(path.Sample(1.5f, &pose, &fov));              // on the second key: exactly its view
  CHECK(Near(pose.position[0], 4) && Near(pose.position[1], 1) && Near(pose.yaw, 0.3f) && Near(pose.pitch, 0.1f) &&
        Near(fov, 40));
  CHECK(path.Sample(0.0f, &pose, &fov) && Near(pose.position[0], 0) && Near(fov, 55));    // before the first: held
  CHECK(path.Sample(60.0f, &pose, &fov) && Near(pose.position[0], 8) && Near(fov, 70));   // after the last: held
}

void TestAKeysEaseGoesIntoThePath() {
  Item camera = Camera();
  camera.keys = {0, 60, 120};
  camera.views = {Seen(0, 0, 0, 0, 0, 0, 55), Seen(4, 0, 0, 0, 0, 0, 40), Seen(8, 0, 0, 0, 0, 0, 70)};
  camera.views[1].ease = KeyEase::Hold;
  const CameraPath path = PathOf(camera, 60);
  CHECK(path.size() == 3 && path.keys()[0].ease == KeyEase::Smooth && path.keys()[1].ease == KeyEase::Hold);
  FlyPose pose;
  float fov = 0;
  CHECK(path.Sample(1.5f, &pose, &fov));              // held: halfway to the third key it is still the second's view
  CHECK(Near(pose.position[0], 4) && Near(fov, 40));
}

void TestACameraWithoutKeysHasNoPath() {
  const Item camera = Camera();
  CHECK(PathOf(camera, 60).size() == 0);
  Item actor = Camera();
  actor.kind = ItemKind::Actor;
  actor.keys = {0, 10};
  CHECK(PathOf(actor, 60).size() == 0);               // only a camera is looked through
}

void TestKeysWithoutViewsAreLeftOut() {
  Item camera = Camera();
  camera.keys = {0, 60, 120};
  camera.views = {Seen(1, 0, 0, 0, 0, 0, 55)};        // damaged: two views short
  CHECK(PathOf(camera, 60).size() == 1);
  CHECK(PathOf(camera, 0).size() == 1);               // and a frame rate of nothing does not divide
}

void TestWhereAKeyFromTheFlightGoes() {
  Item camera = Camera();
  // A camera without keys: the key goes where the playhead is.
  CHECK(FlightKeyFrame(camera, 42, 60, 1.0f) == 42);
  camera.keys = {0, 180};
  camera.views.resize(2);
  // A frame without a key, before, between or after the keys: there, and nowhere else.
  CHECK(FlightKeyFrame(camera, 90, 60, 1.0f) == 90);
  CHECK(FlightKeyFrame(camera, 300, 60, 1.0f) == 300);
  CHECK(FlightKeyFrame(camera, 181, 60, 1.0f) == 181);
  // A frame that has a key already: one step after the last key, so that keys placed again
  // and again from the flight make a path, a step apart.
  CHECK(FlightKeyFrame(camera, 180, 60, 1.0f) == 240);
  CHECK(FlightKeyFrame(camera, 0, 60, 1.0f) == 240);
  CHECK(FlightKeyFrame(camera, 0, 30, 2.0f) == 240);   // 180 and two seconds at 30
  CHECK(FlightKeyFrame(camera, 0, 0, 1.0f) == 0);      // no frame rate: no step, the key there is seen anew
}

// Regression (2026-12-08): the game draws a frame with the camera of two ticks before (measured
// live: 5 to 22 cm behind the flight's pose while it moved), so the editor draws over the picture
// with that camera, as the game handed it to Streamline: its axes and lens.
void TestAViewFromTheAxesItWasDrawnWith() {
  FlyPose pose;
  pose.position[0] = -967.5f;
  pose.position[1] = 199.6f;
  pose.position[2] = 172.2f;
  pose.yaw = 2.0085f;
  pose.pitch = -0.31f;
  pose.roll = 0.4547f;
  float m[16] = {};
  WriteFlyMatrix(pose, m);
  const float right[3] = {m[0], m[1], m[2]};
  const float up[3] = {m[4], m[5], m[6]};
  const float forward[3] = {-m[8], -m[9], -m[10]};
  CameraView view;
  CHECK(ViewFromAxes(pose.position, right, up, forward, 0.9599311f, &view));
  CHECK(Near(view.position[0], pose.position[0]) && Near(view.position[1], pose.position[1]) &&
        Near(view.position[2], pose.position[2]));
  CHECK(Near(view.yaw, pose.yaw, 1e-3f));
  CHECK(Near(view.pitch, pose.pitch, 1e-3f));
  CHECK(Near(view.roll, pose.roll, 1e-3f));
  CHECK(Near(view.fov, 55.0f, 1e-2f));
  // Axes that are no camera's, or no lens: none.
  const float none[3] = {0, 0, 0};
  CHECK(!ViewFromAxes(pose.position, right, up, none, 0.96f, &view));
  CHECK(!ViewFromAxes(pose.position, right, up, forward, 0.0f, &view));
  CHECK(!ViewFromAxes(pose.position, right, up, forward, std::nanf(""), &view));
  const float far_off[3] = {std::nanf(""), 0, 0};
  CHECK(!ViewFromAxes(far_off, right, up, forward, 0.96f, &view));
}

// The axes as this game hands them to Streamline: its right and forward are the camera's left and
// back (read live 2026-12-08 at three poses, these numbers at yaw 0.3, pitch 0.2, no roll, 55 deg).
void TestTheGamesOwnAxes() {
  const float position[3] = {-966.95f, 199.47f, 171.02f};
  const float right[3] = {-0.9553f, 0.0f, 0.2955f};
  const float up[3] = {0.0587f, 0.9801f, 0.1898f};
  const float forward[3] = {0.2896f, -0.1987f, 0.9363f};
  CameraView view;
  CHECK(ViewFromDrawnCamera(position, right, up, forward, 0.95990f, &view));
  CHECK(Near(view.yaw, 0.3f, 2e-3f));
  CHECK(Near(view.pitch, 0.2f, 2e-3f));
  CHECK(Near(view.roll, 0.0f, 2e-3f));
  CHECK(Near(view.fov, 55.0f, 0.05f));
  CHECK(Near(view.position[2], 171.02f));
}

}  // namespace

int main() {
  TestAViewIsAPoseAndALens();
  TestTheKeysOfACameraAreItsPath();
  TestAKeysEaseGoesIntoThePath();
  TestACameraWithoutKeysHasNoPath();
  TestKeysWithoutViewsAreLeftOut();
  TestWhereAKeyFromTheFlightGoes();
  TestAViewFromTheAxesItWasDrawnWith();
  TestTheGamesOwnAxes();
  return test::Finish("camera_track_tests");
}
