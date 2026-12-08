#pragma once

// File > Export still, a small window of its own: what a still is made as. The game draws its
// picture at 10 bits a channel; a 16-bit PNG keeps every shade of it, where an 8-bit one rounds
// four together. Drawn larger (core/export_settings.h kSupersamples), the game makes its own
// picture finer. Nothing here knows the game or a file: plugin/director.cpp takes the still,
// ui/still_dialog.cpp shows these.

#include <cstdint>
#include <string>
#include <string_view>

#include "core/export_settings.h"
#include "core/json.h"

namespace bf6d {

enum class StillFormat {
  Png,     // 8 bits a channel: opens anywhere
  Png16,   // 16 bits a channel: every shade the game drew, for grading
};
enum class StillPreset { Quick, Best };

struct StillSettings {
  StillFormat format = StillFormat::Png16;
  float supersample = 2.0f;     // the game draws at this many times the picture's size: 1, 1.5 or 2
  int height = 0;               // 0: the picture's own; a smaller one is made so in linear light
  bool hide_interface = true;   // the game's HUD off while it is taken, put back after

  bool operator==(const StillSettings& other) const {
    return format == other.format && supersample == other.supersample && height == other.height &&
           hide_interface == other.hide_interface;
  }
  bool operator!=(const StillSettings& other) const { return !(*this == other); }
};

// A preset sets the file and how large the game draws it; the size stays the person's.
void ApplyStillPreset(StillPreset preset, StillSettings* settings);
// The preset these settings are, or false when they are one's own.
bool StillPresetOf(const StillSettings& settings, StillPreset* out);
const char* StillPresetName(StillPreset preset);   // "Quick", "Best"
const char* StillFormatName(StillFormat format);   // "png", "png16": as commands and the file say

// What will be made.
struct StillPlan {
  uint32_t width = 0;          // the file's size, 0 when the picture is not known
  uint32_t height = 0;
  uint32_t drawn_width = 0;    // the size the game draws it at
  uint32_t drawn_height = 0;
  float supersample = 1.0f;    // of those offered
  int bits = 8;                // a channel
  double estimate = 0;         // seconds it should take
};
StillPlan PlanStill(const StillSettings& settings, uint32_t picture_width, uint32_t picture_height);

// "1920 x 1030 PNG, 16 bits a channel, drawn at 3840 x 2060: about 4 s".
std::string StillSummary(const StillPlan& plan);

// One option of `still export key=value ...`: preset=quick|best (sets the file and the supersample,
// so it comes first), format=png|png16, supersample=1|1.5|2, height=<pixels|picture>,
// interface=hide|show. False with a reason when the key or the value is not one.
bool ApplyStillOption(std::string_view key, std::string_view value, StillSettings* settings, std::string* error);

// The settings as the editor keeps them in settings.json ("still"), and read back: what the value
// does not say, or says wrongly, stays as it was.
json::Value StillSettingsValue(const StillSettings& settings);
void ReadStillSettings(const json::Value& value, StillSettings* settings);

}  // namespace bf6d
