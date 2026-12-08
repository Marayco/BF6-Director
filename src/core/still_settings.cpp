#include "core/still_settings.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>

namespace bf6d {

namespace {

struct PresetValues {
  StillFormat format;
  float supersample;
};

PresetValues ValuesOf(StillPreset preset) {
  return preset == StillPreset::Quick ? PresetValues{StillFormat::Png, 1.0f} : PresetValues{StillFormat::Png16, 2.0f};
}

bool ParseInt(std::string_view text, int* out) {
  if (text.empty()) return false;
  int value = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc() || end != text.data() + text.size()) return false;
  *out = value;
  return true;
}

}  // namespace

void ApplyStillPreset(StillPreset preset, StillSettings* settings) {
  const PresetValues values = ValuesOf(preset);
  settings->format = values.format;
  settings->supersample = values.supersample;
  settings->hide_interface = true;
}

bool StillPresetOf(const StillSettings& settings, StillPreset* out) {
  for (const StillPreset preset : {StillPreset::Quick, StillPreset::Best}) {
    const PresetValues values = ValuesOf(preset);
    if (settings.format == values.format && settings.supersample == values.supersample && settings.hide_interface) {
      *out = preset;
      return true;
    }
  }
  return false;
}

const char* StillPresetName(StillPreset preset) { return preset == StillPreset::Quick ? "Quick" : "Best"; }

const char* StillFormatName(StillFormat format) { return format == StillFormat::Png16 ? "png16" : "png"; }

StillPlan PlanStill(const StillSettings& settings, uint32_t picture_width, uint32_t picture_height) {
  StillPlan plan;
  ExportSize(picture_width, picture_height, settings.height, false, &plan.width, &plan.height);
  const float supersample = NearestSupersample(settings.supersample);
  plan.supersample = supersample;
  plan.drawn_width = static_cast<uint32_t>(std::lround(picture_width * static_cast<double>(supersample)));
  plan.drawn_height = static_cast<uint32_t>(std::lround(picture_height * static_cast<double>(supersample)));
  plan.bits = settings.format == StillFormat::Png16 ? 16 : 8;
  // Read and written in about half a second; drawn larger, the game first makes its buffers again
  // (1-2.5 s) and draws a few frames at its slower rate, and again when it goes back.
  plan.estimate = 0.5;
  if (supersample > 1.0f) plan.estimate += 2.0 + kSupersampleSettleFrames / ExpectedPresentRate(supersample);
  return plan;
}

std::string StillSummary(const StillPlan& plan) {
  char text[200];
  std::string out = "the picture's size";
  if (plan.width && plan.height) {
    std::snprintf(text, sizeof(text), "%u x %u", plan.width, plan.height);
    out = text;
  }
  std::snprintf(text, sizeof(text), " PNG, %d bits a channel", plan.bits);
  out += text;
  if (plan.supersample > 1.0f && plan.drawn_width && plan.drawn_height) {
    std::snprintf(text, sizeof(text), ", drawn at %u x %u", plan.drawn_width, plan.drawn_height);
    out += text;
  }
  std::snprintf(text, sizeof(text), ": about %.0f s", std::max(1.0, std::round(plan.estimate)));
  return out + text;
}

bool ApplyStillOption(std::string_view key, std::string_view value, StillSettings* settings, std::string* error) {
  const auto wrong = [&](const char* what) {
    *error = std::string(key) + "=" + std::string(value) + ": " + what;
    return false;
  };
  int number = 0;
  if (key == "preset") {
    if (value == "quick") ApplyStillPreset(StillPreset::Quick, settings);
    else if (value == "best") ApplyStillPreset(StillPreset::Best, settings);
    else return wrong("quick or best");
    return true;
  }
  if (key == "format") {
    if (value == "png") settings->format = StillFormat::Png;
    else if (value == "png16") settings->format = StillFormat::Png16;
    else return wrong("png or png16");
    return true;
  }
  if (key == "supersample") {
    if (!ParseSupersample(value, &settings->supersample)) return wrong("1, 1.5 or 2");
    return true;
  }
  if (key == "height") {
    if (value == "picture") {
      settings->height = 0;
      return true;
    }
    if (!ParseInt(value, &number) || number < 16 || number > 8640) return wrong("16 to 8640 pixels, or picture");
    settings->height = number;
    return true;
  }
  if (key == "interface") {
    if (value == "hide") settings->hide_interface = true;
    else if (value == "show") settings->hide_interface = false;
    else return wrong("hide or show");
    return true;
  }
  *error = "no option " + std::string(key) + " (preset, format, supersample, height, interface)";
  return false;
}

json::Value StillSettingsValue(const StillSettings& settings) {
  json::Value value = json::Value::Object();
  value.Set("format", json::Value::String(StillFormatName(settings.format)));
  value.Set("supersample", json::Value::Number(settings.supersample));
  value.Set("height", json::Value::Number(settings.height));
  value.Set("interface", json::Value::String(settings.hide_interface ? "hide" : "show"));
  return value;
}

void ReadStillSettings(const json::Value& value, StillSettings* settings) {
  if (!value.is_object()) return;
  std::string ignored;
  for (const auto& [key, member] : value.members()) {
    if (key == "preset") continue;
    if (member.is_string()) {
      ApplyStillOption(key, member.as_string(), settings, &ignored);
    } else if (member.is_number()) {
      const double n = member.as_number();
      if (!std::isfinite(n) || std::fabs(n) > 1e6) continue;
      if (key == "height" && n == 0) {   // the picture's own
        settings->height = 0;
        continue;
      }
      char text[32];
      std::snprintf(text, sizeof(text), "%g", n);
      ApplyStillOption(key, text, settings, &ignored);
    }
  }
}

}  // namespace bf6d
