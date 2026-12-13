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
  // The editor supplies a float. At a tenth of the speed the last camera key
  // lands on sample 2400 at 60 fps and 1200 at 30 fps, counting from zero.
  slow.film_speed = 0.1f;
  plan = PlanExport(ExportSettings{}, slow);
  CHECK_EQ(plan.frames, 2401);
  CHECK_NEAR(plan.first + (plan.frames - 1) * plan.step, plan.last, 1e-9);
  CHECK_EQ(PlanExport(thirty, slow).frames, 1201);
  slow.film_speed = 0.05f;
  CHECK_EQ(PlanExport(thirty, slow).frames, 2401);
  slow.film_speed = 0.10001f;   // a genuinely different speed still ends between samples
  CHECK_EQ(PlanExport(thirty, slow).frames, 1200);
  slow.camera_keys = {0, 1000000000};
  slow.film_length = 1000000001;
  CHECK(!PlanExport(thirty, slow).ok);   // too many output frames for the writer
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
  CHECK(settings.format == ExportFormat::Png16Sequence);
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
  CHECK(settings.format == ExportFormat::Png16Sequence);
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

// A video may be drawn at 1.5 or 2 times the picture's size (the game makes it smaller itself), and
// its frames written with every shade the game drew (16-bit PNG).
void TheBestIsDrawnLargerAndKeepsEveryShade() {
  ExportSettings settings;
  CHECK_NEAR(settings.supersample, 1.0, 1e-9);   // the default stays Quick
  ApplyPreset(ExportPreset::Best, &settings);
  CHECK_NEAR(settings.supersample, 2.0, 1e-9);
  CHECK(settings.format == ExportFormat::Mp4);
  ApplyPreset(ExportPreset::Editing, &settings);
  CHECK(settings.format == ExportFormat::Png16Sequence && settings.supersample == 2.0f);
  ExportPreset seen = ExportPreset::Quick;
  CHECK(PresetOf(settings, &seen) && seen == ExportPreset::Editing);
  settings.supersample = 1.0f;   // one's own
  CHECK(!PresetOf(settings, &seen));
  ApplyPreset(ExportPreset::Quick, &settings);
  CHECK_NEAR(settings.supersample, 1.0, 1e-9);

  std::string error;
  CHECK(ApplyExportOption("supersample", "1.5", &settings, &error) && settings.supersample == 1.5f);
  CHECK(ApplyExportOption("supersample", "2x", &settings, &error) && settings.supersample == 2.0f);
  CHECK(!ApplyExportOption("supersample", "4", &settings, &error) && settings.supersample == 2.0f);
  CHECK(ApplyExportOption("format", "png16", &settings, &error) && settings.format == ExportFormat::Png16Sequence);
  CHECK_EQ(std::string(ExportFormatName(ExportFormat::Png16Sequence)), std::string("png16"));

  ExportSettings back;
  ReadExportSettings(ExportSettingsValue(settings), &back);
  CHECK(back == settings);
  json::Value wrong = json::Value::Object();
  wrong.Set("supersample", json::Value::Number(9));
  ExportSettings kept = settings;
  ReadExportSettings(wrong, &kept);
  CHECK(kept.supersample == 2.0f);

  // A 16-bit PNG frame need not be of even size; drawn larger, it takes longer to make.
  ExportSource odd = Source();
  odd.picture_width = 1921;
  odd.picture_height = 1031;
  ExportSettings deep;
  deep.format = ExportFormat::Png16Sequence;
  ExportPlan plan = PlanExport(deep, odd);
  CHECK(plan.ok && plan.width == 1921 && plan.height == 1031);
  const double plain = plan.estimate;
  deep.supersample = 2.0f;
  plan = PlanExport(deep, odd);
  CHECK(plan.estimate > plain * 2);
  CHECK(ExpectedPresentRate(1.0f) > ExpectedPresentRate(1.5f) && ExpectedPresentRate(1.5f) > ExpectedPresentRate(2.0f));
  CHECK_NEAR(NearestSupersample(1.4f), 1.5, 1e-9);
  CHECK_NEAR(NearestSupersample(0.2f), 1.0, 1e-9);
  CHECK_NEAR(NearestSupersample(9.0f), 2.0, 1e-9);
}

// The game's 10 bits a channel as 16: black is 0, white 65535, and each of the 1024 shades comes
// back exactly when narrowed again.
void TenBitsWidenedLoseNothing() {
  CHECK_EQ(Widen10(0), 0);
  CHECK_EQ(Widen10(1023), 65535);
  CHECK_EQ(Widen8(0), 0);
  CHECK_EQ(Widen8(255), 65535);
  CHECK_EQ(Widen8(128), 128 * 257);
  bool exact = true;
  uint16_t last = 0;
  for (uint32_t v = 0; v < 1024; ++v) {
    const uint16_t wide = Widen10(v);
    if ((wide * 1023u + 32767u) / 65535u != v) exact = false;
    if (v > 0 && wide <= last) exact = false;
    last = wide;
  }
  CHECK(exact);
  // To 8 bits: rounded, and a row longer than the picture is read as wide as the picture.
  const uint16_t rgb[] = {0, 65535, 257 * 77, 128, 129, 32896, 9, 9, 9};
  std::vector<uint8_t> narrow;
  NarrowRgb16(rgb, 2, 1, 3, &narrow);
  CHECK_EQ(narrow.size(), size_t{6});
  CHECK(narrow.size() == 6 && narrow[0] == 0 && narrow[1] == 255 && narrow[2] == 77 && narrow[3] == 0 && narrow[4] == 1 &&
        narrow[5] == 128);
}

// Made smaller at 16 bits, as at 8: in linear light, a fine pattern of black and white is a grey as
// bright as the pattern.
void ADeepFrameMadeSmaller() {
  std::vector<uint16_t> checker(4 * 4 * 3);
  for (uint32_t y = 0; y < 4; ++y) {
    for (uint32_t x = 0; x < 4; ++x) {
      const uint16_t v = (x + y) % 2 ? 65535 : 0;
      for (int c = 0; c < 3; ++c) checker[(y * 4 + x) * 3 + c] = v;
    }
  }
  std::vector<uint16_t> out;
  ShrinkRgb16(checker.data(), 4, 4, 4, 2, 2, &out);
  CHECK_EQ(out.size(), size_t{2 * 2 * 3});
  for (const uint16_t v : out) CHECK(std::abs(static_cast<int>(v) - 48195) <= 40);
  std::vector<uint16_t> flat(5 * 3 * 3);
  for (size_t i = 0; i < flat.size(); i += 3) {
    flat[i] = 51400;
    flat[i + 1] = 10280;
    flat[i + 2] = 23130;
  }
  ShrinkRgb16(flat.data(), 5, 3, 5, 3, 2, &out);
  for (size_t i = 0; i < out.size(); i += 3) {
    CHECK(std::abs(out[i] - 51400) <= 2 && std::abs(out[i + 1] - 10280) <= 2 && std::abs(out[i + 2] - 23130) <= 2);
  }
  std::vector<uint16_t> wide(6 * 2 * 3, 65535);
  for (uint32_t y = 0; y < 2; ++y) {
    for (int c = 0; c < 3; ++c) wide[(y * 6 + 4) * 3 + c] = wide[(y * 6 + 5) * 3 + c] = 0;   // past the width
  }
  ShrinkRgb16(wide.data(), 4, 2, 6, 2, 1, &out);
  for (const uint16_t v : out) CHECK(v == 65535);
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

// Where a saved file went, as its note says it (regression, 2026-12-08: a still saved by command in
// another folder was said to be "in Documents\BF6 Director\Stills").
void TheNoteNamesTheFolderItWentTo() {
  const std::string stills = "C:\\Users\\someone\\Documents\\BF6 Director\\Stills";
  const std::string shown = "Documents\\BF6 Director\\Stills";
  CHECK_EQ(SavedWhere(stills + "\\Still 1.png", stills, shown), "in Documents\\BF6 Director\\Stills");
  // Case and the kind of slash do not matter on Windows.
  CHECK_EQ(SavedWhere("c:/users/someone/documents/bf6 director/stills/Still 1.png", stills, shown),
           "in Documents\\BF6 Director\\Stills");
  // Anywhere else: that folder, whole.
  CHECK_EQ(SavedWhere("D:\\Renders\\shot.png", stills, shown), "in D:\\Renders");
  CHECK_EQ(SavedWhere(stills + "\\deeper\\shot.png", stills, shown), "in " + stills + "\\deeper");
  // A folder of frames is named as it is, wherever it lies.
  CHECK_EQ(SavedWhere("D:\\Renders\\frames", "C:\\Videos", "Documents\\BF6 Director\\Videos"), "in D:\\Renders");
  // A bare name and an unknown home: nothing to say but the known folder's name.
  CHECK_EQ(SavedWhere("shot.png", stills, shown), "in Documents\\BF6 Director\\Stills");
  CHECK_EQ(SavedWhere("D:\\Renders\\shot.png", "", shown), "in D:\\Renders");
}

void MultiPassOptionsAndPaths() {
  ExportSettings settings;
  std::string error;
  CHECK(!settings.pass_depth && !settings.pass_matte);
  CHECK(ApplyExportOption("depth", "on", &settings, &error) && settings.pass_depth);
  CHECK(ApplyExportOption("matte", "on", &settings, &error) && settings.pass_matte);
  CHECK(!ApplyExportOption("depth", "maybe", &settings, &error));
  CHECK(settings.pass_depth);
  ExportSettings back;
  ReadExportSettings(ExportSettingsValue(settings), &back);
  CHECK(back.pass_depth && back.pass_matte);
  CHECK(ApplyExportOption("depth", "off", &settings, &error) && !settings.pass_depth);
  CHECK(ApplyExportOption("matte", "off", &settings, &error) && !settings.pass_matte);
  CHECK(ApplyExportOption("clean", "on", &settings, &error) && settings.pass_matte);
  CHECK(ApplyExportOption("clean", "off", &settings, &error) && !settings.pass_matte);
  CHECK_EQ(ExportPassPath("C:\\Videos\\Shot.mp4", false, "matte"), "C:\\Videos\\Shot_matte.mp4");
  CHECK_EQ(ExportPassPath("C:\\Videos\\Shot.mp4", false, "depth"), "C:\\Videos\\Shot_depth.mp4");
  CHECK_EQ(ExportPassPath("C:\\Videos\\Shot", true, "matte"), "C:\\Videos\\Shot\\matte");
  CHECK_EQ(ExportPassPath("C:\\Videos\\Shot\\", true, "depth"), "C:\\Videos\\Shot\\depth");
  ExportSettings plain;
  ExportSettings with_matte;
  with_matte.pass_matte = true;
  CHECK(PlanExport(with_matte, Source()).estimate > PlanExport(plain, Source()).estimate);
  // Upscaling a lower-res DLSS depth buffer to output resolution preserves flat values cleanly.
  std::vector<uint8_t> small(2 * 2 * 3, 180);
  std::vector<uint8_t> up;
  ShrinkRgb(small.data(), 2, 2, 2, 4, 4, &up);
  CHECK_EQ(up.size(), size_t{4 * 4 * 3});
  for (const uint8_t v : up) CHECK(std::abs(static_cast<int>(v) - 180) <= 1);
}

}  // namespace

int main() {
  TheNoteNamesTheFolderItWentTo();
  TheBandOnTheTimeline();
  TheDefaultIsTheCamerasPath();
  TheStretchIsChosen();
  TheRateAndTheSpeed();
  TheSize();
  PresetsSetTheFileAndTheCare();
  OptionsByCommand();
  KeptInTheSettingsFile();
  AFrameMadeSmaller();
  TheBestIsDrawnLargerAndKeepsEveryShade();
  TenBitsWidenedLoseNothing();
  ADeepFrameMadeSmaller();
  MultiPassOptionsAndPaths();
  return test::Finish("export_settings_tests");
}
