#include "core/night.h"

#include <cmath>

#include "check.h"

#define CHECK_EQ(a, b) CHECK((a) == (b))
#define CHECK_NEAR(a, b, e) CHECK(std::fabs(static_cast<double>(a) - static_cast<double>(b)) <= (e))

using namespace bf6d;

namespace {

// Measured on the game's frames the same day: the sun off and the picture taken down 1.5 EV read as
// a moonlit night.
void NightTakesTheSunAndLowersTheExposure() {
  Night night;
  const LightWrites w = NightComes(&night, 0.0f);
  CHECK(!w.sun);
  CHECK_NEAR(w.shift, -1.5f, 1e-6);
  CHECK(night.on);
  CHECK(IsNight(false, night));
}

// The person's own exposure shift is kept under the night: it is lowered from where they had it.
void NightLowersFromThePersonsShift() {
  Night night;
  CHECK_NEAR(NightComes(&night, 0.5f).shift, -1.0f, 1e-6);
  Night dark;
  CHECK_NEAR(NightComes(&dark, -2.5f).shift, kLeastShift, 1e-6);   // no lower than the slider goes
}

// Day puts back what the night changed: the sun, and the shift as it was before.
void DayPutsBackWhatTheNightChanged() {
  Night night;
  NightComes(&night, 0.5f);
  const LightWrites w = DayComes(&night, -1.0f);
  CHECK(w.sun);
  CHECK_NEAR(w.shift, 0.5f, 1e-6);
  CHECK(!night.on);
  CHECK(!IsNight(true, night));
}

// The sun switched back on by hand ends the night as far as the page shows it; a second night after
// that starts from the shift the person had before the first, not from the night's, so it is not
// twice as dark.
void ASecondNightIsNotTwiceAsDark() {
  Night night;
  NightComes(&night, 0.0f);
  CHECK(!IsNight(true, night));   // the sun is on again: not night
  const LightWrites w = NightComes(&night, -1.5f);
  CHECK_NEAR(w.shift, -1.5f, 1e-6);
  CHECK_NEAR(DayComes(&night, w.shift).shift, 0.0f, 1e-6);
}

// Day without a night before it only brings the sun: the shift stays as it is.
void DayWithoutANightOnlyBringsTheSun() {
  Night night;
  const LightWrites w = DayComes(&night, 0.7f);
  CHECK(w.sun);
  CHECK_NEAR(w.shift, 0.7f, 1e-6);
  CHECK(!IsNight(false, night));   // the sun off by hand is not the director's night
}

}  // namespace

int main() {
  NightTakesTheSunAndLowersTheExposure();
  NightLowersFromThePersonsShift();
  DayPutsBackWhatTheNightChanged();
  ASecondNightIsNotTwiceAsDark();
  DayWithoutANightOnlyBringsTheSun();
  return test::Finish("night_tests");
}
