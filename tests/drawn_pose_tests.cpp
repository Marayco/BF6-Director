#include "core/drawn_pose.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <thread>

#include "check.h"

using namespace bf6d;

namespace {

struct Rows {
  alignas(16) uint8_t bytes[kDrawnRowsSize];
  float at(int row, int i) const {
    float value;
    std::memcpy(&value, bytes + row * 16 + i * 4, sizeof(value));
    return value;
  }
};

// The game's own rows, its fourth floats told apart from anything the pose could write.
Rows GameRows() {
  Rows rows;
  const float all[16] = {1, 0, 0, 11, 0, 1, 0, 12, 0, 0, 1, 13, 5, 6, 7, 14};
  std::memcpy(rows.bytes, all, sizeof(all));
  return rows;
}

bool Near(float a, float b) { return std::fabs(a - b) < 1e-5f; }

void APoseWithoutATurnIsTheWorldsAxesAtItsPlace() {
  DrawnPose pose;
  pose.position[0] = -1152.9f;
  pose.position[1] = 217.6f;
  pose.position[2] = 295.8f;
  const Rows game = GameRows();
  Rows out;
  RowsOfPose(pose, game.bytes, out.bytes);
  CHECK(Near(out.at(0, 0), 1) && Near(out.at(0, 1), 0) && Near(out.at(0, 2), 0));
  CHECK(Near(out.at(1, 0), 0) && Near(out.at(1, 1), 1) && Near(out.at(1, 2), 0));
  CHECK(Near(out.at(2, 0), 0) && Near(out.at(2, 1), 0) && Near(out.at(2, 2), 1));
  CHECK(Near(out.at(3, 0), -1152.9f) && Near(out.at(3, 1), 217.6f) && Near(out.at(3, 2), 295.8f));
}

void EachRowsFourthFloatStaysTheGames() {
  DrawnPose pose;
  pose.turn[1] = 0.6f;
  pose.turn[3] = 0.8f;
  const Rows game = GameRows();
  Rows out;
  RowsOfPose(pose, game.bytes, out.bytes);
  CHECK(out.at(0, 3) == 11 && out.at(1, 3) == 12 && out.at(2, 3) == 13 && out.at(3, 3) == 14);
}

// A quarter turn about the world's up (x y z w = 0, sin 45, 0, cos 45) takes the world's forward to its
// right and its right to its back: the rows are those axes.
void AQuarterTurnAboutUpTurnsTheAxes() {
  DrawnPose pose;
  pose.turn[1] = std::sqrt(0.5f);
  pose.turn[3] = std::sqrt(0.5f);
  const Rows game = GameRows();
  Rows out;
  RowsOfPose(pose, game.bytes, out.bytes);
  CHECK(Near(out.at(0, 0), 0) && Near(out.at(0, 1), 0) && Near(out.at(0, 2), -1));
  CHECK(Near(out.at(1, 0), 0) && Near(out.at(1, 1), 1) && Near(out.at(1, 2), 0));
  CHECK(Near(out.at(2, 0), 1) && Near(out.at(2, 1), 0) && Near(out.at(2, 2), 0));
}

// The axes of any turn are at right angles and of length one, and a turn and its negative (the same
// turn) give the same rows.
void AnyTurnGivesThreeAxesAtRightAngles() {
  DrawnPose pose;
  const float q[4] = {0.18257419f, 0.36514837f, 0.54772256f, 0.73029674f};
  std::memcpy(pose.turn, q, sizeof(q));
  const Rows game = GameRows();
  Rows out;
  RowsOfPose(pose, game.bytes, out.bytes);
  for (int a = 0; a < 3; ++a) {
    for (int b = 0; b < 3; ++b) {
      float dot = 0;
      for (int i = 0; i < 3; ++i) dot += out.at(a, i) * out.at(b, i);
      CHECK(std::fabs(dot - (a == b ? 1.0f : 0.0f)) < 1e-4f);
    }
  }
  for (float& v : pose.turn) v = -v;
  Rows other;
  RowsOfPose(pose, game.bytes, other.bytes);
  CHECK(RowsTurnApart(out.bytes, other.bytes) < 1e-6f);
}

void TwoTransformsAreToldApart() {
  DrawnPose one, other;
  other.position[0] = 3;
  other.position[2] = 4;
  other.turn[1] = std::sqrt(0.5f);
  other.turn[3] = std::sqrt(0.5f);
  const Rows game = GameRows();
  Rows a, b;
  RowsOfPose(one, game.bytes, a.bytes);
  RowsOfPose(other, game.bytes, b.bytes);
  CHECK(Near(RowsPlaceApart(a.bytes, b.bytes), 5));
  CHECK(Near(RowsTurnApart(a.bytes, b.bytes), 1));
  CHECK(RowsPlaceApart(a.bytes, a.bytes) == 0 && RowsTurnApart(a.bytes, a.bytes) == 0);
}

DrawnPose PoseAt(float x) {
  DrawnPose pose;
  pose.position[0] = x;
  pose.position[1] = x + 1;
  pose.position[2] = x + 2;
  return pose;
}

void APinIsReadBackByItsHandle() {
  PinTable table;
  DrawnPose out;
  CHECK(table.count() == 0 && !table.Get(4990, &out));
  CHECK(table.Put(4990, PoseAt(10)));
  CHECK(table.Put(4920, PoseAt(20)));
  CHECK(table.count() == 2);
  CHECK(table.Get(4990, &out) && out.position[0] == 10 && out.position[2] == 12 && out.turn[3] == 1);
  CHECK(table.Get(4920, &out) && out.position[0] == 20);
  CHECK(!table.Get(5208, &out));
  // The same handle again moves its pin; it is no second one.
  CHECK(table.Put(4990, PoseAt(30)));
  CHECK(table.count() == 2 && table.Get(4990, &out) && out.position[0] == 30);
  CHECK(!table.Put(PinTable::kNoHandle, PoseAt(1)) && !table.Get(PinTable::kNoHandle, &out));
}

void PinsThatAreNotKeptGo() {
  PinTable table;
  table.Put(1, PoseAt(1));
  table.Put(2, PoseAt(2));
  table.Put(3, PoseAt(3));
  table.Keep({2, 9});
  DrawnPose out;
  CHECK(table.count() == 1 && !table.Get(1, &out) && table.Get(2, &out) && !table.Get(3, &out));
  // A place that was let go is taken again.
  CHECK(table.Put(7, PoseAt(7)) && table.count() == 2 && table.Get(7, &out) && out.position[0] == 7);
  table.Clear();
  CHECK(table.count() == 0 && !table.Get(2, &out) && !table.Get(7, &out));
}

void OnePinGoesAtOnce() {
  PinTable table;
  table.Put(1, PoseAt(1));
  table.Put(2, PoseAt(2));
  table.Drop(1);
  table.Drop(77);                      // one it never had
  table.Drop(PinTable::kNoHandle);
  DrawnPose out;
  CHECK(table.count() == 1 && !table.Get(1, &out) && table.Get(2, &out) && out.position[0] == 2);
  table.Drop(1);                       // twice is once
  CHECK(table.count() == 1);
}

// The crash of 2026-12-14: a vehicle made anew was pinned by the handle of the one before it.
void AYoungVehicleIsNotPinned() {
  PinChoice choice;
  CHECK(choice.Look(100.0, 0.5, 5030) == PinTable::kNoHandle);
  CHECK(choice.Look(100.0, 2.4, 5030) == PinTable::kNoHandle);
  // Old enough: the first look only notes the object, the second takes it.
  CHECK(choice.Look(100.0, 2.5, 5030) == PinTable::kNoHandle);
  CHECK(choice.Look(100.0, 2.75, 5030) == 5030u);
  CHECK(choice.Look(100.0, 9.0, 5030) == 5030u);
}

void AVehicleMadeAnewIsLookedUpAfresh() {
  PinChoice choice;
  choice.Look(100.0, 3.0, 5030);
  CHECK(choice.Look(100.0, 3.25, 5030) == 5030u);
  // Made again (another time of making), the client copy still naming the old object: no pin while it
  // is young, and none on the first look after.
  CHECK(choice.Look(140.0, 0.1, 5030) == PinTable::kNoHandle);
  CHECK(choice.Look(140.0, 2.6, 5030) == PinTable::kNoHandle);
  CHECK(choice.Look(140.0, 2.85, 5223) == PinTable::kNoHandle);   // it names its own now: noted
  CHECK(choice.Look(140.0, 3.1, 5223) == 5223u);
  // The same making at an age that is old at once (a film carried over a swap): still two looks.
  PinChoice other;
  CHECK(other.Look(7.0, 50.0, 4990) == PinTable::kNoHandle && other.Look(7.0, 50.25, 4990) == 4990u);
}

void ALookThatNamesNothingOrAnotherLetsGo() {
  PinChoice choice;
  choice.Look(1.0, 5.0, 4990);
  CHECK(choice.Look(1.0, 5.25, 4990) == 4990u);
  CHECK(choice.Look(1.0, 5.5, PinTable::kNoHandle) == PinTable::kNoHandle);
  CHECK(choice.Look(1.0, 5.75, 4990) == PinTable::kNoHandle);    // named again: noted first
  CHECK(choice.Look(1.0, 6.0, 4990) == 4990u);
  CHECK(choice.Look(1.0, 6.25, 5208) == PinTable::kNoHandle);    // another object: let go, noted
  CHECK(choice.Look(1.0, 6.5, 5208) == 5208u);
  choice.Forget();
  CHECK(choice.handle == PinTable::kNoHandle && choice.seen == PinTable::kNoHandle && choice.made == 0);
}

void TheTableHoldsNoMoreThanItHasRoomFor() {
  PinTable table;
  for (int i = 0; i < PinTable::kMost; ++i) CHECK(table.Put(100 + static_cast<uint32_t>(i), PoseAt(static_cast<float>(i))));
  CHECK(!table.Put(9999, PoseAt(1)));
  CHECK(table.count() == PinTable::kMost);
  DrawnPose out;
  CHECK(table.Get(100 + PinTable::kMost - 1, &out) && out.position[0] == static_cast<float>(PinTable::kMost - 1));
  CHECK(table.Put(100, PoseAt(55)) && table.Get(100, &out) && out.position[0] == 55);   // one it has is moved all the same
}

// The game reads in the middle of the keeper's writes: a pose is never read half of one and half of
// another (PoseAt keeps its three floats one apart).
void APoseIsNeverReadTorn() {
  PinTable table;
  table.Put(42, PoseAt(0));
  std::atomic<bool> stop{false};
  std::atomic<int> torn{0};
  std::atomic<int> read{0};
  std::thread reader([&] {
    DrawnPose out;
    while (!stop.load(std::memory_order_relaxed)) {
      if (!table.Get(42, &out)) continue;
      read.fetch_add(1, std::memory_order_relaxed);
      if (out.position[1] != out.position[0] + 1 || out.position[2] != out.position[0] + 2) torn.fetch_add(1);
    }
  });
  for (int i = 0; i < 200000; ++i) table.Put(42, PoseAt(static_cast<float>(i % 1000)));
  while (read.load() < 1000) std::this_thread::yield();
  stop.store(true);
  reader.join();
  CHECK(torn.load() == 0);
  CHECK(read.load() >= 1000);
}

}  // namespace

int main() {
  APoseWithoutATurnIsTheWorldsAxesAtItsPlace();
  EachRowsFourthFloatStaysTheGames();
  AQuarterTurnAboutUpTurnsTheAxes();
  AnyTurnGivesThreeAxesAtRightAngles();
  TwoTransformsAreToldApart();
  APinIsReadBackByItsHandle();
  PinsThatAreNotKeptGo();
  OnePinGoesAtOnce();
  AYoungVehicleIsNotPinned();
  AVehicleMadeAnewIsLookedUpAfresh();
  ALookThatNamesNothingOrAnotherLetsGo();
  TheTableHoldsNoMoreThanItHasRoomFor();
  APoseIsNeverReadTorn();
  return test::Finish("drawn_pose_tests");
}