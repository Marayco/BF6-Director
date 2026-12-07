// The animation browser: the level's clips in a window of their own, searched by name and
// walked by folder. A level has hundreds of them, too many for a page of the properties.

#include <algorithm>
#include <climits>
#include <cmath>
#include <map>

#include "core/anim_names.h"
#include "imgui_internal.h"
#include "ui/director_ui.h"
#include "ui/ui_parts.h"

namespace bf6d::ui {
namespace {

// While the browser is open the host gives every clip; else only how many there are.
constexpr size_t kAllClips = 100000;

}  // namespace

// --- what the host has ------------------------------------------------------------------------

void DirectorUi::RefreshClips() {
  // Seconds between two questions about how the host's clips stand.
  constexpr double kAskEvery = 0.25;
  const double now = ImGui::GetTime();
  const bool all = browser_open_;
  // Wanted at once: the editor asked for it (anims_at_ below 0), or it now wants every clip
  // where it had only how many there are, or the other way round.
  const bool wanted = anims_at_ < 0 || all != anims_all_;
  if (!wanted && now - anims_at_ < kAskEvery) return;
  anims_at_ = now;
  // How the host's clips stand, without the clips: cheap enough to ask a few times a second.
  AnimListing state = host_->Animations({}, 0);
  // The clips themselves are asked for again only when the host's list has changed: a reading
  // of them ended, or what it has is not what it had. Otherwise every clip, and the folders
  // made from them, would be made again every few seconds for nothing.
  const bool ended = anims_.reading && !state.reading;
  const bool changed = wanted || ended || state.can_read != anims_.can_read || state.read != anims_.read ||
                       state.total != anims_.total || state.generation != anims_.generation;
  if (!changed) {
    anims_.reading = state.reading;
    anims_.progress = state.progress;
    return;
  }
  if (all) state = host_->Animations({}, kAllClips);
  anims_ = std::move(state);
  anims_all_ = all;
  ++anims_version_;
  // The first time they are wanted, the host finds the clips: a few seconds, away from the
  // drawing.
  if (anims_.can_read && !anims_.read && !anims_.reading && !anims_asked_) {
    anims_asked_ = true;
    host_->ReadAnimations();
    anims_at_ = -1;
  }
}

std::string DirectorUi::ClipStatus() const {
  if (anims_.reading) return "Finding the level's clips\xE2\x80\xA6 " + Format("%.0f%%", anims_.progress * 100.0);
  if (!anims_.read) return {};
  return std::to_string(anims_.total) + (anims_.total == 1 ? " clip in this level" : " clips in this level");
}

void DirectorUi::ReadClipsAgain() {
  host_->ReadAnimations();
  anims_at_ = -1;
}

void DirectorUi::ChooseClip(const AnimInfo& clip) { browser_chosen_ = clip; }

void DirectorUi::OpenBrowser(const std::string& folder, uint64_t clip) {
  browser_open_ = true;
  browser_focus_ = true;
  browser_folder_ = folder;
  // The folder shows, and so does what is in it.
  for (size_t slash = folder.find('/'); slash != std::string::npos; slash = folder.find('/', slash + 1)) {
    browser_unfolded_.insert(folder.substr(0, slash));
  }
  if (!folder.empty()) browser_unfolded_.insert(folder);
  browser_pending_clip_ = clip;
  anims_at_ = -1;
}

// --- the browser --------------------------------------------------------------------------------

void DirectorUi::PrepareBrowser() {
  if (browser_tree_for_ != anims_version_) {
    browser_tree_for_ = anims_version_;
    std::vector<std::string> names;
    names.reserve(anims_.shown.size());
    for (const AnimInfo& clip : anims_.shown) names.push_back(clip.name);
    browser_tree_ = ClipFolders(names);
    // A folder that went with its level is not shown any more.
    if (!browser_folder_.empty() && std::none_of(browser_tree_.begin(), browser_tree_.end(), [this](const ClipFolderNode& node) {
          return node.path == browser_folder_;
        })) {
      browser_folder_.clear();
    }
  }
  if (browser_pending_clip_ != 0) {
    for (const AnimInfo& clip : anims_.shown) {
      if (clip.id != browser_pending_clip_) continue;
      ChooseClip(clip);
      browser_pending_clip_ = 0;
      break;
    }
  }
  const std::string key = anim_filter_ + '\n' + browser_folder_;
  if (browser_rows_version_ == anims_version_ && browser_rows_for_ == key) return;
  browser_rows_version_ = anims_version_;
  browser_rows_for_ = key;
  browser_rows_.clear();
  // How many clips match in each folder, so the tree says where the search found them.
  std::map<std::string, size_t> where;
  for (size_t i = 0; i < browser_tree_.size(); ++i) where[browser_tree_[i].path] = i;
  browser_matches_.assign(browser_tree_.size(), 0);
  browser_matching_ = 0;
  for (size_t i = 0; i < anims_.shown.size(); ++i) {
    const AnimInfo& clip = anims_.shown[i];
    if (!ClipMatches(clip.name, anim_filter_)) continue;
    ++browser_matching_;
    const std::string folder = ClipFolder(clip.name);
    if (!folder.empty()) {
      for (size_t slash = folder.find('/');; slash = folder.find('/', slash + 1)) {
        const auto found = where.find(slash == std::string::npos ? folder : folder.substr(0, slash));
        if (found != where.end()) ++browser_matches_[found->second];
        if (slash == std::string::npos) break;
      }
    }
    if (ClipInFolder(clip.name, browser_folder_)) browser_rows_.push_back(i);
  }
}

void DirectorUi::DrawAnimBrowser() {
  if (!browser_open_) return;
  RefreshClips();
  PrepareBrowser();
  const bool take_keyboard = browser_focus_;
  Rect area;
  const bool room = BeginPopOut("##animations", "Animations", ImVec2(px(820), px(580)), ImVec2(px(440), px(320)),
                                &browser_open_, take_keyboard, &area);
  browser_focus_ = false;
  if (!room) {
    EndPopOut();
    return;
  }
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 window_min = ImGui::GetWindowPos();
  const float strip = px(46);

  // In the title strip: how many there are, and reading them again.
  {
    const float title_end = window_min.x + px(16) + TextWidth(fonts_.title, "Animations") + px(14);
    const std::string status = ClipStatus();
    float right = area.right() - px(36);
    if (anims_.can_read && anims_.read && !anims_.reading) {
      const float again = TextWidth(fonts_.caption, "Find again") + px(12);
      if (CaptionButton("##find-again", "Find again", ImVec2(right, window_min.y + std::round((strip - fonts_.caption->FontSize - px(8)) * 0.5f)),
                        "Reads the level's clips again, after the level changed")) {
        ReadClipsAgain();
      }
      right -= again + px(8);
    }
    DrawTextFit(list, fonts_.caption, ImVec2(title_end, window_min.y + std::round((strip - fonts_.caption->FontSize) * 0.5f) + px(1)),
                right - title_end, color::kTextFaint, status);
  }

  if (!anims_.can_read) {
    Note(fonts_.body, area.x, area.y + px(6), area.w, "The level's clips cannot be read here.");
    EndPopOut();
    return;
  }

  // The search, across the top.
  {
    const ImVec2 min(area.x, area.y);
    const float height = px(30);
    const ImVec2 max(area.right(), min.y + height);
    const bool active = ImGui::GetActiveID() == ImGui::GetID("##anim-search");
    Recessed(list, min, max, px(6), active || ImGui::IsMouseHoveringRect(min, max) ? color::kInsetHover : color::kInset);
    if (active) FocusRim(list, min, max, px(6));
    DrawIcon(list, Icon::Search, ImVec2(min.x + px(16), min.y + height * 0.5f), px(14), color::kTextDim);
    if (anim_filter_.empty() && !active) {
      list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(min.x + px(30), min.y + std::round((height - fonts_.body->FontSize) * 0.5f)),
                    color::kTextFaint, "Search: reload, idle, vault, HK433\xE2\x80\xA6");
    }
    ImGui::SetCursorScreenPos(ImVec2(min.x + px(22), min.y));
    PushWellStyle(px(8), height);
    ImGui::SetNextItemWidth(area.w - px(22));
    if (take_keyboard) ImGui::SetKeyboardFocusHere();
    InputString("##anim-search", &anim_filter_);
    PopWellStyle();
  }

  // Folders on the left, clips on the right, the chosen clip along the bottom.
  const float top = area.y + px(40);
  const float bottom = area.bottom() - px(62);
  const float folders_width = std::round(std::min(px(280), std::max(px(160), area.w * 0.32f)));
  if (bottom - top > px(40)) {
    const ImVec2 folders_min(area.x, top);
    const ImVec2 folders_max(area.x + folders_width, bottom);
    const ImVec2 clips_min(folders_max.x + px(10), top);
    const ImVec2 clips_max(area.right(), bottom);
    Recessed(list, folders_min, folders_max, px(6), color::kInset);
    Recessed(list, clips_min, clips_max, px(6), color::kInset);

    ImGui::SetCursorScreenPos(ImVec2(folders_min.x + px(4), folders_min.y + px(4)));
    ImGui::BeginChild("##folders", ImVec2(folders_max.x - folders_min.x - px(8), folders_max.y - folders_min.y - px(8)), false,
                      ImGuiWindowFlags_NoBackground);
    DrawFolderTree(ImGui::GetContentRegionAvail().x);
    ImGui::EndChild();

    ImGui::SetCursorScreenPos(ImVec2(clips_min.x + px(4), clips_min.y + px(4)));
    ImGui::BeginChild("##clips", ImVec2(clips_max.x - clips_min.x - px(8), clips_max.y - clips_min.y - px(8)), false,
                      ImGuiWindowFlags_NoBackground);
    DrawClipRows(ImGui::GetContentRegionAvail().x);
    ImGui::EndChild();
  }
  DrawChosenClip(ImVec2(area.x, bottom + px(10)), ImVec2(area.right(), area.bottom()));
  EndPopOut();
}

void DirectorUi::DrawFolderTree(float width) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const bool searching = !anim_filter_.empty();
  const float height = px(26);
  const auto row = [&](const std::string& path, const std::string& label, int depth, size_t count, bool parent) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::PushID(path.empty() ? "##every" : path.c_str());
    const bool clicked = ImGui::InvisibleButton("##folder", ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    const bool current = browser_folder_ == path;
    const bool unfolded = browser_unfolded_.count(path) != 0;
    RowPlate(list, ImVec2(at.x + px(2), at.y + px(1)), ImVec2(at.x + width - px(2), at.y + height - px(1)), current, hovered);
    const float indent = at.x + px(8) + px(13) * static_cast<float>(depth);
    const float text_x = indent + px(14);
    if (parent) {
      // Right when folded, down when it shows what is in it.
      const ImVec2 c(indent + px(4), at.y + height * 0.5f);
      const float r = px(3.5f);
      const ImU32 colour = hovered ? color::kText : color::kTextFaint;
      if (unfolded) {
        list->AddTriangleFilled(ImVec2(c.x - r, c.y - r * 0.55f), ImVec2(c.x + r, c.y - r * 0.55f), ImVec2(c.x, c.y + r * 0.75f), colour);
      } else {
        list->AddTriangleFilled(ImVec2(c.x - r * 0.55f, c.y - r), ImVec2(c.x + r * 0.75f, c.y), ImVec2(c.x - r * 0.55f, c.y + r), colour);
      }
    }
    const std::string number = std::to_string(count);
    const float number_width = TextWidth(fonts_.caption, number);
    const ImU32 text = current ? color::kText : count == 0 ? color::kTextFaint : color::kTextDim;
    DrawTextFit(list, fonts_.body, ImVec2(text_x, at.y + std::round((height - fonts_.body->FontSize) * 0.5f)),
                at.x + width - px(10) - number_width - px(8) - text_x, current ? color::Accent() : text, label);
    list->AddText(fonts_.caption, fonts_.caption->FontSize,
                  ImVec2(at.x + width - px(10) - number_width, at.y + std::round((height - fonts_.caption->FontSize) * 0.5f)),
                  color::kTextFaint, number.c_str());
    if (clicked) {
      // The triangle folds and unfolds; the name shows the folder's clips, and what is in it.
      if (parent && ImGui::GetIO().MousePos.x < text_x - px(2)) {
        if (unfolded) {
          browser_unfolded_.erase(path);
        } else {
          browser_unfolded_.insert(path);
        }
      } else {
        browser_folder_ = path;
        if (parent) browser_unfolded_.insert(path);
      }
    }
  };
  row({}, "Every clip", 0, searching ? browser_matching_ : anims_.shown.size(), false);
  int folded_at = INT_MAX;   // the depth of a folded folder: what is deeper after it is not shown
  for (size_t i = 0; i < browser_tree_.size(); ++i) {
    const ClipFolderNode& node = browser_tree_[i];
    if (node.depth > folded_at) continue;
    folded_at = INT_MAX;
    const bool parent = i + 1 < browser_tree_.size() && browser_tree_[i + 1].depth > node.depth;
    const size_t count = searching && i < browser_matches_.size() ? browser_matches_[i] : node.clips;
    row(node.path, node.label, node.depth, count, parent);
    if (parent && browser_unfolded_.count(node.path) == 0) folded_at = node.depth;
  }
}

void DirectorUi::DrawClipRows(float width) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  if (browser_rows_.empty()) {
    const char* note = anims_.reading                          ? "Finding the level's clips\xE2\x80\xA6"
                       : anims_.read && anims_.shown.empty()   ? "No clips were found. Find again once the level has loaded."
                       : !anim_filter_.empty()                 ? "No clip here has that in its name."
                                                               : "No clips in this folder.";
    Note(fonts_.body, at.x + px(8), at.y + px(8), width - px(16), note);
    return;
  }
  const float height = px(40);
  ImGuiListClipper clipper;
  clipper.Begin(static_cast<int>(browser_rows_.size()), height);
  while (clipper.Step()) {
    for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
      const AnimInfo& clip = anims_.shown[browser_rows_[static_cast<size_t>(r)]];
      const ImVec2 row = ImGui::GetCursorScreenPos();
      ImGui::PushID(r);
      const bool clicked = ImGui::InvisibleButton("##clip", ImVec2(width, height));
      const bool hovered = ImGui::IsItemHovered();
      ImGui::PopID();
      const bool chosen = clip.id == browser_chosen_.id;
      RowPlate(list, ImVec2(row.x + px(2), row.y + px(1)), ImVec2(row.x + width - px(2), row.y + height - px(1)), chosen, hovered);
      const std::string length = ClipLength(clip.frames, clip.fps);
      const float length_width = length.empty() ? 0.0f : TextWidth(fonts_.caption, length) + px(10);
      DrawTextFit(list, fonts_.body, ImVec2(row.x + px(10), row.y + px(4)), width - px(20) - length_width,
                  chosen ? color::Accent() : hovered ? color::kText : Hex(0xD0D0D0), ClipShortName(clip.name));
      if (!length.empty()) {
        list->AddText(fonts_.caption, fonts_.caption->FontSize,
                      ImVec2(row.x + width - px(10) - TextWidth(fonts_.caption, length), row.y + px(6)), color::kTextFaint,
                      length.c_str());
      }
      DrawTextFit(list, fonts_.caption, ImVec2(row.x + px(10), row.y + px(6) + fonts_.body->FontSize), width - px(20),
                  color::kTextFaint, ClipFolder(clip.name));
      if (hovered) Tooltip(clip.name, {});
      if (clicked) ChooseClip(clip);
    }
  }
}

void DirectorUi::DrawChosenClip(ImVec2 min, ImVec2 max) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  if (browser_chosen_.id == 0) {
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(min.x + px(2), min.y + px(14)), color::kTextFaint,
                  "Choose a clip to see it here.");
    return;
  }
  // Playing it on the actor is the next step; the button is here so the place is known.
  const char* play = "Play on the actor";
  const float button_width = TextWidth(fonts_.body, play) + px(36);
  const ImVec2 button_min(max.x - button_width, min.y + px(6));
  const ImVec2 button_max(max.x, min.y + px(38));
  const int first = list->VtxBuffer.Size;
  ImGui::SetCursorScreenPos(button_min);
  ImGui::InvisibleButton("##play-clip", ImVec2(button_max.x - button_min.x, button_max.y - button_min.y));
  const bool hovered = ImGui::IsItemHovered();
  ButtonFace(list, button_min, button_max, px(6), Face::Rest);
  DrawIcon(list, Icon::Play, ImVec2(button_min.x + px(16), (button_min.y + button_max.y) * 0.5f), px(13), color::kTextDim);
  list->AddText(fonts_.body, fonts_.body->FontSize,
                ImVec2(button_min.x + px(28), std::round((button_min.y + button_max.y - fonts_.body->FontSize) * 0.5f)),
                color::kTextDim, play);
  Fade(list, first, 0.45f);
  if (hovered) Tooltip("Comes next: playing a clip on a soldier", {});

  const float text_width = button_min.x - min.x - px(14);
  DrawTextFit(list, fonts_.body, ImVec2(min.x + px(2), min.y + px(4)), text_width, color::kText, ClipShortName(browser_chosen_.name));
  std::string facts = ClipFolder(browser_chosen_.name);
  const std::string length = ClipLength(browser_chosen_.frames, browser_chosen_.fps);
  if (!length.empty()) {
    facts += (facts.empty() ? "" : "   ") + length;
    if (browser_chosen_.fps > 0 && browser_chosen_.frames > 0) {
      facts += Format(", %.0f frames", browser_chosen_.frames) + Format(" at %.0f fps", browser_chosen_.fps);
    }
  }
  DrawTextFit(list, fonts_.caption, ImVec2(min.x + px(2), min.y + px(8) + fonts_.body->FontSize), text_width, color::kTextFaint,
              facts);
  if (ImGui::IsMouseHoveringRect(min, ImVec2(button_min.x, max.y))) Tooltip(browser_chosen_.name, {});
}

}  // namespace bf6d::ui
