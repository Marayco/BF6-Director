#include <cmath>
#include <initializer_list>

#include "check.h"
#include "core/fly_camera.h"

using namespace bf6d;

namespace {

bool Near(float a, float b, float tolerance = 1e-3f) { return std::fabs(a - b) <= tolerance; }

struct V {
  float x, y, z;
};
V Row(const float* m, int row) { return {m[row * 4], m[row * 4 + 1], m[row * 4 + 2]}; }
V Cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float Dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V Forward(const float* m) { return {-m[8], -m[9], -m[10]}; }   // the camera looks along minus its third row

// The free camera's transform as read from the game on 2026-12-06 (rows right, up, back,
// position), after the game copied the first-person view into it.
const float kLive[16] = {0.127f, 0.000f, -0.992f, 0.0f, -0.098f, 0.995f, -0.012f, 0.0f,
                         0.987f, 0.099f, 0.126f,  0.0f, -954.756f, 205.651f, 172.447f, 1.0f};

void TestALevelPoseIsTheIdentity() {
  float m[16] = {};
  FlyPose pose;
  WriteFlyMatrix(pose, m);
  CHECK(Near(Row(m, 0).x, 1) && Near(Row(m, 0).y, 0) && Near(Row(m, 0).z, 0));
  CHECK(Near(Row(m, 1).x, 0) && Near(Row(m, 1).y, 1) && Near(Row(m, 1).z, 0));
  CHECK(Near(Row(m, 2).x, 0) && Near(Row(m, 2).y, 0) && Near(Row(m, 2).z, 1));
}

void TestTheGamesOwnMatrixSurvivesARoundTrip() {
  // Whatever the game put in the camera has to come back out the same, or the view would
  // jump the moment flying starts.
  const FlyPose pose = ReadFlyMatrix(kLive);
  CHECK(Near(pose.position[0], -954.756f) && Near(pose.position[1], 205.651f) && Near(pose.position[2], 172.447f));
  float m[16] = {};
  WriteFlyMatrix(pose, m);
  for (int row = 0; row < 3; ++row) {
    const V a = Row(kLive, row);
    const V b = Row(m, row);
    CHECK(Near(a.x, b.x, 3e-3f) && Near(a.y, b.y, 3e-3f) && Near(a.z, b.z, 3e-3f));
  }
  CHECK(Near(m[12], kLive[12]) && Near(m[13], kLive[13]) && Near(m[14], kLive[14]));
}

void TestWritingLeavesTheFourthColumnAlone() {
  float m[16];
  for (int i = 0; i < 16; ++i) m[i] = 77.0f;
  WriteFlyMatrix(FlyPose{}, m);
  CHECK(m[3] == 77.0f && m[7] == 77.0f && m[11] == 77.0f && m[15] == 77.0f);
}

void TestForwardFliesWhereTheCameraLooks() {
  const FlyPose start = ReadFlyMatrix(kLive);
  FlyInput input;
  input.forward = 1;
  FlyTuning tuning;
  tuning.speed = 6;
  const FlyPose next = StepFly(start, input, 1.0f, tuning);
  const V look = Forward(kLive);
  CHECK(Near(next.position[0] - start.position[0], 6 * look.x, 0.03f));
  CHECK(Near(next.position[1] - start.position[1], 6 * look.y, 0.03f));
  CHECK(Near(next.position[2] - start.position[2], 6 * look.z, 0.03f));
  CHECK(Near(next.yaw, start.yaw) && Near(next.pitch, start.pitch));
}

void TestRightStrafesAlongTheFirstRowAndUpRisesStraight() {
  const FlyPose start = ReadFlyMatrix(kLive);
  FlyTuning tuning;
  tuning.speed = 4;
  FlyInput right;
  right.right = 1;
  const FlyPose a = StepFly(start, right, 0.5f, tuning);
  const V r = Row(kLive, 0);
  CHECK(Near(a.position[0] - start.position[0], 2 * r.x, 0.02f) && Near(a.position[2] - start.position[2], 2 * r.z, 0.02f));
  FlyInput up;
  up.up = 1;
  const FlyPose b = StepFly(start, up, 0.5f, tuning);
  CHECK(Near(b.position[0], start.position[0]) && Near(b.position[1] - start.position[1], 2.0f) &&
        Near(b.position[2], start.position[2]));
}

void TestADiagonalIsNoFasterThanAStraightLine() {
  FlyTuning tuning;
  tuning.speed = 10;
  FlyInput input;
  input.forward = 1;
  input.right = 1;
  const FlyPose next = StepFly(FlyPose{}, input, 1.0f, tuning);
  const float moved = std::sqrt(next.position[0] * next.position[0] + next.position[1] * next.position[1] +
                                next.position[2] * next.position[2]);
  CHECK(Near(moved, 10.0f, 0.01f));
}

void TestTheSpeedScaleMultiplies() {
  FlyTuning tuning;
  tuning.speed = 3;
  FlyInput input;
  input.forward = 1;
  input.speed_scale = 5;
  const FlyPose next = StepFly(FlyPose{}, input, 1.0f, tuning);
  CHECK(Near(next.position[2], -15.0f, 0.01f));   // a level camera looks along -z
}

void TestMouseRightTurnsTheViewToTheRight() {
  const FlyPose start = ReadFlyMatrix(kLive);
  float before[16] = {};
  WriteFlyMatrix(start, before);
  FlyInput input;
  input.turn = 200;   // mouse counts to the right
  const FlyPose next = StepFly(start, input, 0.016f, FlyTuning{});
  float after[16] = {};
  WriteFlyMatrix(next, after);
  CHECK(Dot(Forward(after), Row(before, 0)) > 0.05f);    // the new view leans towards the old right
  CHECK(Near(next.pitch, start.pitch));
  CHECK(Near(next.position[0], start.position[0]) && Near(next.position[1], start.position[1]));
}

void TestMouseUpLooksUpAndStopsShortOfStraightUp() {
  FlyInput input;
  input.look_up = 100;   // mouse counts away from the user
  const FlyPose a = StepFly(FlyPose{}, input, 0.016f, FlyTuning{});
  float m[16] = {};
  WriteFlyMatrix(a, m);
  CHECK(Forward(m).y > 0.05f);
  input.look_up = 1e6f;
  const FlyPose b = StepFly(FlyPose{}, input, 0.016f, FlyTuning{});
  WriteFlyMatrix(b, m);
  CHECK(Forward(m).y > 0.99f && Forward(m).y < 1.0f);
  CHECK(Row(m, 1).y > 0.0f);                       // not flipped over
  input.look_up = -1e6f;
  const FlyPose c = StepFly(FlyPose{}, input, 0.016f, FlyTuning{});
  WriteFlyMatrix(c, m);
  CHECK(Forward(m).y < -0.99f && Row(m, 1).y > 0.0f);
}

void TestTheAxesStaySquareAndRightHanded() {
  FlyPose pose;
  for (int i = 0; i < 40; ++i) {
    pose.yaw = -3.0f + 0.31f * static_cast<float>(i);
    pose.pitch = -1.4f + 0.07f * static_cast<float>(i);
    float m[16] = {};
    WriteFlyMatrix(pose, m);
    const V right = Row(m, 0), up = Row(m, 1), back = Row(m, 2);
    const bool unit = Near(Dot(right, right), 1) && Near(Dot(up, up), 1) && Near(Dot(back, back), 1);
    const bool square = Near(Dot(right, up), 0) && Near(Dot(up, back), 0) && Near(Dot(back, right), 0);
    const V cross = Cross(right, up);
    const bool handed = Near(cross.x, back.x) && Near(cross.y, back.y) && Near(cross.z, back.z);
    const bool level = Near(right.y, 0);            // no roll
    CHECK(unit && square && handed && level);
  }
}

void TestNoInputMeansNoChange() {
  const FlyPose start = ReadFlyMatrix(kLive);
  const FlyPose next = StepFly(start, FlyInput{}, 0.25f, FlyTuning{});
  CHECK(next.position[0] == start.position[0] && next.position[1] == start.position[1] &&
        next.position[2] == start.position[2] && next.yaw == start.yaw && next.pitch == start.pitch);
}

void TestRollTipsTheHorizonAndLeavesTheViewDirectionAlone() {
  FlyPose level;
  level.yaw = 0.7f;
  level.pitch = -0.3f;
  FlyPose rolled = level;
  rolled.roll = 0.5f;
  float a[16] = {}, b[16] = {};
  WriteFlyMatrix(level, a);
  WriteFlyMatrix(rolled, b);
  const V look_a = Forward(a), look_b = Forward(b);
  CHECK(Near(look_a.x, look_b.x) && Near(look_a.y, look_b.y) && Near(look_a.z, look_b.z));
  CHECK(Row(b, 0).y < -0.3f);   // rolling right puts the camera's right side down
  const V right = Row(b, 0), up = Row(b, 1), back = Row(b, 2);
  CHECK(Near(Dot(right, right), 1) && Near(Dot(up, up), 1) && Near(Dot(right, up), 0) && Near(Dot(up, back), 0));
  const V cross = Cross(right, up);
  CHECK(Near(cross.x, back.x) && Near(cross.y, back.y) && Near(cross.z, back.z));
}

void TestARolledViewSurvivesARoundTrip() {
  for (int i = 0; i < 24; ++i) {
    FlyPose pose;
    pose.yaw = -2.9f + 0.25f * static_cast<float>(i);
    pose.pitch = -1.3f + 0.11f * static_cast<float>(i);
    pose.roll = -3.0f + 0.26f * static_cast<float>(i);
    float m[16] = {};
    WriteFlyMatrix(pose, m);
    const FlyPose back = ReadFlyMatrix(m);
    CHECK(Near(back.yaw, pose.yaw, 2e-3f) && Near(back.pitch, pose.pitch, 2e-3f) && Near(back.roll, pose.roll, 2e-3f));
  }
}

void TestTheRollKeysTurnAtTheirRateAndLevelPutsItBack() {
  FlyTuning tuning;
  tuning.roll_rate = 0.5f;
  FlyInput input;
  input.roll = 1;
  const FlyPose right = StepFly(FlyPose{}, input, 2.0f, tuning);
  CHECK(Near(right.roll, 1.0f));
  input.roll = -1;
  const FlyPose left = StepFly(FlyPose{}, input, 0.5f, tuning);
  CHECK(Near(left.roll, -0.25f));
  input.level = true;
  const FlyPose levelled = StepFly(right, input, 0.5f, tuning);
  CHECK(levelled.roll == 0.0f);
  // Rolling on and on stays within one turn.
  input.level = false;
  input.roll = 1;
  FlyPose spun;
  for (int i = 0; i < 100; ++i) spun = StepFly(spun, input, 1.0f, tuning);
  CHECK(spun.roll >= -3.1416f && spun.roll <= 3.1416f);
}

void TestFlyingGoesTheSameWayHoweverTheCameraIsRolled() {
  FlyPose level;
  level.yaw = 0.4f;
  level.pitch = 0.2f;
  FlyPose rolled = level;
  rolled.roll = 1.1f;
  FlyInput input;
  input.forward = 1;
  input.right = 1;
  input.up = 1;
  const FlyPose a = StepFly(level, input, 1.0f, FlyTuning{});
  const FlyPose b = StepFly(rolled, input, 1.0f, FlyTuning{});
  CHECK(Near(a.position[0], b.position[0]) && Near(a.position[1], b.position[1]) && Near(a.position[2], b.position[2]));
  CHECK(Near(b.roll, 1.1f));
}

void TestTheSpeedKeysStepTheSpeed() {
  CHECK(Near(StepFlySpeed(8.0f, 1), 10.0f));     // plus: a quarter faster
  CHECK(Near(StepFlySpeed(10.0f, -1), 8.0f));    // minus: back again
  CHECK(Near(StepFlySpeed(8.0f, 0), 8.0f));
  CHECK(Near(StepFlySpeed(8.0f, 3), 15.625f));
  CHECK(Near(StepFlySpeed(0.11f, -5), 0.1f));    // never below the slowest
  CHECK(Near(StepFlySpeed(390.0f, 4), 400.0f));  // never above the fastest
}

void TestTheWheelZooms() {
  CHECK(Near(StepFlyFov(55.0f, 1), 53.0f));      // a notch away from the user zooms in
  CHECK(Near(StepFlyFov(55.0f, -2), 59.0f));
  CHECK(Near(StepFlyFov(6.0f, 3), 5.0f));        // the longest lens
  CHECK(Near(StepFlyFov(149.0f, -3), 150.0f));   // the widest
  CHECK(Near(StepFlyFov(55.0f, 0), 55.0f));
}

void TestLookingSlowsDownWithTheZoom() {
  // The same hand movement covers the same share of the picture at any zoom.
  CHECK(Near(FlyLookScale(55.0f), 1.0f));
  CHECK(Near(FlyLookScale(27.5f), 0.5f));
  CHECK(Near(FlyLookScale(110.0f), 1.0f));       // a wide lens does not speed it up
}

// As in MGSV Director: the camera flies while the right mouse button is held; otherwise the
// mouse is the editor's while the editor is up (its pointer is the system cursor), and the
// wheel and the speed keys go to the camera only while it is down.
void TestNothingIsReadWhileTheGameIsNotInFront() {
  for (const bool right : {false, true}) {
    for (const bool editor : {false, true}) {
      const FlyRoute route = RouteFlyInput(false, right, editor);
      CHECK(!route.steer && !route.lens);
    }
  }
}

void TestTheRightMouseButtonFliesTheCamera() {
  for (const bool editor : {false, true}) {
    const FlyRoute route = RouteFlyInput(true, true, editor);
    CHECK(route.steer);
    CHECK(route.lens);
  }
}

void TestWithoutItTheEditorHasTheMouseAndTheWheel() {
  const FlyRoute route = RouteFlyInput(true, false, true);
  CHECK(!route.steer);
  CHECK(!route.lens);
}

void TestWithTheEditorDownTheWheelStillZooms() {
  const FlyRoute route = RouteFlyInput(true, false, false);
  CHECK(!route.steer);
  CHECK(route.lens);
}

FlyPose PoseAt(float x, float yaw) {
  FlyPose pose;
  pose.position[0] = x;
  pose.yaw = yaw;
  return pose;
}

// Regression (2026-12-08, the loop test's video check): a scrub placed the camera on the path at
// the old playhead, a `fly to` asked after it waited for the same step, and the step took the move
// first and the placement after it, so the camera went back and the next key was set there.
void TestAMoveAskedAfterAPlacementWins() {
  FlyAsked asked;
  asked.place = true;
  asked.place_pose = PoseAt(0, 0.5f);
  asked.place_fov = 40;
  asked.place_order = 1;
  asked.move = true;
  asked.move_pose = PoseAt(9, 0);
  asked.move_order = 2;
  const FlyTaken taken = TakeAsked(PoseAt(4, 0.1f), asked);
  CHECK(Near(taken.pose.position[0], 9));
  CHECK(Near(taken.pose.yaw, 0.5f));   // a move without angles keeps the placement's
  CHECK(taken.placed && Near(taken.fov, 40));
}

void TestAPlacementAskedAfterAMoveWins() {
  FlyAsked asked;
  asked.move = true;
  asked.move_angles = true;
  asked.move_pose = PoseAt(9, 1.0f);
  asked.move_order = 1;
  asked.place = true;
  asked.place_pose = PoseAt(2, 0.5f);
  asked.place_order = 2;
  const FlyTaken taken = TakeAsked(PoseAt(4, 0.1f), asked);
  CHECK(Near(taken.pose.position[0], 2) && Near(taken.pose.yaw, 0.5f));
  CHECK(taken.placed && taken.fov == 0);
}

void TestAMoveAloneKeepsTheAnglesUnlessItGivesThem() {
  FlyAsked asked;
  asked.move = true;
  asked.move_pose = PoseAt(9, 1.0f);
  FlyTaken taken = TakeAsked(PoseAt(4, 0.1f), asked);
  CHECK(Near(taken.pose.position[0], 9) && Near(taken.pose.yaw, 0.1f) && !taken.placed);
  asked.move_angles = true;
  taken = TakeAsked(PoseAt(4, 0.1f), asked);
  CHECK(Near(taken.pose.yaw, 1.0f));
  taken = TakeAsked(PoseAt(4, 0.1f), FlyAsked());
  CHECK(Near(taken.pose.position[0], 4) && Near(taken.pose.yaw, 0.1f) && !taken.placed);
}

}  // namespace

int main() {
  TestALevelPoseIsTheIdentity();
  TestTheGamesOwnMatrixSurvivesARoundTrip();
  TestWritingLeavesTheFourthColumnAlone();
  TestForwardFliesWhereTheCameraLooks();
  TestRightStrafesAlongTheFirstRowAndUpRisesStraight();
  TestADiagonalIsNoFasterThanAStraightLine();
  TestTheSpeedScaleMultiplies();
  TestMouseRightTurnsTheViewToTheRight();
  TestMouseUpLooksUpAndStopsShortOfStraightUp();
  TestTheAxesStaySquareAndRightHanded();
  TestNoInputMeansNoChange();
  TestRollTipsTheHorizonAndLeavesTheViewDirectionAlone();
  TestARolledViewSurvivesARoundTrip();
  TestTheRollKeysTurnAtTheirRateAndLevelPutsItBack();
  TestFlyingGoesTheSameWayHoweverTheCameraIsRolled();
  TestTheSpeedKeysStepTheSpeed();
  TestTheWheelZooms();
  TestLookingSlowsDownWithTheZoom();
  TestNothingIsReadWhileTheGameIsNotInFront();
  TestTheRightMouseButtonFliesTheCamera();
  TestWithoutItTheEditorHasTheMouseAndTheWheel();
  TestWithTheEditorDownTheWheelStillZooms();
  TestAMoveAskedAfterAPlacementWins();
  TestAPlacementAskedAfterAMoveWins();
  TestAMoveAloneKeepsTheAnglesUnlessItGivesThem();
  return test::Finish("fly_camera_tests");
}
