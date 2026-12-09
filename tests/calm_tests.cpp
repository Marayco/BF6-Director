#include "core/calm.h"

#include "check.h"

using namespace bf6d;

namespace {

// Calm takes the level's soldiers away at once, and again whenever the mission brings new ones.
void CalmTakesTheLevelsSoldiersAtOnce() {
  Calm calm;
  calm.on = true;
  CHECK(CalmClearsNow(calm, 31, false, 0.0));
  CHECK(!CalmClearsNow(calm, 0, false, 0.0));   // nobody to take
}

void OffItDoesNothing() {
  Calm calm;
  CHECK(!CalmClearsNow(calm, 31, false, 0.0));
}

// The stage takes one request at a time.
void NotWhileTheStageIsAtWork() {
  Calm calm;
  calm.on = true;
  CHECK(!CalmClearsNow(calm, 31, true, 0.0));
}

// The soldiers the level holds on to (the squad's) stay after a clear: they do not make it ask again
// and again; new ones do (a wave a beat spawned).
void WhatTheLevelHoldsOnToIsNotAskedForAgain() {
  Calm calm;
  calm.on = true;
  CalmAsked(&calm, 10.0);
  CalmCleared(&calm, 3);
  CHECK(!CalmClearsNow(calm, 3, false, 20.0));
  CHECK(CalmClearsNow(calm, 5, false, 20.0));
}

// At most once every few seconds, whatever the count says.
void NotTooOften() {
  Calm calm;
  calm.on = true;
  CalmAsked(&calm, 10.0);
  CalmCleared(&calm, 0);
  CHECK(!CalmClearsNow(calm, 4, false, 10.0 + kCalmEverySeconds - 0.1));
  CHECK(CalmClearsNow(calm, 4, false, 10.0 + kCalmEverySeconds + 0.1));
}

// Switched on again, it starts from nothing known: the level's soldiers go at once.
void OnAgainStartsAfresh() {
  Calm calm;
  calm.on = true;
  CalmAsked(&calm, 10.0);
  CalmCleared(&calm, 3);
  CalmSwitch(&calm, false);
  CHECK(!calm.on);
  CalmSwitch(&calm, true);
  CHECK(CalmClearsNow(calm, 3, false, 10.5));
}

}  // namespace

int main() {
  CalmTakesTheLevelsSoldiersAtOnce();
  OffItDoesNothing();
  NotWhileTheStageIsAtWork();
  WhatTheLevelHoldsOnToIsNotAskedForAgain();
  NotTooOften();
  OnAgainStartsAfresh();
  return test::Finish("calm_tests");
}
