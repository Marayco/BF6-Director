#include "core/vehicle_engine.h"

#include <cmath>

#include "check.h"

using namespace bf6d;

namespace {

const char* kUh60 = "Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/TransportAir/Vehicle_UH60_SP";
const char* kAbrams = "Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/CombatGround/Vehicle_Abrams_SP";
const char* kF16 = "Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/Planes/Vehicle_F16_SP";

// Rotors turn on what flies and is not a jet. Fails if a tank or a jet is given an engine to run, or a
// helicopter is not.
void WhoHasRotors() {
  CHECK(TurnsRotors(kUh60));
  CHECK(!TurnsRotors(kAbrams));
  CHECK(!TurnsRotors(kF16));
  CHECK(!TurnsRotors(""));
}

// The engine runs up to its speed in kSpinUpSeconds and down from it in kSpinDownSeconds, a straight
// ramp, never past where it is going. Fails if it jumps, overshoots, or the rates are swapped.
void TheEngineRampsUpAndDown() {
  const float up = kRotorRpm / static_cast<float>(kSpinUpSeconds);
  const float down = kRotorRpm / static_cast<float>(kSpinDownSeconds);
  CHECK(std::fabs(EngineRpmAfter(0, kRotorRpm, 1.0) - up) < 1e-3f);
  CHECK(EngineRpmAfter(0, kRotorRpm, kSpinUpSeconds + 1) == kRotorRpm);
  CHECK(EngineRpmAfter(kRotorRpm - 1, kRotorRpm, 1.0) == kRotorRpm);
  CHECK(std::fabs(EngineRpmAfter(kRotorRpm, 0, 1.0) - (kRotorRpm - down)) < 1e-3f);
  CHECK(EngineRpmAfter(10, 0, 5.0) == 0);
  CHECK(EngineRpmAfter(400, kRotorRpm, 1.0) < 400);           // faster than wanted: down to it
  CHECK(EngineRpmAfter(400, kRotorRpm, 60.0) == kRotorRpm);
  CHECK(EngineRpmAfter(100, kRotorRpm, 0) == 100);            // no time passed
  CHECK(EngineRpmAfter(100, kRotorRpm, -1) == 100);
  CHECK(std::fabs(EngineRpmAfter(NAN, kRotorRpm, 1.0) - up) < 1e-3f);   // nothing read: from a standstill
  CHECK(EngineRpmAfter(-5, 0, 1.0) == 0);
}

// The speed a kind's engine settles at when the game runs it (learned while it moves), else the UH-60's.
// Fails if a reading of a spinning-up engine is taken, or a wild one.
void TheGovernedSpeed() {
  CHECK(GovernedRpm(0) == kRotorRpm);
  CHECK(GovernedRpm(350) == 350);
  CHECK(GovernedRpm(NAN) == kRotorRpm);
  CHECK(GovernedRpm(5) == kRotorRpm);       // an engine still running up
  CHECK(GovernedRpm(50000) == kRotorRpm);   // no rotor turns so
  CHECK(SteadyRpm(283.9f, 284.0f, 2.0));
  CHECK(!SteadyRpm(250, 284, 2.0));          // still rising
  CHECK(!SteadyRpm(284, 284, 0.5));          // not long enough to tell
}

}  // namespace

int main() {
  WhoHasRotors();
  TheEngineRampsUpAndDown();
  TheGovernedSpeed();
  return test::Finish("vehicle_engine_tests");
}
