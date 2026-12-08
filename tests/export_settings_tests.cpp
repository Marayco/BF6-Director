#include "core/export_settings.h"

#include <cmath>
#include <string>
#include <vector>

#include "check.h"

#define CHECK_EQ(a, b) CHECK((a) == (b))
#define CHECK_NEAR(a, b, e) CHECK(std::fabs(static_cast<double>(a) - static_cast<double>(b)) <= (e))

using namespace bf6d;

namespace {

bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

ExportSource Source() {
  ExportSource source;
  source.film_fps = 60;
  source.film_speed = 1.0;
  source.film_length = 600;
  source.camera_keys = {30, 90, 270};
  source.picture_width = 1920;
  source.picture_height = 1030;
  return source;
}

// By default it is what it was: the camera's path, first key to last, at the film's rate and the
// picture's size.
void TheDefaultIsTheCamerasPath() {
  const ExportPlan plan = PlanExport(ExportSettings{}, Source());
  CHECK(plan.ok);
  CHECK_EQ(plan.first, 30);
  CHECK_EQ(plan.last, 270);
  CHECK_EQ(plan.fps, 60);
  CHECK_NEAR(plan.step, 1.0, 1e-9);
  CHECK_EQ(plan.frames, 241);
  CHECK_EQ(plan.width, 1920u);
  CHECK_EQ(plan.height, 1030u);
  CHECK_NEAR(plan.seconds, 241.0 / 60, 1e-9);
  CHECK(plan.estimate > 10);
  const std::string summary = ExportSummary(plan);
  CHECK(Has(summary, "1920 x 1030") && Has(summary, "60 fps") && Has(summary, "241 frames") && Has(summary, "to make"));
}

void TheStretchIsChosen() {
  ExportSettings whole;
  whole.range = ExportRange::WholeFilm;
  ExportPlan plan = PlanExport(whole, Source());
  CHECK(plan.ok && plan.first == 0 && plan.last == 599 && plan.frames == 600);
  ExportSettings custom;
  custom.range = ExportRange::Custom;
  custom.in = 100;
  custom.out = 159;
  plan = PlanExport(custom, Source());
  CHECK(plan.ok && plan.first == 100 && plan.last == 159 && plan.frames == 60);
  custom.out = 9000;   // brought inside the film
  CHECK_EQ(PlanExport(custom, Source()).last, 599);
  custom.out = 100;    // nothing between: no video, and the reason in words
  plan = PlanExport(custom, Source());
  CHECK(!plan.ok && Has(plan.problem, "after"));
  ExportSource one = Source();
  one.camera_keys = {30};
  plan = PlanExport(ExportSettings{}, one);
  CHECK(!plan.ok && Has(plan.problem, "two keys"));
  CHECK(PlanExport(whole, one).ok);   // the whole film needs no keys
}

// A rate of its own: a 60 fps film made at 30 has a frame of the video every two of the film; at
// the film's speed 0.25, four times as many frames.
void TheRateAndTheSpeed() {
  ExportSettings thirty;
  thirty.fps = 30;
  ExportPlan plan = PlanExport(thirty, Source());
  CHECK(plan.ok && plan.fps == 30);
  CHECK_NEAR(plan.step, 2.0, 1e-9);
  CHECK_EQ(plan.frames, 121);
  CHECK_NEAR(plan.seconds, 121.0 / 30, 1e-9);
  ExportSource slow = Source();
  slow.film_speed = 0.25;
  plan = PlanExport(ExportSettings{}, slow);
  CHECK_NEAR(plan.step, 0.25, 1e-9);
  CHECK_EQ(plan.frames, 961);
  thirty.fps = 1000;   // brought into its range
  CHECK_EQ(PlanExport(thirty, Source()).fps, kExportFpsMost);
}

// A size of its own, never larger than the picture, even for an MP4.
void TheSize() {
  uint32_t w = 0, h = 0;
  ExportSize(1920, 1030, 0, true, &w, &h);
  CHECK(w == 1920 && h == 1030);
  ExportSize(1921, 1031, 0, true, &w, &h);
  CHECK(w == 1920 && h == 1030);
  ExportSize(1921, 1031, 0, false, &w, &h);
  CHECK(w == 1921 && h == 1031);
  ExportSize(1920, 1080, 720, true, &w, &h);
  CHECK(w == 1280 && h == 720);
  ExportSize(1920, 1030, 720, true, &w, &h);
  CHECK(h == 720 && w % 2 == 0 && std::abs(static_cast<int>(w) - 1342) <= 1);
  ExportSize(1280, 720, 1080, true, &w, &h);   // never above the picture
  CHECK(w == 1280 && h == 720);
  ExportSettings small;
  small.height = 720;
  const ExportPlan plan = PlanExport(small, Source());
  CHECK(plan.height == 720 && plan.width % 2 == 0);
  ExportSource unknown = Source();
  unknown.picture_width = unknown.picture_height = 0;
  CHECK(PlanExport(small, unknown).ok && PlanExport(small, unknown).width == 0);
  CHECK(Has(ExportSummary(PlanExport(small, unknown)), "picture"));
}

void PresetsSetTheFileAndTheCare() {
  ExportSettings settings;
  settings.range = ExportRange::WholeFilm;
  settings.fps = 30;
  ApplyPreset(ExportPreset::Editing, &settings);
  CHECK(settings.format == ExportFormat::PngSequence);
  CHECK(settings.range == ExportRange::WholeFilm && settings.fps == 30);   // the stretch and rate stay
  ExportPreset seen = ExportPreset::Quick;
  CHECK(PresetOf(settings, &seen) && seen == ExportPreset::Editing);
  ApplyPreset(ExportPreset::Best, &settings);
  CHECK(settings.format == ExportFormat::Mp4 && settings.quality == ExportQuality::Best && settings.settle_ms > 75);
  CHECK(PresetOf(settings, &seen) && seen == ExportPreset::Best);
  ApplyPreset(ExportPreset::Quick, &settings);
  CHECK(PresetOf(settings, &seen) && seen == ExportPreset::Quick);
  CHECK(PresetOf(ExportSettings{}, &seen) && seen == ExportPreset::Quick);   // the default is Quick
  settings.quality = ExportQuality::Good;
  CHECK(!PresetOf(settings, &seen));
  CHECK_EQ(std::string(ExportPresetName(ExportPreset::Editing)), std::string("For editing"));
}

void OptionsByCommand() {
  ExportSettings settings;
  std::string error;
  CHECK(ApplyExportOption("preset", "editing", &settings, &error));
  CHECK(settings.format == ExportFormat::PngSequence);
  CHECK(ApplyExportOption("range", "custom", &settings, &error) && settings.range == ExportRange::Custom);
  CHECK(ApplyExportOption("in", "12", &settings, &error) && settings.in == 12);
  CHECK(ApplyExportOption("out", "48", &settings, &error) && settings.out == 48);
  CHECK(ApplyExportOption("fps", "24", &settings, &error) && settings.fps == 24);
  CHECK(ApplyExportOption("fps", "film", &settings, &error) && settings.fps == 0);
  CHECK(ApplyExportOption("height", "1080", &settings, &error) && settings.height == 1080);
  CHECK(ApplyExportOption("height", "picture", &settings, &error) && settings.height == 0);
  CHECK(ApplyExportOption("format", "mp4", &settings, &error) && settings.format == ExportFormat::Mp4);
  CHECK(ApplyExportOption("quality", "good", &settings, &error) && settings.quality == ExportQuality::Good);
  CHECK(ApplyExportOption("interface", "show", &settings, &error) && !settings.hide_interface);
  CHECK(ApplyExportOption("settle", "200", &settings, &error) && settings.settle_ms == 200);
  CHECK(!ApplyExportOption("fps", "0", &settings, &error) && !error.empty());
  CHECK(!ApplyExportOption("format", "gif", &settings, &error));
  CHECK(!ApplyExportOption("colour", "red", &settings, &error) && Has(error, "colour"));
  CHECK(!ApplyExportOption("settle", "5", &settings, &error));
  CHECK_EQ(settings.settle_ms, 200);   // a wrong value leaves it as it was
}

void KeptInTheSettingsFile() {
  ExportSettings settings;
  settings.range = ExportRange::Custom;
  settings.in = 5;
  settings.out = 95;
  settings.fps = 24;
  settings.height = 1080;
  settings.format = ExportFormat::PngSequence;
  settings.quality = ExportQuality::Best;
  settings.hide_interface = false;
  settings.settle_ms = 300;
  ExportSettings back;
  ReadExportSettings(ExportSettingsValue(settings), &back);
  CHECK(back.range == settings.range && back.in == 5 && back.out == 95 && back.fps == 24 && back.height == 1080);
  CHECK(back.format == settings.format && back.quality == settings.quality && !back.hide_interface && back.settle_ms == 300);
  // What it says wrongly stays as it was.
  json::Value wrong = json::Value::Object();
  wrong.Set("fps", json::Value::Number(-3));
  wrong.Set("format", json::Value::String("gif"));
  wrong.Set("settle", json::Value::String("long"));
  ExportSettings kept = settings;
  ReadExportSettings(wrong, &kept);
  CHECK(kept.fps == 24 && kept.format == ExportFormat::PngSequence && kept.settle_ms == 300);
}

// Smaller, each pixel is the mean of what it covers in linear light: a fine pattern of black and
// white is a grey as bright as the pattern (188 of 255), not 128.
void AFrameMadeSmaller() {
  std::vector<uint8_t> checker(4 * 4 * 3);
  for (uint32_t y = 0; y < 4; ++y) {
    for (uint32_t x = 0; x < 4; ++x) {
      const uint8_t v = (x + y) % 2 ? 255 : 0;
      for (int c = 0; c < 3; ++c) checker[(y * 4 + x) * 3 + c] = v;
    }
  }
  std::vector<uint8_t> out;
  ShrinkRgb(checker.data(), 4, 4, 4, 2, 2, &out);
  CHECK_EQ(out.size(), size_t{2 * 2 * 3});
  for (const uint8_t v : out) CHECK(std::abs(static_cast<int>(v) - 188) <= 1);
  // One colour stays that colour, at a size that does not divide.
  std::vector<uint8_t> flat(5 * 3 * 3);
  for (size_t i = 0; i < flat.size(); i += 3) {
    flat[i] = 200;
    flat[i + 1] = 40;
    flat[i + 2] = 90;
  }
  ShrinkRgb(flat.data(), 5, 3, 5, 3, 2, &out);
  CHECK_EQ(out.size(), size_t{3 * 2 * 3});
  for (size_t i = 0; i < out.size(); i += 3) {
    CHECK(std::abs(out[i] - 200) <= 1 && std::abs(out[i + 1] - 40) <= 1 && std::abs(out[i + 2] - 90) <= 1);
  }
  // A row longer than the picture (the read frame's own stride) is read as wide as the picture.
  std::vector<uint8_t> wide(6 * 2 * 3, 255);
  for (uint32_t y = 0; y < 2; ++y) {
    for (int c = 0; c < 3; ++c) wide[(y * 6 + 4) * 3 + c] = wide[(y * 6 + 5) * 3 + c] = 0;   // past the width
  }
  ShrinkRgb(wide.data(), 4, 2, 6, 2, 1, &out);
  for (const uint8_t v : out) CHECK(v == 255);
}

// The band on the timeline's ruler: where the export goes from and to.
void TheBandOnTheTimeline() {
  ExportSettings settings;
  const ExportSource source = Source();
  // The camera's path: only while the window is open.
  CHECK(!BandOf(settings, PlanExport(settings, source), 600, false).shown);
  ExportBand band = BandOf(settings, PlanExport(settings, source), 600, true);
  CHECK(band.shown && band.ok && band.first == 30 && band.last == 270);
  // One's own stretch: always, and it follows the frames chosen.
  settings.range = ExportRange::Custom;
  settings.in = 100;
  settings.out = 400;
  band = BandOf(settings, PlanExport(settings, source), 600, false);
  CHECK(band.shown && band.ok && band.first == 100 && band.last == 400);
  settings.out = 450;
  CHECK(BandOf(settings, PlanExport(settings, source), 600, false).last == 450);
  // Past the film's end it stops at the last frame; backwards it is shown, not made.
  settings.out = 900;
  CHECK(BandOf(settings, PlanExport(settings, source), 600, false).last == 599);
  settings.in = 300;
  settings.out = 200;
  band = BandOf(settings, PlanExport(settings, source), 600, false);
  CHECK(band.shown && !band.ok && band.first == 300 && band.last == 300);
  // A camera path of one key makes nothing: no band.
  ExportSource one = source;
  one.camera_keys = {30};
  CHECK(!BandOf(ExportSettings{}, PlanExport(ExportSettings{}, one), 600, true).shown);
}

}  // namespace

int main() {
  TheBandOnTheTimeline();
  TheDefaultIsTheCamerasPath();
  TheStretchIsChosen();
  TheRateAndTheSpeed();
  TheSize();
  PresetsSetTheFileAndTheCare();
  OptionsByCommand();
  KeptInTheSettingsFile();
  AFrameMadeSmaller();
  return test::Finish("export_settings_tests");
}
