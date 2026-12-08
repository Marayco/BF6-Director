// The keys of a camera the person has picked: by a click, with Ctrl and Shift, and by a sweep.

#include <vector>

#include "check.h"
#include "core/key_picks.h"

using namespace bf6d;

namespace {

const std::vector<int> kKeys = {0, 30, 60, 90};   // the keys of camera 3

std::vector<int> Frames(std::initializer_list<int> frames) { return std::vector<int>(frames); }

void TestAClickPicksOneKey() {
  KeyPicks picks;
  CHECK(picks.item == 0 && picks.frames.empty());
  ClickKey(&picks, 3, kKeys, 30, false, false);
  CHECK(picks.item == 3 && picks.frames == Frames({30}) && picks.anchor == 30);
  CHECK(Picked(picks, 3, 30) && !Picked(picks, 3, 60) && !Picked(picks, 4, 30));
  ClickKey(&picks, 3, kKeys, 60, false, false);       // another: it takes the place of the first
  CHECK(picks.frames == Frames({60}) && picks.anchor == 60);
  ClickKey(&picks, 3, kKeys, 45, false, false);       // no key there: nothing is picked
  CHECK(picks.frames.empty() && picks.item == 0 && !Picked(picks, 3, 60));
}

void TestCtrlAddsAKeyOrDropsIt() {
  KeyPicks picks;
  ClickKey(&picks, 3, kKeys, 30, false, false);
  ClickKey(&picks, 3, kKeys, 90, true, false);
  CHECK(picks.frames == Frames({30, 90}));
  ClickKey(&picks, 3, kKeys, 0, true, false);
  CHECK(picks.frames == Frames({0, 30, 90}));         // kept in the order of the film
  ClickKey(&picks, 3, kKeys, 30, true, false);
  CHECK(picks.frames == Frames({0, 90}) && picks.item == 3);
  ClickKey(&picks, 3, kKeys, 0, true, false);
  ClickKey(&picks, 3, kKeys, 90, true, false);
  CHECK(picks.frames.empty() && picks.item == 0);     // the last one dropped: none picked
  ClickKey(&picks, 3, kKeys, 45, true, false);        // Ctrl on no key leaves things as they are
  CHECK(picks.frames.empty());
}

void TestShiftPicksTheRunFromTheLastClick() {
  KeyPicks picks;
  ClickKey(&picks, 3, kKeys, 30, false, false);
  ClickKey(&picks, 3, kKeys, 90, false, true);
  CHECK(picks.frames == Frames({30, 60, 90}) && picks.anchor == 30);
  ClickKey(&picks, 3, kKeys, 0, false, true);         // the other way from the same key
  CHECK(picks.frames == Frames({0, 30}) && picks.anchor == 30);
  KeyPicks fresh;
  ClickKey(&fresh, 3, kKeys, 60, false, true);        // nothing to run from: that key alone
  CHECK(fresh.frames == Frames({60}) && fresh.anchor == 60);
}

void TestAnotherCamerasKeyStartsOver() {
  KeyPicks picks;
  ClickKey(&picks, 3, kKeys, 30, false, false);
  ClickKey(&picks, 4, {10, 20}, 10, true, false);     // Ctrl, but the keys of one camera only are picked
  CHECK(picks.item == 4 && picks.frames == Frames({10}));
  ClickKey(&picks, 3, kKeys, 90, false, true);        // Shift across cameras has no run either
  CHECK(picks.item == 3 && picks.frames == Frames({90}));
}

void TestASweepPicksWhatItPasses() {
  KeyPicks picks;
  SweepKeys(&picks, 3, kKeys, 30, 90);
  CHECK(picks.item == 3 && picks.frames == Frames({30, 60, 90}));
  SweepKeys(&picks, 3, kKeys, 30, 60);                // drawn back: it lets go of what it no longer covers
  CHECK(picks.frames == Frames({30, 60}));
  SweepKeys(&picks, 3, kKeys, 85, 20);                // either way round, and between keys
  CHECK(picks.frames == Frames({30, 60}));
  SweepKeys(&picks, 3, kKeys, 31, 59);                // over no key at all
  CHECK(picks.frames.empty() && picks.item == 0);
  SweepKeys(&picks, 3, kKeys, 60, 1000, {0, 45});     // beside what was picked before; 45 is no key
  CHECK(picks.frames == Frames({0, 60, 90}));
  SweepKeys(&picks, 3, kKeys, 30, 30);                // a sweep that has not left its key
  CHECK(picks.frames == Frames({30}) && picks.anchor == 30);
}

void TestPicksFollowTheFilm() {
  KeyPicks picks;
  SweepKeys(&picks, 3, kKeys, 30, 90);
  ShiftPicks(&picks, 5);                              // the picked keys were moved
  CHECK(picks.frames == Frames({35, 65, 95}) && picks.anchor == 35);
  KeepPicks(&picks, {0, 35, 95, 99});                 // one of them is gone from the film
  CHECK(picks.frames == Frames({35, 95}) && picks.item == 3);
  KeepPicks(&picks, {});                              // the camera has no keys any more, or is gone
  CHECK(picks.frames.empty() && picks.item == 0 && picks.anchor == -1);
  ClickKey(&picks, 3, kKeys, 60, false, false);
  ClearPicks(&picks);
  CHECK(picks.frames.empty() && picks.item == 0 && picks.anchor == -1);
}

}  // namespace

int main() {
  TestAClickPicksOneKey();
  TestCtrlAddsAKeyOrDropsIt();
  TestShiftPicksTheRunFromTheLastClick();
  TestAnotherCamerasKeyStartsOver();
  TestASweepPicksWhatItPasses();
  TestPicksFollowTheFilm();
  return test::Finish("key_picks_tests");
}
