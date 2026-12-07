#include <cmath>
#include <initializer_list>

#include "check.h"
#include "core/grain_tint.h"

using namespace bf6d;

namespace {

bool Near(float a, float b, float within = 1e-3f) { return std::fabs(a - b) <= within; }

// Hues are a circle: 359.99 is next to 0.
bool HueNear(float a, float b, float within) {
  const float d = std::fabs(a - b);
  return std::fmin(d, 360.0f - d) <= within && a >= 0.0f && a < 360.0f;
}

bool Scales(float amount, float saturation, float hue, float r, float g, float b) {
  float scales[3] = {};
  GrainScales(amount, saturation, hue, scales);
  return Near(scales[0], r) && Near(scales[1], g) && Near(scales[2], b);
}

// Saturation 0 is the game's grain: grey, the same amount in every channel, whatever the hue.
void TestGreyGrainIsTheSameInEveryChannel() {
  CHECK(Scales(3.0f, 0.0f, 30.0f, 3.0f, 3.0f, 3.0f));
  CHECK(Scales(10.0f, 0.0f, 240.0f, 10.0f, 10.0f, 10.0f));
  CHECK(Scales(0.0f, 1.0f, 120.0f, 0.0f, 0.0f, 0.0f));   // no grain is no grain in any colour
}

// At full saturation the grain is the hue at full strength: its strongest channel carries the
// amount, and a channel the hue does not have gets none.
void TestFullSaturationIsTheHue() {
  CHECK(Scales(10.0f, 1.0f, 0.0f, 10.0f, 0.0f, 0.0f));      // red
  CHECK(Scales(10.0f, 1.0f, 120.0f, 0.0f, 10.0f, 0.0f));    // green
  CHECK(Scales(10.0f, 1.0f, 240.0f, 0.0f, 0.0f, 10.0f));    // blue
  CHECK(Scales(10.0f, 1.0f, 60.0f, 10.0f, 10.0f, 0.0f));    // yellow
  CHECK(Scales(4.0f, 1.0f, 30.0f, 4.0f, 2.0f, 0.0f));       // orange
  CHECK(Scales(4.0f, 1.0f, 390.0f, 4.0f, 2.0f, 0.0f));      // round the circle
  CHECK(Scales(4.0f, 1.0f, -330.0f, 4.0f, 2.0f, 0.0f));
}

// Between the two, each channel goes from the amount toward the hue's share of it.
void TestHalfSaturationIsHalfWay() {
  CHECK(Scales(3.0f, 0.5f, 30.0f, 3.0f, 2.25f, 1.5f));
  CHECK(Scales(8.0f, 0.25f, 240.0f, 6.0f, 6.0f, 8.0f));
}

// The grain is never stronger than its amount, and saturation is kept between 0 and 1.
void TestTheAmountIsTheMost() {
  for (float hue = 0.0f; hue < 360.0f; hue += 7.5f) {
    for (const float saturation : {0.0f, 0.3f, 0.7f, 1.0f}) {
      float scales[3] = {};
      GrainScales(5.0f, saturation, hue, scales);
      const float most = std::fmax(scales[0], std::fmax(scales[1], scales[2]));
      CHECK(Near(most, 5.0f));
      for (const float scale : scales) CHECK(scale >= 0.0f && scale <= 5.0f + 1e-4f);
    }
  }
  CHECK(Scales(5.0f, 2.0f, 0.0f, 5.0f, 0.0f, 0.0f));
  CHECK(Scales(5.0f, -1.0f, 0.0f, 5.0f, 5.0f, 5.0f));
}

// What the game holds reads back as the amount, saturation and hue that made it.
void TestTheScalesReadBack() {
  for (const float amount : {0.5f, 3.0f, 10.0f}) {
    for (const float saturation : {0.1f, 0.5f, 1.0f}) {
      for (const float hue : {0.0f, 30.0f, 60.0f, 95.0f, 180.0f, 222.0f, 300.0f, 359.0f}) {
        float scales[3] = {};
        GrainScales(amount, saturation, hue, scales);
        float a = -5.0f;
        float s = -5.0f;
        float h = -5.0f;
        CHECK(ReadGrainScales(scales, &a, &s, &h));
        CHECK(Near(a, amount));
        CHECK(Near(s, saturation));
        CHECK(HueNear(h, hue, 0.05f));
      }
    }
  }
}

// Grey grain has no hue to read: the hue is left as it was, as it is for no grain at all.
void TestGreyGrainLeavesTheHue() {
  float a = 0;
  float s = 0;
  float h = 77.0f;
  const float grey[3] = {3.0f, 3.0f, 3.0f};
  CHECK(ReadGrainScales(grey, &a, &s, &h));
  CHECK(Near(a, 3.0f) && Near(s, 0.0f) && Near(h, 77.0f));
  const float none[3] = {0.0f, 0.0f, 0.0f};
  s = 0.5f;
  CHECK(ReadGrainScales(none, &a, &s, &h));
  CHECK(Near(a, 0.0f) && Near(s, 0.0f) && Near(h, 77.0f));
}

// A trace of colour too small to read back is no colour: it is written as grey, so what is written
// reads back as what was given (a lent grain given back at 0 from the slider depends on it).
void TestATraceOfColourIsGrey() {
  float scales[3] = {};
  GrainScales(3.0f, kGrainLeastSaturation * 0.9f, 30.0f, scales);
  CHECK(scales[0] == 3.0f && scales[1] == 3.0f && scales[2] == 3.0f);
  float a = 0;
  float s = 1;
  float h = 77.0f;
  CHECK(ReadGrainScales(scales, &a, &s, &h));
  CHECK(s == 0.0f && h == 77.0f);
}

// The least colour that is written reads back, at any hue and amount: it is not lost on the way.
void TestTheLeastColourReadsBack() {
  for (const float amount : {0.5f, 3.0f, 12.0f}) {
    for (float hue = 0.0f; hue < 360.0f; hue += 15.0f) {
      float scales[3] = {};
      GrainScales(amount, kGrainLeastSaturation, hue, scales);
      float a = 0;
      float s = 0;
      float h = -1.0f;
      CHECK(ReadGrainScales(scales, &a, &s, &h));
      CHECK(Near(s, kGrainLeastSaturation, 1e-5f));
    }
  }
}

// While the game does not force its grain it keeps -1 in each channel: nothing to read.
void TestTheGamesOwnGrainIsNotRead() {
  float a = 1;
  float s = 1;
  float h = 1;
  const float own[3] = {-1.0f, -1.0f, -1.0f};
  CHECK(!ReadGrainScales(own, &a, &s, &h));
  const float broken[3] = {std::nanf(""), 3.0f, 3.0f};
  CHECK(!ReadGrainScales(broken, &a, &s, &h));
  CHECK(a == 1 && s == 1 && h == 1);
}

}  // namespace

int main() {
  TestGreyGrainIsTheSameInEveryChannel();
  TestFullSaturationIsTheHue();
  TestHalfSaturationIsHalfWay();
  TestTheAmountIsTheMost();
  TestTheScalesReadBack();
  TestGreyGrainLeavesTheHue();
  TestATraceOfColourIsGrey();
  TestTheLeastColourReadsBack();
  TestTheGamesOwnGrainIsNotRead();
  return test::Finish("grain_tint_tests");
}
