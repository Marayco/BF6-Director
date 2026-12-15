#include "core/write_census.h"

#include <string>
#include <thread>
#include <vector>

#include "check.h"

using namespace bf6d;
using namespace bf6d::write_census;

namespace {

void KeepsWhatEachCallSaidLast() {
  Census census(64);
  CHECK(census.ok());
  CHECK(census.handles() == 64);
  Row row;
  CHECK(!census.Of(5, &row));

  const float first[3] = {1, 2, 3};
  const float second[3] = {10, 20, 30};
  census.Set(5, first, 0x1000);
  census.Set(5, second, 0x2000);
  census.Parts(5, 29, 0x3000);
  census.Parent(5, 77, 0x4000);
  census.Value(5, 0x5000);
  const float world[3] = {110, 220, 330};
  census.World(5, world, 0x6000);

  CHECK(census.Of(5, &row));
  CHECK(row.handle == 5);
  CHECK(row.calls[static_cast<size_t>(Call::Set)] == 2);
  CHECK(row.calls[static_cast<size_t>(Call::Parts)] == 1);
  CHECK(row.calls[static_cast<size_t>(Call::Parent)] == 1);
  CHECK(row.calls[static_cast<size_t>(Call::Value)] == 1);
  CHECK(row.calls[static_cast<size_t>(Call::World)] == 1);
  CHECK(row.has_set && row.set[0] == 10 && row.set[1] == 20 && row.set[2] == 30);
  CHECK(row.has_world && row.world[0] == 110 && row.world[1] == 220 && row.world[2] == 330);
  CHECK(row.parts == 29);
  CHECK(row.parent == 77);
  CHECK(row.caller[static_cast<size_t>(Call::Set)] == 0x2000);
  CHECK(row.caller[static_cast<size_t>(Call::Parts)] == 0x3000);
  CHECK(row.caller[static_cast<size_t>(Call::Parent)] == 0x4000);
  CHECK(row.caller[static_cast<size_t>(Call::Value)] == 0x5000);
  CHECK(row.caller[static_cast<size_t>(Call::World)] == 0x6000);

  // An object only ever asked about has no place that was given.
  census.World(6, world, 0x6000);
  CHECK(census.Of(6, &row));
  CHECK(!row.has_set && row.has_world);
  CHECK(!census.Of(7, &row));
}

void CountsAHandleItHasNoRoomForAndKeepsNothingOfIt() {
  Census census(8);
  const float place[3] = {1, 2, 3};
  census.Set(8, place, 1);
  census.Parts(1000000, 3, 1);
  census.World(0xFFFFFFFFu, place, 1);
  census.Set(7, place, 1);
  const Totals totals = census.totals();
  CHECK(totals.outside == 3);
  CHECK(totals.calls[static_cast<size_t>(Call::Set)] == 1);
  CHECK(totals.handles[static_cast<size_t>(Call::Set)] == 1);
  CHECK(totals.calls[static_cast<size_t>(Call::Parts)] == 0);
  Row row;
  CHECK(!census.Of(8, &row));
  CHECK(!census.Of(1000000, &row));
  CHECK(census.Of(7, &row));
}

void TotalsCountCallsAndTheHandlesThatHadThem() {
  Census census(32);
  const float place[3] = {0, 0, 0};
  for (int i = 0; i < 5; ++i) census.Set(3, place, 1);
  census.Set(4, place, 1);
  census.Parts(4, 2, 1);
  census.World(9, place, 1);
  census.World(9, place, 1);
  const Totals totals = census.totals();
  CHECK(totals.calls[static_cast<size_t>(Call::Set)] == 6);
  CHECK(totals.handles[static_cast<size_t>(Call::Set)] == 2);
  CHECK(totals.calls[static_cast<size_t>(Call::Parts)] == 1);
  CHECK(totals.handles[static_cast<size_t>(Call::Parts)] == 1);
  CHECK(totals.calls[static_cast<size_t>(Call::World)] == 2);
  CHECK(totals.handles[static_cast<size_t>(Call::World)] == 1);
  CHECK(totals.calls[static_cast<size_t>(Call::Parent)] == 0);
  CHECK(totals.handles[static_cast<size_t>(Call::Parent)] == 0);
  CHECK(totals.outside == 0);
}

void FindsTheObjectsNearAPointNearestFirst() {
  Census census(64);
  const float far_away[3] = {500, 200, 500};
  const float four_off[3] = {104, 200, 300};
  const float one_off[3] = {100, 201, 300};
  const float local[3] = {0.5f, 0, 0};          // a child's place under its parent: near nothing
  const float childs_world[3] = {100, 200, 302};
  census.Set(1, far_away, 1);
  census.Set(2, four_off, 1);
  census.Set(3, one_off, 1);
  census.Set(4, local, 1);
  census.World(4, childs_world, 1);
  census.Parts(5, 3, 1);                        // never given a place: at no point at all

  const float point[3] = {100, 200, 300};
  std::vector<Row> near = census.Near(point, 5, 10);
  CHECK(near.size() == 3);
  if (near.size() == 3) {
    CHECK(near[0].handle == 3 && near[0].distance > 0.99f && near[0].distance < 1.01f);
    CHECK(near[1].handle == 4 && near[1].distance > 1.99f && near[1].distance < 2.01f);
    CHECK(near[2].handle == 2 && near[2].distance > 3.99f && near[2].distance < 4.01f);
  }
  near = census.Near(point, 1.5f, 10);
  CHECK(near.size() == 1 && near[0].handle == 3);
  near = census.Near(point, 5, 2);
  CHECK(near.size() == 2 && near[0].handle == 3 && near[1].handle == 4);
  // The origin: an object without a place is not there, the child's own small place is.
  const float origin[3] = {0, 0, 0};
  near = census.Near(origin, 1, 10);
  CHECK(near.size() == 1 && near[0].handle == 4);
  CHECK(census.Near(point, 5, 0).empty());
}

void RanksTheHandlesWrittenMost() {
  Census census(64);
  const float place[3] = {0, 0, 0};
  for (int i = 0; i < 3; ++i) census.Set(10, place, 1);
  for (int i = 0; i < 7; ++i) census.Set(20, place, 1);
  for (int i = 0; i < 3; ++i) census.Set(5, place, 1);
  census.Parts(30, 4, 1);
  std::vector<Row> top = census.Top(Call::Set, 10);
  CHECK(top.size() == 3);
  if (top.size() == 3) {
    CHECK(top[0].handle == 20);
    CHECK(top[1].handle == 5);     // equal counts: the lower handle first
    CHECK(top[2].handle == 10);
  }
  top = census.Top(Call::Set, 1);
  CHECK(top.size() == 1 && top[0].handle == 20);
  top = census.Top(Call::Parts, 10);
  CHECK(top.size() == 1 && top[0].handle == 30 && top[0].parts == 4);
  CHECK(census.Top(Call::World, 10).empty());
}

void SaysWhoWrites() {
  Census census(64);
  const float place[3] = {0, 0, 0};
  census.Set(1, place, 0xA);
  census.Set(2, place, 0xA);
  census.Set(2, place, 0xA);
  census.Set(3, place, 0xA);
  census.Set(4, place, 0xB);
  census.Set(5, place, 0xC);
  census.Set(6, place, 0xC);
  census.Parts(7, 1, 0xD);
  std::vector<Caller> callers = census.Callers(Call::Set, 10);
  CHECK(callers.size() == 3);
  if (callers.size() == 3) {
    CHECK(callers[0].caller == 0xA && callers[0].handles == 3 && callers[0].calls == 4);
    CHECK(callers[1].caller == 0xC && callers[1].handles == 2 && callers[1].calls == 2);
    CHECK(callers[2].caller == 0xB && callers[2].handles == 1 && callers[2].calls == 1);
  }
  callers = census.Callers(Call::Set, 2);
  CHECK(callers.size() == 2);
  callers = census.Callers(Call::Parts, 10);
  CHECK(callers.size() == 1 && callers[0].caller == 0xD);
}

void ClearForgetsEverything() {
  Census census(16);
  const float place[3] = {1, 2, 3};
  census.Set(3, place, 1);
  census.Set(99, place, 1);
  census.Clear();
  Row row;
  CHECK(!census.Of(3, &row));
  const Totals totals = census.totals();
  CHECK(totals.calls[static_cast<size_t>(Call::Set)] == 0);
  CHECK(totals.outside == 0);
  CHECK(census.Near(place, 1, 10).empty());
}

void ToldFromSeveralThreadsItLosesNoCall() {
  Census census(128);
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; ++t) {
    threads.emplace_back([&census, t] {
      const float place[3] = {static_cast<float>(t), 0, 0};
      for (int i = 0; i < 20000; ++i) {
        census.Set(static_cast<uint32_t>(i % 100), place, static_cast<uint64_t>(t) + 1);
        census.World(100, place, 1);
      }
    });
  }
  for (std::thread& thread : threads) thread.join();
  const Totals totals = census.totals();
  CHECK(totals.calls[static_cast<size_t>(Call::Set)] == 80000);
  CHECK(totals.handles[static_cast<size_t>(Call::Set)] == 100);
  CHECK(totals.calls[static_cast<size_t>(Call::World)] == 80000);
  Row row;
  CHECK(census.Of(0, &row) && row.calls[static_cast<size_t>(Call::Set)] == 800);
}

void CallsHaveNames() {
  const Call all[] = {Call::Set, Call::Parts, Call::Parent, Call::Value, Call::World};
  for (Call call : all) {
    Call back = Call::World;
    CHECK(std::string(Name(call)).size() > 0);
    CHECK(CallNamed(Name(call), &back) && back == call);
  }
  Call call = Call::Set;
  CHECK(std::string(Name(Call::Set)) == "set");
  CHECK(std::string(Name(Call::World)) == "world");
  CHECK(!CallNamed("nothing", &call));
  CHECK(!CallNamed("", &call));
}

}  // namespace

int main() {
  KeepsWhatEachCallSaidLast();
  CountsAHandleItHasNoRoomForAndKeepsNothingOfIt();
  TotalsCountCallsAndTheHandlesThatHadThem();
  FindsTheObjectsNearAPointNearestFirst();
  RanksTheHandlesWrittenMost();
  SaysWhoWrites();
  ClearForgetsEverything();
  ToldFromSeveralThreadsItLosesNoCall();
  CallsHaveNames();
  return test::Finish("write_census_tests");
}
