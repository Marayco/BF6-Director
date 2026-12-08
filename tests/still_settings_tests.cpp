#include "core/still_settings.h"

#include <cmath>
#include <string>

#include "check.h"

#define CHECK_EQ(a, b) CHECK((a) == (b))
#define CHECK_NEAR(a, b, e) CHECK(std::fabs(static_cast<double>(a) - static_cast<double>(b)) <= (e))

using namespace bf6d;

namespace {

bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// A still starts at its best: every shade the game drew (16 bits a channel), drawn at twice the
// size.
void AStillStartsAtItsBest() {
  const StillSettings settings;
  CHECK(settings.format == StillFormat::Png16);
  CHECK_NEAR(settings.supersample, 2.0, 1e-9);
  CHECK_EQ(settings.height, 0);
  CHECK(settings.hide_interface);
  StillPreset preset = StillPreset::Quick;
  CHECK(StillPresetOf(settings, &preset) && preset == StillPreset::Best);
}

void PresetsSetTheFileAndTheDetail() {
  StillSettings settings;
  settings.height = 720;
  ApplyStillPreset(StillPreset::Quick, &settings);
  CHECK(settings.format == StillFormat::Png);
  CHECK_NEAR(settings.supersample, 1.0, 1e-9);
  CHECK_EQ(settings.height, 720);   // the size stays the person's
  StillPreset seen = StillPreset::Best;
  CHECK(StillPresetOf(settings, &seen) && seen == StillPreset::Quick);
  ApplyStillPreset(StillPreset::Best, &settings);
  CHECK(StillPresetOf(settings, &seen) && seen == StillPreset::Best);
  settings.supersample = 1.5f;   // one's own
  CHECK(!StillPresetOf(settings, &seen));
  CHECK_EQ(std::string(StillPresetName(StillPreset::Best)), std::string("Best"));
}

// The plan: the file's size, what the game draws it at, the bits and about how long.
void ThePlanSaysWhatIsMade() {
  StillSettings settings;
  StillPlan plan = PlanStill(settings, 1920, 1030);
  CHECK(plan.width == 1920 && plan.height == 1030);
  CHECK(plan.drawn_width == 3840 && plan.drawn_height == 2060);
  CHECK_EQ(plan.bits, 16);
  CHECK(plan.estimate > 1.0 && plan.estimate < 15.0);
  std::string summary = StillSummary(plan);
  CHECK(Has(summary, "1920 x 1030") && Has(summary, "16 bits") && Has(summary, "3840 x 2060") && Has(summary, "about"));

  ApplyStillPreset(StillPreset::Quick, &settings);
  plan = PlanStill(settings, 1920, 1030);
  CHECK(plan.drawn_width == 1920 && plan.drawn_height == 1030 && plan.bits == 8);
  CHECK(plan.estimate < 2.0);
  summary = StillSummary(plan);
  CHECK(Has(summary, "8 bits") && !Has(summary, "drawn at"));

  // Smaller: the width kept in proportion; never larger than the picture.
  settings.height = 720;
  plan = PlanStill(settings, 1920, 1080);
  CHECK(plan.width == 1280 && plan.height == 720);
  settings.height = 2160;
  plan = PlanStill(settings, 1920, 1080);
  CHECK(plan.width == 1920 && plan.height == 1080);
  // A picture not known yet: no size, still a plan.
  plan = PlanStill(StillSettings{}, 0, 0);
  CHECK(plan.width == 0 && Has(StillSummary(plan), "picture"));
}

void OptionsByCommand() {
  StillSettings settings;
  std::string error;
  CHECK(ApplyStillOption("preset", "quick", &settings, &error) && settings.format == StillFormat::Png);
  CHECK(ApplyStillOption("format", "png16", &settings, &error) && settings.format == StillFormat::Png16);
  CHECK(ApplyStillOption("supersample", "1.5", &settings, &error));
  CHECK_NEAR(settings.supersample, 1.5, 1e-9);
  CHECK(ApplyStillOption("supersample", "2x", &settings, &error));
  CHECK_NEAR(settings.supersample, 2.0, 1e-9);
  CHECK(ApplyStillOption("height", "1080", &settings, &error) && settings.height == 1080);
  CHECK(ApplyStillOption("height", "picture", &settings, &error) && settings.height == 0);
  CHECK(ApplyStillOption("interface", "show", &settings, &error) && !settings.hide_interface);
  CHECK(!ApplyStillOption("supersample", "3", &settings, &error) && Has(error, "1, 1.5 or 2"));
  CHECK_NEAR(settings.supersample, 2.0, 1e-9);   // a wrong value leaves it as it was
  CHECK(!ApplyStillOption("format", "jpeg", &settings, &error));
  CHECK(!ApplyStillOption("colour", "red", &settings, &error) && Has(error, "colour"));
}

void KeptInTheSettingsFile() {
  StillSettings settings;
  settings.format = StillFormat::Png;
  settings.supersample = 1.5f;
  settings.height = 1080;
  settings.hide_interface = false;
  StillSettings back;
  ReadStillSettings(StillSettingsValue(settings), &back);
  CHECK(back == settings);
  json::Value wrong = json::Value::Object();
  wrong.Set("supersample", json::Value::Number(7));
  wrong.Set("format", json::Value::String("tiff"));
  wrong.Set("height", json::Value::Number(-4));
  StillSettings kept = settings;
  ReadStillSettings(wrong, &kept);
  CHECK(kept == settings);
}

}  // namespace

int main() {
  AStillStartsAtItsBest();
  PresetsSetTheFileAndTheDetail();
  ThePlanSaysWhatIsMade();
  OptionsByCommand();
  KeptInTheSettingsFile();
  return test::Finish("still_settings_tests");
}
