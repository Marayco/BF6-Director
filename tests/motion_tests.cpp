#include <cmath>
#include <initializer_list>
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

// A window that begins to open is nine tenths of its size and not seen yet; before it began, the
// same.
void TestAnOpeningBeginsSmallAndUnseen() {
  const Opening start = OpeningAt(0.0f);
  CHECK(Near(start.scale, 0.9f));
  CHECK(start.alpha == 0.0f);
  CHECK(!start.done());
  const Opening before = OpeningAt(-1.0f);
  CHECK(Near(before.scale, 0.9f));
  CHECK(before.alpha == 0.0f);
}

// It is short (user, 2026-12-07: "a pop out animation"): still opening at 0.15 s, open by 0.2 s,
// and then exactly as it is, with nothing left to scale or fade.
void TestAnOpeningIsShortAndEndsExactlyOpen() {
  const Opening late = OpeningAt(0.15f);
  CHECK(late.scale < 1.0f);
  CHECK(late.alpha < 1.0f);
  CHECK(!late.done());
  for (const float seconds : {0.2f, 1.0f, 100.0f}) {
    const Opening open = OpeningAt(seconds);
    CHECK(open.scale == 1.0f);
    CHECK(open.alpha == 1.0f);
    CHECK(open.done());
  }
  CHECK(OpeningAt(kOpenSeconds).done());
}

// On the way it only grows and fades in: never smaller or fainter than a moment before, never
// past its own size.
void TestAnOpeningOnlyGrows() {
  Opening last = OpeningAt(0.0f);
  for (int ms = 1; ms <= 250; ++ms) {
    const Opening now = OpeningAt(static_cast<float>(ms) / 1000.0f);
    CHECK(now.scale >= last.scale);
    CHECK(now.alpha >= last.alpha);
    CHECK(now.scale >= 0.9f - 1e-6f);
    CHECK(now.scale <= 1.0f);
    CHECK(now.alpha >= 0.0f);
    CHECK(now.alpha <= 1.0f);
    last = now;
  }
}

// It starts quick and settles: more than half of the way at half of its time.
void TestAnOpeningEasesOut() {
  const Opening half = OpeningAt(kOpenSeconds * 0.5f);
  CHECK(half.alpha > 0.5f);
  CHECK(half.scale > 0.95f);
}

// The same opening at 30 and at 300 frames a second: its time is what the frames add up to.
void TestAnOpeningIsTheSameAtAnyFrameRate() {
  float slow = 0;
  float fast = 0;
  for (int i = 0; i < 3; ++i) slow = OpeningTime(slow, 1.0f / 30.0f);
  for (int i = 0; i < 30; ++i) fast = OpeningTime(fast, 1.0f / 300.0f);
  CHECK(Near(slow, 0.1f));
  CHECK(Near(fast, 0.1f));
  CHECK(Near(OpeningAt(slow).scale, OpeningAt(fast).scale, 1e-4f));
  CHECK(Near(OpeningAt(slow).alpha, OpeningAt(fast).alpha, 1e-4f));
  CHECK(!OpeningAt(slow).done());
  for (int i = 0; i < 3; ++i) slow = OpeningTime(slow, 1.0f / 30.0f);
  CHECK(OpeningAt(slow).done());
}

// A frame longer than the opening ends it; a frame of no time, or of time running backwards,
// moves nothing.
void TestALongFrameOpensItAtOnce() {
  CHECK(OpeningAt(OpeningTime(0.0f, 1.0f)).done());
  CHECK(OpeningTime(0.05f, 0.0f) == 0.05f);
  CHECK(OpeningTime(0.05f, -0.016f) == 0.05f);
}

// A time that cannot be read opens it at once: a window is never left half shown.
void TestAnOpeningWithBadNumbersIsOpen() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  CHECK(OpeningAt(nan).done());
  CHECK(OpeningAt(inf).done());
  CHECK(OpeningAt(OpeningTime(0.05f, nan)).done());
  CHECK(OpeningAt(OpeningTime(0.05f, inf)).done());
  CHECK(OpeningAt(OpeningTime(nan, 0.016f)).done());
}

}  // namespace

int main() {
  TestNoTimeNoMove();
  TestMostOfTheWayInItsTime();
  TestTheFrameRateDoesNotChangeTheMotion();
  TestItArrives();
  TestNoTimeToTakeOrBadNumbersGiveTheTarget();
  TestEaseOut();
  TestAnOpeningBeginsSmallAndUnseen();
  TestAnOpeningIsShortAndEndsExactlyOpen();
  TestAnOpeningOnlyGrows();
  TestAnOpeningEasesOut();
  TestAnOpeningIsTheSameAtAnyFrameRate();
  TestALongFrameOpensItAtOnce();
  TestAnOpeningWithBadNumbersIsOpen();
  return test::Finish("motion_tests");
}
