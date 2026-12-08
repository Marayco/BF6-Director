// File > Export still: a small window of its own beside the outliner, as Export video's. A preset
// sets the file and how large the game draws it; the size and the HUD are chosen under it. The
// bottom line says what will be made and about how long it takes.

#include <algorithm>
#include <cmath>
#include <ctime>
#include <iterator>
#include <string>
#include <vector>

#include "core/file_names.h"
#include "core/still_settings.h"
#include "ui/director_ui.h"
#include "ui/files.h"

namespace bf6d::ui {

namespace {

constexpr Choice kStillPresets[] = {
    {0, "Quick", "A PNG of the picture as it is, at once"},
    {1, "Best", "Every shade the game drew (16 bits), drawn at twice the size: a few seconds"},
};
constexpr Choice kStillFiles[] = {
    {0, "PNG", "8 bits a channel: opens anywhere"},
    {1, "PNG 16-bit", "Every shade the game drew (it draws 10 bits), for grading"},
};
constexpr Choice kStillDetail[] = {
    {1.0f, "1x", "The picture as the game draws it"},
    {1.5f, "1.5x", "Drawn at 1.5 times the size and made smaller by the game: finer"},
    {2.0f, "2x", "Drawn at twice the size: the finest, and the game slows for a few seconds"},
};
constexpr int kStillHeights[] = {720, 1080, 1440};
constexpr const char* kStillHeightNames[] = {"720p", "1080p", "1440p"};

}  // namespace

void DirectorUi::OpenStillDialog() {
  const StillNow still = host_->StillState();
  if (!still.can) {
    Notify("A still can only be taken from the game.", 2);
    return;
  }
  if (still_open_) {   // the menu or the action again closes it, as Export video's does
    still_open_ = false;
    return;
  }
  still_open_ = true;
  still_focus_ = true;
}

void DirectorUi::DrawStillDialog() {
  if (!still_open_) return;
  const StillNow still = host_->StillState();
  StillSettings chosen = settings_.still;
  const uint32_t picture_width = static_cast<uint32_t>(std::max(0.0f, in_->width));
  const uint32_t picture_height = static_cast<uint32_t>(std::max(0.0f, in_->height));
  const int rows = 5;
  const float strip = px(46);
  const float width = px(440);
  const float height = strip + px(10) + px(34) * static_cast<float>(rows) + px(12) + px(40) + px(32) + px(18);
  // Beside the outliner, over the top of the picture, as the other small windows are.
  const ImVec2 anchor((layout_.left.w > 0 ? layout_.left.right() : 0.0f) + px(10) + width, layout_.picture.y + px(10));
  Rect content;
  const bool focus = still_focus_;
  still_focus_ = false;
  bool start = false;
  if (BeginPopOut("##still", "Export still", ImVec2(width, height), ImVec2(width, height), &still_open_, focus, &content,
                  &anchor)) {
    const float page_width = row_width_;
    const float page_share = label_share_;
    row_width_ = content.w;
    label_share_ = 0.26f;
    ImGui::SetCursorScreenPos(ImVec2(content.x, content.y));
    // Each row from the content's left edge (the window has no padding of its own).
    const auto row = [&] { ImGui::SetCursorScreenPos(ImVec2(content.x, ImGui::GetCursorScreenPos().y)); };

    StillPreset preset = StillPreset::Quick;
    const float lit = StillPresetOf(chosen, &preset) ? static_cast<float>(preset) : NAN;
    const int picked = ChoiceField("Preset", kStillPresets, 2, lit);
    if (picked >= 0) ApplyStillPreset(static_cast<StillPreset>(picked), &chosen);

    row();
    const int file = ChoiceField("File", kStillFiles, 2, chosen.format == StillFormat::Png16 ? 1.0f : 0.0f);
    if (file >= 0) chosen.format = file == 1 ? StillFormat::Png16 : StillFormat::Png;

    // Drawn larger needs the game's own settings: elsewhere (the stand-in) only 1x is offered.
    row();
    const int detail_count = still.supersample ? 3 : 1;
    const int detail = ChoiceField("Detail", kStillDetail, detail_count, NearestSupersample(chosen.supersample));
    if (detail >= 0) chosen.supersample = kStillDetail[detail].value;

    // The picture's size, or a smaller one of the usual heights.
    std::vector<Choice> sizes{{0, "Picture", "The game's picture as it is"}};
    for (size_t i = 0; i < std::size(kStillHeights); ++i) {
      if (static_cast<float>(kStillHeights[i]) < in_->height - 0.5f) {
        sizes.push_back({static_cast<float>(kStillHeights[i]), kStillHeightNames[i], "Made smaller, in linear light"});
      }
    }
    if (chosen.height > 0 && static_cast<float>(chosen.height) >= in_->height - 0.5f) chosen.height = 0;
    row();
    const int size = ChoiceField("Size", sizes.data(), static_cast<int>(sizes.size()), static_cast<float>(chosen.height));
    if (size >= 0) chosen.height = static_cast<int>(sizes[static_cast<size_t>(size)].value);

    row();
    ToggleField("Hide the HUD", &chosen.hide_interface);
    row_width_ = page_width;
    label_share_ = page_share;

    // What will be made; then Take still.
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float y = ImGui::GetCursorScreenPos().y + px(8);
    StillSettings shown = chosen;
    if (!still.supersample) shown.supersample = 1.0f;
    const std::string line = StillSummary(PlanStill(shown, picture_width, picture_height));
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(content.x, y), color::kTextDim, line.c_str(), nullptr,
                  content.w);
    const char* label = still.busy ? "Taking..." : "Take still";
    const float button = std::max(px(110), DialogButtonWidth(label));
    const ImVec2 at(content.right() - button, y + px(44));
    start = DialogButton(label, at, button, 1, !still.busy);
    if (CaptionButton("##show-stills", "Show the folder", ImVec2(at.x - px(12), at.y + px(6)), "Documents\\BF6 Director\\Stills")) {
      const std::string folder = StillsFolder();
      std::string error;
      if (folder.empty() || !ShowFolder(folder, &error)) Notify("The stills folder cannot be shown: " + error, 2);
    }
  }
  EndPopOut();
  if (chosen != settings_.still) {
    Settings next = settings_;
    next.still = chosen;
    ChangeSettings(next);
  }
  if (start) StartStill();   // the window stays: a still is taken in a few seconds, and often again
}

// A still as the window says, into Documents\BF6 Director\Stills: "<film> <time>.png".
void DirectorUi::StartStill() {
  const StillNow still = host_->StillState();
  if (!still.can) {
    Notify("A still can only be taken from the game.", 2);
    return;
  }
  if (still.busy) return;
  const std::string folder = StillsFolder();
  if (folder.empty()) {
    Notify("Windows did not say where Documents is: the still has nowhere to go.", 2);
    return;
  }
  const std::time_t seconds = std::time(nullptr);
  std::tm now = {};
  localtime_s(&now, &seconds);
  char stamp[32];
  std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H-%M-%S", &now);
  const std::string name = SafeFileName(FilmName());
  StillSettings settings = settings_.still;
  if (!still.supersample) settings.supersample = 1.0f;
  host_->ExportStill(folder + "\\" + (name.empty() ? std::string("Still") : name) + " " + stamp + ".png", settings);
  Notify(settings.supersample > 1.0f ? "Taking a still, drawn larger: a few seconds..." : "Taking a still...");
}

}  // namespace bf6d::ui
