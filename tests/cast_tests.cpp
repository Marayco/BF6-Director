#include <cmath>
#include <vector>

#include "check.h"
#include "core/cast.h"
#include "core/film.h"

using namespace bf6d;

#define CHECK_NEAR(a, b, eps) CHECK(std::fabs((a) - (b)) <= (eps))

namespace {

constexpr float kAspect = 16.0f / 9.0f;

// The director starts with only its actors in the picture: the person's own soldier and the level's
// other soldiers are out of it.
void TestAtFirstOnlyTheActorsAreDrawn() {
  const Cast cast;
  CHECK(cast.own_hidden);
  CHECK(cast.level_hidden);
  CHECK(!WantDrawn(cast, Role::Own, false));
  CHECK(!WantDrawn(cast, Role::Level, false));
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

bool Near(float a, float b, float within = 0.002f) { return a > b - within && a < b + within; }

// A point straight ahead is in the middle of the picture; one at the top edge of the field of view
// is at the top; one at the side edge, at the side.
void TestAPointShowsWhereTheLensPutsIt() {
  const CameraView view = Ahead();
  float u = -1, v = -1;
  const float middle[3] = {0.0f, 1.2f, -10.0f};
  CHECK(PictureOf(view, kAspect, middle, &u, &v));
  CHECK(Near(u, 0.5f) && Near(v, 0.5f));
  const float top[3] = {0.0f, 1.2f + 10.0f * 0.52056705f, -10.0f};   // tan(27.5 degrees)
  CHECK(PictureOf(view, kAspect, top, &u, &v));
  CHECK(Near(u, 0.5f) && Near(v, 0.0f));
  const float side[3] = {10.0f * 0.52056705f * kAspect, 1.2f, -10.0f};
  CHECK(PictureOf(view, kAspect, side, &u, &v));
  CHECK(Near(u, 1.0f) && Near(v, 0.5f));
  const float behind[3] = {0.0f, 1.2f, 10.0f};
  CHECK(!PictureOf(view, kAspect, behind, &u, &v));
}

// Rolled to the right (its right side down), the picture turns the other way: what is on the
// right shows higher in it, as it does when a person tips their head to the right.
void TestTheRollTurnsThePicture() {
  CameraView view = Ahead();
  view.roll = 0.5f;
  float u = 0, v = 0;
  const float right[3] = {3.0f, 1.2f, -10.0f};
  CHECK(PictureOf(view, kAspect, right, &u, &v));
  CHECK(u > 0.5f && v < 0.5f);
}

// A click below the middle of a level camera's picture is on the ground in front of it; a click
// above the horizon is on nothing.
void TestAClickBelowTheHorizonIsOnTheGround() {
  const CameraView view = Ahead();
  float point[3] = {};
  CHECK(GroundAt(view, kAspect, 0.5f, 0.75f, 0.0f, 500.0f, point));
  // A quarter of the picture down is half of tan(27.5 degrees) below the axis: 1.2 m down over
  // 4.61 m ahead.
  CHECK(Near(point[0], 0.0f, 0.01f) && Near(point[1], 0.0f, 0.001f) && Near(point[2], -4.61f, 0.02f));
  CHECK(!GroundAt(view, kAspect, 0.5f, 0.25f, 0.0f, 500.0f, point));
  // Just below the horizon the ground is kilometres away: beyond `farthest`, it is not taken.
  CHECK(!GroundAt(view, kAspect, 0.5f, 0.5005f, 0.0f, 500.0f, point));
}

// Wherever the camera is and however it is turned, the ground point of a click shows where the
// click was.
void TestTheGroundPointOfAClickShowsWhereTheClickWas() {
  CameraView view;
  view.position[0] = -951.7f;
  view.position[1] = 202.6f;
  view.position[2] = 172.4f;
  view.yaw = 1.5708f;
  view.pitch = -0.3f;
  view.roll = 0.2f;
  view.fov = 40.0f;
  const float clicks[][2] = {{0.5f, 0.6f}, {0.2f, 0.9f}, {0.8f, 0.55f}, {0.05f, 0.95f}};
  for (const auto& click : clicks) {
    float point[3] = {};
    CHECK(GroundAt(view, kAspect, click[0], click[1], 199.0f, 500.0f, point));
    CHECK(Near(point[1], 199.0f, 0.001f));
    float u = 0, v = 0;
    CHECK(PictureOf(view, kAspect, point, &u, &v));
    CHECK(Near(u, click[0]) && Near(v, click[1]));
  }
}

// A click on a soldier's figure takes him; of two the click is on, the nearer; a click beside
// them, none.
void TestAClickTakesTheSoldierItIsOn() {
  const CameraView view = Ahead();
  const std::vector<Candidate> soldiers = {Soldier(1, 0.0f, 0.0f, -20.0f), Soldier(2, 0.1f, 0.0f, -8.0f),
                                           Soldier(3, 4.0f, 0.0f, -10.0f)};
  float u = 0, v = 0;
  const float chest[3] = {0.1f, 1.2f, -8.0f};
  CHECK(PictureOf(view, kAspect, chest, &u, &v));
  CHECK(SoldierAt(view, kAspect, u, v, soldiers, 0.01f) == 2);
  const float third[3] = {4.0f, 0.3f, -10.0f};   // at his shins
  CHECK(PictureOf(view, kAspect, third, &u, &v));
  CHECK(SoldierAt(view, kAspect, u, v, soldiers, 0.01f) == 3);
  const float beside[3] = {2.0f, 1.0f, -10.0f};   // between the two, two metres from either
  CHECK(PictureOf(view, kAspect, beside, &u, &v));
  CHECK(SoldierAt(view, kAspect, u, v, soldiers, 0.01f) == 0);
  const float above[3] = {4.0f, 2.4f, -10.0f};    // a little over his head: within a generous reach
  CHECK(PictureOf(view, kAspect, above, &u, &v));
  CHECK(SoldierAt(view, kAspect, u, v, soldiers, 0.01f) == 0);
  CHECK(SoldierAt(view, kAspect, u, v, soldiers, 0.06f) == 3);
  CHECK(SoldierAt(view, kAspect, 0.5f, 0.5f, {Soldier(1, 0.0f, 0.0f, 10.0f)}, 0.05f) == 0);   // behind
}

// A cue that warps its soldier away from his mark is left out of the Perform list. Measured live
// on 2026-12-07 (23 cues of the Prologue, one soldier, 7 s each): the patrol idle went to its post
// 14 m off, the sitting station's warp clip 38 m, and the six states named only "Player" sent him
// to the map's origin and on to the person's soldier, over and over. Every other cue (explosion
// flinches, the truck, forklift and giving-orders vignettes) kept him within a centimetre.
void TestACueThatWarpsItsSoldierIsNotOffered() {
  CHECK(CueStaysInPlace("AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_01"));
  CHECK(CueStaysInPlace("AS_Stand_Civilain_Vignette_M01_TruckDiscussion_A"));
  CHECK(CueStaysInPlace("AS_Stand_Civilian_Vignette_M01_Forklift_Loop_B"));
  CHECK(CueStaysInPlace("AS_Stand_Civilian_Giving_Orders_ExtState_Loop"));
  CHECK(!CueStaysInPlace("AS_Idle_Stand_Patrol_All_Various_SF"));
  CHECK(!CueStaysInPlace("MM.ActionStationIdleSitting.WarpClip"));
  CHECK(!CueStaysInPlace("Player"));
  CHECK(!CueStaysInPlace("player"));
  CHECK(!CueStaysInPlace(""));
}
// An actor's facing is his motion machine's stored rotation, a turn about the vertical axis
// (measured live 2026-12-07: a soldier the client showed at heading 11.3 degrees had the rotation
// (0, 0.9952, 0, -0.0975); written as (0, 0.6348, 0, -0.7727) he turned to 101.1 and stayed).
void TestAHeadingIsTheRotationTheGameKeeps() {
  constexpr float kDegree = 3.14159265f / 180.0f;
  float q[4];
  HeadingRotation(11.3f * kDegree, q);
  const float sign = q[3] < 0 ? 1.0f : -1.0f;   // q and -q are the same turn
  CHECK_NEAR(q[0], 0.0f, 1e-6f);
  CHECK_NEAR(q[1] * sign, 0.9952f, 2e-3f);   // the heading was read to 0.1 degree
  CHECK_NEAR(q[2], 0.0f, 1e-6f);
  CHECK_NEAR(q[3] * sign, -0.0975f, 2e-3f);
  const float turned[4] = {0.0f, 0.6348f, 0.0f, -0.7727f};
  CHECK_NEAR(HeadingOfRotation(turned), 101.1f * kDegree, 2e-3f);
  const float negated[4] = {0.0f, -0.6348f, 0.0f, 0.7727f};
  CHECK_NEAR(HeadingOfRotation(negated), 101.1f * kDegree, 2e-3f);
  for (float h : {-3.0f, -1.0f, 0.0f, 0.5f, 2.0f, 3.1f}) {
    HeadingRotation(h, q);
    CHECK_NEAR(HeadingApart(HeadingOfRotation(q), h), 0.0f, 1e-5f);
  }
}

// Facing a point: a soldier's forward is (-sin h, 0, -cos h).
void TestAnActorCanBeTurnedTowardAPoint() {
  const float at[3] = {10.0f, 200.0f, 10.0f};
  const float ahead[3] = {10.0f, 205.0f, 0.0f};   // straight down -z: heading 0, whatever the height
  CHECK_NEAR(FacingToward(at, ahead), 0.0f, 1e-6f);
  const float left[3] = {0.0f, 200.0f, 10.0f};    // down -x: forward (-1, 0, 0), heading +pi/2
  CHECK_NEAR(FacingToward(at, left), 3.14159265f / 2, 1e-6f);
}

// The keeper turns an actor back only when he has strayed from his facing, whichever way round.
void TestHeadingsAreComparedTheShortWayRound() {
  CHECK_NEAR(HeadingApart(3.1f, -3.1f), 2 * 3.14159265f - 6.2f, 1e-5f);
  CHECK_NEAR(HeadingApart(-3.1f, 3.1f), 2 * 3.14159265f - 6.2f, 1e-5f);
  CHECK_NEAR(HeadingApart(0.25f, 0.0f), 0.25f, 1e-6f);
  CHECK_NEAR(HeadingApart(0.0f, 0.25f), 0.25f, 1e-6f);
  CHECK_NEAR(HeadingApart(10.0f, 10.0f - 4 * 3.14159265f), 0.0f, 1e-4f);
}

// The level can hold a soldier in a looping state of its own (a post it snaps him back to, a turn
// it undoes). The keeper sees the tug-of-war and releases him once.
void TestTheKeeperReleasesASoldierTheLevelKeepsTakingBack() {
  Tug tug;
  CHECK(!ShouldRelease(tug, 10.0));
  tug.put_backs = {1.0, 2.5};
  CHECK(!ShouldRelease(tug, 3.0));                // twice is not yet a fight
  tug.put_backs = {1.0, 2.5, 3.9};
  CHECK(ShouldRelease(tug, 4.0));                 // three times within 8 s is
  CHECK(!ShouldRelease(tug, 9.5));                // the first of them is too old by then
  tug.put_backs = {};
  tug.failed_turns = 1;
  CHECK(!ShouldRelease(tug, 4.0));
  tug.failed_turns = 2;
  CHECK(ShouldRelease(tug, 4.0));                 // his turn undone twice in a row
  tug.released_at = 0.0;
  CHECK(!ShouldRelease(tug, 15.0));               // not again within 20 s of the last release
  CHECK(ShouldRelease(tug, 21.0));
}

void TestTheReleaseIsAFlinchWhereHeStands() {
  const std::vector<std::string> cues = {"AISE_M01_0310_Squad_Run_to_GearUp_Crate_Idle_Dash",
                                         "AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Back_01",
                                         "AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_01",
                                         "AS_Stand_Civilian_Vignette_M01_Forklift_Loop_A"};
  const std::vector<size_t> order = ReleaseCues(cues);
  CHECK(order.size() == 4);
  if (order.size() != 4) return;
  CHECK(order[0] == 2 && order[1] == 1);          // a flinch from the front first, then other flinches
  CHECK(ReleaseCues({}).empty());
}

// A new actor's soldier is made by one of the level's own spawners (plugin/stage.h Spawn).
void TestANewSoldierComesFromAnOrdinarySpawnerThatIsReady() {
  std::vector<SpawnerChoice> spawners = {
      {0x10, 7, true},    // a squad mate's: the only one of its kind
      {0x20, 3, false},   // an ordinary soldier's, busy
      {0x30, 3, true},
      {0x40, 3, true},
  };
  CHECK(DefaultSpawner(spawners, 0) == 0x30);      // of the kind most of the level's are, the first that is ready
  CHECK(DefaultSpawner(spawners, 0x40) == 0x40);   // the one used before, while it is ready
  CHECK(DefaultSpawner(spawners, 0x20) == 0x30);   // not while it is busy
  CHECK(DefaultSpawner(spawners, 0x99) == 0x30);   // nor one that is gone
  spawners[2].ready = spawners[3].ready = false;
  CHECK(DefaultSpawner(spawners, 0) == 0x10);      // one of another kind rather than none
  spawners[0].ready = false;
  CHECK(DefaultSpawner(spawners, 0) == 0);
  CHECK(DefaultSpawner({}, 0) == 0);
}

// The level has no ground to ask: the nearest soldier's feet say how high it is.
void TestANewActorGoesOnTheGroundInFrontOfTheCamera() {
  CameraView view;
  view.position[0] = 0, view.position[1] = 2, view.position[2] = 0;   // looking level along -z
  const std::vector<Candidate> soldiers = {{1, {5, 0.5f, -4}}, {2, {100, 9, 0}}};
  float place[3] = {0, 0, 0};
  CHECK(NewActorPlace(view, soldiers, place));
  CHECK_NEAR(place[0], 0, 0.001f);
  CHECK_NEAR(place[1], 0.5f, 0.001f);   // the feet of the soldier nearest the spot
  CHECK_NEAR(place[2], -4, 0.001f);     // 4 m ahead
  // The camera turned a quarter to the left: ahead is along -x.
  view.yaw = 1.5707963f;
  CHECK(NewActorPlace(view, soldiers, place));
  CHECK_NEAR(place[0], -4, 0.001f);
  CHECK_NEAR(place[2], 0, 0.001f);
  CHECK(!NewActorPlace(view, {}, place));   // no soldier, no ground
}

void TestANewActorGoesWhereTheCameraLooksDownAt() {
  CameraView view;
  view.position[0] = 0, view.position[1] = 10.5f, view.position[2] = 0;
  view.pitch = -0.7853982f;   // 45 degrees down: the middle of the picture meets the ground 10 m ahead
  const std::vector<Candidate> soldiers = {{1, {1, 0.5f, -9}}};
  float place[3] = {0, 0, 0};
  CHECK(NewActorPlace(view, soldiers, place));
  CHECK_NEAR(place[0], 0, 0.01f);
  CHECK_NEAR(place[1], 0.5f, 0.001f);
  CHECK_NEAR(place[2], -10, 0.01f);
  // Looking at ground too far away to place anyone on: 4 m ahead instead.
  view.pitch = -0.1f;   // meets it about 100 m ahead
  CHECK(NewActorPlace(view, soldiers, place));
  CHECK_NEAR(place[2], -4, 0.001f);
  CHECK_NEAR(place[1], 0.5f, 0.001f);
}
}  // namespace

int main() {
  TestAHeadingIsTheRotationTheGameKeeps();
  TestAnActorCanBeTurnedTowardAPoint();
  TestHeadingsAreComparedTheShortWayRound();
  TestTheKeeperReleasesASoldierTheLevelKeepsTakingBack();
  TestTheReleaseIsAFlinchWhereHeStands();
  TestANewSoldierComesFromAnOrdinarySpawnerThatIsReady();
  TestANewActorGoesOnTheGroundInFrontOfTheCamera();
  TestANewActorGoesWhereTheCameraLooksDownAt();
  TestACueThatWarpsItsSoldierIsNotOffered();
  TestAPointShowsWhereTheLensPutsIt();
  TestTheRollTurnsThePicture();
  TestAClickBelowTheHorizonIsOnTheGround();
  TestTheGroundPointOfAClickShowsWhereTheClickWas();
  TestAClickTakesTheSoldierItIsOn();
  TestAtFirstOnlyTheActorsAreDrawn();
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
