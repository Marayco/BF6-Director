// File > Export video: a small window of its own beside the timeline. A preset sets the file and
// how carefully each frame is made; the stretch, size and rate are chosen under it. The bottom line
// says what will be made and about how long it takes, or why it cannot be.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <iterator>
#include <string>
#include <vector>

#include "core/export_settings.h"
#include "core/file_names.h"
#include "ui/director_ui.h"
#include "ui/files.h"

namespace bf6d::ui {

namespace {

constexpr Choice kPresets[] = {
    {0, "Quick", "An MP4 of the picture as it is: the fastest"},
    {1, "Best", "An MP4 at its best quality, drawn at twice the size: slow"},
    {2, "For editing", "16-bit PNG frames drawn at twice the size, without loss, for an editing program: slow"},
};
constexpr Choice kDetail[] = {
    {1.0f, "1x", "The picture as the game draws it"},
    {1.5f, "1.5x", "Drawn at 1.5 times the size and made smaller by the game: finer, about four times as slow"},
    {2.0f, "2x", "Drawn at twice the size: the finest, about ten times as slow"},
};
constexpr Choice kRanges[] = {
    {0, "Camera keys", "The camera's path, from its first key to its last"},
    {1, "Whole film", "From the film's first frame to its last"},
    {2, "Custom", "From one frame to another of your own"},
};
constexpr Choice kRates[] = {
    {0, "Film's", "The film's own frames a second"},
    {24, "24", "24 frames a second, as cinema"},
    {30, "30", "30 frames a second"},
    {60, "60", "60 frames a second"},
};
constexpr Choice kFiles[] = {
    {0, "MP4", "H.264 in an MP4: plays anywhere"},
    {1, "PNG frames", "A folder of numbered pictures and timing.json, without loss"},
    {2, "PNG 16-bit", "The same with every shade the game drew (it draws 10 bits), for grading"},
};
constexpr Choice kQualities[] = {
    {0, "Good", "A small file"},
    {1, "High", "Film grain and fine ground keep their detail"},
    {2, "Best", "As clean as the encoder gets it: a large file"},
};
constexpr const char* kHeightNames[] = {"720p", "1080p", "1440p", "2160p"};

ExportRange RangeOf(float value) {
  return value > 1.5f ? ExportRange::Custom : value > 0.5f ? ExportRange::WholeFilm : ExportRange::CameraKeys;
}
float ValueOf(ExportRange range) {
  return range == ExportRange::Custom ? 2.0f : range == ExportRange::WholeFilm ? 1.0f : 0.0f;
}

}  // namespace

void DirectorUi::OpenExportDialog() {
  const VideoNow video = host_->VideoState();
  if (!video.can) {
    Notify("A video can only be made in the game.", 2);
    return;
  }
  if (video.busy) return;
  if (export_open_) {   // the menu or the action again closes it, as the browser's does
    export_open_ = false;
    return;
  }
  export_open_ = true;
  export_focus_ = true;
}

ExportSource DirectorUi::ExportSourceNow() const {
  ExportSource source;
  source.film_fps = std::max(1, doc_->film().fps);
  source.film_speed = doc_->speed();
  source.film_length = doc_->shot().length;
  if (const Item* camera = Camera()) source.camera_keys = camera->keys;
  source.picture_width = static_cast<uint32_t>(std::max(0.0f, in_->width));
  source.picture_height = static_cast<uint32_t>(std::max(0.0f, in_->height));
  return source;
}

void DirectorUi::DrawExportDialog() {
  if (!export_open_) return;
  const VideoNow video = host_->VideoState();
  if (video.busy) {
    export_open_ = false;
    return;
  }
  ExportSettings chosen = settings_.video;
  const ExportSource source = ExportSourceNow();
  const ExportPlan plan = PlanExport(chosen, source);
  const bool mp4 = chosen.format == ExportFormat::Mp4;
  const bool custom = chosen.range == ExportRange::Custom;
  const bool larger = host_->StillState().supersample;   // drawing larger needs the game's settings
  const bool blasted = video.level_blasted;
  const int rows = 9 + (custom ? 2 : 0) + (mp4 ? 1 : 0);
  const float strip = px(46);
  const float width = px(440);
  const float blast_extra = blasted ? px(34) : 0.0f;
  const float height = strip + px(10) + px(34) * static_cast<float>(rows) + px(12) + blast_extra + px(40) + px(32) + px(18);
  // Beside the outliner, over the top of the picture, as the other small windows are.
  const ImVec2 anchor((layout_.left.w > 0 ? layout_.left.right() : 0.0f) + px(10) + width, layout_.picture.y + px(10));
  Rect content;
  const bool focus = export_focus_;
  export_focus_ = false;
  bool start = false;
  if (BeginPopOut("##export", "Export video", ImVec2(width, height), ImVec2(width, height), &export_open_, focus, &content,
                  &anchor)) {
    const float page_width = row_width_;
    const float page_share = label_share_;
    row_width_ = content.w;
    label_share_ = 0.26f;
    ImGui::SetCursorScreenPos(ImVec2(content.x, content.y));
    // Each row from the content's left edge: the window has no padding of its own, so a new line
    // would start at its very edge (regression, 2026-12-08: every row under the first fell off it).
    const auto row = [&] { ImGui::SetCursorScreenPos(ImVec2(content.x, ImGui::GetCursorScreenPos().y)); };

    ExportPreset preset = ExportPreset::Quick;
    const float lit = PresetOf(chosen, &preset) ? static_cast<float>(preset) : NAN;
    const int picked = ChoiceField("Preset", kPresets, 3, lit);
    if (picked >= 0) bf6d::ApplyPreset(static_cast<ExportPreset>(picked), &chosen);

    row();
    const int range = ChoiceField("Range", kRanges, 3, ValueOf(chosen.range));
    if (range >= 0) {
      chosen.range = RangeOf(kRanges[range].value);
      // A stretch of one's own starts as the camera's path, or the whole film without one.
      if (chosen.range == ExportRange::Custom && chosen.out <= chosen.in) {
        const bool path = source.camera_keys.size() >= 2;
        chosen.in = path ? source.camera_keys.front() : 0;
        chosen.out = path ? source.camera_keys.back() : std::max(0, source.film_length - 1);
      }
    }
    if (chosen.range == ExportRange::Custom) {
      const float last = static_cast<float>(std::max(1, source.film_length - 1));
      float in = static_cast<float>(chosen.in);
      float out = static_cast<float>(chosen.out);
      const auto at = [&](float frame) {
        char text[48];
        std::snprintf(text, sizeof(text), "%.2f s (frame %d)", frame / source.film_fps, static_cast<int>(std::lround(frame)));
        return std::string(text);
      };
      row();
      if (SliderField("From", &in, 0, last, at(in))) chosen.in = static_cast<int>(std::lround(in));
      row();
      if (SliderField("To", &out, 0, last, at(out))) chosen.out = static_cast<int>(std::lround(out));
    }

    // The picture's size, or a smaller one of the usual heights.
    std::vector<Choice> sizes{{0, "Picture", "The game's picture as it is"}};
    for (size_t i = 0; i < std::size(kExportHeights); ++i) {
      if (static_cast<float>(kExportHeights[i]) < in_->height - 0.5f) {
        sizes.push_back({static_cast<float>(kExportHeights[i]), kHeightNames[i], "Made smaller, in linear light"});
      }
    }
    if (chosen.height > 0 && static_cast<float>(chosen.height) >= in_->height - 0.5f) chosen.height = 0;
    row();
    const int size = ChoiceField("Size", sizes.data(), static_cast<int>(sizes.size()), static_cast<float>(chosen.height));
    if (size >= 0) chosen.height = static_cast<int>(sizes[static_cast<size_t>(size)].value);

    row();
    const int rate = ChoiceField("Rate", kRates, 4, static_cast<float>(chosen.fps));
    if (rate >= 0) chosen.fps = static_cast<int>(kRates[rate].value);

    row();
    const int detail = ChoiceField("Detail", kDetail, larger ? 3 : 1, NearestSupersample(chosen.supersample));
    if (detail >= 0) chosen.supersample = kDetail[detail].value;

    row();
    const float file_lit = chosen.format == ExportFormat::Png16Sequence ? 2.0f : chosen.format == ExportFormat::PngSequence ? 1.0f : 0.0f;
    const int file = ChoiceField("File", kFiles, 3, file_lit);
    if (file >= 0) {
      chosen.format = file == 2 ? ExportFormat::Png16Sequence : file == 1 ? ExportFormat::PngSequence : ExportFormat::Mp4;
    }
    if (mp4) {
      row();
      const int quality = ChoiceField("Quality", kQualities, 3, static_cast<float>(static_cast<int>(chosen.quality)));
      if (quality >= 0) chosen.quality = static_cast<ExportQuality>(quality);
    }
    row();
    ToggleField("Hide the HUD", &chosen.hide_interface);
    row();
    ToggleField("Depth pass (DLSS)", &chosen.pass_depth);
    row();
    ToggleField("Matte / clean pass", &chosen.pass_matte);
    row_width_ = page_width;
    label_share_ = page_share;

    // What will be made, or why not; blast warning when prior explosions damaged walls; then Export.
    ImDrawList* list = ImGui::GetWindowDrawList();
    float y = ImGui::GetCursorScreenPos().y + px(8);
    if (blasted) {
      list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(content.x, y), color::Accent(),
                    "Level has blast damage: reload checkpoint for pristine walls before final export.", nullptr, content.w);
      y += px(34);
    }
    const std::string line = ExportSummary(plan);
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(content.x, y), plan.ok ? color::kTextDim : color::kRecord,
                  line.c_str(), nullptr, content.w);
    const float button = std::max(px(110), DialogButtonWidth("Export"));
    const ImVec2 at(content.right() - button, y + px(44));
    start = DialogButton("Export", at, button, 1, plan.ok);
    if (CaptionButton("##show-videos", "Show the folder", ImVec2(at.x - px(12), at.y + px(6)), "Documents\\BF6 Director\\Videos")) {
      const std::string folder = VideosFolder();
      std::string error;
      if (folder.empty() || !ShowFolder(folder, &error)) Notify("The videos folder cannot be shown: " + error, 2);
    }
  }
  EndPopOut();
  if (chosen != settings_.video) {
    Settings next = settings_;
    next.video = chosen;
    ChangeSettings(next);
  }
  if (start) {
    export_open_ = false;
    StartExport();
  }
}

// The video as the window says, into Documents\BF6 Director\Videos: "<film> <time>.mp4", or a
// folder of that name for PNG frames.
void DirectorUi::StartExport() {
  const VideoNow video = host_->VideoState();
  if (!video.can || video.busy) return;
  ExportSettings settings = settings_.video;
  if (!host_->StillState().supersample) settings.supersample = 1.0f;   // only the game draws larger
  const ExportPlan plan = PlanExport(settings, ExportSourceNow());
  if (!plan.ok) {
    Notify(plan.problem, 2);
    return;
  }
  const std::string folder = VideosFolder();
  if (folder.empty()) {
    Notify("Windows did not say where Documents is: the video has nowhere to go.", 2);
    return;
  }
  const std::time_t seconds = std::time(nullptr);
  std::tm now = {};
  localtime_s(&now, &seconds);
  char stamp[32];
  std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H-%M-%S", &now);
  const std::string name = SafeFileName(FilmName());
  StopPlayback();
  if (catalog_open_) CloseCatalog();
  EndPlacing(true);   // one carried stays where he stands; one not there yet is not added
  const bool mp4 = settings.format == ExportFormat::Mp4;
  host_->ExportVideo(folder + "\\" + (name.empty() ? std::string("Video") : name) + " " + stamp + (mp4 ? ".mp4" : ""),
                     settings);
}

}  // namespace bf6d::ui
