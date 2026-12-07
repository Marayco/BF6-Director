#include <cmath>
#include <initializer_list>
#include <limits>

#include "check.h"
#include "core/forced_value.h"

using namespace bf6d;

namespace {

bool Near(float a, float b) { return std::fabs(a - b) < 1e-5f; }

float Shown(float game, float unset, float inverse) {
  float shown = 12345.0f;
  CHECK(ShownForcedVec(game, unset, inverse, &shown));
  return shown;
}

// --- values of floats --------------------------------------------------------------------------

void TestAValueTheGameDoesNotForceShowsAsUnset() {
  CHECK(Near(Shown(-1.0f, -1.0f, 0), -1.0f));   // bloom's amount: the level's own
  CHECK(Near(Shown(-1.0f, 1.0f, 0), 1.0f));     // the vignette's: the game's own is exactly 1
}

void TestAForcedValueShowsAsItIs() {
  CHECK(Near(Shown(0.3f, -1.0f, 0), 0.3f));
  CHECK(Near(Shown(0.0f, -1.0f, 0), 0.0f));     // forced to none is not the same as not forced
  CHECK(Near(Shown(12.0f, -1.0f, 0), 12.0f));
}

void TestAnInverseShowsASizeForTheGamesScale() {
  // Film grain: the level's own texture scale is 1.5, shown as a size of 1; a smaller scale is
  // a larger grain.
  CHECK(Near(Shown(1.5f, -1.0f, 1.5f), 1.0f));
  CHECK(Near(Shown(0.25f, -1.0f, 1.5f), 6.0f));
  CHECK(Near(Shown(3.0f, -1.0f, 1.5f), 0.5f));
}

void TestAnInverseOfNothingIsNotForced() {
  CHECK(Near(Shown(-1.0f, -1.0f, 1.5f), -1.0f));
  CHECK(Near(Shown(0.0f, -1.0f, 1.5f), -1.0f));
}

void TestAValueThatCannotBeReadIsNoValue() {
  float shown = 0;
  CHECK(!ShownForcedVec(std::numeric_limits<float>::quiet_NaN(), -1.0f, 0, &shown));
  CHECK(!ShownForcedVec(std::numeric_limits<float>::infinity(), -1.0f, 3.0f, &shown));
}

void TestTheEditorsValueIsWrittenAsItIs() {
  float game = 0;
  CHECK(WrittenForcedVec(0.25f, 0, &game));
  CHECK(Near(game, 0.25f));
  CHECK(WrittenForcedVec(0.0f, 0, &game));     // none, forced
  CHECK(Near(game, 0.0f));
}

void TestBelowZeroTheGamesOwnGoesBack() {
  float game = 7.0f;
  CHECK(!WrittenForcedVec(-1.0f, 0, &game));
  CHECK(!WrittenForcedVec(-1.0f, 1.5f, &game));
}

void TestASizeIsWrittenAsTheGamesScale() {
  float game = 0;
  CHECK(WrittenForcedVec(1.0f, 1.5f, &game));
  CHECK(Near(game, 1.5f));
  CHECK(WrittenForcedVec(6.0f, 1.5f, &game));
  CHECK(Near(game, 0.25f));
  // A size of nothing has no scale: the game's own goes back.
  CHECK(!WrittenForcedVec(0.0f, 1.5f, &game));
}

void TestASizeComesBackAsItWasGiven() {
  for (const float size : {0.5f, 1.0f, 2.0f, 4.0f, 8.0f}) {
    float game = 0;
    CHECK(WrittenForcedVec(size, 1.5f, &game));
    CHECK(Near(Shown(game, -1.0f, 1.5f), size));
  }
}

void TestAValueThatIsNoNumberIsNotWritten() {
  float game = 0;
  CHECK(!WrittenForcedVec(std::numeric_limits<float>::quiet_NaN(), 0, &game));
  CHECK(!WrittenForcedVec(std::numeric_limits<float>::infinity(), 1.5f, &game));
}

// --- switches ----------------------------------------------------------------------------------

void TestASwitchTheGameDoesNotForceShowsOn() { CHECK(ShownForcedSwitch(-1) == 1.0f); }

void TestAForcedSwitchShowsWhatItIsForcedTo() {
  CHECK(ShownForcedSwitch(1) == 1.0f);
  CHECK(ShownForcedSwitch(0) == 0.0f);
}

void TestASwitchIsForcedOnOrOff() {
  CHECK(WrittenForcedSwitch(1.0f) == 1);
  CHECK(WrittenForcedSwitch(0.0f) == 0);
  CHECK(WrittenForcedSwitch(0.6f) == 1);
  CHECK(WrittenForcedSwitch(0.4f) == 0);
}

}  // namespace

int main() {
  TestAValueTheGameDoesNotForceShowsAsUnset();
  TestAForcedValueShowsAsItIs();
  TestAnInverseShowsASizeForTheGamesScale();
  TestAnInverseOfNothingIsNotForced();
  TestAValueThatCannotBeReadIsNoValue();
  TestTheEditorsValueIsWrittenAsItIs();
  TestBelowZeroTheGamesOwnGoesBack();
  TestASizeIsWrittenAsTheGamesScale();
  TestASizeComesBackAsItWasGiven();
  TestAValueThatIsNoNumberIsNotWritten();
  TestASwitchTheGameDoesNotForceShowsOn();
  TestAForcedSwitchShowsWhatItIsForcedTo();
  TestASwitchIsForcedOnOrOff();
  return test::Finish("forced_value_tests");
}
