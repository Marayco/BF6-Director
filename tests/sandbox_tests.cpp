// Sandbox rules (core/sandbox.h): when the level is scanned for its fences, and when the person's
// soldier is made whole.

#include <cmath>
#include <limits>

#include "check.h"
#include "core/sandbox.h"

using namespace bf6d;

namespace {

// The fence can only be held wide once a scan has found it. Fails if a director with no actor in
// its film never looks (the gap before 2026-12-14: the fences were only known after `stage refresh`
// or a film with an actor), or if it scans without end where there is no fence.
void TheLevelIsScannedForItsFencesUntilOneIsKnown() {
  CHECK(FenceScanDue(0, -1.0, 0));            // never asked: now
  CHECK(!FenceScanDue(11, -1.0, 0));          // known: never
  CHECK(!FenceScanDue(11, 1000.0, 5));
  CHECK(!FenceScanDue(0, kFenceScanEvery - 0.1, 0));
  CHECK(FenceScanDue(0, kFenceScanEvery, 0));
}

void ScansThatFoundNoneComeLessOften() {
  CHECK(!FenceScanDue(0, kFenceScanEvery, 1));
  CHECK(FenceScanDue(0, kFenceScanEvery * 2, 1));
  CHECK(!FenceScanDue(0, kFenceScanEvery * 3.9, 2));
  CHECK(FenceScanDue(0, kFenceScanEvery * 4, 2));
  // Never slower than the slowest, however many found none.
  CHECK(FenceScanDue(0, kFenceScanSlowest, 12));
  CHECK(FenceScanDue(0, kFenceScanSlowest, 1000));
  CHECK(!FenceScanDue(0, kFenceScanSlowest - 1, 1000));
  CHECK(FenceScanDue(0, kFenceScanEvery, -3));   // a count that is none
}

// Fails if the person's soldier can die of one hit while directing: the game's full measure (100)
// is a single long fall or blast, so he is kept at the reserve, not made whole after the hit.
void ALivingSoldierIsKeptAtTheReserveADeadOneIsLeft() {
  CHECK(HealthToGive(100.0f, 100.0f) == kHealthReserve);   // whole, as the game made him
  CHECK(HealthToGive(60.0f, 100.0f) == kHealthReserve);
  CHECK(HealthToGive(0.5f, 150.0f) == kHealthReserve);
  CHECK(HealthToGive(kHealthReserve - 1002.0f, 100.0f) == kHealthReserve);   // after a hit
  CHECK(HealthToGive(kHealthReserve, 100.0f) < 0);         // nothing to give
  CHECK(HealthToGive(0.0f, 100.0f) < 0);                   // dead: the game's own death runs
  CHECK(HealthToGive(-5.0f, 100.0f) < 0);
  CHECK(kHealthReserve >= 100000.0f);
}

// Fails if the director leaves him with a health the game never gave (a HUD bar off its scale, a
// soldier nothing in the mission can kill after the director has gone).
void HeIsLeftWithHisFullMeasure() {
  CHECK(HealthToLeave(kHealthReserve, 100.0f) == 100.0f);
  CHECK(HealthToLeave(kHealthReserve - 75.0f, 150.0f) == 150.0f);
  CHECK(HealthToLeave(100.0f, 100.0f) < 0);
  CHECK(HealthToLeave(40.0f, 100.0f) < 0);     // hurt before the director came: his to keep
  CHECK(HealthToLeave(0.0f, 100.0f) < 0);
  const float nan = std::numeric_limits<float>::quiet_NaN();
  CHECK(HealthToLeave(nan, 100.0f) < 0 && HealthToLeave(500.0f, nan) < 0 && HealthToLeave(500.0f, 0.0f) < 0);
}

void TheLevelIsReadAgainForALostSoldierOnceAMinute() {
  CHECK(OwnSoldierScanDue(-1.0));
  CHECK(!OwnSoldierScanDue(kOwnScanEvery - 0.5));
  CHECK(OwnSoldierScanDue(kOwnScanEvery));
}

void NumbersThatAreNoHealthAreLeft() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  CHECK(HealthToGive(nan, 100.0f) < 0 && HealthToGive(50.0f, nan) < 0);
  CHECK(HealthToGive(50.0f, inf) < 0 && HealthToGive(inf, 100.0f) < 0);
  CHECK(HealthToGive(50.0f, 0.0f) < 0 && HealthToGive(0.2f, 0.5f) < 0);
  CHECK(HealthToGive(50.0f, 1.0e9f) < 0);
  CHECK(HealthToGive(-8.9e37f, 100.0f) < 0);   // what an unset field of the component reads
  CHECK(HealthToGive(8.9e37f, 100.0f) < 0);
}

}  // namespace

int main() {
  TheLevelIsScannedForItsFencesUntilOneIsKnown();
  ScansThatFoundNoneComeLessOften();
  ALivingSoldierIsKeptAtTheReserveADeadOneIsLeft();
  HeIsLeftWithHisFullMeasure();
  TheLevelIsReadAgainForALostSoldierOnceAMinute();
  NumbersThatAreNoHealthAreLeft();
  return test::Finish("sandbox_tests");
}