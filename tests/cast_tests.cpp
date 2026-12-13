#include "core/seek_settle.h"
#include <algorithm>
#include <cmath>
#include <map>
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

bool Holds(const std::vector<uint64_t>& list, uint64_t one) { return std::find(list.begin(), list.end(), one) != list.end(); }

// Regression (2026-12-09, open item of 2026-12-08: "actors::ShowAllBut can lose a hidden soldier to a look
// cut short"): drawing everyone again walked the game's lists once, and a soldier the walk did not reach
// (the game changed a list under it) was forgotten without being drawn. Since only a soldier the director
// hid is drawn again (CastFor), he stayed out of the picture for good, after the plugin left too.
void TestASoldierALookCutShortDidNotReachStaysTheDirectorsToDraw() {
  // Soldiers 1, 2 and 3 are hidden; a look cut short reached only 1.
  ShowingAgain cut = ShowAgain({1, 2, 3}, {1}, false, {});
  CHECK(cut.draw.size() == 1 && Holds(cut.draw, 1));
  CHECK(cut.kept.size() == 2 && Holds(cut.kept, 2) && Holds(cut.kept, 3));
  // A whole look that did not find them: they left the level.
  ShowingAgain whole = ShowAgain({1, 2, 3}, {1}, true, {});
  CHECK(whole.draw.size() == 1 && Holds(whole.draw, 1));
  CHECK(whole.kept.empty());
  // Those that stay hidden stay the director's, and are not drawn.
  ShowingAgain stay = ShowAgain({1, 2, 3}, {1, 2, 3, 4}, true, {2, 4});
  CHECK(stay.draw.size() == 2 && Holds(stay.draw, 1) && Holds(stay.draw, 3));
  CHECK(stay.kept.size() == 1 && Holds(stay.kept, 2));   // 4 was never the director's
  // One to stay hidden whom a cut look missed is still the director's; a whole look forgets him.
  CHECK(Holds(ShowAgain({2}, {}, false, {2}).kept, 2));
  CHECK(ShowAgain({2}, {}, true, {2}).kept.empty());
  // The same for one soldier drawn or hidden by himself (actors::SetVisible).
  CHECK(!ForgetHidden(false, false));   // not found by a look cut short: kept
  CHECK(ForgetHidden(false, true));     // a whole look did not find him: he left the level
  CHECK(!ForgetHidden(true, false));
  CHECK(!ForgetHidden(true, true));
}

// Regression (2026-12-09, found in the actor stability audit): the calm stage and Clear level kept
// the soldiers one look at the game's lists found to be actors'. A wave spawning is when a look is cut
// short, and an actor the look missed was taken away with the level's soldiers. The soldiers kept are
// those the film's actors were given, those still carried over a swap and the one the catalog shows,
// whatever a look finds.
void TestAClearKeepsEveryActorsSoldierWhateverALookFound() {
  // Actors' soldiers 10 and 11; 12 still carried over a swap; the catalog shows 13. A look cut short
  // found only 11 of them, and 11 twice.
  const std::vector<uint64_t> keep = KeptFromAClear({10, 11}, {12}, 13, {11, 11});
  CHECK(keep.size() == 4 && Holds(keep, 10) && Holds(keep, 11) && Holds(keep, 12) && Holds(keep, 13));
  CHECK(KeptFromAClear({}, {}, 0, {}).empty());   // no catalog open: no soldier 0
  CHECK(KeptFromAClear({}, {}, 0, {5}).size() == 1);   // an actor only a look knows of is kept too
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
  float uv[4];
  const float left[3] = {-100,1.2f,-10}, right[3] = {100,1.2f,-10};
  CHECK(PictureSegment(view,kAspect,left,right,uv));
  CHECK(Near(uv[0],0) && Near(uv[2],1));
  CHECK(PictureSegment(view,kAspect,behind,side,uv));
  CHECK(Near(uv[2],1));
  CHECK(!PictureSegment(view,kAspect,behind,behind,uv));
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
  CHECK(!ShouldRelease(tug, 10.0, false));
  tug.put_backs = {1.0, 2.5};
  CHECK(!ShouldRelease(tug, 3.0, false));         // twice is not yet a fight
  tug.put_backs = {1.0, 2.5, 3.9};
  CHECK(ShouldRelease(tug, 4.0, false));          // three times within 8 s is
  CHECK(!ShouldRelease(tug, 9.5, false));         // the first of them is too old by then
  tug.put_backs = {};
  tug.failed_turns = 1;
  CHECK(!ShouldRelease(tug, 4.0, false));
  tug.failed_turns = 2;
  CHECK(ShouldRelease(tug, 4.0, false));          // his turn undone twice in a row
  tug.released_at = 0.0;
  CHECK(!ShouldRelease(tug, 15.0, false));        // not again within 20 s of the last release
  CHECK(ShouldRelease(tug, 21.0, false));
}

// Nothing of the level's holds a soldier of the director's own once its state is stopped: pushed
// off his mark (by another soldier, say) he is put back, and no flinch is played on him for it.
void TestASoldierOfTheDirectorsOwnIsNeverReleased() {
  Tug tug;
  tug.put_backs = {1.0, 2.5, 3.9};
  tug.failed_turns = 2;
  CHECK(ShouldRelease(tug, 4.0, false));
  CHECK(!ShouldRelease(tug, 4.0, true));
}

// Regression, 2026-12-09 (pid 24152): Actor 1, a soldier of the director's own, was held 88 m off
// his mark by the game from 14:40, and the keeper settled him every 2.2 s for 3.5 hours (707
// settles, two teleports each), not one of which held. Three settles in a row that leave him off:
// one release is tried, then he is settled again less and less often; a settle that holds, or a
// mark moved, starts it over.
void TestAPinnedSoldierIsNotSettledForever() {
  Pin pin;
  CHECK(NextForPinned(pin, 0.0) == PinStep::Settle);
  NoteSettle(&pin, false, 0.0);
  NoteSettle(&pin, false, 2.2);
  CHECK(!PinnedNow(pin));
  CHECK(NextForPinned(pin, 4.4) == PinStep::Settle);    // twice is not yet a pin
  NoteSettle(&pin, false, 4.4);
  CHECK(PinnedNow(pin));
  CHECK(NextForPinned(pin, 6.6) == PinStep::Release);   // three in a row: one release
  NoteRelease(&pin);
  CHECK(NextForPinned(pin, 6.7) == PinStep::Settle);    // then a settle, to see if it helped
  NoteSettle(&pin, false, 8.8);
  CHECK(NextForPinned(pin, 9.0) == PinStep::Wait);      // it did not: left be
  CHECK(NextForPinned(pin, 8.8 + kPinRest - 0.1) == PinStep::Wait);
  CHECK(NextForPinned(pin, 8.8 + kPinRest) == PinStep::Settle);
  NoteSettle(&pin, false, 8.8 + kPinRest);
  CHECK(NextForPinned(pin, 8.8 + 2.5 * kPinRest) == PinStep::Wait);   // longer each time
  CHECK(NextForPinned(pin, 8.8 + 3.0 * kPinRest) == PinStep::Settle);
  NoteSettle(&pin, true, 200.0);                         // he held: over
  CHECK(!PinnedNow(pin));
  CHECK(NextForPinned(pin, 200.1) == PinStep::Settle);
  NoteSettle(&pin, false, 201.0);
  NoteSettle(&pin, false, 203.0);
  NoteSettle(&pin, false, 205.0);
  CHECK(NextForPinned(pin, 206.0) == PinStep::Release);  // a new pin is released again

  // The night of 2026-12-09 again: a pass every 2.2 s for 3.5 hours, none holding.
  Pin night;
  int settles = 0, releases = 0;
  for (double t = 0; t < 3.5 * 3600; t += 2.2) {
    switch (NextForPinned(night, t)) {
      case PinStep::Settle: ++settles; NoteSettle(&night, false, t); break;
      case PinStep::Release: ++releases; NoteRelease(&night); break;
      case PinStep::Wait: break;
    }
  }
  CHECK(releases == 1);
  CHECK(settles <= 60);    // was 707
  CHECK(settles >= 10);    // still tried now and then: what held him may let go
}

// A soldier with nothing to play is turned by his own AI to where he aims, and the game keeps that
// as a yaw of its own: pi minus the heading, from 0 up to a whole turn (measured live 2026-12-08:
// a soldier at heading 1.2 held 1.9416 there, and -2.5 written came back as 3.7832).
void TestTheAimIsKeptAsAYawOfItsOwn() {
  constexpr float kPi = 3.14159265f;
  CHECK_NEAR(AimYaw(1.2f), 1.9416f, 1e-4f);
  CHECK_NEAR(AimYaw(0.0f), kPi, 1e-5f);
  CHECK_NEAR(AimYaw(-kPi / 2), 1.5f * kPi, 1e-5f);
  CHECK_NEAR(AimYaw(kPi + 2.5f), 3.7832f, 1e-4f);
  for (float h : {-9.0f, -3.0f, -1.0f, 0.0f, 0.5f, 2.0f, 3.1f, 3.14159265f, 12.0f}) {
    const float yaw = AimYaw(h);
    CHECK(yaw >= 0.0f && yaw < 2 * kPi);
    CHECK_NEAR(HeadingApart(kPi - yaw, h), 0.0f, 1e-4f);
  }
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

// The level plays a state of its own on what some of its spawners make: a soldier of the
// director's own does nothing by himself, so what he plays that the director did not is stopped.
void TestAStateTheDirectorDidNotPlayIsTheLevels() {
  const uint64_t vignette = 0xD27526D60, flinch = 0xD275F4650;
  CHECK(!PlayedByTheLevel(0, 0));                 // nothing plays
  CHECK(!PlayedByTheLevel(0, flinch));            // the director's cue was stopped: nothing plays
  CHECK(PlayedByTheLevel(vignette, 0));           // the level's, on a soldier the director never cued
  CHECK(PlayedByTheLevel(vignette, flinch));      // the level's, played over what the director played before
  CHECK(!PlayedByTheLevel(flinch, flinch));       // the director's own, playing or over (it stays where it was played)
}

// A cue that plays once stays in the soldier's mailbox when it is over, and the game then takes
// him for busy: his AI lets go of him and he may walk off (measured live 2026-12-08: every soldier
// that left his mark had a finished cue lying there, none with an empty mailbox ever moved, and
// with it taken out they stood still). So what lies there is taken out once it is over, as the
// level's own state is.
void TestACueThatIsOverIsTakenOutOfTheMailbox() {
  const uint64_t vignette = 0xD27526D60, flinch = 0xD275F4650;
  CHECK(!ShouldClearMailbox(0, 0, false));               // nothing lies there
  CHECK(!ShouldClearMailbox(0, flinch, false));
  CHECK(!ShouldClearMailbox(0, flinch, true));           // asked for, and not there yet
  CHECK(!ShouldClearMailbox(flinch, flinch, true));      // the director's cue, playing
  CHECK(ShouldClearMailbox(flinch, flinch, false));      // the director's cue, over
  CHECK(ShouldClearMailbox(vignette, 0, false));         // the level's
  CHECK(ShouldClearMailbox(vignette, flinch, false));
  CHECK(ShouldClearMailbox(vignette, flinch, true));     // the level's, come over the director's cue
}

// A soldier just made may be running off (his AI began it before it was held) while he is looked at.
void TestAWalkIsToldFromAFallAndFromStandingStill() {
  const float put[3] = {-967.0f, 199.41f, 171.4f};
  const float ran[3] = {-967.3f, 199.11f, 171.5f};       // 0.32 m along the ground in 66 ms: 4.8 m/s
  const float walked[3] = {-967.11f, 199.11f, 171.4f};   // 0.11 m: 1.7 m/s
  const float fell[3] = {-967.0f, 199.11f, 171.4f};      // dropped onto the floor, and nowhere along it
  const float stood[3] = {-967.004f, 199.41f, 171.403f}; // 5 mm: the game's own unrest
  CHECK(Walks(put, ran, 0.066f));
  CHECK(Walks(put, walked, 0.066f));
  CHECK(!Walks(put, fell, 0.066f));
  CHECK(!Walks(put, stood, 0.066f));
  CHECK(!Walks(put, put, 0.066f));
  CHECK(!Walks(put, ran, 0.0f));                         // no time between the two looks: not known
  CHECK(!Walks(put, ran, -1.0f));
}

// The two looks are a few ticks of the world's own time apart: in a slowed world that takes longer
// on the clock, and in one that stands (or breathes) a walk cannot be told at all.
void TestAWalkIsLookedForInTheWorldsOwnTime() {
  CHECK_NEAR(WalkLookSeconds(1.0f), 0.066f, 1e-4f);
  CHECK_NEAR(WalkLookSeconds(2.0f), 0.066f, 1e-4f);      // never less than two ticks of the clock's
  CHECK_NEAR(WalkLookSeconds(0.25f), 0.264f, 1e-3f);
  CHECK_NEAR(WalkLookSeconds(0.1f), 0.4f, 1e-4f);        // never more than 0.4 s of it
  CHECK_NEAR(WalkLookSeconds(0.05f), 0.4f, 1e-4f);       // 20 ms of the world's: the least that tells
  CHECK(WalkLookSeconds(0.04f) == 0.0f);
  CHECK(WalkLookSeconds(0.005f) == 0.0f);                // a frozen world taking a breath
  CHECK(WalkLookSeconds(0.0f) == 0.0f);
  CHECK(WalkLookSeconds(-1.0f) == 0.0f);
  CHECK(WalkLookSeconds(std::nanf("")) == 0.0f);
}

// What the stage asks out of a mailbox goes when the motion machine next runs: at once in a world
// that runs, and in one that stands not until it moves (measured live 2026-12-08: a vignette stopped
// in a frozen world lay there, stopped, until the world ran; asking again each second did nothing).
void TestWhatLiesInAMailboxIsAskedOutOnceWhileTheWorldStands() {
  const uint64_t flinch = 0xD275F4650, vignette = 0xD27526D60;
  CHECK(AskOut(flinch, 0, 1e9, false));           // never asked
  CHECK(AskOut(flinch, 0, 1e9, true));
  CHECK(AskOut(flinch, vignette, 0.1, true));     // asked for another one: this one is new
  CHECK(!AskOut(flinch, flinch, 0.1, true));      // asked a moment ago, and the world stands
  CHECK(!AskOut(flinch, flinch, 3600.0, true));   // however long it stands
  CHECK(!AskOut(flinch, flinch, 0.5, false));     // the world runs: a moment for it to go
  CHECK(AskOut(flinch, flinch, 2.0, false));      // still there: asked again
}

void TestASoldierJustPlacedIsSettledOneThingAtATime() {
  const Tried none;
  Standing s;
  s.turned = true;
  CHECK(NextToSettle(s, none) == Settle::Done);          // on his mark, still, turned
  s.turned = false;
  CHECK(NextToSettle(s, none) == Settle::Turn);
  // What the level plays on him goes first: it takes him to a post of its own and holds him there.
  s = Standing();
  s.mailbox = true;
  s.walking = true;
  s.off = 23.0f;
  CHECK(NextToSettle(s, none) == Settle::ClearMailbox);
  // Then his walk is ended: put back while he walks, he walks on from his mark.
  s.mailbox = false;
  CHECK(NextToSettle(s, none) == Settle::Still);
  s.walking = false;
  CHECK(NextToSettle(s, none) == Settle::PutBack);
  s.off = 0.05f;                                         // where he was dropped, give or take
  CHECK(NextToSettle(s, none) == Settle::Turn);
  s.off = kOffMark + 0.01f;
  CHECK(NextToSettle(s, none) == Settle::PutBack);
  // A turn that did not hold: his AI has him at something, which is ended before he is turned again.
  s.off = 0;
  s.refused = true;
  CHECK(NextToSettle(s, none) == Settle::Still);
  s.refused = false;
  s.turned = true;
  CHECK(NextToSettle(s, none) == Settle::Done);
}

// In a frozen world a walk his AI has begun does not show until the world runs again (measured live
// 2026-12-08: one placed frozen ran 7 m when it did; with what his AI was at ended while the world
// stood, he stayed). So one just made has it ended once, seen to walk or not.
void TestASoldierJustMadeIsStilledOnceWhetherHeWalksOrNot() {
  const Tried none;
  Standing s;
  s.fresh = true;
  s.turned = true;
  CHECK(NextToSettle(s, none) == Settle::Still);
  Tried once;
  once.stilled = 1;
  CHECK(NextToSettle(s, once) == Settle::Done);          // once is enough for one who stands
  s.walking = true;
  CHECK(NextToSettle(s, once) == Settle::Still);         // one who walks on is stilled again
  s.walking = false;
  s.mailbox = true;
  CHECK(NextToSettle(s, none) == Settle::ClearMailbox);  // the level's state still goes first
  s.mailbox = false;
  s.fresh = false;
  CHECK(NextToSettle(s, none) == Settle::Done);          // one given again was stilled when he was made
}

void TestSettlingGivesUpRatherThanGoOnForEver() {
  Standing s;
  s.mailbox = true;
  s.walking = true;
  s.off = 5.0f;
  Tried tried;
  // Each thing is tried kSettleTries times; what did not work is left, and the rest still done.
  tried.cleared = kSettleTries;
  CHECK(NextToSettle(s, tried) == Settle::Still);
  tried.stilled = kSettleTries;
  CHECK(NextToSettle(s, tried) == Settle::PutBack);
  tried.put_back = kSettleTries;
  CHECK(NextToSettle(s, tried) == Settle::Turn);
  tried.turned = kSettleTries;
  CHECK(NextToSettle(s, tried) == Settle::Done);
  // One short of the limit is still tried.
  tried.cleared = kSettleTries - 1;
  CHECK(NextToSettle(s, tried) == Settle::ClearMailbox);
  // A turn refused with nothing left to end it with: he is left as he is.
  Standing refused;
  refused.refused = true;
  Tried spent;
  spent.stilled = kSettleTries;
  spent.turned = kSettleTries;
  CHECK(NextToSettle(refused, spent) == Settle::Done);
  // Whatever is found, the steps run out: never more than four kinds of them, kSettleTries each.
  Tried count;
  int steps = 0;
  for (; steps < 100; ++steps) {
    const Settle next = NextToSettle(s, count);
    if (next == Settle::Done) break;
    if (next == Settle::ClearMailbox) ++count.cleared;
    if (next == Settle::Still) ++count.stilled;
    if (next == Settle::PutBack) ++count.put_back;
    if (next == Settle::Turn) ++count.turned;
  }
  CHECK(steps == 4 * kSettleTries);
}

// The level's state comes to a new soldier up to a second and a half after he is made.
void TestANewSoldiersMailboxIsLookedAtOften() {
  CHECK(SweepDue(0.0, 0.0));        // just placed: on every pass
  CHECK(SweepDue(1.5, 0.02));
  CHECK(SweepDue(kFreshSeconds - 0.1, 0.02));
  CHECK(!SweepDue(kFreshSeconds + 0.1, 0.02));
  CHECK(!SweepDue(60.0, 0.9));      // after that once a second
  CHECK(SweepDue(60.0, 1.0));
  CHECK(SweepDue(3600.0, 5.0));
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

const char kEnemyKit[] = "Game/GlacierSP/Kits/Enemies/Assault/PDAISC_Enemy_Assault_SP_Build_Random";
const char kSupportTestKit[] = "Test/TestData/SP/Kits/PDAISC_Squad_Support_Testrange";
const char kAssaultTestKit[] = "Test/TestData/SP/Kits/PDAISC_Squad_Assault_Testrange";
const char kAssaultM01Kit[] = "Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Assault_M01";
const char kFriendlyKit[] = "Game/GlacierSP/Kits/Friendlies/US/PDAISC_Friendlies_Assault_US";

// The catalog offers every kit of the campaign the level carries, each under a name of its own;
// not a multiplayer kit (its soldier is made and nothing of him is drawn: measured live
// 2026-12-07 in the Prologue).
void TestTheCatalogOffersTheCampaignsKits() {
  CHECK(KitOffered(kEnemyKit));
  CHECK(KitOffered("Game/GlacierSP/Kits/Mission09/PDAISC_Squad_Assault_M09"));
  CHECK(KitOffered("Test/TestData/SP/Kits/PDAISC_Squad_Engineer_Testrange"));
  CHECK(!KitOffered("Game/GlacierMP/Kits/Engineer/PDAISC_MP_Engineer_Coalition"));
  CHECK(!KitOffered(""));
  // The Prologue's twelve are told apart by their names.
  const char* const kits[] = {
      kEnemyKit,
      "Game/GlacierSP/Kits/Enemies/Assault/PDAISC_Enemy_Assault_SP_Build_Random_Flashlight",
      kFriendlyKit,
      "Game/GlacierSP/Kits/Friendlies/US/PDAISC_Friendlies_Engineer_US",
      kAssaultM01Kit,
      "Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Recon_M01",
      "Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Support_M01",
      "Game/GlacierSP/Kits/Mission09/PDAISC_Squad_Assault_M09",
      kAssaultTestKit,
      "Test/TestData/SP/Kits/PDAISC_Squad_Recon_Testrange",
      kSupportTestKit,
      "Test/TestData/SP/Kits/PDAISC_Squad_Engineer_Testrange",
  };
  std::vector<std::string> names;
  for (const char* kit : kits) {
    const std::string name = KitLabel(kit);
    CHECK(std::find(names.begin(), names.end(), name) == names.end());
    names.push_back(name);
  }
  CHECK(KitLabel(kAssaultM01Kit) == "Squad Assault M01");
  CHECK(KitLabel(kits[1]) == "Enemy Assault Flashlight");
}

// Whether a soldier comes with his weapon in his hands goes by the spawner that makes him, not by
// his kit (measured live 2026-12-07 in the Prologue: three kits on five spawners, paused at once
// or left alone: the squad's Support, Recon and Assault spawners gave every kit with empty hands,
// the Engineer's and an ambient soldier's gave every kit armed). Nothing read of a spawner says
// which, so it is learned by looking at the soldiers: one the director made settles it; one of the
// level's own is a first guess only (he may have put his weapon away for what he is doing).
void TestWhatASpawnerGivesIsLearnedByLooking() {
  CHECK(ArmsSeen(Arms::Unknown, true, true) == Arms::Armed);
  CHECK(ArmsSeen(Arms::Unknown, false, true) == Arms::Unarmed);
  CHECK(ArmsSeen(Arms::Armed, false, true) == Arms::Unarmed);
  CHECK(ArmsSeen(Arms::Unarmed, true, true) == Arms::Armed);
  CHECK(ArmsSeen(Arms::Unknown, true, false) == Arms::Armed);
  CHECK(ArmsSeen(Arms::Unknown, false, false) == Arms::Unarmed);
  CHECK(ArmsSeen(Arms::Armed, false, false) == Arms::Armed);
  CHECK(ArmsSeen(Arms::Unarmed, true, false) == Arms::Unarmed);
}

// A new actor's soldier is made by one of the level's spawners. Of its ordinary ones (the test
// after this one) that can take a request, the best is not known to give empty hands; then leaves
// him alone in it, so that it can take him away again without taking anybody else; then was seen
// to arm; then holds only the director's own.
void TestANewSoldierComesFromTheBestSlot() {
  std::vector<SpawnerSlot> slots = {
      {0x10, kEnemyKit, 1, 0, true, Arms::Unarmed},   // one with its soldier, seen with empty hands
      {0x20, kEnemyKit, 1, 0, true, Arms::Armed},     // one with its soldier, armed
      {0x30, kEnemyKit, 0, 0, true, Arms::Unknown},   // one that never made a soldier
      {0x40, kEnemyKit, 0, 0, true, Arms::Unarmed},   // an empty one seen to give empty hands
  };
  SlotChoice choice;
  CHECK(ChooseSlot(slots, kAssaultTestKit, &choice));
  CHECK(choice.spawner == 0x30 && choice.swap_kit && !choice.lift_limit && choice.alone && choice.arms == Arms::Unknown);
  CHECK(choice.ordinary);
  CHECK(ChooseSlot(slots, kEnemyKit, &choice));
  CHECK(choice.spawner == 0x30 && !choice.swap_kit && !choice.lift_limit && choice.alone);

  // It has an actor now and was seen to arm him: the next goes there rather than to one that
  // holds a soldier of the level's.
  slots[2].alive = 1, slots[2].ours = 1, slots[2].arms = Arms::Armed;
  CHECK(ChooseSlot(slots, kAssaultTestKit, &choice));
  CHECK(choice.spawner == 0x30 && choice.swap_kit && choice.lift_limit && !choice.alone && choice.arms == Arms::Armed);
  // An empty one nothing is known of comes before sharing: alone, he can be taken away alone.
  slots.push_back({0x50, kEnemyKit, 0, 0, true, Arms::Unknown});
  CHECK(ChooseSlot(slots, kAssaultTestKit, &choice));
  CHECK(choice.spawner == 0x50 && choice.alone && choice.arms == Arms::Unknown);
  // Of two empty ones, the one seen to arm.
  slots.push_back({0x60, kEnemyKit, 0, 0, true, Arms::Armed});
  CHECK(ChooseSlot(slots, kAssaultTestKit, &choice));
  CHECK(choice.spawner == 0x60 && choice.swap_kit);

  // Busy ones are passed over: the one that arms and holds the level's, its limit lifted.
  slots[2].ready = slots[4].ready = slots[5].ready = false;
  CHECK(ChooseSlot(slots, kAssaultM01Kit, &choice));
  CHECK(choice.spawner == 0x20 && choice.lift_limit && choice.swap_kit && !choice.alone && choice.arms == Arms::Armed);
  // Nothing left that arms: with empty hands rather than not at all, alone first.
  slots[1].ready = false;
  CHECK(ChooseSlot(slots, kAssaultTestKit, &choice));
  CHECK(choice.spawner == 0x40 && choice.arms == Arms::Unarmed && choice.alone && choice.swap_kit);
  slots[3].ready = false;
  CHECK(ChooseSlot(slots, kAssaultTestKit, &choice));
  CHECK(choice.spawner == 0x10 && choice.lift_limit);
  slots[0].ready = false;
  CHECK(!ChooseSlot(slots, kAssaultTestKit, &choice));
  CHECK(!ChooseSlot({}, kEnemyKit, &choice));
  slots[0].ready = true;
  CHECK(!ChooseSlot(slots, "", &choice));
}

// What a new soldier does by himself goes by the spawner that made him, not by his kit: the level
// plays its states on what a spawner makes and gives him his orders. So he comes from one of the
// level's ordinary spawners (those of the kit most of its spawners give) while one can take a
// request, whatever else is known of the others. Measured live in the Prologue: on 2026-12-07,
// its soldiers taken away, the ambient soldiers' spawners gave every kit and their soldiers stood
// where they were put; on 2026-12-08 one soldier read with empty hands (a state of the level's had
// him put his weapon away as he was looked at) sent the stage to the others for the next twenty,
// with the old order (one not known for empty hands, then one he is alone in, before an ordinary
// one): the squad's spawners' soldiers had every turn undone, the ones the level keeps for its
// battle fought them, and the person's own soldier was killed (the game's "Mission failed").
void TestTheLevelsOrdinarySpawnersComeBeforeAnyOther() {
  std::vector<SpawnerSlot> slots = {
      {0x10, kSupportTestKit, 0, 0, true},   // a squad mate's, emptied
      {0x20, kFriendlyKit, 0, 0, true},      // two of the level's ordinary soldiers'
      {0x30, kFriendlyKit, 0, 0, true},
  };
  SlotChoice choice;
  CHECK(ChooseSlot(slots, kEnemyKit, &choice));
  CHECK(choice.spawner == 0x20 && choice.swap_kit && choice.alone && choice.ordinary);
  // For the squad mate's own kit too: it is written into an ordinary one.
  CHECK(ChooseSlot(slots, kSupportTestKit, &choice));
  CHECK(choice.spawner == 0x20 && choice.swap_kit);
  // A squad mate's seen to arm still comes after.
  slots[0].arms = Arms::Armed;
  CHECK(ChooseSlot(slots, kEnemyKit, &choice));
  CHECK(choice.spawner == 0x20);
  // Even after ordinary ones known to give empty hands: a soldier without his weapon out stands
  // where he is put, which is worth more.
  slots[1].arms = slots[2].arms = Arms::Unarmed;
  CHECK(ChooseSlot(slots, kEnemyKit, &choice));
  CHECK(choice.spawner == 0x20 && choice.arms == Arms::Unarmed);
  // And even when he has to share: an ordinary one that holds a soldier of the level's comes
  // before an empty squad mate's (a level nobody emptied: each ordinary spawner holds its soldier).
  slots[0].arms = slots[1].arms = slots[2].arms = Arms::Unknown;
  slots[1].alive = slots[2].alive = 1;
  CHECK(ChooseSlot(slots, kEnemyKit, &choice));
  CHECK(choice.spawner == 0x20 && choice.lift_limit && !choice.alone && choice.ordinary);
  // Another kind's only when no ordinary one can take a request; the choice says so.
  slots[1].ready = slots[2].ready = false;
  CHECK(ChooseSlot(slots, kEnemyKit, &choice));
  CHECK(choice.spawner == 0x10 && choice.alone && !choice.ordinary);
  // Of two of other kinds as good, the one that gives his kit as it is.
  slots.push_back({0x40, kAssaultTestKit, 0, 0, true});
  CHECK(ChooseSlot(slots, kAssaultTestKit, &choice));
  CHECK(choice.spawner == 0x40 && !choice.swap_kit && !choice.ordinary);
  // Not an ordinary one known to make its own soldier whatever is asked, though: the kind asked
  // for comes first.
  slots[1].ready = true, slots[1].kits = Kits::Ignored;
  CHECK(ChooseSlot(slots, kEnemyKit, &choice));
  CHECK(choice.spawner == 0x10);
}

// Each new soldier gets a spawner of his own while there is one: alone in it he can be taken away
// again without taking anybody else, which a soldier who shares his spawner cannot. Measured live
// 2026-12-07: with the old order (a proven spawner before an empty one) 22 soldiers of 22 kinds
// were all made by the one spawner that had proven itself first.
void TestEachNewSoldierGetsASpawnerOfHisOwnWhileThereIsOne() {
  std::vector<SpawnerSlot> slots = {
      {0x10, kSupportTestKit, 1, 1, true, Arms::Armed, Kits::Given},   // proven, and holding the first actor
      {0x20, kFriendlyKit, 0, 0, true},                                // two empty ones nothing is known of
      {0x30, kFriendlyKit, 0, 0, true},
  };
  SlotChoice choice;
  CHECK(ChooseSlot(slots, kEnemyKit, &choice));
  CHECK(choice.spawner == 0x20 && choice.alone && !choice.lift_limit);
  slots[1].alive = slots[1].ours = 1, slots[1].arms = Arms::Armed, slots[1].kits = Kits::Given;
  CHECK(ChooseSlot(slots, kEnemyKit, &choice));
  CHECK(choice.spawner == 0x30 && choice.alone);
  // None left to be alone in: he shares one that holds only the director's own, an ordinary one.
  slots[2].alive = 1;   // a soldier of the level's came back into the last
  CHECK(ChooseSlot(slots, kEnemyKit, &choice));
  CHECK(choice.spawner == 0x20 && choice.lift_limit && !choice.alone);
}

// A spawner whose soldiers walk one of the level's waypoint paths (a patrol route) comes after the
// other ordinary ones. Measured live in the Prologue, 2026-12-08: 3 of its 23 ordinary spawners
// are such, the first of them among them. A soldier made there set off along the route the moment
// he was made, at 1.75 m/s and up to 14 m from his place, with his AI held; and each soldier made
// there afterwards set every one made before off again.
void TestASpawnerWhoseSoldiersWalkAPathComesAfterTheOtherOrdinaryOnes() {
  std::vector<SpawnerSlot> slots = {
      {0x10, kFriendlyKit, 1, 0, true},   // the first ordinary one: its soldier patrols
      {0x20, kFriendlyKit, 1, 0, true},   // two whose soldiers stand
      {0x30, kFriendlyKit, 1, 0, true},
      {0x40, kSupportTestKit, 0, 0, true, Arms::Armed, Kits::Given},   // a squad mate's, emptied and proven
  };
  slots[0].walks = true;
  SlotChoice choice;
  CHECK(ChooseSlot(slots, kEnemyKit, &choice));
  CHECK(choice.spawner == 0x20 && choice.ordinary && !choice.walks);
  // Whatever else speaks for the one whose soldiers walk: proven, armed, and he would be alone in it.
  slots[0].alive = 0, slots[0].arms = Arms::Armed, slots[0].kits = Kits::Given;
  slots[1].arms = slots[2].arms = Arms::Unarmed;
  CHECK(ChooseSlot(slots, kEnemyKit, &choice));
  CHECK(choice.spawner == 0x20);
  // It still comes before another kind's: there the following of his path can be paused and he
  // stands (ShouldPausePath), where a squad mate's soldier is not held at all. The choice says it.
  slots[1].ready = slots[2].ready = false;
  CHECK(ChooseSlot(slots, kEnemyKit, &choice));
  CHECK(choice.spawner == 0x10 && choice.ordinary && choice.walks);
  // But not before one that gives the kind asked for when it does not.
  slots[0].kits = Kits::Ignored;
  CHECK(ChooseSlot(slots, kEnemyKit, &choice));
  CHECK(choice.spawner == 0x40 && !choice.walks);
}

// A soldier of the director's own does not walk the level's paths. For each AI agent the game
// keeps the waypoint path he follows (-1 for none) and a word of flags, one bit of which its own
// Pause sets: while it is set no move is asked of him. Measured live in the Prologue, 2026-12-08,
// at a spawner whose soldiers patrol: one made with the bit set 0.4 s after he was built never
// left his place (minutes); two who were walking had no move asked of them 0.25 s after it was
// set and stood half a metre on. The game clears it again when it sets him off anew (each soldier
// made at that spawner did, for all of them), so it is looked at again and again.
void TestASoldierOnAPathHasItsFollowingPaused() {
  CHECK(kPathPaused == 0x200);
  CHECK(!ShouldPausePath(-1, 0));        // no path: most soldiers, and one in a state of the level's
  CHECK(ShouldPausePath(38, 0x01C0));    // just set off, as the game leaves the flags at a start
  CHECK(ShouldPausePath(38, 0x01C8));
  CHECK(ShouldPausePath(38, 0x01E0));    // walking from one node to the next
  CHECK(ShouldPausePath(38, 0x41E0));
  CHECK(ShouldPausePath(38, 0x01E2));    // at its end, or waiting at its start: the next start takes him along
  CHECK(ShouldPausePath(0, 0x01C0));     // a path's id may be 0
  CHECK(!ShouldPausePath(38, 0x03C0));   // paused a moment ago
  CHECK(!ShouldPausePath(38, 0x03C1));   // and as the game has it once it took note
  CHECK(!ShouldPausePath(38, 0x43E1));
}

// Which soldier is the person's own. The game's pointer to the person's player names him, as a
// rule; after the checkpoint was loaded again (2026-12-08, the Prologue, after "Mission failed")
// it led to memory that is no player's any more, and the director took the person's own soldier
// for one of the level's. He is then the only soldier of the class the game builds the person's
// from (the AI's soldiers are of another class).
void TestThePersonsOwnSoldierIsFoundWhenTheGamesPointerIsStale() {
  const std::vector<uint64_t> all = {0xA0, 0xB0, 0xC0};
  CHECK(OwnSoldier(0xA0, all, {0xA0}) == 0xA0);    // as a rule: named, and among the soldiers
  CHECK(OwnSoldier(0, all, {0xA0}) == 0xA0);       // the pointer leads nowhere
  CHECK(OwnSoldier(0xDEAD0, all, {0xA0}) == 0xA0); // or to a soldier that is not there any more
  CHECK(OwnSoldier(0xB0, all, {0xA0}) == 0xB0);    // one the game names and that is there is taken at its word
  CHECK(OwnSoldier(0, all, {}) == 0);              // nobody of the person's class: not known
  CHECK(OwnSoldier(0, all, {0xA0, 0xC0}) == 0);    // two of them: not told apart
  CHECK(OwnSoldier(0, {}, {}) == 0);
}

// Some spawners make a soldier of their own whatever kit they are asked for (measured live
// 2026-12-07 in the Prologue: four of the spawners whose data names the enemies' assault kit gave
// another soldier, whose character is not one of that kit's). That is learned by looking too, as the
// weapon is: a soldier the director made settles it, one of the level's own is a first guess.
void TestWhetherASpawnerGivesTheKitAskedIsLearnedByLooking() {
  CHECK(KitsSeen(Kits::Unknown, true, true) == Kits::Given);
  CHECK(KitsSeen(Kits::Unknown, false, true) == Kits::Ignored);
  CHECK(KitsSeen(Kits::Given, false, true) == Kits::Ignored);
  CHECK(KitsSeen(Kits::Ignored, true, true) == Kits::Given);
  CHECK(KitsSeen(Kits::Unknown, true, false) == Kits::Given);
  CHECK(KitsSeen(Kits::Unknown, false, false) == Kits::Ignored);
  CHECK(KitsSeen(Kits::Given, false, false) == Kits::Given);
  CHECK(KitsSeen(Kits::Ignored, true, false) == Kits::Ignored);
}

// The kind asked for comes before the weapon: a soldier of another kind is not the one asked for.
void TestANewSoldierComesFromASpawnerThatGivesHisKit() {
  std::vector<SpawnerSlot> slots = {
      {0x10, kEnemyKit, 0, 0, true, Arms::Armed, Kits::Ignored},         // arms, but makes its own soldier
      {0x20, kSupportTestKit, 0, 0, true, Arms::Unarmed, Kits::Given},   // gives the kit, with empty hands
  };
  SlotChoice choice;
  CHECK(ChooseSlot(slots, kFriendlyKit, &choice));
  CHECK(choice.spawner == 0x20 && choice.kits == Kits::Given && choice.arms == Arms::Unarmed);
  // One nothing is known of before either.
  slots.push_back({0x30, kEnemyKit, 0, 0, true, Arms::Unknown, Kits::Unknown});
  CHECK(ChooseSlot(slots, kFriendlyKit, &choice));
  CHECK(choice.spawner == 0x30 && choice.kits == Kits::Unknown);
  // One he will be alone in before one proven (it gives the kit asked, armed) that he would share:
  // what an untried spawner gives is seen as he is made, and alone he can be taken away again.
  slots.push_back({0x40, kAssaultTestKit, 2, 2, true, Arms::Armed, Kits::Given});
  CHECK(ChooseSlot(slots, kFriendlyKit, &choice));
  CHECK(choice.spawner == 0x30 && choice.alone);
  // Of two he would share, the proven one before one nothing is known of.
  slots[2].ready = false;
  slots.push_back({0x50, kFriendlyKit, 1, 0, true, Arms::Unknown, Kits::Unknown});
  CHECK(ChooseSlot(slots, kFriendlyKit, &choice));
  CHECK(choice.spawner == 0x40 && choice.lift_limit && !choice.alone);
  // Only the one that makes its own is free: it is named, and said to ignore the kit, so that the
  // stage can refuse rather than hand over a soldier of another kind.
  slots[1].ready = slots[2].ready = slots[3].ready = slots[4].ready = false;
  CHECK(ChooseSlot(slots, kFriendlyKit, &choice));
  CHECK(choice.spawner == 0x10 && choice.kits == Kits::Ignored);
}

// A soldier who came out wrong (of another kind, or with empty hands) is made again elsewhere
// when his spawner can take him away alone and another one promises better.
void TestASoldierWhoCameOutWrongIsMadeAgainElsewhere() {
  std::vector<SpawnerSlot> slots = {
      {0x10, kEnemyKit, 1, 1, true, Arms::Unarmed, Kits::Given},   // where he was made: empty hands
      {0x20, kEnemyKit, 0, 0, true, Arms::Unknown, Kits::Unknown},
  };
  CHECK(WorthMakingAgain(slots, 0x10, kFriendlyKit));
  slots[1].arms = Arms::Unarmed;   // the other is no better
  CHECK(!WorthMakingAgain(slots, 0x10, kFriendlyKit));
  slots[1].arms = Arms::Unknown, slots[1].kits = Kits::Ignored;   // or worse
  CHECK(!WorthMakingAgain(slots, 0x10, kFriendlyKit));
  slots[1].kits = Kits::Unknown, slots[1].ready = false;   // or busy
  CHECK(!WorthMakingAgain(slots, 0x10, kFriendlyKit));
  slots[1].ready = true;
  slots[0].alive = 2;   // he is not alone: taking him away would take another with him
  CHECK(!WorthMakingAgain(slots, 0x10, kFriendlyKit));
  slots[0].alive = 2, slots[0].ours = 2;   // even another of the director's own
  CHECK(!WorthMakingAgain(slots, 0x10, kFriendlyKit));
  slots[0].alive = 1, slots[0].ours = 1;
  // Of another kind, though armed: one that gives his kit with empty hands is better.
  slots[0].kits = Kits::Ignored, slots[0].arms = Arms::Armed;
  slots[1].arms = Arms::Unarmed;
  CHECK(WorthMakingAgain(slots, 0x10, kFriendlyKit));
  slots[0].kits = Kits::Given;   // he came out right: nothing to make again
  CHECK(!WorthMakingAgain(slots, 0x10, kFriendlyKit));
  CHECK(!WorthMakingAgain(slots, 0x99, kFriendlyKit));   // a spawner that is gone
}

// Never for his weapon from one of the level's ordinary spawners to another kind's: there he
// would stand with it in his hands and do what that spawner's soldiers do (the firefight of
// 2026-12-08 began this way). For his kind he is: a soldier of another kind is not the one asked.
void TestASoldierIsNotMadeAgainAwayFromTheOrdinarySpawnersForHisWeapon() {
  std::vector<SpawnerSlot> slots = {
      {0x10, kFriendlyKit, 1, 1, true, Arms::Unarmed, Kits::Given},   // an ordinary one: empty hands
      {0x20, kFriendlyKit, 1, 0, false, Arms::Unarmed, Kits::Given},  // the other ordinary one is busy
      {0x30, kSupportTestKit, 0, 0, true, Arms::Armed, Kits::Given},  // a squad mate's, proven
  };
  CHECK(!WorthMakingAgain(slots, 0x10, kEnemyKit));
  // The other ordinary one, free again and not known for empty hands, is worth it.
  slots[1].ready = true, slots[1].arms = Arms::Unknown;
  CHECK(WorthMakingAgain(slots, 0x10, kEnemyKit));
  slots[1].ready = false;
  // His kind was ignored where he was made: then another kind's spawner that gives it is better.
  slots[0].kits = Kits::Ignored;
  CHECK(WorthMakingAgain(slots, 0x10, kEnemyKit));
  // And from another kind's spawner to an ordinary one always, whatever its weapon: there he
  // stands where he is put.
  slots = {
      {0x30, kSupportTestKit, 1, 1, true, Arms::Armed, Kits::Given},    // where he was made
      {0x10, kFriendlyKit, 1, 0, true, Arms::Unarmed, Kits::Unknown},   // two ordinary ones
      {0x20, kFriendlyKit, 1, 0, true, Arms::Unarmed, Kits::Unknown},
  };
  CHECK(WorthMakingAgain(slots, 0x30, kEnemyKit));
}

// A new soldier's weapon is looked at to learn what his spawner gives, and he may put it away
// for a state the level plays on him the moment he is made. Measured live in the Prologue: one who
// had it in his hands as he appeared put it away 0.35 s later, as the level's `Player` state
// arrived (2026-12-08, the soldier the firefight began with); another came with it put away under
// a forklift vignette of the level's and had it in his hands 60 ms after the state was taken out.
// So a weapon put away counts against the spawner only once his mailbox has held nothing of the
// level's for the whole watch; one in his hands counts once it has been there steadily.
void TestAWeaponPutAwayForAStateOfTheLevelsSaysNothingOfTheSpawner() {
  // In his hands: after kWeaponSteadyMs, whatever plays.
  CHECK(WeaponSeen(true, 0, 0) == WeaponLook::Wait);
  CHECK(WeaponSeen(true, kWeaponSteadyMs - 1, 5000) == WeaponLook::Wait);
  CHECK(WeaponSeen(true, kWeaponSteadyMs, 5000) == WeaponLook::InHands);
  CHECK(WeaponSeen(true, kWeaponSteadyMs, 0) == WeaponLook::InHands);
  // Put away while a state of the level's lies in his mailbox (quiet for 0 ms): nothing is said,
  // however long.
  CHECK(WeaponSeen(false, 0, 0) == WeaponLook::Wait);
  CHECK(WeaponSeen(false, 1151, 0) == WeaponLook::Wait);       // the soldier of 2026-12-08
  CHECK(WeaponSeen(false, 60000, 0) == WeaponLook::Wait);
  // The state is out: he has the whole watch to take it up again.
  CHECK(WeaponSeen(false, 1317, 166) == WeaponLook::Wait);     // the same soldier as the old watch ended
  CHECK(WeaponSeen(false, 5000, kWeaponWatchMs - 1) == WeaponLook::Wait);
  CHECK(WeaponSeen(false, 5000, kWeaponWatchMs) == WeaponLook::PutAway);
  // Nothing ever lay in his mailbox and he came without: said after the watch.
  CHECK(WeaponSeen(false, kWeaponWatchMs - 1, kWeaponWatchMs - 1) == WeaponLook::Wait);
  CHECK(WeaponSeen(false, kWeaponWatchMs, kWeaponWatchMs) == WeaponLook::PutAway);
  // Put away a moment ago, the mailbox quiet for long: he is given the time it has been away,
  // no more (a soldier who puts it away by himself is one who comes without).
  CHECK(WeaponSeen(false, 200, 9000) == WeaponLook::Wait);
  CHECK(WeaponSeen(false, kWeaponWatchMs, 9000) == WeaponLook::PutAway);
}

// Asked for no kind in particular, the stage makes the level's ordinary soldier: the kit most of
// its spawners give.
void TestTheLevelsOrdinarySoldierIsTheKitMostSpawnersGive() {
  CHECK(CommonestKit({{0x10, kSupportTestKit, 1, 0, true}, {0x20, kEnemyKit, 0, 0, false}, {0x30, kEnemyKit, 0, 0, true}}) ==
        kEnemyKit);
  CHECK(CommonestKit({{0x10, kSupportTestKit, 1, 0, true}, {0x20, kEnemyKit, 0, 0, true}}) == kSupportTestKit);
  CHECK(CommonestKit({{0x10, "", 0, 0, true}}).empty());
  CHECK(CommonestKit({}).empty());
}

// A spawner takes all its soldiers away at once, so it is asked to only when every one of them is
// the director's own.
void TestASpawnerTakesAwayOnlyTheDirectorsOwn() {
  CHECK(MayUnspawn({0x10, kEnemyKit, 1, 1, true}));
  CHECK(MayUnspawn({0x10, kEnemyKit, 3, 3, false}));   // busy or not
  CHECK(!MayUnspawn({0x10, kEnemyKit, 2, 1, true}));   // one of the level's is in it
  CHECK(!MayUnspawn({0x10, kEnemyKit, 0, 0, true}));   // nothing to take away
}

// The film's actors are made to match it: an actor of a kind (Item::kit) without a soldier is
// given a spare one of his kind, else one is made for him; a spawner whose soldiers no actor has
// takes them away once every actor has his.
void TestTheCastFollowsTheFilm() {
  const std::string enemy = kEnemyKit, friendly = kFriendlyKit;
  std::vector<CastActor> actors = {{1, enemy, 0xA1}, {2, friendly, 0}, {3, enemy, 0}};
  std::vector<CastSoldier> made = {{0xA1, enemy, 0x30, true}};
  CastPlan plan = PlanCast(actors, made, 0);
  CHECK(plan.give_item == 0 && plan.make_item == 2 && plan.unspawn.empty());   // the first without one

  // A spare of his kind is given rather than another made, and stays while an actor waits.
  made.push_back({0xB7, enemy, 0x31, true});
  made.push_back({0xB8, friendly, 0x32, true});
  plan = PlanCast(actors, made, 0);
  CHECK(plan.give_item == 2 && plan.give_soldier == 0xB8 && plan.make_item == 0 && plan.unspawn.empty());
  actors[1].soldier = 0xB8;
  plan = PlanCast(actors, made, 0);
  CHECK(plan.give_item == 3 && plan.give_soldier == 0xB7);
  actors[2].soldier = 0xB7;

  // Everyone has his: nothing to do.
  plan = PlanCast(actors, made, 0);
  CHECK(plan.give_item == 0 && plan.make_item == 0 && plan.unspawn.empty());

  // An actor taken out of the film: his soldier's spawner takes him away...
  actors.erase(actors.begin() + 1);
  plan = PlanCast(actors, made, 0);
  CHECK(plan.make_item == 0 && plan.unspawn.size() == 1 && plan.unspawn[0] == 0x32);
  // ...unless it would take an actor's with him, or the level's (it cannot take one alone)...
  made[2].spawner = 0x30;
  CHECK(PlanCast(actors, made, 0).unspawn.empty());
  made[2].spawner = 0x32, made[2].removable = false;
  CHECK(PlanCast(actors, made, 0).unspawn.empty());
  made[2].removable = true;
  // ...or he is the one the catalog shows.
  CHECK(PlanCast(actors, made, 0xB8).unspawn.empty());
  // An actor with no kind (one of the level's, taken into the film) is never made.
  actors.push_back({9, "", 0});
  plan = PlanCast(actors, made, 0);
  CHECK(plan.make_item == 0 && plan.give_item == 0 && plan.unspawn.size() == 1);
}

// A soldier nobody has is not taken away at once: the editor adds an actor a moment after its
// soldier is there, and the stage is still settling one it has only just made.
void TestASpareSoldierStaysAWhile() {
  const std::string enemy = kEnemyKit;
  std::vector<CastActor> actors = {{1, enemy, 0xA1}};
  std::vector<CastSoldier> made = {{0xA1, enemy, 0x30, true}, {0xB7, enemy, 0x31, true}};
  CHECK(PlanCast(actors, made, 0).unspawn.size() == 1);
  made[1].fresh = true;
  CHECK(PlanCast(actors, made, 0).unspawn.empty());
  // One of several of a spawner being fresh keeps them all: it takes all its soldiers or none.
  made.push_back({0xB9, enemy, 0x31, true});
  CHECK(PlanCast(actors, made, 0).unspawn.empty());
  made.pop_back();
  // A fresh one is given to an actor of his kind that waits all the same.
  actors.push_back({2, enemy, 0});
  const CastPlan plan = PlanCast(actors, made, 0);
  CHECK(plan.give_item == 2 && plan.give_soldier == 0xB7);

  // Fresh: seen spare for less than kSpareGrace seconds running.
  SpareWatch watch;
  LookAtSpares(&watch, {0xB7}, 10.0);
  CHECK(Fresh(watch, 0xB7, 10.0));
  CHECK(Fresh(watch, 0xB7, 10.0 + kSpareGrace - 0.1));
  CHECK(!Fresh(watch, 0xB7, 10.0 + kSpareGrace));
  // One never looked at is fresh: nothing is known of him yet.
  CHECK(Fresh(watch, 0xC1, 50.0));
  // Looking again does not start his time anew...
  LookAtSpares(&watch, {0xB7}, 11.0);
  CHECK(!Fresh(watch, 0xB7, 10.0 + kSpareGrace));
  // ...but being an actor's in between does.
  LookAtSpares(&watch, {}, 20.0);
  LookAtSpares(&watch, {0xB7}, 30.0);
  CHECK(Fresh(watch, 0xB7, 30.0 + kSpareGrace - 0.1));
  CHECK(!Fresh(watch, 0xB7, 30.0 + kSpareGrace));
}

// In a take the person plays in first person: their own soldier and the level's are drawn, and the
// film's actors unless their row hides them. A soldier the director made that no actor has is not.
void TestATakeShowsTheFilmsCastAndTheLevel() {
  CHECK(DrawnInTake(Role::Own, false, false));
  CHECK(DrawnInTake(Role::Level, false, false));
  CHECK(!DrawnInTake(Role::Level, false, true));   // one the director made, spare
  CHECK(DrawnInTake(Role::Actor, false, false));
  CHECK(!DrawnInTake(Role::Actor, true, false));   // hidden on its row
  CHECK(DrawnInTake(Role::Actor, false, true));    // an actor's soldier is his, whoever made him
  CHECK(DrawnInTake(Role::Own, true, true));       // the person's own is always there to play
}

// The cast is kept by itself, so a request is not repeated without end: a soldier that cannot be
// made, or one that keeps going from the level, is asked for one actor three times in two minutes
// at the most, and after a request that failed not again for a while.
void TestARequestIsNotRepeatedWithoutEnd() {
  CastAsks asks;
  CHECK(MayAsk(asks, 100.0));
  Asked(&asks, 100.0);
  CHECK(MayAsk(asks, 101.0));   // it went well: he may be asked for again when he is gone again
  AskFailed(&asks, 101.0);
  CHECK(!MayAsk(asks, 101.0 + kCastRetry - 0.1));
  CHECK(MayAsk(asks, 101.0 + kCastRetry));
  Asked(&asks, 125.0);
  Asked(&asks, 130.0);          // the third within the window
  CHECK(!MayAsk(asks, 131.0));
  CHECK(!MayAsk(asks, 100.0 + kCastWindow - 0.1));
  CHECK(MayAsk(asks, 100.0 + kCastWindow));   // the window has passed: counted anew
  Asked(&asks, 100.0 + kCastWindow);
  CHECK(MayAsk(asks, 101.0 + kCastWindow));
  // A failure holds through a new window too.
  AskFailed(&asks, 400.0);
  CHECK(!MayAsk(asks, 400.0 + kCastRetry - 0.1));
  CHECK(MayAsk(asks, 400.0 + kCastRetry));
}

// Nothing is asked of a level that has only just come: the person's own soldier must have been
// the same one for a while. Another one than before means the level came anew (a death, a
// checkpoint loaded again), and what was read of it earlier is stale.
void TestTheLevelMustStandBeforeItIsAsked() {
  LevelWatch watch;
  bool again = true;
  CHECK(!LevelStands(&watch, 0, 10.0, &again) && !again);     // no soldier of the person's: no level
  CHECK(!LevelStands(&watch, 0xA0, 11.0, &again) && again);   // there he is: the level is to be read
  CHECK(!LevelStands(&watch, 0xA0, 11.0 + kLevelSettle - 0.1, &again) && !again);
  CHECK(LevelStands(&watch, 0xA0, 11.0 + kLevelSettle, &again) && !again);
  CHECK(LevelStands(&watch, 0xA0, 60.0, &again) && !again);
  // Loaded again: a while with none, then another soldier.
  CHECK(!LevelStands(&watch, 0, 61.0, &again) && !again);
  CHECK(!LevelStands(&watch, 0xB0, 63.0, &again) && again);
  CHECK(!LevelStands(&watch, 0xB0, 64.0, &again) && !again);
  CHECK(LevelStands(&watch, 0xB0, 63.0 + kLevelSettle, &again) && !again);
  // None found, then one at the same place in memory: he may be another level's all the same.
  CHECK(!LevelStands(&watch, 0, 81.0, &again) && !again);
  CHECK(!LevelStands(&watch, 0xB0, 82.0, &again) && again);
  CHECK(!LevelStands(&watch, 0xB0, 82.0 + kLevelSettle - 0.1, &again) && !again);
  CHECK(LevelStands(&watch, 0xB0, 82.0 + kLevelSettle, &again) && !again);
}

// A look at the level's soldiers can be cut short (the game's list changed while it was read), so
// one look that does not find a soldier proves nothing. An actor's soldier is taken for gone when
// two looks running did not find him; and a soldier a look did not find is given to nobody, and
// keeps his spawner from taking anybody away (it would take him along).
void TestOneLookThatMissesASoldierProvesNothing() {
  GoneWatch watch;
  LookForGone(&watch, {3});
  CHECK(!Gone(watch, 3));
  LookForGone(&watch, {3});
  CHECK(Gone(watch, 3));
  CHECK(!Gone(watch, 4));   // never missed
  LookForGone(&watch, {});  // found again
  CHECK(!Gone(watch, 3));
  LookForGone(&watch, {3, 4});
  CHECK(!Gone(watch, 3) && !Gone(watch, 4));   // counted anew
  LookForGone(&watch, {4});
  CHECK(!Gone(watch, 3) && Gone(watch, 4));

  const std::string enemy = kEnemyKit;
  // The actor's soldier 0xA1 was not found at this look, so the actor seems to have none (and is
  // not yet without one: no kit). 0xB7 is spare, on the same spawner.
  std::vector<CastActor> actors = {{1, "", 0}};
  std::vector<CastSoldier> made = {{0xA1, enemy, 0x30, true}, {0xB7, enemy, 0x30, true}};
  made[0].unseen = true;
  CHECK(PlanCast(actors, made, 0).unspawn.empty());
  made[0].unseen = false;   // found, and nobody's: both go
  CHECK(PlanCast(actors, made, 0).unspawn.size() == 1);
  // One a look did not find is not given: the actor waits for a look that finds him, or has one
  // made when there is no other.
  actors[0].kit = enemy;
  made[0].unseen = true;
  CastPlan plan = PlanCast(actors, made, 0);
  CHECK(plan.give_item == 1 && plan.give_soldier == 0xB7);
  made[1].unseen = true;
  plan = PlanCast(actors, made, 0);
  CHECK(plan.give_item == 0 && plan.make_item == 1);
}

// The server soldier a client soldier is (PairServer). Two soldiers made one after the other from
// one spawner had their halves crossed: the actor's client was paired with the spare's server, so
// the keeper and the cues went to the spare on the mark while the actor's own soldier was taken by
// the level 150 m away.
constexpr uint64_t kActorClient = 0xA1, kActorServer = 0x5A1;
constexpr uint64_t kSpareClient = 0xA2, kSpareServer = 0x5A2;
constexpr uint64_t kLevelClient = 0xB1, kLevelServer = 0x5B1;

std::vector<ServerAt> TwoMadeAndOneOfTheLevel() {
  return {{kActorServer, {150, 0, 0}}, {kSpareServer, {0, 0, 0.2f}}, {kLevelServer, {40, 0, 0}}};
}
const std::vector<MadePair> kMade = {{kSpareClient, kSpareServer}, {kActorClient, kActorServer}};

void TestASoldierTheStageMadeIsHisOwnServersWhateverIsNearer() {
  const float at_the_mark[3] = {0, 0, 0};
  const std::map<uint64_t, uint64_t> crossed = {{kActorClient, kSpareServer}, {kSpareClient, kActorServer}};
  CHECK(PairServer(kActorClient, at_the_mark, kMade, crossed, TwoMadeAndOneOfTheLevel(), 0.5f) == kActorServer);
  CHECK(PairServer(kActorClient, at_the_mark, kMade, {}, TwoMadeAndOneOfTheLevel(), 0.5f) == kActorServer);
  const float far_away[3] = {150, 0, 0};
  CHECK(PairServer(kSpareClient, far_away, kMade, crossed, TwoMadeAndOneOfTheLevel(), 0.5f) == kSpareServer);
}

void TestASoldierTheStageMadeWhoseServerIsGoneHasNone() {
  const float at_the_mark[3] = {0, 0, 0};
  const std::vector<ServerAt> without_his = {{kSpareServer, {0, 0, 0.2f}}, {kLevelServer, {40, 0, 0}}};
  CHECK(PairServer(kActorClient, at_the_mark, kMade, {}, without_his, 0.5f) == 0);
}

void TestALevelSoldierIsNeverPairedWithOneTheStageMade() {
  const float beside_the_spare[3] = {0, 0, 0.1f};
  CHECK(PairServer(kLevelClient, beside_the_spare, kMade, {}, TwoMadeAndOneOfTheLevel(), 0.5f) == 0);
  const std::map<uint64_t, uint64_t> wrong = {{kLevelClient, kSpareServer}};
  CHECK(PairServer(kLevelClient, beside_the_spare, kMade, wrong, TwoMadeAndOneOfTheLevel(), 0.5f) == 0);
}

void TestALevelSoldierKeepsHisPairOrTakesTheNearestFreeServer() {
  const float at[3] = {40, 0, 0.3f};
  CHECK(PairServer(kLevelClient, at, kMade, {}, TwoMadeAndOneOfTheLevel(), 0.5f) == kLevelServer);
  const float wandered[3] = {45, 0, 0};
  const std::map<uint64_t, uint64_t> paired = {{kLevelClient, kLevelServer}};
  CHECK(PairServer(kLevelClient, wandered, kMade, paired, TwoMadeAndOneOfTheLevel(), 0.5f) == kLevelServer);
  CHECK(PairServer(kLevelClient, wandered, kMade, {}, TwoMadeAndOneOfTheLevel(), 0.5f) == 0);
  const std::map<uint64_t, uint64_t> taken = {{0xC1, kLevelServer}};
  CHECK(PairServer(kLevelClient, at, kMade, taken, TwoMadeAndOneOfTheLevel(), 0.5f) == 0);
}

// How a mark that a cue takes along is followed (CarryTravel). By teleports alone the actor's
// stumble stuttered: each came on his brain's update, and his client half went back and forth
// between them.
TravelStep Stepped(float moved, float turned = 0, float off = 0, float turned_off = 0) {
  TravelStep step;
  step.moved = moved;
  step.turned = turned;
  step.off = off;
  step.turned_off = turned_off;
  return step;
}

void TestATravellingMarkIsFollowedSmoothlyStepByStep() {
  TravelStep fall;
  fall.height_off = 1.6f;
  CHECK(CarryTravel(fall) == Carry::Glide);
  fall.height_off = 0.01f;
  CHECK(CarryTravel(fall) == Carry::Nothing);
  fall.moved = 0.02f;
  fall.below_floor = 0.15f;
  CHECK(CarryTravel(fall) == Carry::Glide);
  fall.below_floor = 0.16f;
  CHECK(CarryTravel(fall) == Carry::Jump);
  fall.moved = 0;
  fall.below_floor = 2.6f;
  CHECK(CarryTravel(fall) == Carry::Jump);
  CHECK(CarryTravel(Stepped(0.01f)) == Carry::Glide);
  CHECK(CarryTravel(Stepped(0.002f)) == Carry::Glide);   // a slow film: millimetres a frame
  CHECK(CarryTravel(Stepped(0.0005f)) == Carry::Nothing);
  CHECK(CarryTravel(Stepped(0, 0.003f)) == Carry::Glide);
  CHECK(CarryTravel(Stepped(0, 0.001f)) == Carry::Nothing);
  CHECK(CarryTravel(Stepped(0.4f, 0.5f)) == Carry::Glide);
}

void TestAMarkThatJumpsIsATeleport() {
  CHECK(CarryTravel(Stepped(0.6f)) == Carry::Jump);   // the playhead taken elsewhere by hand
  CHECK(CarryTravel(Stepped(0, 0, 0.8f)) == Carry::Jump);   // he is far from it for another reason
}

void TestOneLeftShortOfAStillMarkIsCarriedAgain() {
  CHECK(CarryTravel(Stepped(0, 0, 0.06f)) == Carry::Glide);
  CHECK(CarryTravel(Stepped(0, 0, 0.03f)) == Carry::Nothing);
  CHECK(CarryTravel(Stepped(0, 0, 0, 0.03f)) == Carry::Glide);
  CHECK(CarryTravel(Stepped(0, 0, 0, 0.01f)) == Carry::Nothing);
}

// Regression (2026-12-08): after a jump of more than 2 m his motion machine's place was refused for
// good, so every glide was a teleport and the game pulled him back to the old place each tick. Read,
// the place must stand near him; written back where he is to go, it may have been left far behind.
void TestAPlaceLeftBehindIsWrittenBack() {
  const float he[3] = {-964.44f, 199.11f, 171.12f};
  const float near[3] = {-963.0f, 199.11f, 171.5f};
  const float behind[3] = {-962.53f, 199.11f, 168.76f};   // 3 m off, as the log had it
  const float lost[3] = {0.0f, 200.0f, 0.0f};
  CHECK(SlotNearEnough(near, he, false));
  CHECK(SlotNearEnough(near, he, true));
  CHECK(!SlotNearEnough(behind, he, false));
  CHECK(SlotNearEnough(behind, he, true));
  CHECK(!SlotNearEnough(lost, he, true));   // not his: nowhere near
  const float nan[3] = {std::nanf(""), 0.0f, 0.0f};
  CHECK(!SlotNearEnough(nan, he, true));
}

}  // namespace

// Regression (2026-12-08, seen in the log): while a take was recorded the keeper let the actors go, and
// the level's Player state took them about 136 m to the person; a take beside an actor had nobody beside
// it. The director keeps them on their marks while the free camera flies and while a take is recorded.
void TestActorsAreKeptWhileATakeIsRecorded() {
  CHECK(KeepsActors(true, false));
  CHECK(KeepsActors(false, true));
  CHECK(!KeepsActors(false, false));
}

// Recast: an actor given another kind lets go of the soldier the director made for his old one, and
// the keeper makes him one of his new kind; an undo gives the old kind back the same way. One of
// the level's own soldiers, or an actor of no kind, keeps whoever he has: nothing says that soldier
// is of another kind.
void TestAnActorRecastLetsGoOfASoldierOfAnotherKind() {
  const char* assault = "Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Assault_M01";
  const char* medic = "Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Medic_M01";
  CHECK(LetGoOfSoldier(medic, true, assault));     // made as an assault, now a medic
  CHECK(!LetGoOfSoldier(assault, true, assault));  // of his kind
  CHECK(!LetGoOfSoldier("", true, assault));       // no kind: whoever he has
  CHECK(!LetGoOfSoldier(medic, false, ""));        // one of the level's: not known to be another kind
  CHECK(!LetGoOfSoldier(medic, true, ""));         // made, but of a kind not known
}

// Regression (2026-12-10): ServerDiceAISpawnerEntity stops building soldiers once it has 4 living
// soldiers (pending=0). ChooseSlot spreads spawns across spawners with fewer living soldiers, avoids
// full spawners (>= kSpawnerMaxAlive), and honors the `skip` list of spawners that refused.
void TestSpawnersSpreadBelowCapAndHonorSkipList() {
  const std::string ordinary = "Game/GlacierSP/Kits/Friendlies_Assault_US";
  const std::string wanted = "Game/GlacierSP/Kits/Squad_Assault_M09";
  SpawnerSlot full{0x100, ordinary, 4, 3, true, Arms::Armed, Kits::Given, false};
  SpawnerSlot busy{0x200, ordinary, 2, 1, true, Arms::Armed, Kits::Given, false};
  SpawnerSlot light{0x300, ordinary, 1, 0, true, Arms::Armed, Kits::Given, false};
  SlotChoice choice;
  // Never pick the full (alive=4) spawner when lighter ones exist; prefer alive=1 over alive=2.
  CHECK(ChooseSlot({full, busy, light}, wanted, &choice));
  CHECK(choice.spawner == 0x300);
  // Skipping 0x300 falls back to 0x200 (alive=2), still avoiding full 0x100 (alive=4).
  CHECK(ChooseSlot({full, busy, light}, wanted, {0x300}, &choice));
  CHECK(choice.spawner == 0x200);
  // Skipping both light ones falls back to 0x100; skipping all returns false.
  CHECK(ChooseSlot({full, busy, light}, wanted, {0x300, 0x200}, &choice));
  CHECK(choice.spawner == 0x100);
  CHECK(!ChooseSlot({full, busy, light}, wanted, {0x300, 0x200, 0x100}, &choice));
}

void TestReclaimSpawnerPicksUnusedAmbientSlotWhenPoolFull() {
  const std::string ordinary = "Game/GlacierSP/Kits/Friendlies_Assault_US";
  const std::string squad = "Game/GlacierSP/Kits/Squad_Recon_M01";
  const SpawnerSlot empty{0x10, ordinary, 0, 0, true};
  const SpawnerSlot film{0x20, ordinary, 2, 1, true};         // has one of the director's actors: never touch
  const SpawnerSlot squad_slot{0x30, squad, 1, 0, true};      // special story spawner
  const SpawnerSlot ambient_big{0x40, ordinary, 4, 0, true};  // ordinary ambient, 4 soldiers
  const SpawnerSlot ambient_one{0x50, ordinary, 1, 0, true};  // ordinary ambient, 1 soldier (preferred)
  const std::vector<SpawnerSlot> slots = {empty, film, squad_slot, ambient_big, ambient_one};
  CHECK(ChooseReclaimSpawner(slots) == 0x50);
  CHECK(ChooseReclaimSpawner(slots, {0x50}) == 0x40);
  CHECK(ChooseReclaimSpawner(slots, {0x50, 0x40}) == 0x30);
  CHECK(ChooseReclaimSpawner(slots, {0x50, 0x40, 0x30}) == 0);  // never touches `film` (ours=1) or `empty`
}

int main() {
  TestReclaimSpawnerPicksUnusedAmbientSlotWhenPoolFull();
  TestSpawnersSpreadBelowCapAndHonorSkipList();
  TestAnActorRecastLetsGoOfASoldierOfAnotherKind();
  TestAPlaceLeftBehindIsWrittenBack();
  TestASoldierTheStageMadeIsHisOwnServersWhateverIsNearer();
  TestASoldierTheStageMadeWhoseServerIsGoneHasNone();
  TestALevelSoldierIsNeverPairedWithOneTheStageMade();
  TestALevelSoldierKeepsHisPairOrTakesTheNearestFreeServer();
  TestALineOfSightGoesThroughThePointClicked();
  TestTheRingLiesOnTheGroundWhateverTheRoll();
  TestAFigureStandsOnItsSpot();
  TestAKindOfSoldierIsNamedAfterItsKit();
  TestASoldierOfAChosenKindComesFromASpawnerOfIt();
  TestTheCatalogOffersTheCampaignsKits();
  TestWhatASpawnerGivesIsLearnedByLooking();
  TestANewSoldierComesFromTheBestSlot();
  TestTheLevelsOrdinarySpawnersComeBeforeAnyOther();
  TestEachNewSoldierGetsASpawnerOfHisOwnWhileThereIsOne();
  TestASpawnerWhoseSoldiersWalkAPathComesAfterTheOtherOrdinaryOnes();
  TestASoldierOnAPathHasItsFollowingPaused();
  TestThePersonsOwnSoldierIsFoundWhenTheGamesPointerIsStale();
  TestWhetherASpawnerGivesTheKitAskedIsLearnedByLooking();
  TestANewSoldierComesFromASpawnerThatGivesHisKit();
  TestASoldierWhoCameOutWrongIsMadeAgainElsewhere();
  TestASoldierIsNotMadeAgainAwayFromTheOrdinarySpawnersForHisWeapon();
  TestAWeaponPutAwayForAStateOfTheLevelsSaysNothingOfTheSpawner();
  TestTheLevelsOrdinarySoldierIsTheKitMostSpawnersGive();
  TestASpawnerTakesAwayOnlyTheDirectorsOwn();
  TestTheCastFollowsTheFilm();
  TestASpareSoldierStaysAWhile();
  TestATakeShowsTheFilmsCastAndTheLevel();
  TestARequestIsNotRepeatedWithoutEnd();
  TestTheLevelMustStandBeforeItIsAsked();
  TestOneLookThatMissesASoldierProvesNothing();
  TestAHeadingIsTheRotationTheGameKeeps();
  TestAnActorCanBeTurnedTowardAPoint();
  TestHeadingsAreComparedTheShortWayRound();
  TestTheKeeperReleasesASoldierTheLevelKeepsTakingBack();
  TestASoldierOfTheDirectorsOwnIsNeverReleased();
  TestAPinnedSoldierIsNotSettledForever();
  TestTheAimIsKeptAsAYawOfItsOwn();
  TestTheReleaseIsAFlinchWhereHeStands();
  TestAStateTheDirectorDidNotPlayIsTheLevels();
  TestACueThatIsOverIsTakenOutOfTheMailbox();
  TestAWalkIsToldFromAFallAndFromStandingStill();
  TestAWalkIsLookedForInTheWorldsOwnTime();
  TestWhatLiesInAMailboxIsAskedOutOnceWhileTheWorldStands();
  TestASoldierJustPlacedIsSettledOneThingAtATime();
  TestASoldierJustMadeIsStilledOnceWhetherHeWalksOrNot();
  TestSettlingGivesUpRatherThanGoOnForEver();
  TestANewSoldiersMailboxIsLookedAtOften();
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
  TestASoldierALookCutShortDidNotReachStaysTheDirectorsToDraw();
  TestAClearKeepsEveryActorsSoldierWhateverALookFound();
  TestPlusTakesTheSoldierInTheMiddleOfThePicture();
  TestASoldierOutOfThePictureIsNotTaken();
  TestOfTwoInTheMiddleTheNearerIsTaken();
  TestTheMiddleFollowsTheCamera();
  TestATravellingMarkIsFollowedSmoothlyStepByStep();
  TestAMarkThatJumpsIsATeleport();
  TestOneLeftShortOfAStillMarkIsCarriedAgain();
  TestActorsAreKeptWhileATakeIsRecorded();
  bf6d::SeekSettle seek;
  seek.Start(1.0);
  CHECK(!seek.Waiting(1.01, 0.08));
  seek.Start(2.0);
  CHECK(seek.Waiting(2.01, 23.19));
  CHECK(seek.Waiting(2.04, 0.01));
  CHECK(seek.Waiting(2.06, 23.19));
  CHECK(seek.Waiting(2.09, 0.01));
  CHECK(seek.Waiting(2.12, 0.01));
  CHECK(!seek.Waiting(2.15, 0.01));
  seek.Start(3.0);
  CHECK(seek.Waiting(3.1, 30));
  CHECK(!seek.Waiting(5.5, 30));
  seek.Start(6.0);
  CHECK(!seek.Waiting(6.01, 0));
  // ActorPosedWithin: horizontal + wrapped yaw check for export readback barrier.
  {
    const float w[3] = {-1100.0f, 199.1f, 240.0f};
    const float near[3] = {-1100.10f, 199.5f, 240.05f};
    const float far[3] = {-1100.20f, 199.1f, 240.0f};
    const float bad[3] = {std::nanf(""), 199.1f, 240.0f};
    CHECK(ActorPosedWithin(w, 1.0f, true, near, 1.05f));
    CHECK(!ActorPosedWithin(w, 1.0f, true, far, 1.0f));
    CHECK(!ActorPosedWithin(w, 1.0f, true, near, 1.30f));
    CHECK(ActorPosedWithin(w, 1.0f, false, near, 3.0f));       // unfaced ignores yaw
    CHECK(ActorPosedWithin(w, 3.10f, true, near, -3.14f));     // wraps across +-pi (0.043 rad)
    CHECK(!ActorPosedWithin(w, 1.0f, true, bad, 1.0f));
  }
  return test::Finish("cast_tests");
}
