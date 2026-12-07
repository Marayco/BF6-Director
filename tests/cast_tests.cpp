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

// The line of sight through a point of the picture leads back to that point, however the camera
// is turned and rolled: what the game's ray cast is given to find the ground under the pointer.
void TestALineOfSightGoesThroughThePointClicked() {
  CameraView view;
  view.position[0] = -951.7f, view.position[1] = 202.6f, view.position[2] = 172.4f;
  view.yaw = 2.1f, view.pitch = -0.4f, view.roll = 0.6f, view.fov = 69.0f;
  const float clicks[][2] = {{0.5f, 0.5f}, {0.1f, 0.9f}, {0.85f, 0.2f}};
  for (const auto& click : clicks) {
    float origin[3] = {}, direction[3] = {};
    RayThrough(view, kAspect, click[0], click[1], origin, direction);
    CHECK_NEAR(origin[0], view.position[0], 0.0001f);
    CHECK_NEAR(origin[1], view.position[1], 0.0001f);
    CHECK_NEAR(origin[2], view.position[2], 0.0001f);
    CHECK_NEAR(direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2], 1.0f, 0.0001f);
    const float point[3] = {origin[0] + direction[0] * 7, origin[1] + direction[1] * 7, origin[2] + direction[2] * 7};
    float u = 0, v = 0;
    CHECK(PictureOf(view, kAspect, point, &u, &v));
    CHECK(Near(u, click[0]) && Near(v, click[1]));
  }
}

// The ring under an actor lies on the ground: seen from above at a slant it is wider than tall,
// and with the camera rolled a quarter turn it is taller than wide by as much. (It was drawn as
// an upright oval whatever the roll.)
void TestTheRingLiesOnTheGroundWhateverTheRoll() {
  CameraView view;
  view.position[0] = 0, view.position[1] = 3, view.position[2] = 0;
  view.pitch = -0.5404195f;   // looks at the ground 5 m ahead
  const float centre[3] = {0, 0, -5};
  const auto extent = [&](float roll, float* wide, float* tall) {
    view.roll = roll;
    float uv[2 * 24];
    if (!RingInPicture(view, kAspect, centre, 0.45f, 24, uv)) return false;
    float least_u = 9, most_u = -9, least_v = 9, most_v = -9;
    for (int i = 0; i < 24; ++i) {
      least_u = std::min(least_u, uv[2 * i]), most_u = std::max(most_u, uv[2 * i]);
      least_v = std::min(least_v, uv[2 * i + 1]), most_v = std::max(most_v, uv[2 * i + 1]);
    }
    *wide = (most_u - least_u) * kAspect;   // in picture heights, as *tall is
    *tall = most_v - least_v;
    return true;
  };
  float wide = 0, tall = 0, rolled_wide = 0, rolled_tall = 0;
  CHECK(extent(0.0f, &wide, &tall));
  CHECK(wide > tall * 1.5f);
  CHECK(extent(1.5707963f, &rolled_wide, &rolled_tall));
  CHECK_NEAR(rolled_wide, tall, 0.003f);
  CHECK_NEAR(rolled_tall, wide, 0.003f);
  const float behind[3] = {0, 0, 5};
  float uv[2 * 24];
  CHECK(!RingInPicture(view, kAspect, behind, 0.45f, 24, uv));
}

// The figure shown where a new actor will stand: its feet on the spot, its head above them, and
// with the camera upside down, below them in the picture.
void TestAFigureStandsOnItsSpot() {
  CameraView view = Ahead();
  const float feet[3] = {1.0f, 0.0f, -6.0f};
  Figure figure;
  CHECK(FigureInPicture(view, kAspect, feet, &figure));
  CHECK(figure.body.size() >= 12 && figure.body.size() % 2 == 0);
  float u = 0, v = 0;
  CHECK(PictureOf(view, kAspect, feet, &u, &v));
  float lowest = -9, left = 9, right = -9;
  for (size_t i = 0; i < figure.body.size(); i += 2) {
    lowest = std::max(lowest, figure.body[i + 1]);
    left = std::min(left, figure.body[i]), right = std::max(right, figure.body[i]);
  }
  CHECK_NEAR(lowest, v, 0.002f);                  // he stands on the spot
  CHECK(left < u && right > u);                   // astride it
  CHECK(figure.head[1] < lowest - 0.1f);          // his head above his feet
  CHECK(figure.head_radius > 0.005f && figure.head_radius < 0.05f);
  const float top[3] = {1.0f, 1.8f, -6.0f};
  float tu = 0, tv = 0;
  CHECK(PictureOf(view, kAspect, top, &tu, &tv));
  CHECK_NEAR(figure.head[1] - figure.head_radius, tv, 0.004f);   // 1.8 m tall
  view.roll = 3.14159265f;
  CHECK(FigureInPicture(view, kAspect, feet, &figure));
  float highest = 9;
  for (size_t i = 0; i < figure.body.size(); i += 2) highest = std::min(highest, figure.body[i + 1]);
  CHECK(figure.head[1] > highest + 0.1f);         // upside down with the camera
  const float behind[3] = {0, 0, 6};
  CHECK(!FigureInPicture(view, kAspect, behind, &figure));
}

// A kind of soldier is named after the kit its spawner gives him.
void TestAKindOfSoldierIsNamedAfterItsKit() {
  CHECK(KitLabel("Game/GlacierSP/Kits/Enemies/Assault/PDAISC_Enemy_Assault_SP_Build_Random") == "Enemy Assault");
  CHECK(KitLabel("Test/TestData/SP/Kits/PDAISC_Squad_Support_Testrange") == "Squad Support");
  CHECK(KitLabel("PDAISC_Squad_Recon_Testrange") == "Squad Recon");
  CHECK(KitLabel("Kits/Civilian_Worker") == "Civilian Worker");
  CHECK(KitLabel("") == "Soldier");
  CHECK(KitLabel("Kits/PDAISC_SP") == "Soldier");
}

// A soldier of a chosen kind comes from a spawner of that kind that can take a request.
void TestASoldierOfAChosenKindComesFromASpawnerOfIt() {
  std::vector<SpawnerChoice> spawners = {
      {0x10, 7, true},
      {0x20, 3, false},
      {0x30, 3, true},
      {0x40, 3, true},
  };
  CHECK(SpawnerOfKind(spawners, 3, 0) == 0x30);
  CHECK(SpawnerOfKind(spawners, 3, 0x40) == 0x40);   // the one used before, when it is of the kind
  CHECK(SpawnerOfKind(spawners, 7, 0x40) == 0x10);   // not when it is of another
  CHECK(SpawnerOfKind(spawners, 9, 0) == 0);         // a kind the level has none of
  spawners[0].ready = false;
  CHECK(SpawnerOfKind(spawners, 7, 0) == 0);         // none of the kind ready
}
}  // namespace

int main() {
  TestALineOfSightGoesThroughThePointClicked();
  TestTheRingLiesOnTheGroundWhateverTheRoll();
  TestAFigureStandsOnItsSpot();
  TestAKindOfSoldierIsNamedAfterItsKit();
  TestASoldierOfAChosenKindComesFromASpawnerOfIt();
  TestAHeadingIsTheRotationTheGameKeeps();
  TestAnActorCanBeTurnedTowardAPoint();
  TestHeadingsAreComparedTheShortWayRound();
  TestTheKeeperReleasesASoldierTheLevelKeepsTakingBack();
  TestTheReleaseIsAFlinchWhereHeStands();
  TestANewSoldierComesFromAnOrdinarySpawnerThatIsReady();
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
