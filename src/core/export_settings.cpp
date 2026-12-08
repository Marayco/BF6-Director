#include "core/export_settings.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>

namespace bf6d {

namespace {

struct PresetValues {
  ExportFormat format;
  ExportQuality quality;
  int settle_ms;
};

PresetValues ValuesOf(ExportPreset preset) {
  switch (preset) {
    case ExportPreset::Best:
      return {ExportFormat::Mp4, ExportQuality::Best, 150};
    case ExportPreset::Editing:
      return {ExportFormat::PngSequence, ExportQuality::Best, 150};
    case ExportPreset::Quick:
    default:
      return {ExportFormat::Mp4, ExportQuality::High, 75};
  }
}

bool ParseInt(std::string_view text, int* out) {
  if (text.empty()) return false;
  int value = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc() || end != text.data() + text.size()) return false;
  *out = value;
  return true;
}

std::string Duration(double seconds) {
  char text[48];
  if (seconds < 90) {
    std::snprintf(text, sizeof(text), "%.0f s", std::max(1.0, std::round(seconds)));
  } else {
    std::snprintf(text, sizeof(text), "%.0f min", std::round(seconds / 60));
  }
  return text;
}

float ToLinear(uint8_t v) {
  const float c = v / 255.0f;
  return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

uint8_t FromLinear(double c) {
  c = std::clamp(c, 0.0, 1.0);
  const double s = c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055;
  return static_cast<uint8_t>(std::lround(std::clamp(s, 0.0, 1.0) * 255));
}

// For each pixel of the new row (or column), the old ones it covers and how much of each.
struct Cover {
  uint32_t first = 0;
  std::vector<double> weights;
};

std::vector<Cover> Covers(uint32_t from, uint32_t to) {
  std::vector<Cover> covers(to);
  const double scale = static_cast<double>(from) / to;
  for (uint32_t o = 0; o < to; ++o) {
    const double a = o * scale, b = (o + 1) * scale;
    Cover& cover = covers[o];
    cover.first = static_cast<uint32_t>(std::floor(a));
    for (uint32_t i = cover.first; i < from && i < b; ++i) {
      const double w = std::min<double>(i + 1, b) - std::max<double>(i, a);
      cover.weights.push_back(std::max(0.0, w));
    }
  }
  return covers;
}

}  // namespace

void ApplyPreset(ExportPreset preset, ExportSettings* settings) {
  const PresetValues values = ValuesOf(preset);
  settings->format = values.format;
  settings->quality = values.quality;
  settings->settle_ms = values.settle_ms;
  settings->hide_interface = true;
}

bool PresetOf(const ExportSettings& settings, ExportPreset* out) {
  for (const ExportPreset preset : {ExportPreset::Quick, ExportPreset::Best, ExportPreset::Editing}) {
    const PresetValues values = ValuesOf(preset);
    if (settings.format == values.format && settings.quality == values.quality &&
        settings.settle_ms == values.settle_ms && settings.hide_interface) {
      *out = preset;
      return true;
    }
  }
  return false;
}

const char* ExportPresetName(ExportPreset preset) {
  switch (preset) {
    case ExportPreset::Best:
      return "Best";
    case ExportPreset::Editing:
      return "For editing";
    default:
      return "Quick";
  }
}

const char* ExportRangeName(ExportRange range) {
  switch (range) {
    case ExportRange::WholeFilm:
      return "film";
    case ExportRange::Custom:
      return "custom";
    default:
      return "camera";
  }
}

const char* ExportFormatName(ExportFormat format) { return format == ExportFormat::PngSequence ? "png" : "mp4"; }

const char* ExportQualityName(ExportQuality quality) {
  switch (quality) {
    case ExportQuality::Good:
      return "good";
    case ExportQuality::Best:
      return "best";
    default:
      return "high";
  }
}

void ExportSize(uint32_t width, uint32_t height, int height_wanted, bool even, uint32_t* out_width,
                uint32_t* out_height) {
  uint32_t w = width, h = height;
  if (width && height && height_wanted > 0 && static_cast<uint32_t>(height_wanted) < height) {
    h = static_cast<uint32_t>(height_wanted);
    w = static_cast<uint32_t>(std::lround(static_cast<double>(width) * h / height));
  }
  if (even) {
    w &= ~1u;
    h &= ~1u;
  }
  *out_width = w;
  *out_height = h;
}

ExportPlan PlanExport(const ExportSettings& settings, const ExportSource& source) {
  ExportPlan plan;
  const int film_fps = std::max(1, source.film_fps);
  plan.fps = settings.fps > 0 ? std::clamp(settings.fps, kExportFpsLeast, kExportFpsMost) : film_fps;
  const double speed = source.film_speed > 0 ? source.film_speed : 1.0;
  plan.step = speed * film_fps / plan.fps;
  const int last_frame = std::max(0, source.film_length - 1);
  switch (settings.range) {
    case ExportRange::CameraKeys:
      if (source.camera_keys.size() < 2) {
        plan.problem = "Place two keys or more on the camera: the video is its path from the first key to the last.";
        return plan;
      }
      plan.first = source.camera_keys.front();
      plan.last = source.camera_keys.back();
      break;
    case ExportRange::WholeFilm:
      plan.first = 0;
      plan.last = last_frame;
      break;
    case ExportRange::Custom:
      plan.first = std::clamp(settings.in, 0, last_frame);
      plan.last = std::clamp(settings.out, 0, last_frame);
      break;
  }
  if (plan.last <= plan.first) {
    plan.problem = settings.range == ExportRange::WholeFilm ? "The film has no length to make a video of."
                                                            : "The last frame has to come after the first.";
    return plan;
  }
  plan.frames = static_cast<int>(std::floor((plan.last - plan.first) / plan.step + 1e-6)) + 1;
  plan.seconds = static_cast<double>(plan.frames) / plan.fps;
  ExportSize(source.picture_width, source.picture_height, settings.height, settings.format == ExportFormat::Mp4,
             &plan.width, &plan.height);
  const double settle = std::clamp(settings.settle_ms, kExportSettleLeast, kExportSettleMost) / 1000.0;
  plan.estimate = plan.frames * std::max(0.12, settle + 0.045);
  plan.ok = true;
  return plan;
}

ExportBand BandOf(const ExportSettings& settings, const ExportPlan& plan, int film_length, bool window_open) {
  ExportBand band;
  const bool custom = settings.range == ExportRange::Custom;
  if (!(window_open || custom) || !(plan.ok || custom) || film_length < 1) return band;
  band.shown = true;
  band.ok = plan.ok;
  const int end = film_length - 1;
  band.first = std::max(0, std::min(end, custom ? settings.in : plan.first));
  band.last = std::max(band.first, std::min(end, custom ? settings.out : plan.last));
  return band;
}

std::string ExportSummary(const ExportPlan& plan) {
  if (!plan.ok) return plan.problem;
  char text[160];
  std::string size = "the picture's size";
  if (plan.width && plan.height) {
    std::snprintf(text, sizeof(text), "%u x %u", plan.width, plan.height);
    size = text;
  }
  std::snprintf(text, sizeof(text), ", %d fps, %.1f s, %d frames: about %s to make", plan.fps, plan.seconds, plan.frames,
                Duration(plan.estimate).c_str());
  return size + text;
}

bool ApplyExportOption(std::string_view key, std::string_view value, ExportSettings* settings, std::string* error) {
  const auto wrong = [&](const char* what) {
    *error = std::string(key) + "=" + std::string(value) + ": " + what;
    return false;
  };
  int number = 0;
  if (key == "preset") {
    if (value == "quick") ApplyPreset(ExportPreset::Quick, settings);
    else if (value == "best") ApplyPreset(ExportPreset::Best, settings);
    else if (value == "editing") ApplyPreset(ExportPreset::Editing, settings);
    else return wrong("quick, best or editing");
    return true;
  }
  if (key == "range") {
    if (value == "camera") settings->range = ExportRange::CameraKeys;
    else if (value == "film") settings->range = ExportRange::WholeFilm;
    else if (value == "custom") settings->range = ExportRange::Custom;
    else return wrong("camera, film or custom");
    return true;
  }
  if (key == "in" || key == "out") {
    if (!ParseInt(value, &number) || number < 0) return wrong("a frame of the film");
    (key == "in" ? settings->in : settings->out) = number;
    return true;
  }
  if (key == "fps") {
    if (value == "film") {
      settings->fps = 0;
      return true;
    }
    if (!ParseInt(value, &number) || number < kExportFpsLeast || number > kExportFpsMost) return wrong("1 to 240, or film");
    settings->fps = number;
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
  if (key == "format") {
    if (value == "mp4") settings->format = ExportFormat::Mp4;
    else if (value == "png") settings->format = ExportFormat::PngSequence;
    else return wrong("mp4 or png");
    return true;
  }
  if (key == "quality") {
    if (value == "good") settings->quality = ExportQuality::Good;
    else if (value == "high") settings->quality = ExportQuality::High;
    else if (value == "best") settings->quality = ExportQuality::Best;
    else return wrong("good, high or best");
    return true;
  }
  if (key == "interface") {
    if (value == "hide") settings->hide_interface = true;
    else if (value == "show") settings->hide_interface = false;
    else return wrong("hide or show");
    return true;
  }
  if (key == "settle") {
    if (!ParseInt(value, &number) || number < kExportSettleLeast || number > kExportSettleMost) {
      return wrong("40 to 1000 ms");
    }
    settings->settle_ms = number;
    return true;
  }
  *error = "no option " + std::string(key) +
           " (preset, range, in, out, fps, height, format, quality, interface, settle)";
  return false;
}

json::Value ExportSettingsValue(const ExportSettings& settings) {
  json::Value value = json::Value::Object();
  value.Set("range", json::Value::String(ExportRangeName(settings.range)));
  value.Set("in", json::Value::Number(settings.in));
  value.Set("out", json::Value::Number(settings.out));
  value.Set("fps", json::Value::Number(settings.fps));
  value.Set("height", json::Value::Number(settings.height));
  value.Set("format", json::Value::String(ExportFormatName(settings.format)));
  value.Set("quality", json::Value::String(ExportQualityName(settings.quality)));
  value.Set("interface", json::Value::String(settings.hide_interface ? "hide" : "show"));
  value.Set("settle", json::Value::Number(settings.settle_ms));
  return value;
}

void ReadExportSettings(const json::Value& value, ExportSettings* settings) {
  if (!value.is_object()) return;
  std::string ignored;
  for (const auto& [key, member] : value.members()) {
    if (key == "preset") continue;
    if (member.is_string()) {
      ApplyExportOption(key, member.as_string(), settings, &ignored);
    } else if (member.is_number()) {
      const double n = member.as_number();
      if (std::floor(n) != n || std::fabs(n) > 1e6) continue;
      // 0 is what the file says for "the film's" rate and "the picture's" height.
      if ((key == "fps" || key == "height") && n == 0) {
        (key == "fps" ? settings->fps : settings->height) = 0;
        continue;
      }
      ApplyExportOption(key, std::to_string(static_cast<int>(n)), settings, &ignored);
    }
  }
}

void ShrinkRgb(const uint8_t* rgb, uint32_t width, uint32_t height, uint32_t stride, uint32_t out_width,
               uint32_t out_height, std::vector<uint8_t>* out) {
  out->assign(static_cast<size_t>(out_width) * out_height * 3, 0);
  if (!rgb || !width || !height || !out_width || !out_height) return;
  float linear[256];
  for (int i = 0; i < 256; ++i) linear[i] = ToLinear(static_cast<uint8_t>(i));
  const std::vector<Cover> across = Covers(width, out_width);
  const std::vector<Cover> down = Covers(height, out_height);
  std::vector<double> row(static_cast<size_t>(out_width) * 3);
  for (uint32_t oy = 0; oy < out_height; ++oy) {
    std::fill(row.begin(), row.end(), 0.0);
    double total_y = 0;
    const Cover& cy = down[oy];
    for (size_t j = 0; j < cy.weights.size(); ++j) {
      const double wy = cy.weights[j];
      if (wy <= 0) continue;
      total_y += wy;
      const uint8_t* line = rgb + static_cast<size_t>(cy.first + j) * stride * 3;
      for (uint32_t ox = 0; ox < out_width; ++ox) {
        const Cover& cx = across[ox];
        double sum[3] = {0, 0, 0};
        double total_x = 0;
        for (size_t i = 0; i < cx.weights.size(); ++i) {
          const double wx = cx.weights[i];
          if (wx <= 0) continue;
          total_x += wx;
          const uint8_t* p = line + static_cast<size_t>(cx.first + i) * 3;
          for (int c = 0; c < 3; ++c) sum[c] += wx * linear[p[c]];
        }
        if (total_x <= 0) continue;
        for (int c = 0; c < 3; ++c) row[ox * 3 + c] += wy * sum[c] / total_x;
      }
    }
    if (total_y <= 0) continue;
    uint8_t* to = out->data() + static_cast<size_t>(oy) * out_width * 3;
    for (size_t i = 0; i < row.size(); ++i) to[i] = FromLinear(row[i] / total_y);
  }
}

}  // namespace bf6d
