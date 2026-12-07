#include <vector>

#include "check.h"
#include "core/cast.h"
#include "core/film.h"

using namespace bf6d;

namespace {

constexpr float kAspect = 16.0f / 9.0f;

// The director starts with the person's own soldier out of the picture; the level's soldiers
// and the director's actors are in it.
void TestAtFirstOnlyThePersonsOwnSoldierIsHidden() {
  const Cast cast;
  CHECK(cast.own_hidden);
  CHECK(!cast.level_hidden);
  CHECK(!WantDrawn(cast, Role::Own, false));
  CHECK(WantDrawn(cast, Role::Level, false));
  CHECK(WantDrawn(cast, Role::Actor, false));
}

// "Level soldiers" off: of the soldiers, only the director's actors are drawn.
void TestWithTheLevelsSoldiersHiddenOnlyActorsAreDrawn() {
  Cast cast;
  cast.level_hidden = true;
  cast.own_hidden = false;
  CHECK(WantDrawn(cast, Role::Actor, false));
  CHECK(!WantDrawn(cast, Role::Level, false));
  CHECK(WantDrawn(cast, Role::Own, false));   // the person's own follows its own switch
}

// An actor hidden on its row (its eye) is not drawn, whatever the switches say.
void TestAnActorHiddenOnItsRowIsNotDrawn() {
  Cast cast;
  CHECK(!WantDrawn(cast, Role::Actor, true));
  cast.level_hidden = true;
  CHECK(!WantDrawn(cast, Role::Actor, true));
}

void TestThePersonsOwnSoldierFollowsItsSwitchOnly() {
  Cast cast;
  cast.level_hidden = true;
  cast.own_hidden = false;
  CHECK(WantDrawn(cast, Role::Own, false));
  cast.own_hidden = true;
  CHECK(!WantDrawn(cast, Role::Own, false));
  cast.level_hidden = false;
  CHECK(!WantDrawn(cast, Role::Own, false));
}

// The director draws again only a soldier it hid itself: one the game keeps out of the picture
// for its own reasons (a soldier waiting for its scene) stays as the game has it.
void TestOnlyASoldierTheDirectorHidIsDrawnAgain() {
  CHECK(CastFor(true, true, false) == CastWrite::None);
  CHECK(CastFor(true, false, true) == CastWrite::Draw);
  CHECK(CastFor(true, false, false) == CastWrite::None);   // the game's own
  CHECK(CastFor(false, true, false) == CastWrite::Hide);
  CHECK(CastFor(false, false, true) == CastWrite::None);
  CHECK(CastFor(false, false, false) == CastWrite::None);
}

Candidate Soldier(uint64_t id, float x, float y, float z) {
  Candidate soldier;
  soldier.id = id;
  soldier.position[0] = x;
  soldier.position[1] = y;
  soldier.position[2] = z;
  return soldier;
}

// A camera at the origin, 1.2 m above the soldiers' feet, looking along -z (yaw 0).
CameraView Ahead() {
  CameraView view;
  view.position[1] = 1.2f;
  return view;
}

// + takes the soldier nearest the middle of the picture.
void TestPlusTakesTheSoldierInTheMiddleOfThePicture() {
  const std::vector<Candidate> soldiers = {Soldier(1, 3.0f, 0.0f, -10.0f), Soldier(2, 0.2f, 0.0f, -10.0f),
                                           Soldier(3, -2.0f, 0.0f, -6.0f)};
  CHECK(SoldierInTheMiddle(Ahead(), kAspect, soldiers) == 2);
}

// A soldier behind the camera, or beside the picture, is not in it.
void TestASoldierOutOfThePictureIsNotTaken() {
  CHECK(SoldierInTheMiddle(Ahead(), kAspect, {Soldier(1, 0.0f, 0.0f, 10.0f)}) == 0);
  // 63 degrees to the right: outside the picture's 42 degrees on either side at 16:9.
  CHECK(SoldierInTheMiddle(Ahead(), kAspect, {Soldier(1, 20.0f, 0.0f, -10.0f)}) == 0);
  // 40 degrees to the right: inside it.
  CHECK(SoldierInTheMiddle(Ahead(), kAspect, {Soldier(1, 8.4f, 0.0f, -10.0f)}) == 1);
  // 40 degrees below the middle is out of the picture: a field of view of 55 degrees reaches
  // 27.5 up and down.
  CHECK(SoldierInTheMiddle(Ahead(), kAspect, {Soldier(1, 0.0f, -8.4f, -10.0f)}) == 0);
  CHECK(SoldierInTheMiddle(Ahead(), kAspect, {}) == 0);
}

// Of two soldiers within a degree of each other from the middle, the nearer one.
void TestOfTwoInTheMiddleTheNearerIsTaken() {
  const std::vector<Candidate> soldiers = {Soldier(1, 0.05f, 0.0f, -20.0f), Soldier(2, 0.05f, 0.0f, -10.0f)};
  CHECK(SoldierInTheMiddle(Ahead(), kAspect, soldiers) == 2);
  // More than a degree apart, the one nearer the middle wins even when it is farther away.
  const std::vector<Candidate> apart = {Soldier(1, 0.0f, 0.0f, -30.0f), Soldier(2, 0.5f, 0.0f, -5.0f)};
  CHECK(SoldierInTheMiddle(Ahead(), kAspect, apart) == 1);
}

// The camera's heading and pitch say where the middle is.
void TestTheMiddleFollowsTheCamera() {
  CameraView left = Ahead();
  left.yaw = 1.57079633f;   // a quarter turn to the left: looking along -x
  const std::vector<Candidate> soldiers = {Soldier(1, 0.0f, 0.0f, -10.0f), Soldier(2, -10.0f, 0.0f, 0.3f)};
  CHECK(SoldierInTheMiddle(left, kAspect, soldiers) == 2);
  CameraView down = Ahead();
  down.position[1] = 11.2f;
  down.pitch = -0.7853982f;   // looking 45 degrees down
  const std::vector<Candidate> below = {Soldier(1, 0.0f, 0.0f, -30.0f), Soldier(2, 0.0f, 0.0f, -10.0f)};
  CHECK(SoldierInTheMiddle(down, kAspect, below) == 2);
}

}  // namespace

int main() {
  TestAtFirstOnlyThePersonsOwnSoldierIsHidden();
  TestWithTheLevelsSoldiersHiddenOnlyActorsAreDrawn();
  TestAnActorHiddenOnItsRowIsNotDrawn();
  TestThePersonsOwnSoldierFollowsItsSwitchOnly();
  TestOnlyASoldierTheDirectorHidIsDrawnAgain();
  TestPlusTakesTheSoldierInTheMiddleOfThePicture();
  TestASoldierOutOfThePictureIsNotTaken();
  TestOfTwoInTheMiddleTheNearerIsTaken();
  TestTheMiddleFollowsTheCamera();
  return test::Finish("cast_tests");
}
