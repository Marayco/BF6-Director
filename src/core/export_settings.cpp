#include "core/export_settings.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>

namespace bf6d {

namespace {

struct PresetValues {
  ExportFormat format;
  ExportQuality quality;
  int settle_ms;
  float supersample;
};

// Best and For editing are drawn at twice the size; For editing keeps every shade the game drew.
PresetValues ValuesOf(ExportPreset preset) {
  switch (preset) {
    case ExportPreset::Best:
      return {ExportFormat::Mp4, ExportQuality::Best, 150, 2.0f};
    case ExportPreset::Editing:
      return {ExportFormat::Png16Sequence, ExportQuality::Best, 150, 2.0f};
    case ExportPreset::Quick:
    default:
      return {ExportFormat::Mp4, ExportQuality::High, 75, 1.0f};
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

// 16 bits a channel, to linear light and back.
const std::vector<float>& LinearTable16() {
  static const std::vector<float> table = [] {
    std::vector<float> out(65536);
    for (size_t i = 0; i < out.size(); ++i) {
      const double c = static_cast<double>(i) / 65535.0;
      out[i] = static_cast<float>(c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4));
    }
    return out;
  }();
  return table;
}

uint16_t FromLinear16(double c) {
  c = std::clamp(c, 0.0, 1.0);
  const double s = c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055;
  return static_cast<uint16_t>(std::lround(std::clamp(s, 0.0, 1.0) * 65535));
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

float NearestSupersample(float value) {
  if (!std::isfinite(value)) return 1.0f;
  float best = kSupersamples[0];
  for (const float choice : kSupersamples) {
    if (std::fabs(choice - value) < std::fabs(best - value)) best = choice;
  }
  return best;
}

bool ParseSupersample(std::string_view text, float* out) {
  if (!text.empty() && (text.back() == 'x' || text.back() == 'X')) text.remove_suffix(1);
  if (text.empty() || text.size() > 8) return false;
  const std::string copy(text);
  char* end = nullptr;
  const double value = std::strtod(copy.c_str(), &end);
  if (end != copy.c_str() + copy.size() || !std::isfinite(value)) return false;
  for (const float choice : kSupersamples) {
    if (std::fabs(choice - value) < 0.01) {
      *out = choice;
      return true;
    }
  }
  return false;
}

double ExpectedPresentRate(float supersample) {
  // Measured (see the header), joined by straight lines between.
  const float s = std::clamp(supersample, 1.0f, 2.0f);
  if (s <= 1.5f) return 50.0 + (s - 1.0f) / 0.5f * (11.0 - 50.0);
  return 11.0 + (s - 1.5f) / 0.5f * (5.0 - 11.0);
}

void ApplyPreset(ExportPreset preset, ExportSettings* settings) {
  const PresetValues values = ValuesOf(preset);
  settings->format = values.format;
  settings->quality = values.quality;
  settings->settle_ms = values.settle_ms;
  settings->supersample = values.supersample;
  settings->hide_interface = true;
}

bool PresetOf(const ExportSettings& settings, ExportPreset* out) {
  for (const ExportPreset preset : {ExportPreset::Quick, ExportPreset::Best, ExportPreset::Editing}) {
    const PresetValues values = ValuesOf(preset);
    if (settings.format == values.format && settings.quality == values.quality &&
        settings.settle_ms == values.settle_ms && settings.supersample == values.supersample && settings.hide_interface) {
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

const char* ExportFormatName(ExportFormat format) {
  switch (format) {
    case ExportFormat::PngSequence:
      return "png";
    case ExportFormat::Png16Sequence:
      return "png16";
    default:
      return "mp4";
  }
}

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
  double speed = source.film_speed > 0 && std::isfinite(source.film_speed) ? source.film_speed : 1.0;
  // Document stores speed as a float. Promoting 0.1f directly makes each step
  // slightly too long and drops the last key. Recover exact decimal settings
  // only when they round-trip to the supplied speed.
  const double hundredths = std::round(speed * 100.0) / 100.0;
  if (hundredths > 0 && static_cast<float>(hundredths) == speed) speed = hundredths;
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
  const double intervals = std::floor((static_cast<double>(plan.last) - plan.first) / plan.step + 1e-6);
  if (intervals >= std::numeric_limits<int>::max()) {
    plan.problem = "Too many video frames. Choose a shorter range or a lower frame rate.";
    return plan;
  }
  plan.frames = static_cast<int>(intervals) + 1;
  plan.seconds = static_cast<double>(plan.frames) / plan.fps;
  ExportSize(source.picture_width, source.picture_height, settings.height, settings.format == ExportFormat::Mp4,
             &plan.width, &plan.height);
  const double settle = std::clamp(settings.settle_ms, kExportSettleLeast, kExportSettleMost) / 1000.0;
  // Each frame waits for its settling and for the game to draw it a few times; drawn larger, the
  // game draws far fewer frames a second, and it first takes a while to make its buffers again.
  const float supersample = NearestSupersample(settings.supersample);
  const double rate = ExpectedPresentRate(supersample);
  const double extra_pass = (settings.pass_matte ? std::max(0.055, 2.0 / rate + 0.03) : 0.0) +
                            (settings.pass_depth ? 0.015 : 0.0);
  const double each = std::max({0.12, settle + 0.045, kExportFramesEach / rate + 0.045}) + extra_pass;
  plan.estimate = plan.frames * each + (supersample > 1.0f ? 2.0 + kSupersampleSettleFrames / rate : 0.0);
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
    else if (value == "png16") settings->format = ExportFormat::Png16Sequence;
    else return wrong("mp4, png or png16");
    return true;
  }
  if (key == "supersample") {
    if (!ParseSupersample(value, &settings->supersample)) return wrong("1, 1.5 or 2");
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
  if (key == "depth" || key == "matte") {
    bool on = false;
    if (value == "on" || value == "true" || value == "1") on = true;
    else if (value == "off" || value == "false" || value == "0") on = false;
    else return wrong("on or off");
    (key == "depth" ? settings->pass_depth : settings->pass_matte) = on;
    return true;
  }
  *error = "no option " + std::string(key) +
           " (preset, range, in, out, fps, height, format, quality, interface, settle, supersample, depth, matte)";
  return false;
}

std::string ExportPassPath(const std::string& beauty_path, bool png_folder, std::string_view pass_name) {
  if (png_folder) {
    std::string base = beauty_path;
    while (!base.empty() && (base.back() == '\\' || base.back() == '/')) base.pop_back();
    return base + "\\" + std::string(pass_name);
  }
  const size_t slash = beauty_path.find_last_of("\\/");
  const size_t dot = beauty_path.find_last_of('.');
  if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
    return beauty_path.substr(0, dot) + "_" + std::string(pass_name) + beauty_path.substr(dot);
  }
  return beauty_path + "_" + std::string(pass_name);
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
  value.Set("supersample", json::Value::Number(settings.supersample));
  value.Set("depth", json::Value::Bool(settings.pass_depth));
  value.Set("matte", json::Value::Bool(settings.pass_matte));
  return value;
}

void ReadExportSettings(const json::Value& value, ExportSettings* settings) {
  if (!value.is_object()) return;
  std::string ignored;
  for (const auto& [key, member] : value.members()) {
    if (key == "preset") continue;
    if (member.is_bool()) {
      ApplyExportOption(key, member.as_bool() ? "on" : "off", settings, &ignored);
    } else if (member.is_string()) {
      ApplyExportOption(key, member.as_string(), settings, &ignored);
    } else if (member.is_number()) {
      const double n = member.as_number();
      if (key == "supersample") {   // 1.5 is no whole number
        char text[32];
        std::snprintf(text, sizeof(text), "%g", n);
        ParseSupersample(text, &settings->supersample);
        continue;
      }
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

void ShrinkRgb16(const uint16_t* rgb, uint32_t width, uint32_t height, uint32_t stride, uint32_t out_width,
                 uint32_t out_height, std::vector<uint16_t>* out) {
  out->assign(static_cast<size_t>(out_width) * out_height * 3, 0);
  if (!rgb || !width || !height || !out_width || !out_height) return;
  const std::vector<float>& linear = LinearTable16();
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
      const uint16_t* line = rgb + static_cast<size_t>(cy.first + j) * stride * 3;
      for (uint32_t ox = 0; ox < out_width; ++ox) {
        const Cover& cx = across[ox];
        double sum[3] = {0, 0, 0};
        double total_x = 0;
        for (size_t i = 0; i < cx.weights.size(); ++i) {
          const double wx = cx.weights[i];
          if (wx <= 0) continue;
          total_x += wx;
          const uint16_t* p = line + static_cast<size_t>(cx.first + i) * 3;
          for (int c = 0; c < 3; ++c) sum[c] += wx * linear[p[c]];
        }
        if (total_x <= 0) continue;
        for (int c = 0; c < 3; ++c) row[ox * 3 + c] += wy * sum[c] / total_x;
      }
    }
    if (total_y <= 0) continue;
    uint16_t* to = out->data() + static_cast<size_t>(oy) * out_width * 3;
    for (size_t i = 0; i < row.size(); ++i) to[i] = FromLinear16(row[i] / total_y);
  }
}

void NarrowRgb16(const uint16_t* rgb, uint32_t width, uint32_t height, uint32_t stride, std::vector<uint8_t>* out) {
  out->assign(static_cast<size_t>(width) * height * 3, 0);
  if (!rgb || stride < width) return;
  for (uint32_t y = 0; y < height; ++y) {
    const uint16_t* from = rgb + static_cast<size_t>(y) * stride * 3;
    uint8_t* to = out->data() + static_cast<size_t>(y) * width * 3;
    for (size_t i = 0; i < static_cast<size_t>(width) * 3; ++i) {
      to[i] = static_cast<uint8_t>((from[i] * 255u + 32767u) / 65535u);
    }
  }
}

std::string SavedWhere(const std::string& path, const std::string& folder, const std::string& shown) {
  const size_t slash = path.find_last_of("\\/");
  if (slash == std::string::npos) return "in " + shown;
  const std::string parent = path.substr(0, slash);
  // A folder as Windows compares it: one kind of slash, no case, no slash at the end.
  const auto same = [](std::string text) {
    for (char& c : text) {
      if (c == '/') c = '\\';
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    while (!text.empty() && text.back() == '\\') text.pop_back();
    return text;
  };
  if (!folder.empty() && same(parent) == same(folder)) return "in " + shown;
  return "in " + parent;
}

}  // namespace bf6d
