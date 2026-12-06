#include <cmath>

#include "check.h"
#include "core/camera_track.h"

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

void TestWhereThePlayheadGoesAfterAKey() {
  Item camera = Camera();
  camera.keys = {0, 180};
  camera.views.resize(2);
  // A key placed at the end of the path: the playhead moves one gap on, ready for the next.
  CHECK(PlayheadAfterKey(camera, 180, 60, 3.0f) == 360);
  // A key placed among the others stays where it was put.
  CHECK(PlayheadAfterKey(camera, 0, 60, 3.0f) == 0);
  camera.keys = {0, 90, 180};
  camera.views.resize(3);
  CHECK(PlayheadAfterKey(camera, 90, 60, 3.0f) == 90);
  // The first key of a path counts as its end.
  Item fresh = Camera();
  fresh.keys = {45};
  fresh.views.resize(1);
  CHECK(PlayheadAfterKey(fresh, 45, 30, 2.0f) == 105);
  CHECK(PlayheadAfterKey(fresh, 45, 0, 2.0f) == 45);  // no frame rate: nowhere to go
}

}  // namespace

int main() {
  TestAViewIsAPoseAndALens();
  TestTheKeysOfACameraAreItsPath();
  TestACameraWithoutKeysHasNoPath();
  TestKeysWithoutViewsAreLeftOut();
  TestWhereThePlayheadGoesAfterAKey();
  return test::Finish("camera_track_tests");
}
