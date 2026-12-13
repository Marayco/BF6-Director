#include "core/walk_plan.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "check.h"
#include "core/cast.h"
#include "core/anim_names.h"
#include "core/performance.h"

#define CHECK_EQ(a, b) CHECK((a) == (b))
#define CHECK_NEAR(a, b, e) CHECK(std::fabs(static_cast<double>(a) - static_cast<double>(b)) <= (e))

using namespace bf6d;

namespace {

constexpr float kPi = 3.14159265f;

GaitTiming Timing(float speed, float delay, float up, float down) {
  GaitTiming t;
  t.speed = speed;
  t.delay = delay;
  t.speed_up = up;
  t.slow_down = down;
  return t;
}

GaitTable Table() {
  GaitTable table;
  table.walk = Timing(1.5f, 0.2f, 0.6f, 0.4f);
  table.run = Timing(4.5f, 0.2f, 0.8f, 0.6f);
  table.crouch = Timing(1.0f, 0.2f, 0.5f, 0.3f);
  return table;
}

Walk MakeWalk(int start, Gait gait, std::vector<WalkPoint> points) {
  Walk walk;
  walk.start = start;
  walk.gait = gait;
  walk.points = std::move(points);
  return walk;
}

float Wrap(float a) { return std::remainder(a, 2 * kPi); }

void GaitsHaveNamesAndTheGamesSpeeds() {
  Gait gait = Gait::Run;
  CHECK(GaitFromName("walk", &gait));
  CHECK(gait == Gait::Walk);
  CHECK(GaitFromName("run", &gait));
  CHECK(gait == Gait::Run);
  CHECK(GaitFromName("crouch", &gait));
  CHECK(gait == Gait::Crouch);
  CHECK(GaitFromName("crouching", &gait));
  CHECK(gait == Gait::Crouch);
  CHECK(!GaitFromName("crawl", &gait));   // no prone cycle: not a gait
  CHECK(std::string(GaitName(Gait::Walk)) == "walk");
  CHECK(std::string(GaitName(Gait::Run)) == "run");
  CHECK(std::string(GaitName(Gait::Crouch)) == "crouch");
  // The order a click on a walk's gait goes through.
  CHECK(NextGait(Gait::Walk) == Gait::Run);
  CHECK(NextGait(Gait::Run) == Gait::Crouch);
  CHECK(NextGait(Gait::Crouch) == Gait::Walk);
  // The path follower's DesiredMoveSpeed.
  CHECK_EQ(GaitMoveSpeed(Gait::Walk), 3);
  CHECK_EQ(GaitMoveSpeed(Gait::Run), 4);
}

void APathIsMeasuredAlongTheGround() {
  const WalkPoint from{0, 0, 0};
  CHECK_NEAR(PathLength(from, {{3, 0, 4}}), 5.0, 1e-5);
  // Heights do not count: the speed is measured along the ground.
  CHECK_NEAR(PathLength(from, {{3, 10, 4}}), 5.0, 1e-5);
  CHECK_NEAR(PathLength(from, {{3, 0, 4}, {3, 0, 10}}), 11.0, 1e-5);
  CHECK_NEAR(PathLength(from, {}), 0.0, 1e-9);
}

void AWalkLastsItsStartItsCruiseAndItsStop() {
  // T(L) = delay + speed_up / 2 + L / v + slow_down / 2.
  const GaitTiming t = Timing(2.0f, 0.2f, 0.6f, 0.4f);
  CHECK_NEAR(WalkSeconds(10.0, t), 0.2 + 0.3 + 5.0 + 0.2, 1e-6);
  CHECK_NEAR(WalkSeconds(20.0, t), 0.2 + 0.3 + 10.0 + 0.2, 1e-6);
  CHECK_NEAR(WalkSeconds(0.0, t), 0.0, 1e-9);
  // The longer the path, the longer the walk ("it shows on the timeline as the path gets longer").
  double last = 0;
  for (double metres = 0.05; metres < 30; metres += 0.37) {
    const double seconds = WalkSeconds(metres, t);
    CHECK(seconds > last);
    last = seconds;
  }
  // A run of the same path is shorter ("each walking or running animation changes how long").
  const GaitTable table = Table();
  CHECK(WalkSeconds(12.0, table[Gait::Run]) < WalkSeconds(12.0, table[Gait::Walk]));
}

void HeGathersSpeedCruisesAndComesToAStand() {
  const GaitTiming t = Timing(2.0f, 0.2f, 0.6f, 0.4f);
  const double metres = 10.0;
  const double total = WalkSeconds(metres, t);
  CHECK_NEAR(DistanceAt(0.0, metres, t), 0.0, 1e-9);
  CHECK_NEAR(DistanceAt(0.1, metres, t), 0.0, 1e-9);   // still standing
  CHECK_NEAR(DistanceAt(total, metres, t), metres, 1e-6);
  CHECK_NEAR(DistanceAt(total + 5, metres, t), metres, 1e-9);
  CHECK_NEAR(DistanceAt(-1.0, metres, t), 0.0, 1e-9);
  // Never back, and at full speed in the middle.
  double last = 0;
  for (double s = 0; s <= total + 0.5; s += 0.01) {
    const double d = DistanceAt(s, metres, t);
    CHECK(d >= last - 1e-9);
    CHECK(d <= metres + 1e-9);
    last = d;
  }
  const double mid = total * 0.5;
  CHECK_NEAR((DistanceAt(mid + 0.05, metres, t) - DistanceAt(mid - 0.05, metres, t)) / 0.1, 2.0, 1e-4);
  // A step too short to reach full speed still ends where it should, when it should.
  const double short_walk = 0.3;
  const double short_total = WalkSeconds(short_walk, t);
  CHECK(short_total > t.delay);
  CHECK_NEAR(DistanceAt(short_total, short_walk, t), short_walk, 1e-6);
  CHECK(DistanceAt(short_total * 0.6, short_walk, t) > 0);
  CHECK(DistanceAt(short_total * 0.6, short_walk, t) < short_walk);
  // Where a walk is just long enough to reach full speed, short and long agree.
  const double edge = 2.0 * (0.6 + 0.4) / 2.0;
  CHECK_NEAR(WalkSeconds(edge - 1e-4, t), WalkSeconds(edge + 1e-4, t), 1e-3);
  // A gait with no start or stop of its own is distance over speed.
  const GaitTiming flat = Timing(3.0f, 0, 0, 0);
  CHECK_NEAR(WalkSeconds(9.0, flat), 3.0, 1e-6);
  CHECK_NEAR(DistanceAt(1.0, 9.0, flat), 3.0, 1e-6);
}

void APlaceAlongThePathFacesTheWayHeGoes() {
  const WalkPoint from{0, 1, 0};
  const std::vector<WalkPoint> points = {{10, 1, 0}, {10, 3, 10}};
  OnPath at = AlongPath(from, points, 0.0);
  CHECK_NEAR(at.position[0], 0, 1e-5);
  CHECK_NEAR(at.position[1], 1, 1e-5);
  // Going along +x: forward is (-sin h, 0, -cos h), so h = -pi/2.
  at = AlongPath(from, points, 4.0);
  CHECK_NEAR(at.position[0], 4, 1e-5);
  CHECK_NEAR(at.position[2], 0, 1e-5);
  CHECK_NEAR(Wrap(at.heading - (-kPi / 2)), 0, 1e-4);
  // Along +z, the height following the points: h = pi.
  at = AlongPath(from, points, 15.0);
  CHECK_NEAR(at.position[0], 10, 1e-5);
  CHECK_NEAR(at.position[1], 2, 1e-5);
  CHECK_NEAR(at.position[2], 5, 1e-5);
  CHECK_NEAR(Wrap(at.heading - kPi), 0, 1e-4);
  // At the end, and past it: the last point, facing the last way.
  at = AlongPath(from, points, 25.0);
  CHECK_NEAR(at.position[0], 10, 1e-5);
  CHECK_NEAR(at.position[2], 10, 1e-5);
  CHECK_NEAR(Wrap(at.heading - kPi), 0, 1e-4);
  // He turns round a corner, not on it: halfway at the corner itself, and without a jump.
  // From -pi/2 (+x) to pi (+z) the short way round: halfway is -3pi/4, along (1, 0, 1).
  at = AlongPath(from, points, 10.0);
  CHECK_NEAR(Wrap(at.heading - (-3 * kPi / 4)), 0, 0.05);
  float last = AlongPath(from, points, 9.0).heading;
  for (double m = 9.0; m <= 11.0; m += 0.02) {
    const float h = AlongPath(from, points, m).heading;
    CHECK(std::fabs(Wrap(h - last)) < 0.1f);
    last = h;
  }
  // A path of no points: where he stands, the way he faced is not known here (0).
  at = AlongPath(from, {}, 3.0);
  CHECK_NEAR(at.position[0], 0, 1e-6);
  CHECK_NEAR(at.position[1], 1, 1e-6);
}

void ThePointsStillAhead() {
  const WalkPoint from{0, 0, 0};
  const std::vector<WalkPoint> points = {{5, 0, 0}, {5, 0, 5}, {10, 0, 5}};
  CHECK_EQ(PointsAhead(from, points, 0.0).size(), size_t{3});
  CHECK_EQ(PointsAhead(from, points, 4.0).size(), size_t{3});
  const std::vector<WalkPoint> on = PointsAhead(from, points, 6.0);
  CHECK_EQ(on.size(), size_t{2});
  CHECK_NEAR(on[0][2], 5, 1e-6);
  CHECK_EQ(PointsAhead(from, points, 14.0).size(), size_t{1});
  CHECK_EQ(PointsAhead(from, points, 15.0).size(), size_t{0});
  CHECK_EQ(PointsAhead(from, points, 99.0).size(), size_t{0});
}

void WalksAreBlocksOnTheTimelineEachFromWhereTheLastEnded() {
  const GaitTable table = Table();
  const WalkPoint mark{0, 0, 0};
  std::vector<Walk> walks = {MakeWalk(60, Gait::Walk, {{9, 0, 0}}), MakeWalk(600, Gait::Run, {{9, 0, 9}})};
  const std::vector<WalkBlock> blocks = WalkBlocks(walks, mark, 0.0f, 60, table);
  CHECK_EQ(blocks.size(), size_t{2});
  CHECK_EQ(blocks[0].start, 60);
  CHECK_NEAR(blocks[0].metres, 9.0, 1e-5);
  CHECK_NEAR(blocks[0].seconds, WalkSeconds(9.0, table.walk), 1e-6);
  CHECK_EQ(blocks[0].frames, static_cast<int>(std::ceil(blocks[0].seconds * 60 - 1e-9)));
  // The second sets off where the first left him, facing the way he went.
  CHECK_NEAR(blocks[1].from[0], 9, 1e-6);
  CHECK_NEAR(blocks[1].from[2], 0, 1e-6);
  CHECK_NEAR(Wrap(blocks[1].from_heading - (-kPi / 2)), 0, 1e-4);
  CHECK_NEAR(blocks[1].metres, 9.0, 1e-5);
  CHECK_NEAR(blocks[1].seconds, WalkSeconds(9.0, table.run), 1e-6);
  // Where the time is.
  CHECK_EQ(WalkAt(blocks, 59.9), -1);
  CHECK_EQ(WalkAt(blocks, 60.0), 0);
  CHECK_EQ(WalkAt(blocks, 60.0 + blocks[0].frames - 0.01), 0);
  CHECK_EQ(WalkAt(blocks, 60.0 + blocks[0].frames), -1);
  CHECK_EQ(WalkAt(blocks, 600.5), 1);
  // A walk with no points yet is a frame long and goes nowhere.
  const std::vector<WalkBlock> empty = WalkBlocks({MakeWalk(10, Gait::Walk, {})}, mark, 0.0f, 60, table);
  CHECK_EQ(empty[0].frames, 1);
  CHECK_NEAR(empty[0].metres, 0, 1e-9);
}

void WhereHeStandsAtAnyTime() {
  const GaitTable table = Table();
  const WalkPoint mark{1, 0, 1};
  const float facing = 0.7f;
  std::vector<Walk> walks = {MakeWalk(60, Gait::Walk, {{11, 0, 1}}), MakeWalk(1200, Gait::Run, {{11, 0, 11}})};
  const std::vector<WalkBlock> blocks = WalkBlocks(walks, mark, facing, 60, table);
  // On his mark, the way he faces, until he sets off.
  Stand s = StandAt(walks, mark, facing, 0.0, 60, table);
  CHECK_EQ(s.walk, -1);
  CHECK_NEAR(s.position[0], 1, 1e-6);
  CHECK_NEAR(s.heading, facing, 1e-6);
  s = StandAt(walks, mark, facing, 60.0, 60, table);   // setting off: not moved yet
  CHECK_EQ(s.walk, 0);
  CHECK_NEAR(s.position[0], 1, 1e-6);
  // Halfway through the walk's time, past halfway along it (he started slow, stops slower).
  const double half = 60.0 + blocks[0].seconds * 60 * 0.5;
  s = StandAt(walks, mark, facing, half, 60, table);
  CHECK_EQ(s.walk, 0);
  CHECK(s.position[0] > 1 && s.position[0] < 11);
  CHECK_NEAR(s.metres, DistanceAt(blocks[0].seconds * 0.5, 10.0, table.walk), 1e-4);
  CHECK_NEAR(Wrap(s.heading - (-kPi / 2)), 0, 1e-4);
  // At its end, and until the next: the last point, facing the way he went.
  s = StandAt(walks, mark, facing, 60.0 + blocks[0].frames + 5, 60, table);
  CHECK_EQ(s.walk, -1);
  CHECK_NEAR(s.position[0], 11, 1e-5);
  CHECK_NEAR(Wrap(s.heading - (-kPi / 2)), 0, 1e-4);
  // The second walk from there; after it, at its end.
  s = StandAt(walks, mark, facing, 1200.0 + blocks[1].frames * 0.5, 60, table);
  CHECK_EQ(s.walk, 1);
  CHECK_NEAR(s.position[0], 11, 1e-5);
  CHECK(s.position[2] > 1 && s.position[2] < 11);
  s = StandAt(walks, mark, facing, 99999.0, 60, table);
  CHECK_NEAR(s.position[2], 11, 1e-5);
  CHECK_NEAR(Wrap(s.heading - kPi), 0, 1e-4);
  // No walks: his mark.
  s = StandAt({}, mark, facing, 500.0, 60, table);
  CHECK_NEAR(s.position[0], 1, 1e-6);
  CHECK_NEAR(s.heading, facing, 1e-6);
}

void WalksStayInOrderAndApart() {
  const GaitTable table = Table();
  const WalkPoint mark{0, 0, 0};
  std::vector<Walk> walks;
  CHECK_EQ(PlaceWalk(&walks, MakeWalk(300, Gait::Walk, {{0, 0, 3}}), mark, 0.0f, 60, table), 0);
  CHECK_EQ(PlaceWalk(&walks, MakeWalk(0, Gait::Walk, {{6, 0, 0}}), mark, 0.0f, 60, table), 0);
  CHECK_EQ(walks[0].start, 0);
  CHECK_EQ(walks[1].start, 300);
  // A walk that would set off before the last has ended sets off where it ends.
  const int index = PlaceWalk(&walks, MakeWalk(100, Gait::Walk, {{0, 0, 0}}), mark, 0.0f, 60, table);
  CHECK_EQ(index, 1);
  std::vector<WalkBlock> blocks = WalkBlocks(walks, mark, 0.0f, 60, table);
  CHECK_EQ(blocks[1].start, std::max(100, blocks[0].start + blocks[0].frames));
  for (size_t i = 1; i < blocks.size(); ++i) CHECK(blocks[i].start >= blocks[i - 1].start + blocks[i - 1].frames);
  // The path of the first grows: it lasts longer, and the walks after it move on with it.
  walks[0].points.push_back({6, 0, 30});
  SettleWalks(&walks, mark, 0.0f, 60, table);
  blocks = WalkBlocks(walks, mark, 0.0f, 60, table);
  CHECK(blocks[0].frames > 300);
  for (size_t i = 1; i < blocks.size(); ++i) CHECK(blocks[i].start >= blocks[i - 1].start + blocks[i - 1].frames);
  // A run of it is shorter, and the walks after it keep their places then.
  const int before = blocks[1].start;
  const int walked = blocks[0].frames;
  walks[0].gait = Gait::Run;
  SettleWalks(&walks, mark, 0.0f, 60, table);
  blocks = WalkBlocks(walks, mark, 0.0f, 60, table);
  CHECK(blocks[1].start == before);
  CHECK(blocks[0].frames < walked);
  CHECK_EQ(PlaceWalk(nullptr, MakeWalk(0, Gait::Walk, {}), mark, 0.0f, 60, table), -1);
}

void AnActorsWalksGoFromHisMark() {
  const GaitTable table = Table();
  Item item;
  item.kind = ItemKind::Actor;
  item.position[0] = 2;
  item.position[1] = 0.5f;
  item.position[2] = -1;
  item.marked = true;
  item.heading = 90;   // degrees, as the film keeps it
  item.walks = {MakeWalk(30, Gait::Walk, {{2, 0.5f, 5}}), MakeWalk(600, Gait::Run, {{8, 0.5f, 5}})};
  CHECK_NEAR(MarkOf(item)[0], 2, 1e-6);
  CHECK_NEAR(MarkOf(item)[1], 0.5, 1e-6);
  CHECK_NEAR(MarkHeading(item), kPi / 2, 1e-5);
  const std::vector<WalkBlock> blocks = WalkBlocksOf(item, 60, table);
  CHECK_EQ(blocks.size(), size_t{2});
  CHECK_NEAR(blocks[0].metres, 6.0, 1e-5);
  // The shot must reach the end of the last.
  CHECK_EQ(WalksEnd(blocks), blocks[1].start + blocks[1].frames);
  CHECK_EQ(WalksEnd({}), 0);
  const Stand at = StandOf(item, 30 + blocks[0].frames + 1, 60, table);
  CHECK_NEAR(at.position[2], 5, 1e-5);
}

void APointIsPickedWhereItIsSeen() {
  CameraView view;
  view.position[0] = 0;
  view.position[1] = 2;
  view.position[2] = 0;
  view.fov = 60;
  const float aspect = 16.0f / 9.0f;
  const std::vector<Walk> walks = {MakeWalk(0, Gait::Walk, {{1, 0, -8}, {-2, 0, -12}}), MakeWalk(300, Gait::Run, {{3, 0, -6}})};
  // Where each point is in the picture, as the editor draws it.
  for (size_t w = 0; w < walks.size(); ++w) {
    for (size_t p = 0; p < walks[w].points.size(); ++p) {
      float u = 0, v = 0;
      CHECK(PictureOf(view, aspect, walks[w].points[p].data(), &u, &v));
      const WalkPick pick = WalkPointAt(walks, view, aspect, u + 0.004f, v - 0.003f, 0.012f);
      CHECK_EQ(pick.walk, static_cast<int>(w));
      CHECK_EQ(pick.point, static_cast<int>(p));
    }
  }
  // Nowhere near one: none.
  const WalkPick none = WalkPointAt(walks, view, aspect, 0.02f, 0.02f, 0.012f);
  CHECK_EQ(none.walk, -1);
  CHECK_EQ(none.point, -1);
}

// --- the game walking him, as the film goes ---

Shot ShotWith(std::vector<Walk> walks, int id = 7) {
  Shot shot;
  shot.length = 6000;
  Item item;
  item.id = id;
  item.kind = ItemKind::Actor;
  item.marked = true;
  item.walks = std::move(walks);
  shot.items.push_back(item);
  return shot;
}

uint64_t Soldier(int item) { return item == 7 ? 0xABC : 0; }

void ThePlayingFilmSendsHimOffOnceAtTheStart() {
  const GaitTable table = Table();
  const Shot shot = ShotWith({MakeWalk(60, Gait::Run, {{10, 0, 0}, {10, 0, 10}})});
  WalkFollower follower;
  CHECK(follower.Tick(shot, 0, 60, true, Soldier, table).empty());
  CHECK(!follower.Walking(7));
  std::vector<WalkOrder> orders = follower.Tick(shot, 61, 60, true, Soldier, table);
  CHECK_EQ(orders.size(), size_t{1});
  CHECK(orders[0].what == WalkOrder::What::Go);
  CHECK_EQ(orders[0].item, 7);
  CHECK_EQ(orders[0].soldier, uint64_t{0xABC});
  CHECK(orders[0].gait == Gait::Run);
  CHECK_EQ(orders[0].points.size(), size_t{2});
  CHECK(follower.Walking(7));
  // Asked once: the game walks him from there, as the film plays on frame by frame.
  for (double t = 62; t < 400; t += 1.0) CHECK(follower.Tick(shot, t, 60, true, Soldier, table).empty());
  CHECK(follower.Walking(7));
}

void AFilmThatStopsOrAWorldTooSlowHaltsHim() {
  const GaitTable table = Table();
  const Shot shot = ShotWith({MakeWalk(0, Gait::Walk, {{10, 0, 0}})});
  WalkFollower follower;
  CHECK_EQ(follower.Tick(shot, 10, 60, true, Soldier, table).size(), size_t{1});
  std::vector<WalkOrder> orders = follower.Tick(shot, 20, 60, false, Soldier, table);
  CHECK_EQ(orders.size(), size_t{1});
  CHECK(orders[0].what == WalkOrder::What::Halt);
  CHECK(!follower.Walking(7));
  // Standing, nothing more is asked: he stands where the plan has him (the keeper's).
  CHECK(follower.Tick(shot, 20, 60, false, Soldier, table).empty());
  // Played on from inside the walk: sent off from there, with the points still ahead.
  orders = follower.Tick(shot, 300, 60, true, Soldier, table);
  CHECK_EQ(orders.size(), size_t{1});
  CHECK(orders[0].what == WalkOrder::What::Go);
  const Stand at = StandAt(shot.items[0].walks, {0, 0, 0}, 0.0f, 300, 60, table);
  CHECK_NEAR(orders[0].from[0], at.position[0], 1e-4);
}

void AtTheWalksEndHeIsLetGoAfterAMoment() {
  const GaitTable table = Table();
  const Shot shot = ShotWith({MakeWalk(0, Gait::Walk, {{3, 0, 0}})});
  const std::vector<WalkBlock> blocks = WalkBlocks(shot.items[0].walks, {0, 0, 0}, 0.0f, 60, table);
  const int end = blocks[0].start + blocks[0].frames;
  WalkFollower follower;
  follower.Tick(shot, 1, 60, true, Soldier, table);
  // A moment past the end he may still be arriving: still the game's.
  CHECK(follower.Tick(shot, end + 5, 60, true, Soldier, table).empty());
  CHECK(follower.Walking(7));
  std::vector<WalkOrder> orders = follower.Tick(shot, end + 60, 60, true, Soldier, table);
  CHECK_EQ(orders.size(), size_t{1});
  CHECK(orders[0].what == WalkOrder::What::Halt);
  CHECK(!follower.Walking(7));
}

void ATimeMovedByHandSendsHimAgain() {
  const GaitTable table = Table();
  const Shot shot = ShotWith({MakeWalk(0, Gait::Walk, {{30, 0, 0}})});
  WalkFollower follower;
  CHECK_EQ(follower.Tick(shot, 1, 60, true, Soldier, table).size(), size_t{1});
  CHECK(follower.Tick(shot, 2, 60, true, Soldier, table).empty());
  // The playhead taken back (or far ahead) while it plays: he goes from where the plan has him then.
  std::vector<WalkOrder> orders = follower.Tick(shot, 600, 60, true, Soldier, table);
  CHECK_EQ(orders.size(), size_t{1});
  CHECK(orders[0].what == WalkOrder::What::Go);
  orders = follower.Tick(shot, 100, 60, true, Soldier, table);
  CHECK_EQ(orders.size(), size_t{1});
  CHECK(orders[0].what == WalkOrder::What::Go);
}

void TheNextWalkTakesOverAndLeavingLetsGo() {
  const GaitTable table = Table();
  std::vector<Walk> walks = {MakeWalk(0, Gait::Walk, {{3, 0, 0}}), MakeWalk(0, Gait::Run, {{3, 0, 9}})};
  SettleWalks(&walks, {0, 0, 0}, 0.0f, 60, table);
  const Shot shot = ShotWith(walks);
  const std::vector<WalkBlock> blocks = WalkBlocks(walks, {0, 0, 0}, 0.0f, 60, table);
  WalkFollower follower;
  CHECK_EQ(follower.Tick(shot, 1, 60, true, Soldier, table).size(), size_t{1});
  double t = 1;
  int goes = 0;
  for (; t < blocks[1].start + 10; t += 1) {
    for (const WalkOrder& order : follower.Tick(shot, t, 60, true, Soldier, table)) {
      if (order.what == WalkOrder::What::Go) {
        ++goes;
        CHECK_EQ(order.walk, 1);
        CHECK(order.gait == Gait::Run);
      }
    }
  }
  CHECK_EQ(goes, 1);
  std::vector<WalkOrder> left = follower.Leave();
  CHECK_EQ(left.size(), size_t{1});
  CHECK(left[0].what == WalkOrder::What::Halt);
  CHECK(!follower.Walking(7));
  // An actor without a soldier is asked nothing.
  const Shot other = ShotWith({MakeWalk(0, Gait::Walk, {{3, 0, 0}})}, 8);
  WalkFollower none;
  CHECK(none.Tick(other, 5, 60, true, Soldier, table).empty());
}

// Where the game has no path for him (no navmesh under the actors' marks, measured 2026-12-08: the
// follower gave status 4 within two of its updates), the walk is the plan's: the keeper glides him
// along it, and it is not asked of the game again on every tick.
void AWalkTheGameGivesUpIsGlided() {
  const GaitTable table = Table();
  const Shot shot = ShotWith({MakeWalk(0, Gait::Walk, {{30, 0, 0}})});
  WalkFollower follower;
  CHECK_EQ(follower.Tick(shot, 1, 60, true, Soldier, table).size(), size_t{1});
  CHECK(follower.Walking(7));
  follower.Refuse(7);
  CHECK(!follower.Walking(7));
  for (double t = 2; t < 300; t += 1) CHECK(follower.Tick(shot, t, 60, true, Soldier, table).empty());
  CHECK(!follower.Walking(7));
  // The time moved by hand: asked again (the game may have a path from there).
  std::vector<WalkOrder> orders = follower.Tick(shot, 900, 60, true, Soldier, table);
  CHECK_EQ(orders.size(), size_t{1});
  CHECK(orders[0].what == WalkOrder::What::Go);
  CHECK(follower.Walking(7));
  // Refusing one who is not walking changes nothing.
  WalkFollower idle;
  idle.Refuse(7);
  CHECK(!idle.Walking(7));
  CHECK_EQ(idle.Tick(shot, 1, 60, true, Soldier, table).size(), size_t{1});
  CHECK(idle.Walking(7));
}

// The plan's gaits as the game's soldiers went (W4, 2026-12-08, a made Friendlies Assault US on the
// navmesh, his AI order's speed set to the gait, arrival radius 0.1 m): straight walks of 5, 10 and
// 15 m took 2.6, 4.93 and 7.3 s walking (2.16 m/s), 2.2, 3.90 and 5.5 s running (3.06 m/s).
void TheMeasuredGaitsTakeTheTimesMeasured() {
  // Smooth cinematic stops (0.70 s walk/crouch, 0.90 s run) with the measured cruise speeds (2.16 / 3.06 m/s).
  const GaitTable gaits = MeasuredGaits();
  CHECK_NEAR(WalkSeconds(10, gaits.walk), 5.25, 0.1);
  CHECK_NEAR(WalkSeconds(5, gaits.walk), 2.94, 0.15);
  CHECK_NEAR(WalkSeconds(15, gaits.walk), 7.57, 0.15);
  CHECK_NEAR(WalkSeconds(10, gaits.run), 4.16, 0.1);
  CHECK_NEAR(WalkSeconds(5, gaits.run), 2.53, 0.15);
  CHECK_NEAR(WalkSeconds(15, gaits.run), 5.80, 0.15);
  CHECK(gaits.run.speed > gaits.walk.speed);
  CHECK(gaits.walk.slow_down >= 0.65f);
  CHECK(gaits.run.slow_down >= 0.85f);
}

// Regression (2026-12-08): a walk he is glided along (scrubbed, frozen, slowed, off the navmesh)
// moved him with his legs still. Its length on the timeline is now a clip of the gait's cycle for
// the clip follower, after his own clips, so that one of his own over the walk comes first.
void AGlidedWalkIsStridedThroughItsLength() {
  const GaitTable table = Table();
  std::vector<Walk> walks = {MakeWalk(30, Gait::Walk, {{6, 0, 0}}), MakeWalk(600, Gait::Run, {{6, 0, 12}})};
  SettleWalks(&walks, {0, 0, 0}, 0.0f, 60, table);
  CHECK(walks[0].gait == Gait::Walk);
  Shot shot = ShotWith(walks);
  Clip own;
  own.start = 40;
  own.length = 20;
  own.label = "AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Back_01";
  shot.items[0].clips.push_back(own);
  Item camera;
  camera.id = 9;
  camera.kind = ItemKind::Camera;
  shot.items.push_back(camera);
  Strides strides;
  strides.walk = "C_Walk";
  strides.run = "C_Run";
  const std::vector<WalkBlock> blocks = WalkBlocks(walks, {0, 0, 0}, 0.0f, 60, table);

  const Shot all = WithStrides(shot, 60, table, strides, [](int, int) { return true; });
  CHECK_EQ(all.items.size(), size_t{2});
  const std::vector<Clip>& clips = all.items[0].clips;
  CHECK_EQ(clips.size(), size_t{3});
  CHECK_EQ(clips[0].label, own.label);
  CHECK_EQ(clips[1].label, std::string("C_Walk"));
  CHECK_EQ(clips[1].start, blocks[0].start);
  CHECK_EQ(clips[1].length, blocks[0].frames);
  CHECK_EQ(clips[2].label, std::string("C_Run"));
  CHECK_EQ(clips[2].start, blocks[1].start);
  CHECK_EQ(clips[2].length, blocks[1].frames);
  CHECK(all.items[1].clips.empty());   // not an actor: nothing
  // His own clip over the walk comes first; the stride before and after it.
  CHECK_EQ(ClipAt(clips, 45), 0);
  CHECK_EQ(ClipAt(clips, 35), 1);
  CHECK_EQ(ClipAt(clips, 65), 1);
  CHECK_EQ(ClipAt(clips, blocks[1].start + 1.0), 2);
  CHECK_EQ(ClipAt(clips, blocks[1].start + blocks[1].frames + 1.0), -1);

  // Only the walks the game does not walk him on: the one it gave up, say.
  const Shot second = WithStrides(shot, 60, table, strides, [](int item, int walk) { return item == 7 && walk == 1; });
  CHECK_EQ(second.items[0].clips.size(), size_t{2});
  CHECK_EQ(second.items[0].clips[1].label, std::string("C_Run"));
  const Shot none = WithStrides(shot, 60, table, strides, [](int, int) { return false; });
  CHECK_EQ(none.items[0].clips.size(), size_t{1});
  // A gait without a cycle has no stride.
  Strides walk_only;
  walk_only.walk = "C_Walk";
  CHECK_EQ(WithStrides(shot, 60, table, walk_only, [](int, int) { return true; }).items[0].clips.size(), size_t{2});
}

// Which cycles are in memory changes as the game streams: in one reading the rifle's run was gone
// and the sniper's there (2026-12-08). Each gait takes the first of its cycles that can be played.
void TheFirstCycleInMemoryIsTaken() {
  const StrideCycles cycles = GameStrideCycles();
  CHECK(!cycles.walk.empty() && !cycles.run.empty());
  CHECK_EQ(cycles.walk[0], std::string("Animations/Glacier/Assets/3P/Common/Rifle/Loco/C_3P_Rifle_Stand_Walk_Fwd_01"));
  CHECK_EQ(cycles.run[0], std::string("Animations/Glacier/Assets/3P/Common/Rifle/Loco/C_3P_Rifle_Stand_Run_Fwd_01"));
  CHECK_EQ(cycles.run[1], std::string("Animations/Glacier/Assets/3P/Common/Sniper/Loco/C_3P_Sniper_Stand_Run_Fwd_01"));
  const Strides all = ChooseStrides(cycles, [](const std::string&) { return true; });
  CHECK_EQ(all.walk, cycles.walk[0]);
  CHECK_EQ(all.run, cycles.run[0]);
  const Strides no_rifle_run = ChooseStrides(cycles, [&](const std::string& path) { return path != cycles.run[0]; });
  CHECK_EQ(no_rifle_run.walk, cycles.walk[0]);
  CHECK_EQ(no_rifle_run.run, cycles.run[1]);
  const Strides none = ChooseStrides(cycles, [](const std::string&) { return false; });
  CHECK(none.walk.empty() && none.run.empty());
  CHECK(ChooseStrides(cycles, nullptr).walk.empty());
  for (const std::string& path : cycles.walk) CHECK(ClipLoops(path));   // each starts over
  for (const std::string& path : cycles.run) CHECK(ClipLoops(path));
}

// Crouch. The game has no crouched walk; its crouched cycle forward is the rifle's sneak (seen live
// in the clip list, 2.5 s a cycle).
void ACrouchedWalkSneaks() {
  const StrideCycles cycles = GameStrideCycles();
  CHECK(!cycles.crouch.empty());
  CHECK_EQ(cycles.crouch[0], std::string("Animations/Glacier/Assets/3P/Common/Rifle/Loco/C_3P_Rifle_Crouch_Sneak_Fwd_01"));
  for (const std::string& path : cycles.crouch) CHECK(ClipLoops(path));
  for (const std::string& path : cycles.crouch) CHECK(path.find("Crouch") != std::string::npos);
  const Strides all = ChooseStrides(cycles, [](const std::string&) { return true; });
  CHECK_EQ(all.crouch, cycles.crouch[0]);
  CHECK_EQ(all[Gait::Crouch], cycles.crouch[0]);
  const Strides none = ChooseStrides(cycles, [](const std::string&) { return false; });
  CHECK(none.crouch.empty());

  // A crouched walk's length is a clip of the crouched cycle; it is slower than a walk.
  const GaitTable table = Table();
  Shot shot = ShotWith({MakeWalk(0, Gait::Crouch, {{6, 0, 0}})});
  Strides strides;
  strides.walk = "C_Walk";
  strides.run = "C_Run";
  strides.crouch = "C_Crouch";
  const Shot strided = WithStrides(shot, 60, table, strides, [](int, int) { return true; });
  CHECK_EQ(strided.items[0].clips.size(), size_t{1});
  CHECK_EQ(strided.items[0].clips[0].label, std::string("C_Crouch"));
  Shot walked = ShotWith({MakeWalk(0, Gait::Walk, {{6, 0, 0}})});
  const std::vector<WalkBlock> crouched = WalkBlocksOf(shot.items[0], 60, table);
  const std::vector<WalkBlock> upright = WalkBlocksOf(walked.items[0], 60, table);
  CHECK(crouched[0].frames > upright[0].frames);
  // The speed the sneak's own travel gives, so his feet keep to the ground (5.2484 m a 2.5 s cycle).
  CHECK_NEAR(MeasuredGaits().crouch.speed, 2.0994, 0.001);
}

// The walk the game gave up is the one glided while the film plays; the one it walks him on is his.
void TheWalkTheGameGaveUpIsKnown() {
  const GaitTable table = Table();
  const Shot shot = ShotWith({MakeWalk(0, Gait::Walk, {{30, 0, 0}})});
  WalkFollower follower;
  CHECK_EQ(follower.GaveUp(7), -1);
  follower.Tick(shot, 1, 60, true, Soldier, table);
  CHECK_EQ(follower.GaveUp(7), -1);
  follower.Refuse(7);
  CHECK_EQ(follower.GaveUp(7), 0);
  follower.Tick(shot, 900, 60, true, Soldier, table);   // asked again: his, until given up again
  CHECK_EQ(follower.GaveUp(7), -1);
  CHECK_EQ(follower.GaveUp(8), -1);
}

// --- how curved a walk is, and how fast he goes ---

double Turn(const WalkPoint& a, const WalkPoint& b, const WalkPoint& c) {
  const double h1 = std::atan2(static_cast<double>(b[0]) - a[0], static_cast<double>(b[2]) - a[2]);
  const double h2 = std::atan2(static_cast<double>(c[0]) - b[0], static_cast<double>(c[2]) - b[2]);
  return std::fabs(std::remainder(h2 - h1, 2 * 3.14159265358979));
}

void AStraightWalkKeepsItsCorners() {
  const std::vector<WalkPoint> points = {{10, 0, 0}, {10, 0, 10}, {0, 0.5f, 10}};
  const std::vector<WalkPoint> same = RoundedPath({0, 0, 0}, points, 0.0f);
  CHECK_EQ(same.size(), points.size());
  CHECK(same == points);
  // One leg has no corner to round, however curved.
  const std::vector<WalkPoint> one = {{4, 0, 3}};
  CHECK(RoundedPath({0, 0, 0}, one, 1.0f) == one);
  CHECK(RoundedPath({0, 0, 0}, {}, 1.0f).empty());
}

void ACurvedWalkRoundsItsCorners() {
  const WalkPoint from{0, 0, 0};
  const std::vector<WalkPoint> points = {{10, 0, 0}, {10, 0, 10}, {0, 1, 10}};
  for (const float curve : {0.3f, 1.0f}) {
    const std::vector<WalkPoint> path = RoundedPath(from, points, curve);
    CHECK(path.size() > points.size());
    // It still ends where he was told to go, and goes round each corner instead of through it.
    CHECK(path.back() == points.back());
    CHECK(PathLength(from, path) < PathLength(from, points) - 0.1);
    for (const WalkPoint& p : path) CHECK(!(p[0] == 10 && p[2] == 0) && !(p[0] == 10 && p[2] == 10));
    // No turn sharper than a few tens of degrees between the pieces the corner is cut into.
    WalkPoint before = from;
    for (size_t i = 0; i + 1 < path.size(); ++i) {
      CHECK(Turn(before, path[i], path[i + 1]) < 0.6);
      before = path[i];
    }
  }
  // The more curved, the wider the corner: further from the point he was sent through.
  const auto nearest = [&](float curve) {
    double best = 1e9;
    for (const WalkPoint& p : RoundedPath(from, points, curve)) best = std::min(best, std::hypot(p[0] - 10.0, p[2] - 0.0));
    return best;
  };
  CHECK(nearest(1.0f) > nearest(0.3f) + 0.5);
  // The walk's length on the timeline follows the rounded path.
  Walk curved = MakeWalk(0, Gait::Walk, points);
  curved.curve = 1.0f;
  const Walk straight = MakeWalk(0, Gait::Walk, points);
  const GaitTable table = Table();
  const double rounded_m = WalkBlocks({curved}, from, 0.0f, 60, table)[0].metres;
  CHECK(rounded_m < WalkBlocks({straight}, from, 0.0f, 60, table)[0].metres - 0.1);
  CHECK_NEAR(rounded_m, PathLength(from, RoundedPath(from, points, 1.0f)), 1e-6);
  // And where he stands halfway is on the rounded path, not on the corner's straight legs.
  const std::vector<WalkBlock> blocks = WalkBlocks({curved}, from, 0.0f, 60, table);
  const Stand mid = StandAt({curved}, from, 0.0f, blocks[0].frames * 0.25, 60, table);
  const OnPath on = AlongPath(from, RoundedPath(from, points, 1.0f), mid.metres);
  CHECK_NEAR(mid.position[0], on.position[0], 1e-4);
  CHECK_NEAR(mid.position[2], on.position[2], 1e-4);
}

void AWalkAtAGentlerPaceTakesLonger() {
  const GaitTable table = Table();
  Walk brisk = MakeWalk(0, Gait::Walk, {{10, 0, 0}});
  Walk slow = brisk;
  slow.pace = 0.5f;
  const WalkBlock fast_block = WalkBlocks({brisk}, {0, 0, 0}, 0.0f, 60, table)[0];
  const WalkBlock slow_block = WalkBlocks({slow}, {0, 0, 0}, 0.0f, 60, table)[0];
  CHECK_NEAR(slow_block.seconds, WalkSeconds(10, PacedTiming(table.walk, 0.5f)), 1e-9);
  CHECK(slow_block.seconds > fast_block.seconds * 1.6);
  CHECK_NEAR(PacedTiming(table.walk, 0.5f).speed, table.walk.speed * 0.5f, 1e-6);
  // Outside its range a pace is brought into it.
  CHECK_NEAR(PacedTiming(table.walk, 0.0f).speed, table.walk.speed * kSlowestPace, 1e-6);
  CHECK_NEAR(PacedTiming(table.walk, 9.0f).speed, table.walk.speed * kFastestPace, 1e-6);
  // The game is asked for the pace, and the points of the rounded path.
  Walk curved = slow;
  curved.points = {{10, 0, 0}, {10, 0, 10}};
  curved.curve = 0.5f;
  const Shot shot = ShotWith({curved});
  WalkFollower follower;
  const std::vector<WalkOrder> orders = follower.Tick(shot, 1, 60, true, Soldier, table);
  CHECK_EQ(orders.size(), size_t{1});
  CHECK_NEAR(orders[0].pace, 0.5f, 1e-6);
  CHECK(orders[0].points.size() > 2);
  CHECK(orders[0].points.back() == curved.points.back());
  // A glided walk's stride plays at its pace, so his feet keep to the ground.
  Strides strides;
  strides.walk = "C_Walk";
  const Shot strided = WithStrides(shot, 60, table, strides, [](int, int) { return true; });
  CHECK_EQ(strided.items[0].clips.size(), size_t{1});
  CHECK_NEAR(strided.items[0].clips[0].rate, 0.5f, 1e-6);
}

// Regression (2026-12-08): his legs went by the film's clock at the walk's pace while the plan had
// him gather and lose speed, so his feet slid at each start and stop. The stride is locked to the
// ground he has covered: its moment is the metres he has gone over the gait's own speed (the game's
// walk plays its cycle at its own rate at that speed), so a step covers the same ground at any pace
// and any film speed, and the stride stands still where he does.
void AStrideIsLockedToTheGroundHeCovers() {
  const GaitTable table = Table();
  Walk walk = MakeWalk(30, Gait::Walk, {{10, 0, 0}});
  walk.pace = 0.5f;
  const Shot shot = ShotWith({walk});
  const WalkBlock block = WalkBlocks({walk}, {0, 0, 0}, 0.0f, 60, table)[0];
  Strides strides;
  strides.walk = "C_Walk";
  const auto moment_at = [&](double time) {
    const Shot strided = WithStrides(shot, 60, table, strides, [](int, int) { return true; }, time);
    CHECK_EQ(strided.items[0].clips.size(), size_t{1});
    return strided.items[0].clips[0].moment;
  };
  const GaitTiming paced = PacedTiming(table.walk, 0.5f);
  const auto expected = [&](double time) {
    const double seconds = std::clamp((time - block.start) / 60.0, 0.0, block.seconds);
    return DistanceAt(seconds, block.metres, paced) / table.walk.speed * 60.0;
  };
  // Before the walk, nothing covered: the stride's first moment.
  CHECK_NEAR(moment_at(0), 0.0, 1e-9);
  CHECK_NEAR(moment_at(block.start), 0.0, 1e-9);
  // While he gathers speed the stride goes slower than at his cruise; at his cruise it goes at the
  // share of the gait's speed he walks at (a 60th of the film, half a 60th of the cycle).
  const double early = block.start + 24;   // 0.4 s in: past his delay, still gathering speed
  CHECK_NEAR(moment_at(early), expected(early), 1e-9);
  const double mid = block.start + block.frames / 2.0;
  CHECK_NEAR(moment_at(mid), expected(mid), 1e-9);
  CHECK_NEAR(moment_at(mid + 1) - moment_at(mid), 0.5, 1e-6);
  CHECK(moment_at(early) - moment_at(early - 1) < 0.5);
  // Past its end, the whole of its ground: where he stands still.
  const double whole = block.metres / table.walk.speed * 60.0;
  CHECK_NEAR(moment_at(block.start + block.frames + 100.0), whole, 1e-6);
  // The same ground at a brisker pace is the same stride: only the time it takes differs.
  Walk brisk = walk;
  brisk.pace = 1.0f;
  const Shot brisk_shot = ShotWith({brisk});
  const WalkBlock brisk_block = WalkBlocks({brisk}, {0, 0, 0}, 0.0f, 60, table)[0];
  const Shot brisk_end = WithStrides(brisk_shot, 60, table, strides, [](int, int) { return true; },
                                     brisk_block.start + brisk_block.frames + 1.0);
  CHECK_NEAR(brisk_end.items[0].clips[0].moment, whole, 1e-6);
}

// The cycle chosen for a gait is kept while it is in memory, though one ahead of it in the list comes
// in later (2026-12-08: the game streams them; a new cycle mid-walk ended his stride and began another,
// a blend in the middle of a step).
void ACycleIsKeptWhileItIsInMemory() {
  const StrideCycles cycles = GameStrideCycles();
  const Strides sniper = ChooseStrides(cycles, [&](const std::string& path) { return path != cycles.walk[0]; });
  CHECK_EQ(sniper.walk, cycles.walk[1]);
  const Strides kept = ChooseStrides(cycles, [](const std::string&) { return true; }, sniper);
  CHECK_EQ(kept.walk, cycles.walk[1]);
  CHECK_EQ(kept.run, cycles.run[0]);   // the run had the first already
  // Gone from memory: the first that is there.
  const Strides gone = ChooseStrides(cycles, [&](const std::string& path) { return path != cycles.walk[1]; }, sniper);
  CHECK_EQ(gone.walk, cycles.walk[0]);
  // One not of the list is never kept.
  Strides odd;
  odd.walk = "C_Odd";
  CHECK_EQ(ChooseStrides(cycles, [](const std::string&) { return true; }, odd).walk, cycles.walk[0]);
}

}  // namespace

// --- takes: the way the person went, played by an actor ---

BodySample Body(double seconds, float x, float y, float z, float heading) {
  BodySample s;
  s.seconds = seconds;
  s.place = {x, y, z};
  s.heading = heading;
  return s;
}

BodyKey Key(float seconds, float x, float y, float z, float heading) {
  BodyKey k;
  k.seconds = seconds;
  k.place = {x, y, z};
  k.heading = heading;
  return k;
}

Walk MakeTake(int start, std::vector<BodyKey> keys) {
  Walk walk;
  walk.start = start;
  walk.name = "Take 1";
  walk.take = std::move(keys);
  return walk;
}

// A recording comes at the game's pace, a hundred or more samples a second: it keeps the keys a
// straight line between them would miss by a centimetre or half a degree, and one at least every half
// second. Seconds count from its first sample, whatever clock it came on.
void ATakeIsThinnedToTheKeysItNeeds() {
  std::vector<BodySample> samples;
  for (int i = 0; i <= 400; ++i) samples.push_back(Body(1000.0 + i * 0.01, 0, 0, -1.5f * i * 0.01f, 0));
  const std::vector<BodyKey> straight = KeysOfBody(samples);
  CHECK_EQ(straight.size(), size_t{9});   // 0, 0.5 ... 4.0
  CHECK_NEAR(straight.front().seconds, 0.0, 1e-6);
  CHECK_NEAR(straight.back().seconds, 4.0, 1e-4);
  CHECK_NEAR(straight.back().place[2], -6.0, 1e-4);
  for (size_t i = 1; i < straight.size(); ++i) CHECK(straight[i].seconds - straight[i - 1].seconds <= 0.5f + 1e-4f);

  // Standing a second, then off to the side: the corner is kept where he set off.
  std::vector<BodySample> corner;
  for (int i = 0; i <= 100; ++i) corner.push_back(Body(i * 0.01, 2, 0, 0, 0));
  for (int i = 1; i <= 100; ++i) corner.push_back(Body(1.0 + i * 0.01, 2 + 1.5f * i * 0.01f, 0, 0, 0));
  const std::vector<BodyKey> kept = KeysOfBody(corner);
  const bool at_corner = std::any_of(kept.begin(), kept.end(), [](const BodyKey& k) {
    return std::fabs(k.seconds - 1.0f) < 0.011f && std::fabs(k.place[0] - 2.0f) < 0.02f;
  });
  CHECK(at_corner);
  // Between any two keys, the samples lie within a centimetre and half a degree of the line.
  std::vector<BodySample> turning;
  for (int i = 0; i <= 200; ++i) turning.push_back(Body(i * 0.01, std::sin(i * 0.02f), 0, std::cos(i * 0.02f), i * 0.02f));
  const std::vector<BodyKey> round = KeysOfBody(turning);
  CHECK(round.size() > 4 && round.size() < 120);
  for (const BodySample& s : turning) {
    size_t k = 0;
    while (k + 2 < round.size() && round[k + 1].seconds < s.seconds) ++k;
    const BodyKey& a = round[k];
    const BodyKey& b = round[k + 1];
    const double f = std::clamp((s.seconds - a.seconds) / std::max(1e-6, static_cast<double>(b.seconds - a.seconds)), 0.0, 1.0);
    CHECK_NEAR(a.place[0] + (b.place[0] - a.place[0]) * f, s.place[0], 0.0101);
    CHECK_NEAR(a.heading + (b.heading - a.heading) * f, s.heading, 0.0088);
  }
  // A sample that does not come after the one before is left out; one sample or none is no take.
  std::vector<BodySample> stuck = {Body(5, 0, 0, 0, 0), Body(5, 1, 0, 0, 0), Body(6, 0, 0, -1, 0)};
  CHECK_EQ(KeysOfBody(stuck).size(), size_t{2});
  CHECK(KeysOfBody({Body(1, 0, 0, 0, 0)}).empty());
  CHECK(KeysOfBody({}).empty());
}

// Regression (2026-12-08): the person is moved into the actor's body for his take, and the first samples
// still had the person where they stood (83 m away), so the take "walked" 83 m in an instant and pushed
// his next walk 41 s long. A take begins at the first sample in the body's place.
void ATakeBeginsWhereThePersonArrived() {
  std::vector<BodySample> samples;
  for (int i = 0; i < 5; ++i) samples.push_back(Body(i * 0.01, 80, 0, 20, 0));   // still where they stood
  for (int i = 5; i <= 105; ++i) samples.push_back(Body(i * 0.01, (i - 5) * 0.015f, 0, 0, 0));
  const std::vector<BodySample> from = FromArrival(samples, WalkPoint{0, 0, 0}, kArrivedWithin);
  CHECK_EQ(from.size(), size_t{101});
  CHECK_NEAR(from.front().seconds, 0.05, 1e-9);
  const std::vector<BodyKey> keys = KeysOfBody(from);
  CHECK_NEAR(keys.front().place[0], 0.0, 1e-6);
  CHECK_NEAR(keys.back().place[0], 1.5, 1e-4);
  CHECK_NEAR(keys.back().seconds, 1.0, 1e-4);
  // Never arrived (the move did not reach the game): the recording as it was.
  CHECK_EQ(FromArrival(samples, WalkPoint{500, 0, 0}, kArrivedWithin).size(), samples.size());
  CHECK(FromArrival({}, WalkPoint{0, 0, 0}, kArrivedWithin).empty());
}

// A take on his track is as long as it was recorded; the walk after it sets off where it left him.
void ATakeIsABlockAsLongAsItWasRecorded() {
  const GaitTable table = Table();
  Walk take = MakeTake(30, {Key(0, 0, 0, 0, 0), Key(1.0f, 0, 0, -1.5f, 0), Key(2.5f, 0, 0, -1.5f, kPi / 2)});
  CHECK(IsTake(take));
  CHECK(!IsTake(MakeWalk(0, Gait::Walk, {{1, 0, 0}})));
  std::vector<Walk> walks = {take, MakeWalk(400, Gait::Walk, {{-3, 0, -1.5f}})};
  const std::vector<WalkBlock> blocks = WalkBlocks(walks, {0, 0, 0}, 0.0f, 60, table);
  CHECK_EQ(blocks[0].start, 30);
  CHECK_EQ(blocks[0].frames, 150);
  CHECK_NEAR(blocks[0].seconds, 2.5, 1e-6);
  CHECK_NEAR(blocks[0].metres, 1.5, 1e-5);
  CHECK_NEAR(blocks[1].from[2], -1.5, 1e-5);
  CHECK_NEAR(Wrap(blocks[1].from_heading - kPi / 2), 0.0, 1e-5);
  // Settled like walks: one that would begin inside the take begins where it ends.
  std::vector<Walk> crowded = {take, MakeWalk(60, Gait::Walk, {{-3, 0, -1.5f}})};
  SettleWalks(&crowded, {0, 0, 0}, 0.0f, 60, table);
  CHECK_EQ(crowded[1].start, 180);
}

// He plays it from where he stands when it begins, turned as he faces then: on his mark, the take
// is where it was recorded only when the mark is the take's first place. Heights follow it too.
// A take's own clock, as a vehicle's drive recorded by hand uses it too (core/drive_plan.h): how long it
// lasts, how far it has gone, and where it is and faces a moment into it, played from elsewhere. Fails if
// TakeSeconds, TakeMetres or TakeAt stop being what a walk's take is played by.
void ATakesClockIsOpenToADrive() {
  const std::vector<BodyKey> take = {Key(0, 0, 0, 0, 0), Key(2.0f, 3, 0, 4, kPi / 2)};
  CHECK_NEAR(TakeSeconds(take), 2.0, 1e-9);
  CHECK_NEAR(TakeMetres(take, 1.0), 2.5, 1e-6);
  CHECK_NEAR(TakeMetres(take, 5.0), 5.0, 1e-6);
  const OnPath half = TakeAt(take, {10, 0, 0}, 0, 1.0);
  CHECK_NEAR(half.position[0], 11.5, 1e-5);
  CHECK_NEAR(half.position[1], 0, 1e-6);
  CHECK_NEAR(half.position[2], 2, 1e-5);
  CHECK_NEAR(half.heading, kPi / 4, 1e-5);
  CHECK_NEAR(TakeSeconds({}), 0.0, 1e-9);
  CHECK_NEAR(TakeMetres({Key(0, 0, 0, 0, 0)}, 1.0), 0.0, 1e-9);
}

void ATakeIsPlayedWhereHeStandsWhenItBegins() {
  const GaitTable table = Table();
  // Recorded from the origin facing heading 0 (along -z), 3 m ahead in 2 s, climbing a metre.
  const std::vector<Walk> walks = {MakeTake(0, {Key(0, 0, 0, 0, 0), Key(2.0f, 0, 1, -3, 0)})};
  const WalkPoint mark = {10, 2, 5};
  const float facing = kPi / 2;   // along -x
  const Stand mid = StandAt(walks, mark, facing, 60, 60, table);
  CHECK_EQ(mid.walk, 0);
  CHECK_NEAR(mid.seconds, 1.0, 1e-9);
  CHECK_NEAR(mid.position[0], 8.5, 1e-4);
  CHECK_NEAR(mid.position[1], 2.5, 1e-4);
  CHECK_NEAR(mid.position[2], 5.0, 1e-4);
  CHECK_NEAR(Wrap(mid.heading - facing), 0.0, 1e-5);
  CHECK_NEAR(mid.metres, 1.5, 1e-4);
  const Stand after = StandAt(walks, mark, facing, 500, 60, table);
  CHECK_EQ(after.walk, -1);
  CHECK_NEAR(after.position[0], 7.0, 1e-4);
  CHECK_NEAR(after.position[1], 3.0, 1e-4);
  CHECK_NEAR(after.position[2], 5.0, 1e-4);
  CHECK_NEAR(Wrap(after.heading - facing), 0.0, 1e-5);
  // A turn of his in the take turns him the same from the way he faces; heading wraps the short way.
  const std::vector<Walk> turn = {MakeTake(0, {Key(0, 0, 0, 0, 3.0f), Key(1.0f, 0, 0, 0, -3.0f)})};
  const Stand half = StandAt(turn, {0, 0, 0}, 1.0f, 30, 60, table);
  CHECK_NEAR(Wrap(half.heading - (1.0f + 0.1416f)), 0.0, 1e-3);
  // Its path, for the picture: the places after where he sets off, turned the same.
  const std::vector<WalkBlock> blocks = WalkBlocks(walks, mark, facing, 60, table);
  const std::vector<WalkPoint> path = PathOfWalk(walks[0], blocks[0]);
  CHECK_EQ(path.size(), size_t{1});
  if (!path.empty()) {
    CHECK_NEAR(path[0][0], 7.0, 1e-4);
    CHECK_NEAR(path[0][1], 3.0, 1e-4);
    CHECK_NEAR(path[0][2], 5.0, 1e-4);
  }
  // A walk's path is its rounded points, from where it sets off.
  const Walk plain = MakeWalk(0, Gait::Walk, {{4, 0, 0}});
  const std::vector<WalkPoint> plain_path = PathOfWalk(plain, WalkBlocks({plain}, {0, 0, 0}, 0.0f, 60, table)[0]);
  CHECK_EQ(plain_path.size(), size_t{1});
  CHECK_NEAR(plain_path[0][0], 4.0, 1e-6);
}

// His legs walk where he walked and run where he ran, locked to the ground he covers; where he stood
// they stand.
void ATakesLegsWalkAndRunAsHeDid() {
  const GaitTable table = Table();   // walk 1.5 m/s, run 4.5
  // Still a second, walking 1.5 m/s for two, running 4 m/s for one, still a second.
  std::vector<BodyKey> keys = {Key(0, 0, 0, 0, 0), Key(1, 0, 0, 0, 0)};
  for (int i = 1; i <= 4; ++i) keys.push_back(Key(1 + i * 0.5f, 0, 0, -0.75f * i, 0));
  for (int i = 1; i <= 2; ++i) keys.push_back(Key(3 + i * 0.5f, 0, 0, -3 - 2.0f * i, 0));
  keys.push_back(Key(5, 0, 0, -7, 0));
  Shot shot = ShotWith({MakeTake(60, keys)});
  Strides strides;
  strides.walk = "C_Walk";
  strides.run = "C_Run";
  const Shot seen = WithStrides(shot, 60, table, strides, [](int, int) { return true; }, 60 + 120);
  const std::vector<Clip>& clips = seen.items[0].clips;
  CHECK_EQ(clips.size(), size_t{2});
  if (clips.size() == 2) {
    CHECK_EQ(clips[0].label, std::string("C_Walk"));
    CHECK_EQ(clips[0].start, 120);
    CHECK_EQ(clips[0].length, 120);
    CHECK_NEAR(clips[0].moment, 60.0, 1e-3);   // 1.5 m walked, at the walk's own 1.5 m/s: a second
    CHECK_EQ(clips[1].label, std::string("C_Run"));
    CHECK_EQ(clips[1].start, 240);
    CHECK_EQ(clips[1].length, 60);
    CHECK_NEAR(clips[1].moment, 0.0, 1e-6);    // not yet reached: its first moment
  }
  const Shot later = WithStrides(shot, 60, table, strides, [](int, int) { return true; }, 60 + 210);
  if (later.items[0].clips.size() == 2) {
    CHECK_NEAR(later.items[0].clips[0].moment, 120.0, 1e-3);   // all of the walk: 3 m
    CHECK_NEAR(later.items[0].clips[1].moment, 2.0 / 4.5 * 60.0, 1e-3);
  }
  // A take he only stood in has no stride.
  Shot still = ShotWith({MakeTake(0, {Key(0, 0, 0, 0, 0), Key(2, 0.05f, 0, 0, 1.0f)})});
  CHECK(WithStrides(still, 60, table, strides, [](int, int) { return true; }, 30).items[0].clips.empty());
}

// A walk's gait changed on the way (core/walk.h GaitKey): it goes at the new gait's speed from the
// key on, gathering or losing speed as that gait does. Without keys everything is as it was; a key
// that changes nothing changes nothing; the walk is as long as its keys make it; he is never back,
// and is where the path ends at the walk's end.
void AWalkChangesGaitWhereItIsKeyed() {
  const GaitTable table = Table();
  Walk plain = MakeWalk(0, Gait::Walk, {{40, 0, 0}});
  const double metres = 40;
  const double base = WalkSecondsOf(plain, metres, table, 60);
  CHECK_NEAR(base, WalkSeconds(metres, table.walk), 1e-9);   // no keys: the plan as it was
  CHECK_NEAR(DistanceAtOf(plain, 7.0, metres, table, 60), DistanceAt(7.0, metres, table.walk), 1e-9);

  // A key to the gait it is in changes nothing (the stepping agrees with the plan within a few frames).
  Walk same = plain;
  same.gait_keys = {{120, Gait::Walk}};
  CHECK_NEAR(WalkSecondsOf(same, metres, table, 60), base, 0.03);
  CHECK_NEAR(DistanceAtOf(same, 10.0, metres, table, 60), DistanceAt(10.0, metres, table.walk), 0.05);

  // Walking, then running from 3 s: faster than all walking, slower than all running.
  Walk faster = plain;
  faster.gait_keys = {{180, Gait::Run}};
  const double all_run = WalkSeconds(metres, table.run);
  const double mixed = WalkSecondsOf(faster, metres, table, 60);
  CHECK(mixed < base - 1.0 && mixed > all_run + 1.0);
  // Before the key he is where the walk has him; after it he goes at the run's speed.
  CHECK_NEAR(DistanceAtOf(faster, 2.5, metres, table, 60), DistanceAt(2.5, metres, table.walk), 0.02);
  const double a = DistanceAtOf(faster, 6.0, metres, table, 60);
  const double b = DistanceAtOf(faster, 7.0, metres, table, 60);
  CHECK_NEAR(b - a, table.run.speed, 0.05);
  // Never back, all of it at the end and after.
  double last = 0;
  for (double s = 0; s <= mixed + 1.0; s += 0.05) {
    const double d = DistanceAtOf(faster, s, metres, table, 60);
    CHECK(d >= last - 1e-9);
    last = d;
  }
  CHECK_NEAR(DistanceAtOf(faster, mixed, metres, table, 60), metres, 0.02);
  CHECK_NEAR(DistanceAtOf(faster, mixed + 3.0, metres, table, 60), metres, 1e-9);

  // Crouching from 2 s slows him; running, then walking, then crouching goes in order.
  Walk slower = plain;
  slower.gait_keys = {{120, Gait::Crouch}};
  CHECK(WalkSecondsOf(slower, metres, table, 60) > base + 3.0);
  Walk three = MakeWalk(0, Gait::Run, {{60, 0, 0}});
  three.gait_keys = {{120, Gait::Walk}, {300, Gait::Crouch}};
  CHECK_EQ(GaitAtSeconds(three, 0.5, 60), Gait::Run);
  CHECK_EQ(GaitAtSeconds(three, 2.0, 60), Gait::Walk);
  CHECK_EQ(GaitAtSeconds(three, 4.9, 60), Gait::Walk);
  CHECK_EQ(GaitAtSeconds(three, 5.0, 60), Gait::Crouch);
  CHECK_EQ(GaitAtSeconds(plain, 99.0, 60), Gait::Walk);

  // A walk too short to reach its speed before a key still comes to rest at its end.
  Walk short_walk = MakeWalk(0, Gait::Walk, {{1.2f, 0, 0}});
  short_walk.gait_keys = {{30, Gait::Run}};
  CHECK_NEAR(DistanceAtOf(short_walk, WalkSecondsOf(short_walk, 1.2, table, 60), 1.2, table, 60), 1.2, 0.02);
  CHECK(WalkSecondsOf(short_walk, 1.2, table, 60) > 0.2);

  // The timeline's block is as long as its keys make it, and he stands along it by them.
  Item actor;
  actor.id = 7;
  actor.kind = ItemKind::Actor;
  actor.walks = {faster};
  actor.walks[0].points = {{40, 0, 0}};
  const std::vector<WalkBlock> blocks = WalkBlocksOf(actor, 60, table);
  CHECK_EQ(blocks.size(), size_t{1});
  CHECK(blocks[0].frames == static_cast<int>(std::ceil(mixed * 60 - 1e-9)));
  const Stand early = StandOf(actor, 60.0, 60, table);   // 1 s in, walking
  CHECK_NEAR(early.metres, DistanceAt(1.0, metres, table.walk), 0.02);
  const Stand late = StandOf(actor, blocks[0].frames + 30.0, 60, table);
  CHECK_NEAR(late.position[0], 40.0, 0.01);
}

// The legs follow the keys: a stride of each gait for the stretch it is in, each at its own cycle, the
// moment locked to the ground covered inside that stretch.
void AKeyedWalkHasAStrideForEachGait() {
  const GaitTable table = Table();
  Walk walk = MakeWalk(0, Gait::Walk, {{40, 0, 0}});
  walk.gait_keys = {{180, Gait::Run}, {420, Gait::Crouch}};
  Shot shot = ShotWith({walk});
  Strides strides;
  strides.walk = "C_Walk";
  strides.run = "C_Run";
  strides.crouch = "C_Crouch";
  const Shot seen = WithStrides(shot, 60, table, strides, [](int, int) { return true; }, 300.0);   // 5 s in
  const std::vector<Clip>& clips = seen.items[0].clips;
  CHECK_EQ(clips.size(), size_t{3});
  CHECK_EQ(clips[0].label, std::string("C_Walk"));
  CHECK_EQ(clips[1].label, std::string("C_Run"));
  CHECK_EQ(clips[2].label, std::string("C_Crouch"));
  CHECK_EQ(clips[0].start, 0);
  CHECK_EQ(clips[0].length, 180);
  CHECK_EQ(clips[1].start, 180);
  CHECK_EQ(clips[1].length, 240);
  CHECK_EQ(clips[2].start, 420);
  const std::vector<WalkBlock> blocks = WalkBlocksOf(seen.items[0], 60, table);
  CHECK_EQ(clips[2].start + clips[2].length, blocks[0].frames);
  // 5 s in he is 2 s into the run: its moment is the ground covered in it over its speed; the walk's is
  // all of its stretch (it has ended), the crouch's not begun.
  const double into_run = DistanceAtOf(walk, 5.0, 40, table, 60) - DistanceAtOf(walk, 3.0, 40, table, 60);
  CHECK_NEAR(clips[1].moment, into_run / table.run.speed * 60.0, 0.5);
  CHECK(clips[0].moment > 0);
  CHECK_NEAR(clips[2].moment, 0.0, 1e-6);
}

// A change of gait keeps his step: with the cycles' lengths known, each stretch's cycle starts at
// the share of a step the one before had reached, not at its first frame. Fails if the phase is
// dropped at a key.
void AGaitChangeKeepsHisStep() {
  const GaitTable table = Table();
  Walk walk = MakeWalk(0, Gait::Walk, {{40, 0, 0}});
  walk.gait_keys = {{300, Gait::Run}};
  Shot shot = ShotWith({walk});
  Strides strides;
  strides.walk = "C_Walk";
  strides.run = "C_Run";
  strides.walk_length = 168;
  strides.run_length = 120;
  // Just before and just after the key: the walk's phase there, and the run's at its start.
  const Shot before = WithStrides(shot, 60, table, strides, [](int, int) { return true; }, 299.0);
  const Shot after = WithStrides(shot, 60, table, strides, [](int, int) { return true; }, 300.0);
  const double walk_moment = before.items[0].clips[0].moment;
  const double walk_phase = std::fmod(walk_moment, 168.0) / 168.0;
  const double run_moment = after.items[0].clips[1].moment;
  const double run_phase = std::fmod(run_moment, 120.0) / 120.0;
  CHECK(walk_moment > 168.0);   // more than a cycle walked: the phase is not trivially 0
  CHECK_NEAR(run_phase, walk_phase, 0.03);
  // Without the lengths (a cycle not read yet) the run starts at its first frame, as before.
  Strides bare = strides;
  bare.walk_length = bare.run_length = 0;
  CHECK_NEAR(WithStrides(shot, 60, table, bare, [](int, int) { return true; }, 300.0).items[0].clips[1].moment, 0.0, 1e-6);
}

void WalkAndRunOverlapInStep() {
  const GaitTable table = MeasuredGaits();
  Strides strides;
  strides.walk = "C_Walk";
  strides.run = "C_Run";
  strides.walk_length = 168;
  strides.run_length = 120;
  for (const int fps : {24, 60}) {
    for (bool into_run : {true, false}) {
      const int second = 3;
      Walk walk = MakeWalk(0, into_run ? Gait::Walk : Gait::Run, {{50, 0, 0}});
      walk.gait_keys = {{second * fps, into_run ? Gait::Run : Gait::Walk}};
      const Shot shot = ShotWith({walk});
      const auto sample = [&](double time) {
        return WithStrides(shot, fps, table, strides, [](int, int) { return true; }, time);
      };
      const auto velocity = [&](double seconds) {
        return (DistanceAtOf(walk, seconds + 0.02, 50, table, fps) -
                DistanceAtOf(walk, seconds - 0.02, 50, table, fps)) / 0.04;
      };
      const double from = into_run ? table.walk.speed : table.run.speed;
      const double to = into_run ? table.run.speed : table.walk.speed;
      CHECK_NEAR(velocity(second + 0.04), from, 0.045);
      CHECK_NEAR(velocity(second + 0.25), (from + to) / 2, 0.035);
      CHECK_NEAR(velocity(second + 0.46), to, 0.045);
      ClipFollower follower;
      const auto soldier = [](int) { return uint64_t{3}; };
      const double start = second * fps;
      const auto outgoing = into_run ? strides.walk : strides.run;
      const auto incoming = into_run ? strides.run : strides.walk;
      const double length = into_run ? strides.run_length : strides.walk_length;
      double phase = -1;
      for (double time : {start, start + 0.12 * fps, start + 0.24 * fps}) {
        const Shot seen = sample(time);
        const auto& clips = seen.items[0].clips;
        const Clip& active = clips[1];
        CHECK_EQ(active.label, incoming);
        CHECK_EQ(active.fade.cue, outgoing);
        CHECK_NEAR(active.fade.phase, std::fmod(active.moment, length) / length, 1e-8);
        CHECK(phase != active.fade.phase);
        phase = active.fade.phase;
        const auto orders = follower.Tick(seen, time, fps, FilmPace::Running, soldier);
        CHECK(orders.size() == 1 && orders[0].fade.cue == outgoing && orders[0].fade.phase == phase);
        CHECK(follower.Tick(seen, time, fps, FilmPace::Standing, soldier).empty());
      }
      const Shot settled = sample(start + 0.55 * fps);
      CHECK(settled.items[0].clips[1].fade.cue.empty());
      const Shot scrubbed = sample(start + 0.24 * fps);
      CHECK_NEAR(scrubbed.items[0].clips[1].fade.phase, phase, 1e-8);
    }
  }
}

void ExplicitWalkRunKeysBlendBetweenTheDiamonds() {
  const auto gaits = MeasuredGaits();
  for (const bool reverse : {false,true}) {
    const Gait a = reverse ? Gait::Run : Gait::Walk, b = reverse ? Gait::Walk : Gait::Run;
    Walk walk = MakeWalk(0,a,{{40,0,0}});
    walk.gait_keys = {{286,a},{388,b}};
    Strides strides;
    strides.walk = "walk"; strides.walk_length = 168;
    strides.fast_walk = "fast"; strides.fast_walk_length = 124;
    strides.run = "run"; strides.run_length = 120;
    const auto sample = [&](double frame) {
      const auto shot = WithStrides(ShotWith({walk}),60,gaits,strides,[](int,int) { return true; },frame);
      const auto& clips = shot.items.front().clips;
      return clips.at(ClipAt(clips,frame));
    };
    CHECK_EQ(sample(286).label,strides[a]);
    const auto mid = sample(337.25);
    CHECK_EQ(mid.label,strides.fast_walk);
    CHECK(mid.moment != sample(338).moment);
    CHECK_EQ(sample(388).label,strides[b]);
    CHECK_NEAR(sample(337.25).moment,mid.moment,1e-6);
    // The previous clip stays live during the fade. Its feet must not
    // change cadence on the exact sample where the new clip takes over.
    const auto phase = [&](double frame) {
      const Clip c = sample(frame);
      return c.moment / (c.label == "walk" ? 168 : c.label == "fast" ? 124 : 120);
    };
    const auto step = [&](double frame) {
      return std::remainder(phase(frame + 0.25) - phase(frame), 1.0);
    };
    for (double cut : {320.0,354.0}) {
      CHECK(step(cut) > 0);
      CHECK_NEAR(step(cut - 0.25), step(cut), 0.000025);
    }
    strides.fast_walk.clear();
    CHECK_NEAR(step(336.75), step(337), 0.000025);
    const auto at = [&](int frame) { return DistanceAtOf(walk,frame/60.0,40,gaits,60); };
    CHECK_NEAR((at(338)-at(336))*30, (gaits.walk.speed+gaits.run.speed)/2,0.04);
  }
}

void AWalkEasesIntoAndOutOfACrouch() {
  const GaitTable table = Table();
  Walk walk = MakeWalk(0, Gait::Walk, {{40, 0, 0}});
  walk.gait_keys = {{180, Gait::Crouch}, {300, Gait::Walk}};
  const Shot shot = ShotWith({walk});
  Strides strides;
  strides.walk = "C_Walk";
  strides.crouch = "C_Crouch";
  strides.stance = {"T_Stand_to_Crouch", true};
  strides.stance_length = 80;
  const auto leg = [&](const Shot& source, double frame, const Strides& loaded) {
    const Shot seen = WithStrides(source, 60, table, loaded, {}, frame);
    const std::vector<Clip>& clips = seen.items[0].clips;
    const int index = ClipAt(clips, frame);
    CHECK(index >= 0);
    return index < 0 ? Clip{} : clips[static_cast<size_t>(index)];
  };
  CHECK_EQ(leg(shot, 179.0, strides).label, strides.walk);
  CHECK_NEAR(leg(shot, 180.0, strides).moment, 0.0, 1e-6);
  const Clip midway = leg(shot, 198.0, strides);
  CHECK_EQ(midway.label, strides.stance.path);
  CHECK_NEAR(midway.moment, 40.0, 1e-6);
  CHECK_EQ(leg(shot, 216.0, strides).label, strides.crouch);
  CHECK_NEAR(leg(shot, 300.0, strides).moment, 80.0, 1e-6);
  CHECK_NEAR(leg(shot, 318.0, strides).moment, 40.0, 1e-6);
  CHECK_EQ(leg(shot, 336.0, strides).label, strides.walk);

  // Repeating the current gait is a useful mark for later edits, not a new stance.
  Shot repeated = shot;
  repeated.items[0].walks[0].gait_keys = {{180, Gait::Crouch}, {184, Gait::Crouch},
                                         {300, Gait::Walk}, {304, Gait::Walk}};
  for (double frame : {184.0, 198.0, 216.0, 304.0, 318.0, 336.0}) {
    const Clip expected = leg(shot, frame, strides);
    const Clip actual = leg(repeated, frame, strides);
    CHECK_EQ(actual.label, expected.label);
    CHECK_NEAR(actual.moment, expected.moment, 1e-6);
  }

  Shot close_keys = shot;
  close_keys.items[0].walks[0].gait_keys[1].at = 186;
  CHECK_EQ(leg(close_keys, 184.0, strides).label, strides.stance.path);
  CHECK_EQ(leg(close_keys, 185.0, strides).label, strides.crouch);
  strides.stance = {"T_CrouchToStand", false};
  CHECK_NEAR(leg(shot, 180.0, strides).moment, 80.0, 1e-6);
  CHECK_NEAR(leg(shot, 300.0, strides).moment, 0.0, 1e-6);
  strides.stance_length = 0;
  CHECK_EQ(leg(shot, 180.0, strides).label, strides.crouch);
}

int main() {
  WalkAndRunOverlapInStep();
  ExplicitWalkRunKeysBlendBetweenTheDiamonds();
  AWalkEasesIntoAndOutOfACrouch();
  AGaitChangeKeepsHisStep();
  AWalkChangesGaitWhereItIsKeyed();
  AKeyedWalkHasAStrideForEachGait();
  ATakeIsThinnedToTheKeysItNeeds();
  ATakeIsABlockAsLongAsItWasRecorded();
  ATakeIsPlayedWhereHeStandsWhenItBegins();
  ATakesClockIsOpenToADrive();
  ATakesLegsWalkAndRunAsHeDid();
  AStraightWalkKeepsItsCorners();
  ACurvedWalkRoundsItsCorners();
  AWalkAtAGentlerPaceTakesLonger();
  AStrideIsLockedToTheGroundHeCovers();
  ACycleIsKeptWhileItIsInMemory();
  GaitsHaveNamesAndTheGamesSpeeds();
  APathIsMeasuredAlongTheGround();
  AWalkLastsItsStartItsCruiseAndItsStop();
  HeGathersSpeedCruisesAndComesToAStand();
  APlaceAlongThePathFacesTheWayHeGoes();
  ThePointsStillAhead();
  WalksAreBlocksOnTheTimelineEachFromWhereTheLastEnded();
  WhereHeStandsAtAnyTime();
  WalksStayInOrderAndApart();
  AnActorsWalksGoFromHisMark();
  APointIsPickedWhereItIsSeen();
  ThePlayingFilmSendsHimOffOnceAtTheStart();
  AFilmThatStopsOrAWorldTooSlowHaltsHim();
  AtTheWalksEndHeIsLetGoAfterAMoment();
  ATimeMovedByHandSendsHimAgain();
  TheNextWalkTakesOverAndLeavingLetsGo();
  AWalkTheGameGivesUpIsGlided();
  TheMeasuredGaitsTakeTheTimesMeasured();
  AGlidedWalkIsStridedThroughItsLength();
  TheWalkTheGameGaveUpIsKnown();
  TheFirstCycleInMemoryIsTaken();
  ACrouchedWalkSneaks();
  ATakeBeginsWhereThePersonArrived();
  return test::Finish("walk_plan_tests");
}
