#include "core/look_track.h"

#include <cmath>
#include <string>
#include <vector>

#include "check.h"

#define CHECK_EQ(a, b) CHECK((a) == (b))
#define CHECK_NEAR(a, b, e) CHECK(std::fabs(static_cast<double>(a) - static_cast<double>(b)) <= (e))

using namespace bf6d;

namespace {

void ChannelNamesAndClamping() {
  LookChannel ch = LookChannel::Fade;
  CHECK(LookChannelFromName("dof-focus", &ch) && ch == LookChannel::DofFocus);
  CHECK(LookChannelFromName("focus", &ch) && ch == LookChannel::DofFocus);
  CHECK(LookChannelFromName("dof-blur", &ch) && ch == LookChannel::DofBlur);
  CHECK(LookChannelFromName("exposure", &ch) && ch == LookChannel::Exposure);
  CHECK(LookChannelFromName("fade", &ch) && ch == LookChannel::Fade);
  CHECK(!LookChannelFromName("unknown", &ch));
  CHECK_EQ(std::string(LookChannelName(LookChannel::DofFocus)), "dof-focus");
  CHECK_EQ(std::string(LookChannelName(LookChannel::Fade)), "fade");
  CHECK_NEAR(ClampLookValue(LookChannel::DofFocus, -5.0f), 0.1f, 1e-6);
  CHECK_NEAR(ClampLookValue(LookChannel::DofFocus, 999.0f), 500.0f, 1e-6);
  CHECK_NEAR(ClampLookValue(LookChannel::Fade, 1.5f), 1.0f, 1e-6);
  CHECK_NEAR(ClampLookValue(LookChannel::Fade, -0.2f), 0.0f, 1e-6);
  CHECK_NEAR(ClampRampSpeed(0.001f), kMinRampSpeed, 1e-6);
  CHECK_NEAR(ClampRampSpeed(10.0f), kMaxRampSpeed, 1e-6);
}

void LookCurveInterpolationAndMonotonicity() {
  std::vector<LookKey> keys;
  float v = 0;
  CHECK(!SampleLookCurve(keys, 10.0, &v));
  SetLookKey(&keys, 60, 20.0f, KeyEase::Smooth);
  SetLookKey(&keys, 0, 5.0f, KeyEase::Smooth);
  SetLookKey(&keys, 120, 5.0f, KeyEase::Smooth);
  CHECK_EQ(keys.size(), size_t{3});
  CHECK_EQ(keys[0].frame, 0);
  CHECK_EQ(keys[1].frame, 60);
  CHECK_EQ(keys[2].frame, 120);
  // Clamps outside ends.
  CHECK(SampleLookCurve(keys, -10.0, &v) && std::fabs(v - 5.0f) < 1e-5f);
  CHECK(SampleLookCurve(keys, 200.0, &v) && std::fabs(v - 5.0f) < 1e-5f);
  // Hits exact peaks without overshoot.
  for (int f = 0; f <= 120; ++f) {
    CHECK(SampleLookCurve(keys, f, &v));
    CHECK(v >= 5.0f - 1e-4f && v <= 20.0f + 1e-4f);
  }
  CHECK(SampleLookCurve(keys, 60.0, &v) && std::fabs(v - 20.0f) < 1e-5f);
  // Upsert replaces existing frame, Remove deletes it.
  SetLookKey(&keys, 60, 15.0f, KeyEase::Hold);
  CHECK_EQ(keys.size(), size_t{3});
  CHECK(SampleLookCurve(keys, 90.0, &v) && std::fabs(v - 15.0f) < 1e-5f);
  CHECK(RemoveLookKey(&keys, 60));
  CHECK(!RemoveLookKey(&keys, 60));
  CHECK_EQ(keys.size(), size_t{2});
}

void LinearAndEaseSegments() {
  std::vector<LookKey> lin;
  SetLookKey(&lin, 0, 0.0f, KeyEase::Linear);
  SetLookKey(&lin, 100, 1.0f, KeyEase::Linear);
  float v = 0;
  CHECK(SampleLookCurve(lin, 25.0, &v));
  CHECK_NEAR(v, 0.25, 1e-5);
  CHECK(SampleLookCurve(lin, 75.0, &v));
  CHECK_NEAR(v, 0.75, 1e-5);

  std::vector<LookKey> eased;
  SetLookKey(&eased, 0, 0.0f, KeyEase::Ease);
  SetLookKey(&eased, 100, 1.0f, KeyEase::Ease);
  CHECK(SampleLookCurve(eased, 50.0, &v));
  CHECK_NEAR(v, 0.5, 1e-5);
  float v25 = 0;
  CHECK(SampleLookCurve(eased, 25.0, &v25));
  CHECK(v25 > 0.0f && v25 < 0.25f);  // eased start moves slower than linear
}

void SpeedRampAndRampedExportFrames() {
  std::vector<SpeedKey> ramp;
  CHECK_NEAR(SampleSpeedRamp(ramp, 50.0), 1.0, 1e-6);
  // Constant 0.5x ramp doubles the number of output frames compared to 1.0x.
  SetSpeedKey(&ramp, 0, 0.5f, KeyEase::Linear);
  SetSpeedKey(&ramp, 60, 0.5f, KeyEase::Linear);
  const std::vector<double> half = BuildRampedFrames(0, 60, 60, 60, 1.0, ramp);
  CHECK_EQ(half.size(), size_t{121});
  CHECK_NEAR(half.front(), 0.0, 1e-6);
  CHECK_NEAR(half.back(), 60.0, 1e-6);

  // Bullet-time dip 1.0 -> 0.25 -> 1.0 produces strictly monotonic frames ending cleanly at last.
  ramp.clear();
  SetSpeedKey(&ramp, 0, 1.0f, KeyEase::Ease);
  SetSpeedKey(&ramp, 30, 0.25f, KeyEase::Ease);
  SetSpeedKey(&ramp, 60, 1.0f, KeyEase::Ease);
  const std::vector<double> dipped = BuildRampedFrames(0, 60, 60, 60, 1.0, ramp);
  CHECK(dipped.size() > 61 && dipped.size() < 241);
  CHECK_NEAR(dipped.front(), 0.0, 1e-6);
  CHECK_NEAR(dipped.back(), 60.0, 1e-6);
  for (size_t i = 1; i < dipped.size(); ++i) CHECK(dipped[i] > dipped[i - 1]);
  CHECK(RemoveSpeedKey(&ramp, 30) && ramp.size() == 2);
}

void AutoFocusComputesChestDistance() {
  const float cam[3] = {0.0f, 1.35f, 0.0f};
  const float feet[3] = {10.0f, 0.0f, 0.0f};
  CHECK_NEAR(AutoFocusDistance(cam, feet), 10.0, 1e-4);
  const float close[3] = {0.0f, 0.0f, 0.01f};
  CHECK_NEAR(AutoFocusDistance(cam, close), 0.1, 1e-4);
}

}  // namespace

int main() {
  ChannelNamesAndClamping();
  LookCurveInterpolationAndMonotonicity();
  LinearAndEaseSegments();
  SpeedRampAndRampedExportFrames();
  AutoFocusComputesChestDistance();
  return test::Finish("look_track_tests");
}
