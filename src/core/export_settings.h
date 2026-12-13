#pragma once

// What a video export makes: which stretch of the film, at what rate and size, into what kind of
// file and how clean. A preset sets them all; the person may change any one after. Nothing here
// knows the game or a file: plugin/director.cpp makes the video, ui/export_dialog.cpp shows these.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/json.h"

namespace bf6d {

enum class ExportRange {
  CameraKeys,   // the camera's path, its first key to its last
  WholeFilm,    // frame 0 to the film's last
  Custom,       // from `in` to `out`, frames of the film
};
enum class ExportFormat {
  Mp4,             // H.264 in an MP4: plays anywhere
  PngSequence,     // a folder of numbered pictures, without loss, for an editing program
  Png16Sequence,   // the same at 16 bits a channel: every shade the game drew (it draws 10)
};
enum class ExportQuality { Good, High, Best };
enum class ExportPreset { Quick, Best, Editing };

struct ExportSettings {
  ExportRange range = ExportRange::CameraKeys;
  int in = 0;              // Custom: the first frame of the film
  int out = 0;             //         and the last
  int fps = 0;             // the video's frames a second; 0: the film's own
  int height = 0;          // the video's height in pixels; 0: the picture's own (never larger than it)
  ExportFormat format = ExportFormat::Mp4;
  ExportQuality quality = ExportQuality::High;
  bool hide_interface = true;   // the game's HUD off while it is made, put back after
  int settle_ms = 75;           // how long the game has to draw a frame once it is placed
  float supersample = 1.0f;     // the game draws at this many times the picture's size: 1, 1.5 or 2
  bool pass_depth = false;      // synchronized Z-buffer depth pass (requires DLSS/DLAA)
  bool pass_matte = false;      // synchronized matte/clean-plate pass (ground, sky, particles off)

  bool operator==(const ExportSettings& other) const {
    return range == other.range && in == other.in && out == other.out && fps == other.fps && height == other.height &&
           format == other.format && quality == other.quality && hide_interface == other.hide_interface &&
           settle_ms == other.settle_ms && supersample == other.supersample && pass_depth == other.pass_depth &&
           pass_matte == other.pass_matte;
  }
  bool operator!=(const ExportSettings& other) const { return !(*this == other); }
};

// The choices a dialog offers, best first where it matters.
inline constexpr int kExportRates[] = {24, 25, 30, 50, 60};
inline constexpr int kExportHeights[] = {720, 1080, 1440, 2160};
inline constexpr int kExportFpsLeast = 1;
inline constexpr int kExportFpsMost = 240;
inline constexpr int kExportSettleLeast = 40;
inline constexpr int kExportSettleMost = 1000;

// Supersampling: the game draws its picture at this many times its size and makes it smaller itself
// (Render.ResolutionScale, +0xF8 of the settings group, the game's own 1.0). Measured live
// 2026-12-08 at 1920 x 1030: the picture's fine detail (overlay `frame stats`) rose from
// 0.0212-0.0229 to 0.0257 at 1.5x and to 0.0288-0.0298 at 2x, foliage visibly crisper; the game
// drew about 50 frames a second at 1x, 11 at 1.5x and 5 at 2x while it lasted.
inline constexpr float kSupersamples[] = {1.0f, 1.5f, 2.0f};
// The supersample offered nearest `value`.
float NearestSupersample(float value);
// One of those offered, from "1", "1.5", "2" (or with an x after it). False for anything else.
bool ParseSupersample(std::string_view text, float* out);
// Frames a second the game drew at a supersample, as measured above: for estimates only.
double ExpectedPresentRate(float supersample);
// Frames the game is given to draw after the supersample changes before a frame is taken: it makes
// its buffers again (the first frame came 1-2.5 s later) and its anti-aliasing gathers a history.
inline constexpr int kSupersampleSettleFrames = 10;
// Frames the game draws for each frame of a video, at least, after the camera was placed: so that a
// slow picture (5 frames a second at 2x) is never taken before it shows the new place.
inline constexpr int kExportFramesEach = 3;

// A preset sets the file, its quality, how long each frame settles and the interface; the stretch,
// the rate and the size stay the person's.
void ApplyPreset(ExportPreset preset, ExportSettings* settings);
// The preset these settings are, or false when they are one's own.
bool PresetOf(const ExportSettings& settings, ExportPreset* out);

const char* ExportPresetName(ExportPreset preset);     // "Quick", "Best", "For editing"
const char* ExportRangeName(ExportRange range);        // "camera", "film", "custom": as commands and files say
const char* ExportFormatName(ExportFormat format);     // "mp4", "png", "png16"
const char* ExportQualityName(ExportQuality quality);  // "good", "high", "best"

// What the film is, for a plan.
struct ExportSource {
  int film_fps = 60;
  double film_speed = 1.0;           // the film's speed: 0.25 makes a video four times as long
  int film_length = 0;               // frames
  std::vector<int> camera_keys;      // the camera in use's keys, ascending
  uint32_t picture_width = 0;        // the game's picture, 0 when it is not known
  uint32_t picture_height = 0;
};

// What will be made.
struct ExportPlan {
  bool ok = false;
  std::string problem;     // why not, in words a person can act on, when !ok
  int first = 0;           // the film's frames the video goes from
  int last = 0;            // and to
  int fps = 0;             // the video's rate
  double step = 1.0;       // frames of the film between two frames of the video
  int frames = 0;          // of the video
  uint32_t width = 0;      // the video's size (even for an MP4), 0 when the picture is not known
  uint32_t height = 0;
  double seconds = 0;      // the video's length
  double estimate = 0;     // seconds it should take to make
};
ExportPlan PlanExport(const ExportSettings& settings, const ExportSource& source);

// The band along the timeline's ruler that shows the stretch an export makes: shown while the
// export window is open and whenever the range is one's own; its frames inside the film; `ok` when
// the plan can be made.
struct ExportBand {
  bool shown = false;
  bool ok = false;
  int first = 0;
  int last = 0;
};
ExportBand BandOf(const ExportSettings& settings, const ExportPlan& plan, int film_length, bool window_open);

// "1920 x 1080, 30 fps, 4.1 s, 124 frames: about 15 s to make", or the problem.
std::string ExportSummary(const ExportPlan& plan);

// One option of `video export key=value ...`: range=camera|film|custom, in=<frame>, out=<frame>,
// fps=<1-240|film>, height=<pixels|picture>, format=mp4|png|png16, quality=good|high|best,
// interface=hide|show, settle=<ms>, supersample=1|1.5|2, depth=on|off, matte=on|off,
// preset=quick|best|editing (sets them all, so it comes first).
// False with a reason when the key or the value is not one.
bool ApplyExportOption(std::string_view key, std::string_view value, ExportSettings* settings, std::string* error);

// Companion pass output path beside the beauty export: for an MP4 (`foo.mp4`) returns `foo_<pass>.mp4`;
// for a PNG sequence folder (`foo`) returns `foo\<pass>`.
std::string ExportPassPath(const std::string& beauty_path, bool png_folder, std::string_view pass_name);

// The settings as the editor keeps them in settings.json ("export"), and read back: what the value
// does not say, or says wrongly, stays as it was.
json::Value ExportSettingsValue(const ExportSettings& settings);
void ReadExportSettings(const json::Value& value, ExportSettings* settings);

// The size of a frame of `width` x `height` made `height_wanted` high (0: as it is), never larger
// than it is, the width kept in proportion; both even when `even`.
void ExportSize(uint32_t width, uint32_t height, int height_wanted, bool even, uint32_t* out_width, uint32_t* out_height);

// A picture (red, green, blue, 8 bits each, rows top to bottom, `stride` pixels to a row) made
// smaller: each pixel of the new one is the mean of the part of the old one it covers, taken in
// linear light (so that a fine pattern of light and dark keeps its brightness).
void ShrinkRgb(const uint8_t* rgb, uint32_t width, uint32_t height, uint32_t stride, uint32_t out_width, uint32_t out_height,
               std::vector<uint8_t>* out);

// The same at 16 bits a channel.
void ShrinkRgb16(const uint16_t* rgb, uint32_t width, uint32_t height, uint32_t stride, uint32_t out_width,
                 uint32_t out_height, std::vector<uint16_t>* out);

// A channel of the game's picture as 16 bits: 10 bits (its R10G10B10A2 buffer) or 8, black 0 and
// white 65535, each shade on its own value (narrowed to 10 bits again it is what it was).
inline uint16_t Widen10(uint32_t value) {
  return static_cast<uint16_t>(((value & 1023u) * 65535u + 511u) / 1023u);
}
inline uint16_t Widen8(uint8_t value) { return static_cast<uint16_t>(value * 257u); }

// A 16-bit picture (`stride` pixels to a row) as 8 bits a channel, rounded, `width` pixels to a row.
void NarrowRgb16(const uint16_t* rgb, uint32_t width, uint32_t height, uint32_t stride, std::vector<uint8_t>* out);

// Where a saved file or folder of frames went, for its note: "in <shown>" when it lies right in
// `folder` (the editor's own, e.g. Documents\BF6 Director\Stills; case and slashes ignored) or is a
// bare name, otherwise "in " + the folder that holds it.
std::string SavedWhere(const std::string& path, const std::string& folder, const std::string& shown);

}  // namespace bf6d
