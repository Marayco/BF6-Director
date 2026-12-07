#include <cmath>
#include <limits>

#include "check.h"
#include "core/motion.h"

using namespace bf6d;

namespace {

bool Near(float a, float b, float within = 1e-5f) { return std::fabs(a - b) <= within; }

// The value moves only as time passes.
void TestNoTimeNoMove() {
  CHECK(Approach(0.0f, 1.0f, 0.0f, 0.15f) == 0.0f);
  CHECK(Approach(0.3f, 1.0f, 0.0f, 0.15f) == 0.3f);
}

// About 95% of the way in the time asked for, and never past where it is going.
void TestMostOfTheWayInItsTime() {
  float value = 0;
  for (int i = 0; i < 60; ++i) {
    value = Approach(value, 1.0f, 0.15f / 60.0f, 0.15f);
    CHECK(value <= 1.0f);
  }
  CHECK(value >= 0.95f);
  CHECK(value < 1.0f || value == 1.0f);
  float back = 2.0f;
  for (int i = 0; i < 60; ++i) back = Approach(back, -2.0f, 0.15f / 60.0f, 0.15f);
  CHECK(back <= -2.0f + 4.0f * 0.05f);
  CHECK(back >= -2.0f);
}

// The same motion at 30 and at 300 frames a second.
void TestTheFrameRateDoesNotChangeTheMotion() {
  float slow = 0;
  float fast = 0;
  for (int i = 0; i < 3; ++i) slow = Approach(slow, 1.0f, 1.0f / 30.0f, 0.2f);
  for (int i = 0; i < 30; ++i) fast = Approach(fast, 1.0f, 1.0f / 300.0f, 0.2f);
  CHECK(Near(slow, fast, 1e-4f));
}

// A long frame arrives; so does a value within a thousandth of the way.
void TestItArrives() {
  CHECK(Approach(0.0f, 1.0f, 10.0f, 0.15f) == 1.0f);
  CHECK(Approach(0.9995f, 1.0f, 0.001f, 0.15f) == 1.0f);
  CHECK(Approach(5.0f, 5.0f, 0.016f, 0.15f) == 5.0f);
}

// Nothing to ease over, or nothing that can be read: the target at once.
void TestNoTimeToTakeOrBadNumbersGiveTheTarget() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  CHECK(Approach(0.0f, 1.0f, 0.016f, 0.0f) == 1.0f);
  CHECK(Approach(0.0f, 1.0f, 0.016f, -1.0f) == 1.0f);
  CHECK(Approach(nan, 1.0f, 0.016f, 0.15f) == 1.0f);
  CHECK(Approach(0.0f, 1.0f, nan, 0.15f) == 1.0f);
  CHECK(Approach(0.0f, 1.0f, inf, 0.15f) == 1.0f);
  CHECK(Approach(0.0f, 1.0f, -0.016f, 0.15f) == 0.0f);   // time does not run backwards
}

// How an eased value from 0 to 1 is shown: it starts quick and settles.
void TestEaseOut() {
  CHECK(EaseOut(0.0f) == 0.0f);
  CHECK(EaseOut(1.0f) == 1.0f);
  CHECK(EaseOut(-1.0f) == 0.0f);
  CHECK(EaseOut(2.0f) == 1.0f);
  CHECK(EaseOut(0.5f) > 0.5f);
  float last = 0;
  for (int i = 1; i <= 20; ++i) {
    const float t = EaseOut(static_cast<float>(i) / 20.0f);
    CHECK(t >= last);
    last = t;
  }
}

}  // namespace

int main() {
  TestNoTimeNoMove();
  TestMostOfTheWayInItsTime();
  TestTheFrameRateDoesNotChangeTheMotion();
  TestItArrives();
  TestNoTimeToTakeOrBadNumbersGiveTheTarget();
  TestEaseOut();
  return test::Finish("motion_tests");
}
