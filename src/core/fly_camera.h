#pragma once

// A fly camera: where it is, which way it looks, and how a step of input moves it.
//
// The matrix is the engine's: four rows of four floats, the rows being right, up and back,
// then the position. The camera looks along the NEGATIVE of the third row; the axes are
// right-handed with Y up (right x up = back). The fourth float of each row is the engine's
// own and is never written.
//
// The pose is a heading, a pitch and a roll about the view. Flying is level whatever the
// roll: sideways keys move along the level right axis and the up keys straight up.

namespace bf6d {

struct FlyPose {
  float position[3] = {0, 0, 0};
  float yaw = 0;     // radians; 0 looks along -z, turning right makes it smaller
  float pitch = 0;   // radians; positive looks up
  float roll = 0;    // radians; positive tips the camera to the right (its right side down)
};

struct FlyInput {
  float forward = 0;       // -1..1
  float right = 0;         // -1..1
  float up = 0;            // -1..1, straight up whatever the camera looks at
  float turn = 0;          // mouse counts to the right since the last step
  float look_up = 0;       // mouse counts away from the user since the last step
  float speed_scale = 1;   // held modifier: faster or slower
  float roll = 0;          // -1..1: rolling to the left or to the right
  bool level = false;      // put the roll back to none
};

struct FlyTuning {
  float speed = 6.0f;                // metres a second
  float radians_per_count = 0.0022f;
  float pitch_limit = 1.553f;        // 89 degrees
  float roll_rate = 0.7853981634f;   // radians a second: 45 degrees
};

FlyPose ReadFlyMatrix(const float matrix[16]);
void WriteFlyMatrix(const FlyPose& pose, float matrix[16]);
FlyPose StepFly(const FlyPose& pose, const FlyInput& input, float seconds, const FlyTuning& tuning);

// The flight speed after `steps` presses of the faster key (negative: of the slower key).
float StepFlySpeed(float metres_per_second, int steps);
// The field of view, in degrees, after the wheel turned `notches` away from the user
// (negative: towards the user). Away zooms in.
float StepFlyFov(float degrees, float notches);
// How much slower the mouse turns the view at this field of view than at the usual one.
float FlyLookScale(float degrees);

// Who a step's mouse and keys are for, as in MGSV Director: the camera flies while the right
// mouse button is held; otherwise, while the editor is up, the mouse and the wheel are its
// own (its pointer is the system cursor).
struct FlyRoute {
  bool steer = false;   // the keys and the mouse fly the camera, and the cursor is held still
  bool lens = false;    // the wheel zooms and plus and minus change the speed
};
FlyRoute RouteFlyInput(bool in_front, bool right_held, bool editor);

// What was asked of the camera since its last step: a move by command (a place, and the angles
// too when it gave them) and a placement by the film (a whole pose and a field of view, 0 for
// none). Each carries the order it was asked in.
struct FlyAsked {
  bool move = false;
  bool move_angles = false;
  FlyPose move_pose;
  unsigned long long move_order = 0;
  bool place = false;
  FlyPose place_pose;
  float place_fov = 0;
  unsigned long long place_order = 0;
};
struct FlyTaken {
  FlyPose pose;
  bool placed = false;   // a placement was among them: the step is the film's
  float fov = 0;         // the placement's field of view (0: none)
};
// The pose after a step takes what was asked, in the order it was asked: the later word wins
// (2026-12-08: a scrub's placement, asked first, undid a `fly to` asked after it).
FlyTaken TakeAsked(const FlyPose& pose, const FlyAsked& asked);

}  // namespace bf6d
