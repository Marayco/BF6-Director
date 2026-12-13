// Cameras that work with an actor (core/camera_rig.h): one that watches him, one that rides with him,
// one that sees through his eyes, all from the film's own plan of where he is, and a camera of its own
// flown exactly as its path.

#include <cmath>
#include <map>
#include <string>
#include <vector>

#include "check.h"
#include "core/camera_path.h"
#include "core/camera_rig.h"
#include "core/path_preview.h"
#include "core/camera_track.h"
#include "core/film.h"
#include "core/root_motion.h"
#include "core/walk_plan.h"

using namespace bf6d;

namespace {

constexpr int kFps = 30;
constexpr float kPi = 3.14159265f;
constexpr float kDegrees = kPi / 180.0f;

bool Near(float a, float b, float tolerance = 1e-4f) { return std::fabs(a - b) <= tolerance; }

float Wrapped(float radians) {
  while (radians > kPi) radians -= 2 * kPi;
  while (radians < -kPi) radians += 2 * kPi;
  return radians;
}
bool NearAngle(float a, float b, float tolerance = 1e-4f) { return std::fabs(Wrapped(a - b)) <= tolerance; }

CameraView Seen(float x, float y, float z, float yaw, float pitch, float roll = 0, float fov = 55,
                KeyEase ease = KeyEase::Smooth) {
  CameraView view;
  view.position[0] = x;
  view.position[1] = y;
  view.position[2] = z;
  view.yaw = yaw;
  view.pitch = pitch;
  view.roll = roll;
  view.fov = fov;
  view.ease = ease;
  return view;
}

// The same picture: place, aim, roll and lens (the anchor is no part of it).
bool SameSight(const CameraView& a, const CameraView& b, float tolerance = 1e-4f) {
  for (int i = 0; i < 3; ++i) {
    if (!Near(a.position[i], b.position[i], tolerance)) return false;
  }
  return NearAngle(a.yaw, b.yaw, tolerance) && Near(a.pitch, b.pitch, tolerance) &&
         NearAngle(a.roll, b.roll, tolerance) && Near(a.fov, b.fov, tolerance);
}

// The very same numbers.
bool Exactly(const CameraView& view, const FlyPose& pose, float fov) {
  for (int i = 0; i < 3; ++i) {
    if (view.position[i] != pose.position[i]) return false;
  }
  return view.yaw == pose.yaw && view.pitch == pose.pitch && view.roll == pose.roll && view.fov == fov;
}

Item Actor(int id, float x, float y, float z, float degrees) {
  Item actor;
  actor.id = id;
  actor.kind = ItemKind::Actor;
  actor.name = "Actor " + std::to_string(id);
  actor.position[0] = x;
  actor.position[1] = y;
  actor.position[2] = z;
  actor.marked = true;
  actor.heading = degrees;
  actor.faced = true;
  return actor;
}

Item Camera(int id, CameraRig rig, int subject) {
  Item camera;
  camera.id = id;
  camera.kind = ItemKind::Camera;
  camera.name = "Camera " + std::to_string(id);
  camera.rig = rig;
  camera.subject = subject;
  return camera;
}

// Keys in the order of their frames.
void Key(Item* camera, int frame, const CameraView& view) {
  camera->keys.push_back(frame);
  camera->views.push_back(view);
}

PlanSource Source() {
  PlanSource source;
  source.fps = kFps;
  return source;
}

SubjectPlan PlanFor(const Item& actor, const PlanSource& source) {
  return [&actor, source](double time) { return PlannedSubject(actor, time, source); };
}

struct Point {
  float x = 0, y = 0, z = 0;
};
Point Chest(const Placement& place) { return {place.position[0], place.position[1] + kChestHeight, place.position[2]}; }

// The aim from `from` at `to`: a camera at yaw y and pitch p looks along
// (-sin y cos p, sin p, -cos y cos p).
void Aim(Point from, Point to, float* yaw, float* pitch) {
  const float dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
  *yaw = std::atan2(-dx, -dz);
  *pitch = std::asin(dy / std::sqrt(dx * dx + dy * dy + dz * dz));
}

// How nearly it looks at `point`: 1 straight at it.
float LooksAt(const CameraView& view, Point point) {
  const float ahead[3] = {-std::sin(view.yaw) * std::cos(view.pitch), std::sin(view.pitch),
                          -std::cos(view.yaw) * std::cos(view.pitch)};
  const float to[3] = {point.x - view.position[0], point.y - view.position[1], point.z - view.position[2]};
  const float length = std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
  return (ahead[0] * to[0] + ahead[1] * to[1] + ahead[2] * to[2]) / length;
}

TrajectoryKey CueKey(float frame, float yaw_degrees, float x, float y, float z) {
  TrajectoryKey key;
  key.frame = frame;
  key.rotation[1] = std::sin(yaw_degrees * kDegrees / 2);
  key.rotation[3] = std::cos(yaw_degrees * kDegrees / 2);
  key.position[0] = x;
  key.position[1] = y;
  key.position[2] = z;
  return key;
}

void TestRigsAreNamed() {
  const CameraRig rigs[] = {CameraRig::Own, CameraRig::Watch, CameraRig::Follow, CameraRig::Eyes};
  const char* names[] = {"own", "watch", "follow", "eyes"};
  for (int i = 0; i < kCameraRigCount; ++i) {
    CHECK(std::string(CameraRigName(rigs[i])) == names[i]);
    CameraRig back = CameraRig::Own;
    CHECK(CameraRigFromName(names[i], &back) && back == rigs[i]);
  }
  CameraRig rig = CameraRig::Watch;
  CHECK(!CameraRigFromName("orbit", &rig) && rig == CameraRig::Watch);
  CHECK(!CameraRigFromName("", &rig));
}

// A camera of its own is its path, to the last bit: as are a rig with no actor and one whose actor
// nothing places.
void TestACameraOfItsOwnFliesItsPathExactly() {
  Item actor = Actor(2, 5, 0, -5, 0);
  Item camera = Camera(1, CameraRig::Own, 2);
  Key(&camera, 0, Seen(0, 2, 0, 0.3f, -0.1f, 0.05f, 50));
  Key(&camera, 45, Seen(3, 2.5f, 1, -0.4f, 0.2f, 0, 40, KeyEase::Ease));
  Key(&camera, 90, Seen(6, 1, 4, 1.2f, 0, -0.1f, 60, KeyEase::Hold));
  Key(&camera, 120, Seen(2, 3, 2, 2.9f, 0.1f, 0, 55, KeyEase::Linear));
  const SubjectPlan plan = PlanFor(actor, Source());
  const auto flies_its_path = [&]() {
    const CameraPath path = PathOf(camera, kFps);
    bool all = true;
    for (int frame = -10; frame <= 140; frame += 7) {
      const double time = frame + 0.25;
      FlyPose pose;
      float fov = 0;
      CameraView view;
      all = all && path.Sample(static_cast<float>(time / kFps), &pose, &fov) &&
            CameraViewAt(camera, time, kFps, plan, &view) && Exactly(view, pose, fov);
    }
    return all;
  };
  CHECK(flies_its_path());
  camera.rig = CameraRig::Watch;
  camera.subject = 0;
  CHECK(flies_its_path());
  camera.rig = CameraRig::Follow;
  camera.subject = 2;
  actor.marked = false;   // nothing says where he is
  CHECK(flies_its_path());
  camera.rig = CameraRig::Watch;
  CHECK(flies_its_path());
  // Without keys there is nothing to see.
  Item empty = Camera(3, CameraRig::Own, 0);
  CameraView view;
  CHECK(!CameraViewAt(empty, 0, kFps, plan, &view));
  CHECK(!CameraHasView(empty, kFps, plan));
  CHECK(CameraHasView(camera, kFps, plan));
}

// Where the film has him: his mark and facing, along his walks, carried on by his clips' cues.
void TestTheSubjectIsWhereTheFilmHasHim() {
  PlanSource source = Source();
  Item actor = Actor(2, 1, 0.5f, 2, 90);
  SubjectAt at = PlannedSubject(actor, 10, source);
  CHECK(at.known && at.planned);
  CHECK(Near(at.place.position[0], 1) && Near(at.place.position[1], 0.5f) && Near(at.place.position[2], 2));
  CHECK(Near(at.place.heading, kPi / 2));

  Walk walk;
  walk.start = 30;
  walk.points = {{1, 0.5f, -8}};
  actor.walks = {walk};
  for (double time : {0.0, 40.0, 75.5, 200.0, 900.0}) {
    const Stand stand = StandOf(actor, time, kFps, source.gaits);
    at = PlannedSubject(actor, time, source);
    CHECK(at.known && at.planned);
    CHECK(Near(at.place.position[0], stand.position[0]) && Near(at.place.position[1], stand.position[1]) &&
          Near(at.place.position[2], stand.position[2]) && Near(at.place.heading, stand.heading));
  }

  std::map<std::string, CueTravel> cues;
  CueTravel& stumble = cues["Stumble"];
  stumble.trajectory.rate = 60;
  stumble.trajectory.keys = {CueKey(0, 0, 0, 0, 0), CueKey(60, 45, 0, 0, 1)};   // a metre ahead, turning
  stumble.length = 60;
  source.travel_of = [&](const std::string& label) -> const CueTravel* {
    const auto found = cues.find(label);
    return found == cues.end() ? nullptr : &found->second;
  };
  Clip clip;
  clip.start = 600;
  clip.length = 60;
  clip.label = "Stumble";
  actor.clips = {clip};
  for (double time : {590.0, 615.0, 700.0}) {
    const Stand stand = StandOf(actor, time, kFps, source.gaits);
    Placement from;
    for (int i = 0; i < 3; ++i) from.position[i] = stand.position[i];
    from.heading = stand.heading;
    const Placement expected = Moved(from, TravelAlong(actor.clips, time, kFps, source.travel_of));
    at = PlannedSubject(actor, time, source);
    CHECK(at.known && at.planned);
    CHECK(Near(at.place.position[0], expected.position[0]) && Near(at.place.position[2], expected.position[2]) &&
          Near(at.place.heading, expected.heading));
  }
  CHECK(!Near(PlannedSubject(actor, 700, source).place.heading, StandOf(actor, 700, kFps, source.gaits).heading));

  // What the film does not say is the host's, and then not all of it is the film's.
  Item still = Actor(3, 4, 0, 4, 0);
  still.faced = false;
  CHECK(!PlannedSubject(still, 0, source).planned);
  source.facing = [](int item, float* heading) {
    if (item != 3) return false;
    *heading = 1.25f;
    return true;
  };
  at = PlannedSubject(still, 0, source);
  CHECK(at.known && !at.planned && Near(at.place.heading, 1.25f) && Near(at.place.position[0], 4));
  Item loose = Actor(4, 0, 0, 0, 0);
  loose.marked = false;
  CHECK(!PlannedSubject(loose, 0, source).known);
  source.unmarked = [](int item, Placement* out) {
    if (item != 4) return false;
    out->position[0] = 7;
    out->position[1] = 1;
    out->position[2] = -3;
    out->heading = 0.5f;
    return true;
  };
  at = PlannedSubject(loose, 0, source);
  CHECK(at.known && !at.planned && Near(at.place.position[0], 7) && Near(at.place.heading, 0.5f));
  Item faced = Actor(5, 1, 0, 1, 0);
  source.carried = [](int item, Placement* place) {
    if (item != 5) return false;
    place->position[0] += 2;
    return true;
  };
  at = PlannedSubject(faced, 0, source);
  CHECK(at.known && !at.planned && Near(at.place.position[0], 3));
  // No actor: no one to place.
  const Item camera = Camera(6, CameraRig::Own, 0);
  CHECK(!PlannedSubject(camera, 0, source).known);
}

// Keys aimed at him keep him in the middle of the picture all the way between them, from where the
// camera's own path flies.
void TestAWatchingCameraKeepsHimInFrame() {
  const Item actor = Actor(2, 0, 0, 0, 0);
  const SubjectPlan plan = PlanFor(actor, Source());
  const Point chest = Chest(plan(0).place);
  Item camera = Camera(1, CameraRig::Watch, 2);
  const Point from[3] = {{4, 1.7f, 6}, {-5, 2.5f, 3}, {-2, 4, -6}};
  const int frames[3] = {0, 60, 120};
  for (int i = 0; i < 3; ++i) {
    float yaw = 0, pitch = 0;
    Aim(from[i], chest, &yaw, &pitch);
    Key(&camera, frames[i], AnchoredView(camera, Seen(from[i].x, from[i].y, from[i].z, yaw, pitch), frames[i], plan));
  }
  CHECK(camera.views[0].anchored && camera.views[2].anchored);
  const CameraPath path = PathOf(camera, kFps);
  float least_own = 1;
  bool kept = true, flies_its_path = true;
  for (int frame = 0; frame <= 120; frame += 5) {
    CameraView view;
    FlyPose own;
    float fov = 0;
    kept = kept && CameraViewAt(camera, frame, kFps, plan, &view) && LooksAt(view, chest) > 0.99999f;
    path.Sample(static_cast<float>(frame) / kFps, &own, &fov);
    for (int i = 0; i < 3; ++i) flies_its_path = flies_its_path && Near(view.position[i], own.position[i], 1e-5f);
    least_own = std::min(least_own, LooksAt(ViewOf(own, fov), chest));
  }
  CHECK(kept && flies_its_path);
  CHECK(least_own < 0.999f);   // its own path would have lost him
  // At its keys it sees as they saw.
  for (int i = 0; i < 3; ++i) {
    CameraView view;
    CHECK(CameraViewAt(camera, frames[i], kFps, plan, &view) && SameSight(view, camera.views[i]));
  }
}

// A key that had him off the middle keeps him there, wherever the film has him later.
void TestAWatchingCameraKeepsTheFramingOfItsKey() {
  Item actor = Actor(2, 0, 0, 0, 0);
  const SubjectPlan plan = PlanFor(actor, Source());
  Item camera = Camera(1, CameraRig::Watch, 2);
  const Point from = {3, 2, 8};
  float yaw = 0, pitch = 0;
  Aim(from, Chest(plan(0).place), &yaw, &pitch);
  Key(&camera, 0, AnchoredView(camera, Seen(from.x, from.y, from.z, yaw - 0.2f, pitch + 0.1f, 0.03f, 35), 0, plan));
  // His mark is moved after the key was set.
  actor.position[0] = 2;
  actor.position[2] = -1;
  CameraView view;
  CHECK(CameraViewAt(camera, 0, kFps, plan, &view));
  float aim_yaw = 0, aim_pitch = 0;
  Aim(from, Chest(plan(0).place), &aim_yaw, &aim_pitch);
  CHECK(Near(view.position[0], from.x) && Near(view.position[1], from.y) && Near(view.position[2], from.z));
  CHECK(NearAngle(view.yaw - aim_yaw, -0.2f) && Near(view.pitch - aim_pitch, 0.1f));
  CHECK(Near(view.roll, 0.03f) && Near(view.fov, 35));
  // Too near his chest to aim at it: it looks as its own path does.
  Item near = Camera(3, CameraRig::Watch, 2);
  const Point chest = Chest(plan(0).place);
  Key(&near, 0, AnchoredView(near, Seen(chest.x, chest.y, chest.z, 0.5f, 0.1f), 0, plan));
  CHECK(CameraViewAt(near, 0, kFps, plan, &view) && std::isfinite(view.yaw) && Near(view.yaw, 0.5f) &&
        Near(view.pitch, 0.1f));
  // Looking down at him from high above it is held to the steepest the camera looks.
  Item above = Camera(4, CameraRig::Watch, 2);
  actor.position[0] = 0;
  actor.position[2] = 0;
  Key(&above, 0, AnchoredView(above, Seen(1, 11.2f, 0, kPi / 2, -1.55f), 0, plan));
  actor.position[0] = 1.001f;
  CHECK(CameraViewAt(above, 0, kFps, plan, &view) && std::isfinite(view.pitch) && view.pitch >= -kRigPitchLimit - 1e-6f);
}

// Along his walk the camera's aim turns to where the walk has him at each moment.
void TestAWatchingCameraTurnsAsHeWalks() {
  Item actor = Actor(2, 0, 0, 0, 0);
  Walk walk;
  walk.start = 15;
  walk.points = {{0, 0, -12}, {6, 0, -14}};
  actor.walks = {walk};
  const SubjectPlan plan = PlanFor(actor, Source());
  Item camera = Camera(1, CameraRig::Watch, 2);
  const Point from[2] = {{5, 2, 4}, {-6, 3, -6}};
  const int frames[2] = {0, 240};
  for (int i = 0; i < 2; ++i) {
    float yaw = 0, pitch = 0;
    Aim(from[i], Chest(plan(frames[i]).place), &yaw, &pitch);
    Key(&camera, frames[i], AnchoredView(camera, Seen(from[i].x, from[i].y, from[i].z, yaw, pitch), frames[i], plan));
  }
  bool kept = true;
  for (int frame = 0; frame <= 300; frame += 10) {
    CameraView view;
    kept = kept && CameraViewAt(camera, frame, kFps, plan, &view) && LooksAt(view, Chest(plan(frame).place)) > 0.99999f;
  }
  CHECK(kept);
  // A held key stays where it is and goes on watching him until the next key's time.
  camera.views[0].ease = KeyEase::Hold;
  bool held = true;
  for (int frame = 0; frame < 240; frame += 10) {
    CameraView view;
    held = held && CameraViewAt(camera, frame, kFps, plan, &view) && Near(view.position[0], from[0].x) &&
           Near(view.position[1], from[0].y) && Near(view.position[2], from[0].z) &&
           LooksAt(view, Chest(plan(frame).place)) > 0.99999f;
  }
  CHECK(held);
}

// A camera that rides with him keeps its place and look in his terms: behind his shoulder it stays
// behind his shoulder, however he goes and turns.
void TestAFollowingCameraRidesWithHim() {
  Item actor = Actor(2, 0, 0, 0, 0);   // he looks along -z
  Walk walk;
  walk.start = 30;
  walk.points = {{0, 0, -20}};
  actor.walks = {walk};
  const SubjectPlan plan = PlanFor(actor, Source());
  Item camera = Camera(1, CameraRig::Follow, 2);
  Key(&camera, 0, AnchoredView(camera, Seen(0.5f, 1.8f, 3, 0, -0.1f, 0.02f, 45), 0, plan));
  bool rides = true;
  for (double time : {0.0, 40.0, 95.5, 150.0, 600.0}) {
    const SubjectAt at = plan(time);
    CameraView view;
    rides = rides && CameraViewAt(camera, time, kFps, plan, &view) &&
            Near(view.position[0], at.place.position[0] + 0.5f) && Near(view.position[1], at.place.position[1] + 1.8f) &&
            Near(view.position[2], at.place.position[2] + 3) && NearAngle(view.yaw, 0) && Near(view.pitch, -0.1f) &&
            Near(view.roll, 0.02f) && Near(view.fov, 45);
  }
  CHECK(rides);
  CHECK(plan(600).place.position[2] < -19);   // he did go
  // He is turned a quarter to his left: the camera goes round with him, still behind his right shoulder.
  actor.walks.clear();
  actor.heading = 90;   // he looks along -x
  CameraView view;
  CHECK(CameraViewAt(camera, 10, kFps, plan, &view));
  CHECK(Near(view.position[0], 3) && Near(view.position[1], 1.8f) && Near(view.position[2], -0.5f));
  CHECK(NearAngle(view.yaw, kPi / 2) && Near(view.pitch, -0.1f));
}

// With him where its keys had him, a riding camera flies its own path: its keys' eases as they are.
void TestAFollowingCameraOfAStillActorIsItsPath() {
  const Item actor = Actor(2, 10, 2, -3, 40);
  const SubjectPlan plan = PlanFor(actor, Source());
  Item camera = Camera(1, CameraRig::Follow, 2);
  Key(&camera, 0, AnchoredView(camera, Seen(12, 4, 0, 0.3f, -0.2f, 0.05f, 50), 0, plan));
  Key(&camera, 30, AnchoredView(camera, Seen(14, 3, -6, 1.5f, -0.1f, 0, 40, KeyEase::Linear), 30, plan));
  Key(&camera, 75, AnchoredView(camera, Seen(8, 2.5f, -9, 2.8f, 0, -0.1f, 60, KeyEase::Ease), 75, plan));
  Key(&camera, 90, AnchoredView(camera, Seen(6, 3, -2, -2.9f, 0.2f, 0, 55, KeyEase::Hold), 90, plan));
  Key(&camera, 120, AnchoredView(camera, Seen(9, 5, 1, -2.0f, 0.1f, 0, 30), 120, plan));
  const CameraPath path = PathOf(camera, kFps);
  bool same = true;
  for (int frame = -5; frame <= 130; frame += 3) {
    FlyPose own;
    float fov = 0;
    CameraView view;
    path.Sample(static_cast<float>(frame) / kFps, &own, &fov);
    same = same && CameraViewAt(camera, frame, kFps, plan, &view) && SameSight(view, ViewOf(own, fov), 2e-4f);
  }
  CHECK(same);
}

// A key set before it had an actor (or in a film from before rigs) takes him where the film has him at
// the key's own time: still exact at its key.
void TestAKeyWithoutAnAnchorTakesHimAtItsTime() {
  Item actor = Actor(2, 0, 0, 0, 0);
  Walk walk;
  walk.start = 0;
  walk.points = {{8, 0, -8}};
  actor.walks = {walk};
  const SubjectPlan plan = PlanFor(actor, Source());
  for (CameraRig rig : {CameraRig::Watch, CameraRig::Follow}) {
    Item camera = Camera(1, rig, 2);
    Key(&camera, 0, Seen(3, 2, 3, 0.7f, -0.1f));
    Key(&camera, 150, Seen(-2, 2.5f, -4, -1.1f, 0.05f, 0, 40));
    CHECK(!camera.views[0].anchored && !camera.views[1].anchored);
    CameraView view;
    CHECK(CameraViewAt(camera, 0, kFps, plan, &view) && SameSight(view, camera.views[0]));
    CHECK(CameraViewAt(camera, 150, kFps, plan, &view) && SameSight(view, camera.views[1]));
  }
}

// Through his eyes: head height over where he stands, a little ahead, turned with him.
void TestTheEyesSeeFromHisHead() {
  Item actor = Actor(2, 1, 0.5f, 2, 30);
  const SubjectPlan plan = PlanFor(actor, Source());
  Item camera = Camera(1, CameraRig::Eyes, 2);
  CHECK(CameraHasView(camera, kFps, plan));
  CameraView view;
  CHECK(CameraViewAt(camera, 0, kFps, plan, &view));
  float h = 30 * kDegrees;
  CHECK(Near(view.position[0], 1 - std::sin(h) * kEyeAhead) && Near(view.position[1], 0.5f + kEyeHeight) &&
        Near(view.position[2], 2 - std::cos(h) * kEyeAhead));
  CHECK(NearAngle(view.yaw, h) && Near(view.pitch, 0) && Near(view.roll, 0) && Near(view.fov, 55));
  // A key turns the look against his facing and sets its pitch, roll and lens; where it was set does
  // not matter.
  Key(&camera, 0, AnchoredView(camera, Seen(100, 100, 100, h + 0.3f, -0.2f, 0.05f, 40), 0, plan));
  actor.heading = 120;
  h = 120 * kDegrees;
  CHECK(CameraViewAt(camera, 45, kFps, plan, &view));
  CHECK(Near(view.position[0], 1 - std::sin(h) * kEyeAhead) && Near(view.position[1], 0.5f + kEyeHeight) &&
        Near(view.position[2], 2 - std::cos(h) * kEyeAhead));
  CHECK(NearAngle(view.yaw, h + 0.3f) && Near(view.pitch, -0.2f) && Near(view.roll, 0.05f) && Near(view.fov, 40));
  // No one to see through: the camera's own path, or nothing without one.
  actor.marked = false;
  CHECK(CameraViewAt(camera, 45, kFps, plan, &view) && Near(view.position[0], 100) && Near(view.fov, 40));
  camera.keys.clear();
  camera.views.clear();
  CHECK(!CameraViewAt(camera, 45, kFps, plan, &view));
  CHECK(!CameraHasView(camera, kFps, plan));
}

// A key is marked with where he is on a camera that has an actor (one of its own that remembers him
// too, for when it works with him again), and only when the film says where he is.
void TestAKeyIsAnchoredWhereHeIs() {
  Item actor = Actor(2, 3, 0, -4, 45);
  const SubjectPlan plan = PlanFor(actor, Source());
  const CameraView seen = Seen(1, 2, 3, 0.1f, 0.2f);
  CHECK(!AnchoredView(Camera(1, CameraRig::Own, 0), seen, 0, plan).anchored);
  CHECK(AnchoredView(Camera(1, CameraRig::Own, 2), seen, 0, plan).anchored);
  CHECK(!AnchoredView(Actor(1, 0, 0, 0, 0), seen, 0, plan).anchored);
  Item watching = Camera(1, CameraRig::Watch, 2);
  const CameraView anchored = AnchoredView(watching, seen, 0, plan);
  CHECK(anchored.anchored && Near(anchored.anchor[0], 3) && Near(anchored.anchor[2], -4) &&
        Near(anchored.anchor_heading, 45 * kDegrees));
  CHECK(SameSight(anchored, seen));
  CHECK(!AnchoredView(watching, seen, 0, SubjectPlan()).anchored);
  actor.marked = false;
  CHECK(!AnchoredView(watching, seen, 0, plan).anchored);
}

int CameraOf(const Document& doc) {
  for (const Item& item : doc.shot().items) {
    if (item.kind == ItemKind::Camera) return item.id;
  }
  return 0;
}

const Item* Find(const Document& doc, int id) {
  for (const Item& item : doc.shot().items) {
    if (item.id == id) return &item;
  }
  return nullptr;
}

int MarkedActor(Document* doc, const char* name, float x, float z, float degrees) {
  const int id = doc->AddItem(ItemKind::Actor, name);
  Item* actor = doc->EditItem(id, "Mark");
  actor->marked = true;
  actor->faced = true;
  actor->position[0] = x;
  actor->position[2] = z;
  actor->heading = degrees;
  return id;
}

// Choosing his actor marks the camera's keys with where the film has him at each; choosing only the
// way it works with him leaves them be.
void TestSettingARigAnchorsTheKeys() {
  Document doc(GameFilm());
  const int camera = CameraOf(doc);
  const int actor = MarkedActor(&doc, "Actor 1", 3, -4, 45);
  doc.SetPlayhead(0);
  CHECK(doc.KeyCamera(camera, Seen(0, 2, 0, 0.1f, 0)));
  doc.SetPlayhead(60);
  CHECK(doc.KeyCamera(camera, Seen(1, 2, 1, 0.2f, 0)));
  CHECK(!Find(doc, camera)->views[0].anchored);
  PlanSource source;
  source.fps = doc.film().fps;
  CHECK(SetCameraRig(&doc, camera, CameraRig::Watch, actor, source));
  const Item* item = Find(doc, camera);
  CHECK(item->rig == CameraRig::Watch && item->subject == actor);
  CHECK(item->views.size() == 2 && item->views[0].anchored && item->views[1].anchored);
  CHECK(Near(item->views[1].anchor[0], 3) && Near(item->views[1].anchor[2], -4) &&
        Near(item->views[1].anchor_heading, 45 * kDegrees));
  // One step, undone as one.
  CHECK(doc.Undo());
  item = Find(doc, camera);
  CHECK(item->rig == CameraRig::Own && item->subject == 0 && !item->views[0].anchored);
  CHECK(doc.Redo());
  // He is moved; then only the way the camera works with him changes: the keys keep where he was.
  doc.EditItem(actor, "Move")->position[0] = 5;
  CHECK(SetCameraRig(&doc, camera, CameraRig::Follow, actor, source));
  item = Find(doc, camera);
  CHECK(item->rig == CameraRig::Follow && Near(item->views[0].anchor[0], 3));
  CHECK(!SetCameraRig(&doc, camera, CameraRig::Follow, actor, source));   // nothing changes
  // Its own again: the actor is kept for later, and the keys' marks with him.
  CHECK(SetCameraRig(&doc, camera, CameraRig::Own, actor, source));
  item = Find(doc, camera);
  CHECK(item->rig == CameraRig::Own && item->subject == actor && item->views[0].anchored);
  CHECK(RigSubject(doc.shot(), *item) == nullptr);
  // Another actor: the keys are marked anew, with him.
  const int other = MarkedActor(&doc, "Actor 2", -1, -1, 0);
  CHECK(SetCameraRig(&doc, camera, CameraRig::Watch, other, source));
  item = Find(doc, camera);
  CHECK(item->subject == other && Near(item->views[0].anchor[0], -1) && Near(item->views[1].anchor[2], -1));
  // A key moved in time keeps where he was when it was set.
  CHECK(doc.MoveKey(camera, 60, 75));
  item = Find(doc, camera);
  CHECK(item->keys.size() == 2 && item->keys[1] == 75 && item->views[1].anchored && Near(item->views[1].anchor[0], -1));
  // What is no camera, no actor, or no one at all.
  CHECK(!SetCameraRig(&doc, camera, CameraRig::Watch, camera, source));
  CHECK(!SetCameraRig(&doc, actor, CameraRig::Watch, other, source));
  CHECK(!SetCameraRig(&doc, camera, CameraRig::Follow, 0, source));
  CHECK(!SetCameraRig(&doc, camera, CameraRig::Watch, 999, source));
}

// A copied shot's cameras work with the copied shot's actors.
void TestACopiedShotKeepsItsRigs() {
  Document doc(GameFilm());
  const int camera = CameraOf(doc);
  const int actor = MarkedActor(&doc, "Actor 1", 3, -4, 45);
  PlanSource source;
  source.fps = doc.film().fps;
  CHECK(SetCameraRig(&doc, camera, CameraRig::Follow, actor, source));
  CHECK(doc.DuplicateShot());
  const Item* copied_camera = nullptr;
  const Item* copied_actor = nullptr;
  for (const Item& item : doc.shot().items) {
    if (item.kind == ItemKind::Camera) copied_camera = &item;
    if (item.kind == ItemKind::Actor) copied_actor = &item;
  }
  CHECK(copied_camera && copied_actor && copied_actor->id != actor);
  CHECK(copied_camera && copied_actor && copied_camera->subject == copied_actor->id &&
        RigSubject(doc.shot(), *copied_camera) == copied_actor);
}

void TestTheOutlinerSaysWhom() {
  Shot shot;
  shot.items = {Camera(1, CameraRig::Watch, 2), Actor(2, 0, 0, 0, 0), Camera(3, CameraRig::Follow, 1),
                Camera(4, CameraRig::Eyes, 9)};
  CHECK(RigSubject(shot, shot.items[0]) == &shot.items[1]);
  CHECK(RigSubject(shot, shot.items[2]) == nullptr);   // a camera is no actor
  CHECK(RigSubject(shot, shot.items[3]) == nullptr);   // no one by that id
  CHECK(RigsSubject(shot.items[0]) && !RigsSubject(Camera(5, CameraRig::Own, 2)) &&
        !RigsSubject(Camera(5, CameraRig::Watch, 0)));
  CHECK(RigCaption(CameraRig::Watch, "Actor 1") == "watches Actor 1");
  CHECK(RigCaption(CameraRig::Follow, "Actor 1") == "rides Actor 1");
  CHECK(RigCaption(CameraRig::Eyes, "Actor 1") == "eyes of Actor 1");
  CHECK(RigCaption(CameraRig::Own, "Actor 1").empty());
  // The plan of a shot's actor by his id.
  const SubjectPlan plan = PlanOf(shot, 2, Source());
  CHECK(plan && plan(0).known);
  const SubjectPlan none = PlanOf(shot, 1, Source());
  CHECK(!none || !none(0).known);
}

}  // namespace

int main() {
  {
    bf6d::PathPreview cache;
    cache.Request({1,2,0,3,310}, 60, true);
    CHECK(cache.Find({1,2,0,3,312}, 4) == 0);
    CHECK(cache.Find({1,2,0,4,310}, 4) < 0);
    CHECK(cache.Find({1,3,0,3,310}, 4) < 0);
    CHECK(cache.Find({2,2,0,3,310}, 4) < 0);
    CHECK(cache.Find({1,2,0,3,340}, 4) < 0);
    cache.Request({1,2,0,3,311}, 60, true);
    CHECK(cache.Find({1,2,0,3,311}, 0) < 0);
    // Adjacent images at a cue are not interchangeable. Preserve both
    // the intact car and the burst, including the frames between 15 Hz samples.
    for (int frame = 588; frame <= 612; ++frame)
      cache.Request({1,2,0,3,frame}, 60, true, true);
    for (int frame = 588; frame <= 612; ++frame)
      CHECK(cache.Find({1,2,0,3,frame}, 0) >= 0);
    CHECK(cache.Find({1,2,0,3,587}, 0) < 0);
    CHECK(cache.Find({1,2,0,3,613}, 0) < 0);
    // A scrub can land between captures. Never borrow a picture across
    // either side of a burst, even if the wrong side is closer.
    bf6d::PathPreview sparse;
    sparse.Request({1,2,0,3,588}, 60, false);
    sparse.Request({1,2,0,3,592}, 60, false);
    CHECK(sparse.Find({1,2,0,3,589}, 3, 589, 699) == 1);
    CHECK(sparse.Find({1,2,0,3,589}, 2, 589, 699) < 0);
    CHECK(sparse.Find({1,2,0,3,587}, 4, 557, 588) == 0);
    CHECK(sparse.Find({1,2,0,3,587}, 4, 557, 587) < 0);
    CHECK(sparse.Find({1,2,0,3,592}, 3, 589, 699) == 1);
    CHECK(sparse.Find({1,3,0,3,589}, 3, 589, 699) < 0);
    for (int n = 0; n < 330; ++n) cache.Request({1,2,0,3,400 + n*4}, 60, true);
    CHECK(cache.Find({1,2,0,3,310}, 4) < 0);
  }
  TestRigsAreNamed();
  TestACameraOfItsOwnFliesItsPathExactly();
  TestTheSubjectIsWhereTheFilmHasHim();
  TestAWatchingCameraKeepsHimInFrame();
  TestAWatchingCameraKeepsTheFramingOfItsKey();
  TestAWatchingCameraTurnsAsHeWalks();
  TestAFollowingCameraRidesWithHim();
  TestAFollowingCameraOfAStillActorIsItsPath();
  TestAKeyWithoutAnAnchorTakesHimAtItsTime();
  TestTheEyesSeeFromHisHead();
  TestAKeyIsAnchoredWhereHeIs();
  TestSettingARigAnchorsTheKeys();
  TestACopiedShotKeepsItsRigs();
  TestTheOutlinerSaysWhom();
  return test::Finish("camera_rig_tests");
}
