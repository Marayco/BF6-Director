#include "core/mission_area.h"

#include <cmath>
#include <limits>

#include "check.h"

using namespace bf6d;

namespace {

// The Prologue's first area as the game holds it (read live 2026-12-14): the barracks and the yard
// before them. It is not convex: the corner at (-996.6, 185.4) points inwards.
std::vector<FencePoint> Barracks() {
  return {{-933.459f, 161.623f}, {-944.448f, 206.144f}, {-964.091f, 201.310f}, {-984.522f, 201.768f},
          {-1002.347f, 207.175f}, {-996.648f, 185.383f}, {-1016.782f, 180.158f}, {-1007.835f, 143.477f}};
}

void APlaceInsideTheFenceIsInside() {
  const auto fence = Barracks();
  CHECK(InsideFence(fence, -946.24f, 173.92f));    // where the person wakes up
  CHECK(InsideFence(fence, -964.0f, 180.0f));
}

void APlaceOutsideTheFenceIsOutside() {
  const auto fence = Barracks();
  CHECK(!InsideFence(fence, -1118.07f, 251.28f));  // the actor whose take failed the mission
  CHECK(!InsideFence(fence, -900.0f, 170.0f));
  CHECK(!InsideFence(fence, -964.0f, 250.0f));
  // In the notch of the corner that points inwards: between two corners, yet outside.
  CHECK(!InsideFence(fence, -1005.0f, 195.0f));
}

void ClearanceIsTheDistanceToTheNearestSide() {
  const std::vector<FencePoint> square = {{0, 0}, {10, 0}, {10, 10}, {0, 10}};
  CHECK(std::fabs(FenceClearance(square, 5, 5) - 5.0f) < 1e-4f);
  CHECK(std::fabs(FenceClearance(square, 1, 5) - 1.0f) < 1e-4f);
  CHECK(std::fabs(FenceClearance(square, 5, 13) - 3.0f) < 1e-4f);    // outside counts the same way
  CHECK(std::fabs(FenceClearance(square, 13, 14) - 5.0f) < 1e-4f);   // past a corner: to the corner
}

void TheWideFenceHoldsEverythingWithinItsReach() {
  const auto fence = Barracks();
  FencePoint middle;
  CHECK(FenceMiddle(fence, {-946.24f, 173.92f}, &middle));
  std::vector<FencePoint> wide;
  CHECK(WidenFence(fence, middle, 4000.0f, &wide));
  CHECK(wide.size() == fence.size());
  CHECK(InsideFence(wide, -1118.07f, 251.28f));
  // All round, right up to the reach.
  for (int i = 0; i < 72; ++i) {
    const float a = static_cast<float>(i) * 0.0872665f;
    CHECK(InsideFence(wide, middle.x + 3990.0f * std::cos(a), middle.z + 3990.0f * std::sin(a)));
  }
  // What was inside still is.
  CHECK(InsideFence(wide, -946.24f, 173.92f));
  CHECK(InsideFence(wide, -1000.0f, 150.0f));
}

void TheWideFenceKeepsItsShape() {
  const std::vector<FencePoint> square = {{0, 0}, {10, 0}, {10, 10}, {0, 10}};
  std::vector<FencePoint> wide;
  CHECK(WidenFence(square, {5, 5}, 50.0f, &wide));
  // 5 m of room about the middle became 50: every corner ten times as far from it.
  CHECK(std::fabs(wide[0].x - -45.0f) < 1e-3f && std::fabs(wide[0].z - -45.0f) < 1e-3f);
  CHECK(std::fabs(wide[2].x - 55.0f) < 1e-3f && std::fabs(wide[2].z - 55.0f) < 1e-3f);
}

void AFenceIsNeverMadeNarrower() {
  const std::vector<FencePoint> square = {{0, 0}, {10, 0}, {10, 10}, {0, 10}};
  std::vector<FencePoint> wide;
  CHECK(WidenFence(square, {5, 5}, 2.0f, &wide));   // it reaches 5 m already
  for (size_t i = 0; i < square.size(); ++i) {
    CHECK(wide[i].x == square[i].x && wide[i].z == square[i].z);
  }
}

void TheMiddleIsTheCornersMiddleWhenThatIsInside() {
  const std::vector<FencePoint> square = {{0, 0}, {10, 0}, {10, 10}, {0, 10}};
  FencePoint middle;
  CHECK(FenceMiddle(square, {1, 1}, &middle));
  CHECK(std::fabs(middle.x - 5.0f) < 1e-4f && std::fabs(middle.z - 5.0f) < 1e-4f);
}

void AHorseshoesMiddleIsWhereThePersonStands() {
  // The corners' middle lies in the gap of the U, outside the fence.
  const std::vector<FencePoint> u = {{0, 0}, {30, 0}, {30, 30}, {20, 30}, {20, 10}, {10, 10}, {10, 30}, {0, 30}};
  CHECK(!InsideFence(u, 15, 17.5f));
  FencePoint middle;
  CHECK(FenceMiddle(u, {5, 20}, &middle));
  CHECK(middle.x == 5 && middle.z == 20);
  // And with the person outside too there is no middle to widen about.
  CHECK(!FenceMiddle(u, {15, 20}, &middle));
}

void WhatIsNotAFenceIsRefused() {
  std::vector<FencePoint> wide = {{1, 2}};
  const std::vector<FencePoint> two = {{0, 0}, {10, 0}};
  CHECK(!IsFence(two));
  CHECK(!WidenFence(two, {5, 0}, 100.0f, &wide));
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const std::vector<FencePoint> broken = {{0, 0}, {10, nan}, {10, 10}};
  CHECK(!IsFence(broken));
  CHECK(!WidenFence(broken, {5, 5}, 100.0f, &wide));
  const std::vector<FencePoint> spot = {{4, 4}, {4, 4}, {4, 4}};
  CHECK(!IsFence(spot));
  const std::vector<FencePoint> far = {{0, 0}, {1e7f, 0}, {0, 10}};
  CHECK(!IsFence(far));
  CHECK(!IsFence(std::vector<FencePoint>(kMostFenceCorners + 1, FencePoint{1, 1})));
  const std::vector<FencePoint> square = {{0, 0}, {10, 0}, {10, 10}, {0, 10}};
  CHECK(IsFence(square));
  CHECK(!WidenFence(square, {50, 50}, 100.0f, &wide));    // about a point outside it
  CHECK(!WidenFence(square, {0, 5}, 100.0f, &wide));      // about a point on it
  CHECK(!WidenFence(square, {5, 5}, nan, &wide));
  CHECK(!WidenFence(square, {5, 5}, -1.0f, &wide));
  CHECK(wide.size() == 1 && wide[0].x == 1 && wide[0].z == 2);   // nothing was written
}

// The level's own fence goes back in only around a person who stands inside it: a take in first
// person may end out where the wide fence let them walk, and the mission fails six seconds after
// the fence closes behind them.
void TheLevelsFenceGoesBackOnlyAroundAPersonInsideIt() {
  const auto fence = Barracks();
  CHECK(MayPutFenceBack(fence, {-946.24f, 173.92f}, 2.0f));     // where the person wakes up
  CHECK(!MayPutFenceBack(fence, {-1118.07f, 251.28f}, 2.0f));   // where the actor's take stood them
  CHECK(!MayPutFenceBack(fence, {-1005.0f, 195.0f}, 2.0f));     // in the notch: outside
  // Inside, but within a step of the fence: it stays wide.
  const std::vector<FencePoint> square = {{0, 0}, {10, 0}, {10, 10}, {0, 10}};
  CHECK(MayPutFenceBack(square, {5, 5}, 2.0f));
  CHECK(!MayPutFenceBack(square, {1, 5}, 2.0f));
  CHECK(MayPutFenceBack(square, {1, 5}, 0.5f));
  // What is not a fence, or a room that is not a length, is never put anywhere.
  const float nan = std::numeric_limits<float>::quiet_NaN();
  CHECK(!MayPutFenceBack({{0, 0}, {10, 0}}, {5, 0}, 2.0f));
  CHECK(!MayPutFenceBack(square, {5, 5}, nan));
  CHECK(!MayPutFenceBack(square, {nan, 5}, 2.0f));
}

// A fence the director before this one made wide is wide as found: it is not widened again (a second
// widening about another middle would push the corners out a little more with every swap).
void AFenceMadeWideBeforeIsWideAsFound() {
  const auto fence = Barracks();
  const FencePoint person{-946.24f, 173.92f};
  CHECK(!HoldsReach(fence, person, 2000.0f));
  FencePoint middle;
  CHECK(FenceMiddle(fence, person, &middle));
  std::vector<FencePoint> wide;
  CHECK(WidenFence(fence, middle, 4000.0f, &wide));
  CHECK(HoldsReach(wide, person, 2000.0f));
  CHECK(HoldsReach(wide, {-1118.07f, 251.28f}, 2000.0f));       // from the actor's place too
  CHECK(!HoldsReach(wide, {-946.24f + 9000.0f, 173.92f}, 2000.0f));   // a person outside it holds nothing
  const float nan = std::numeric_limits<float>::quiet_NaN();
  CHECK(!HoldsReach(wide, person, nan));
  CHECK(!HoldsReach({{0, 0}, {10, 0}}, {5, 0}, 1.0f));
}

}  // namespace

int main() {
  TheLevelsFenceGoesBackOnlyAroundAPersonInsideIt();
  AFenceMadeWideBeforeIsWideAsFound();
  APlaceInsideTheFenceIsInside();
  APlaceOutsideTheFenceIsOutside();
  ClearanceIsTheDistanceToTheNearestSide();
  TheWideFenceHoldsEverythingWithinItsReach();
  TheWideFenceKeepsItsShape();
  AFenceIsNeverMadeNarrower();
  TheMiddleIsTheCornersMiddleWhenThatIsInside();
  AHorseshoesMiddleIsWhereThePersonStands();
  WhatIsNotAFenceIsRefused();
  return test::Finish("mission_area_tests");
}
