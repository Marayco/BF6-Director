// The animation browser: the level's clips in a small window of its own beside the outliner,
// searched by name and by word chips, walked by section and folder, and offered for the actor the
// Actor page shows: the clips that fit his body unless more are asked for (core/clip_fit.h). A clip
// goes onto his timeline row (the + button, or dragged onto the row), or is played on him at once.

#include <algorithm>
#include <climits>
#include <cmath>
#include <map>

#include "core/anim_names.h"
#include "core/clip_fit.h"
#include "imgui_internal.h"
#include "ui/director_ui.h"
#include "ui/ui_parts.h"

namespace bf6d::ui {
namespace {

// While the browser is open the host gives every clip; else only how many there are.
constexpr size_t kAllClips = 100000;

// A section's or a folder's key among the unfolded ones: folders are folded section by section.
std::string FoldKey(int section, const std::string& path) { return std::to_string(section) + "|" + path; }

// A row with a button over it (a clip's star, a pose's x): the row takes no press while the pointer
// was on that button in the frame before, so the button has it (regression, 2026-12-09: the clip row
// took the star's click, and the star never lit).
constexpr ImGuiButtonFlags kOverlapped =
    static_cast<int>(ImGuiButtonFlags_MouseButtonLeft) | static_cast<int>(ImGuiButtonFlags_AllowItemOverlap);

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
  browser_travels_.clear();   // a reading may have found them elsewhere
  // The first time they are wanted, the host finds the clips: a few seconds, away from the
  // drawing.
  if (anims_.can_read && !anims_.read && !anims_.reading && !anims_asked_) {
    anims_asked_ = true;
    host_->ReadAnimations();
    anims_at_ = -1;
  }
}

std::string DirectorUi::TitleOf(const std::string& label) {
  // Made again when the host gave a new whole list (while the browser is open); kept after it closes.
  if (anims_all_ && clip_titles_for_ != anims_version_) {
    clip_titles_for_ = anims_version_;
    std::vector<std::string> names;
    names.reserve(anims_.shown.size());
    for (const AnimInfo& clip : anims_.shown) names.push_back(clip.name);
    const std::vector<std::string> titles = ClipTitles(names);
    clip_titles_.clear();
    for (size_t i = 0; i < names.size(); ++i) clip_titles_.emplace(names[i], titles[i]);
  }
  const std::map<std::string, std::string>& known = IsClipPath(label) ? clip_titles_ : cue_titles_;
  const auto found = known.find(label);
  return found != known.end() ? found->second : ClipTitleAlone(label);
}

void DirectorUi::NameCues(const std::vector<StageCue>& cues) {
  std::string key;
  for (const StageCue& cue : cues) key += cue.name + '\n';
  if (key == cue_titles_for_) return;
  cue_titles_for_ = std::move(key);
  std::vector<std::string> names;
  names.reserve(cues.size());
  for (const StageCue& cue : cues) names.push_back(cue.name);
  const std::vector<std::string> titles = ClipTitles(names);
  cue_titles_.clear();
  for (size_t i = 0; i < names.size(); ++i) cue_titles_.emplace(names[i], titles[i]);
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
  browser_section_ = -1;
  browser_folder_.clear();
  // A folder asked for is shown in its section, and so is what is in it: the clips are asked for
  // first, every one of them now that it is open, to find which section that is.
  anims_at_ = -1;
  RefreshClips();
  if (!folder.empty()) {
    for (const AnimInfo& one : anims_.shown) {
      if (!ClipInFolder(one.name, folder)) continue;
      browser_section_ = static_cast<int>(SectionOf(one.name));
      break;
    }
    if (browser_section_ >= 0) {
      browser_folder_ = folder;
      browser_unfolded_.insert(FoldKey(browser_section_, {}));
      for (size_t slash = folder.find('/'); slash != std::string::npos; slash = folder.find('/', slash + 1)) {
        browser_unfolded_.insert(FoldKey(browser_section_, folder.substr(0, slash)));
      }
      browser_unfolded_.insert(FoldKey(browser_section_, folder));
    }
  }
  browser_pending_clip_ = clip;
  anims_at_ = -1;
  browser_rig_at_ = -1;
}

const Item* DirectorUi::BrowserActor(uint64_t* soldier) const {
  const Item* chosen = nullptr;
  const Item* first = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Actor) continue;
    if (!first) first = &item;
    if (item.id == actor_) chosen = &item;
  }
  if (!chosen) chosen = first;
  if (soldier) {
    const ActorInfo* info = chosen ? ActorInfoOf(chosen->id) : nullptr;
    *soldier = info ? info->id : 0;
  }
  return chosen;
}

void DirectorUi::RefreshBrowserRig() {
  // Seconds between two questions about what fits him: his cues are read from the game.
  constexpr double kAskEvery = 3.0;
  uint64_t soldier = 0;
  BrowserActor(&soldier);
  const double now = ImGui::GetTime();
  if (soldier == browser_rig_soldier_ && browser_rig_at_ >= 0 && now - browser_rig_at_ < kAskEvery) return;
  browser_rig_at_ = now;
  ActorRig rig = soldier ? host_->RigOf(soldier) : ActorRig();
  if (soldier != browser_rig_soldier_ || rig.rigs != browser_rig_.rigs || rig.dofs != browser_rig_.dofs) {
    browser_rig_ = std::move(rig);
    browser_rig_soldier_ = soldier;
    ++browser_rig_version_;
  }
}

ClipFit DirectorUi::FitFor(const AnimInfo& clip) const {
  return FitOf(ClipBody{clip.rig, clip.dofs, clip.loaded, clip.name}, browser_rig_);
}

int DirectorUi::TravelsOf(const std::string& path, bool ask) {
  const auto known = browser_travels_.find(path);
  if (known != browser_travels_.end()) return known->second;
  if (!ask) return -1;
  const int travels = host_->ClipTravels(path);
  if (travels != -1) browser_travels_[path] = travels;   // what cannot be told is not asked again either
  return travels;
}

// The clip on the browser's actor's row, at `start` (the playhead with -1): as long as it plays once
// through, cut short where the next clip begins or the film ends (AddClip).
void DirectorUi::PutClipOnTimeline(const AnimInfo& clip, int start) {
  const Item* actor = BrowserActor(nullptr);
  if (!actor) {
    Notify("Add an actor first: the clip goes on his track.", 2);
    return;
  }
  StageCue cue;
  cue.name = clip.name;
  cue.seconds = clip.sixtieths > 0 ? static_cast<float>(clip.sixtieths) / 60.0f : 0.0f;
  cue.loops = ClipLoops(clip.name);
  AddClip(actor->id, cue, start);
}

// --- the browser --------------------------------------------------------------------------------

void DirectorUi::PrepareBrowser() {
  if (browser_tree_for_ != anims_version_) {
    browser_tree_for_ = anims_version_;
    std::vector<std::vector<std::string>> names(kClipSections);
    for (const AnimInfo& clip : anims_.shown) names[static_cast<size_t>(SectionOf(clip.name))].push_back(clip.name);
    browser_trees_.assign(kClipSections, {});
    for (int s = 0; s < kClipSections; ++s) browser_trees_[static_cast<size_t>(s)] = ClipFolders(names[static_cast<size_t>(s)]);
    // A folder that went with its level is not shown any more.
    if (browser_section_ >= 0 && !browser_folder_.empty()) {
      const std::vector<ClipFolderNode>& tree = browser_trees_[static_cast<size_t>(browser_section_)];
      if (std::none_of(tree.begin(), tree.end(), [this](const ClipFolderNode& node) { return node.path == browser_folder_; })) {
        browser_folder_.clear();
      }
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
  std::string key = anim_filter_ + '\n' + std::to_string(browser_section_) + '\n' + browser_folder_ + '\n' +
                    std::to_string(browser_fit_) + '\n' + std::to_string(browser_rig_version_);
  for (const std::string& chip : browser_chips_) key += '\n' + chip;
  if (browser_rows_version_ == anims_version_ && browser_rows_for_ == key) return;
  browser_rows_version_ = anims_version_;
  browser_rows_for_ = key;
  browser_rows_.clear();
  // How many clips it offers in each section and folder, so the tree says where they are.
  std::vector<std::map<std::string, size_t>> where(kClipSections);
  browser_matches_.assign(kClipSections, {});
  for (size_t s = 0; s < browser_trees_.size(); ++s) {
    browser_matches_[s].assign(browser_trees_[s].size(), 0);
    for (size_t i = 0; i < browser_trees_[s].size(); ++i) where[s][browser_trees_[s][i].path] = i;
  }
  std::fill(std::begin(browser_section_matches_), std::end(browser_section_matches_), size_t{0});
  browser_matching_ = 0;
  const std::string filter = FilterWithChips(anim_filter_, browser_chips_);
  const bool curated = browser_fit_ == 0;
  const bool partial = browser_fit_ >= 2, every_rig = browser_fit_ >= 3;
  for (size_t i = 0; i < anims_.shown.size(); ++i) {
    const AnimInfo& clip = anims_.shown[i];
    if (curated && !ClipCurated(clip.name, clip.sixtieths)) continue;
    // Its words and its title's: "stumble" finds the explosion reactions.
    if (!ClipMatches(clip.name + ' ' + TitleOf(clip.name), filter) || !FitShown(FitFor(clip), partial, every_rig)) continue;
    ++browser_matching_;
    const size_t section = static_cast<size_t>(SectionOf(clip.name));
    ++browser_section_matches_[section];
    const std::string folder = ClipFolder(clip.name);
    if (!folder.empty()) {
      for (size_t slash = folder.find('/');; slash = folder.find('/', slash + 1)) {
        const auto found = where[section].find(slash == std::string::npos ? folder : folder.substr(0, slash));
        if (found != where[section].end()) ++browser_matches_[section][found->second];
        if (slash == std::string::npos) break;
      }
    }
    if (browser_section_ == -1 || (static_cast<int>(section) == browser_section_ && ClipInFolder(clip.name, browser_folder_))) {
      browser_rows_.push_back(i);
    }
  }
  // By title, as a person reads them ("Death from front 1" before "Death from front 2"), then by path.
  std::vector<std::string> titles(anims_.shown.size());
  for (const size_t i : browser_rows_) titles[i] = TitleOf(anims_.shown[i].name);
  std::stable_sort(browser_rows_.begin(), browser_rows_.end(), [&titles](size_t a, size_t b) {
    if (titles[a] != titles[b]) return ClipNameLess(titles[a], titles[b]);
    return false;
  });
}

void DirectorUi::DrawAnimBrowser() {
  if (!browser_open_) return;
  RefreshClips();
  RefreshBrowserRig();
  PrepareBrowser();
  const bool take_keyboard = browser_focus_;
  Rect area;
  // Small, beside the outliner: the picture stays in view.
  const ImVec2 size(px(540), px(560));
  const ImVec2 anchor(std::max(layout_.left.right(), 0.0f) + px(10) + size.x, layout_.picture.y + px(10));
  const bool room = BeginPopOut("##animations", "Animations", size, ImVec2(px(420), px(380)), &browser_open_, take_keyboard,
                                &area, &anchor);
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
  float y = area.y;
  {
    const ImVec2 min(area.x, y);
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
    y = max.y + px(8);
  }
  y += DrawFitChoice(ImVec2(area.x, y), area.w) + px(6);
  y += DrawChips(ImVec2(area.x, y), area.w) + px(8);

  // Sections and folders on the left, clips on the right, the chosen clip along the bottom.
  const float top = y;
  const float bottom = area.bottom() - px(62);
  const float folders_width = std::round(std::min(px(220), std::max(px(150), area.w * 0.34f)));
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
    if (browser_section_ <= kShelfFavourites) {
      DrawShelfRows(ImGui::GetContentRegionAvail().x);   // the shelf's: Favourites, Recent, Poses
    } else {
      DrawClipRows(ImGui::GetContentRegionAvail().x);
    }
    ImGui::EndChild();
  }
  DrawChosenClip(ImVec2(area.x, bottom + px(10)), ImVec2(area.right(), area.bottom()));
  EndPopOut();
}

// Which clips are offered: Curated full-body clips for the actor (hiding micro-transitions, static
// poses, additives and seat/vehicle fragments), All fitting his rig, Partial ones, or Every rig.
float DirectorUi::DrawFitChoice(ImVec2 min, float width) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float height = px(26);
  uint64_t soldier = 0;
  const Item* actor = BrowserActor(&soldier);
  const bool known = !browser_rig_.rigs.empty() || !browser_rig_.dofs.empty();
  const std::string best = known && actor ? "Best for " + actor->name : "Best";
  const char* labels[4] = {best.c_str(), "All fitting", "Partial", "Every rig"};
  const char* tips[4] = {
      "Curated full-body performances and actions: hides short transitions, static poses, additives and seat fragments",
      "Every full-body clip that fits his rig, including short transitions and poses",
      "Also clips of his rig that move only part of him (upper body, weapon parts)",
      "Every clip, first-person arms, props and vehicles included: they may give a wrong pose",
  };
  Recessed(list, min, ImVec2(min.x + width, min.y + height), px(5), color::kInset);
  const float inset = px(2) + Pixel();
  float x = min.x;
  const float widths[4] = {std::round(width * 0.34f), std::round(width * 0.24f), std::round(width * 0.20f), 0};
  for (int i = 0; i < 4; ++i) {
    const float cell = i == 3 ? min.x + width - x : widths[i];
    const ImVec2 cell_min(x, min.y), cell_max(x + cell, min.y + height);
    ImGui::SetCursorScreenPos(cell_min);
    ImGui::PushID(i);
    const bool clicked = ImGui::InvisibleButton("##fit", ImVec2(std::max(1.0f, cell), height));
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    const bool lit = browser_fit_ == i;
    if (lit) ButtonFace(list, ImVec2(cell_min.x + inset, cell_min.y + inset), ImVec2(cell_max.x - inset, cell_max.y - inset), px(4), Face::Rest);
    DrawTextFit(list, fonts_.caption, ImVec2(cell_min.x + px(8), cell_min.y + std::round((height - fonts_.caption->FontSize) * 0.5f)),
                cell - px(16), lit ? color::kText : hovered ? color::kTextDim : color::kTextFaint, labels[i]);
    if (hovered) Tooltip(i == 0 && !known ? "Curated full-body clips (actor rig not read yet)" : tips[i], {});
    if (clicked) browser_fit_ = i;
    x += cell;
  }
  return height;
}

// The words of the game's names as chips under the search (stance, action, direction): each chosen
// is another word every name must have. They wrap onto as many lines as they need.
float DirectorUi::DrawChips(ImVec2 min, float width) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float height = px(22);
  const float gap = px(5);
  float x = min.x, y = min.y;
  int index = 0;
  for (const std::string& chip : ClipChips()) {
    const float w = TextWidth(fonts_.caption, chip) + px(16);
    if (x > min.x && x + w > min.x + width) {
      x = min.x;
      y += height + gap;
    }
    const auto chosen_at = std::find(browser_chips_.begin(), browser_chips_.end(), chip);
    const bool chosen = chosen_at != browser_chips_.end();
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushID(index++);
    const bool clicked = ImGui::InvisibleButton("##chip", ImVec2(w, height));
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    list->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + height), chosen ? color::kRaised : hovered ? color::kInsetHover : color::kInset,
                        height * 0.5f);
    if (chosen) list->AddRect(ImVec2(x, y), ImVec2(x + w, y + height), color::Accent(), height * 0.5f, 0, Pixel());
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(x + px(8), y + std::round((height - fonts_.caption->FontSize) * 0.5f)),
                  chosen ? color::Accent() : hovered ? color::kText : color::kTextDim, chip.c_str());
    if (clicked) {
      if (chosen) {
        browser_chips_.erase(chosen_at);
      } else {
        browser_chips_.push_back(chip);
      }
    }
    x += w + gap;
  }
  return y + height - min.y;
}

void DirectorUi::DrawFolderTree(float width) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float height = px(26);
  // A row: a section (depth 0, `section` with an empty path), or a folder of one.
  const auto row = [&](int section, const std::string& path, const std::string& label, int depth, size_t count, bool parent) {
    const std::string key = FoldKey(section, path);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::PushID(key.c_str());
    const bool clicked = ImGui::InvisibleButton("##folder", ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    const bool current = browser_section_ == section && browser_folder_ == path;
    const bool unfolded = browser_unfolded_.count(key) != 0;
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
    const ImU32 text = current ? color::kText : count == 0 ? color::kTextFaint : depth == 0 && section >= 0 ? color::kText : color::kTextDim;
    DrawTextFit(list, fonts_.body, ImVec2(text_x, at.y + std::round((height - fonts_.body->FontSize) * 0.5f)),
                at.x + width - px(10) - number_width - px(8) - text_x, current ? color::Accent() : text, label);
    list->AddText(fonts_.caption, fonts_.caption->FontSize,
                  ImVec2(at.x + width - px(10) - number_width, at.y + std::round((height - fonts_.caption->FontSize) * 0.5f)),
                  color::kTextFaint, number.c_str());
    if (clicked) {
      // The triangle folds and unfolds; the name shows what is in it.
      if (parent && ImGui::GetIO().MousePos.x < text_x - px(2)) {
        if (unfolded) {
          browser_unfolded_.erase(key);
        } else {
          browser_unfolded_.insert(key);
        }
      } else {
        browser_section_ = section;
        browser_folder_ = path;
        if (parent) browser_unfolded_.insert(key);
      }
    }
  };
  // The person's shelf first (core/pose_shelf.h): what they starred, what they used last, and their
  // poses, whatever level is loaded.
  {
    const ImVec2 first = ImGui::GetCursorScreenPos();
    row(kShelfFavourites, {}, "Favourites", 0, settings_.shelf.favourites.size(), false);
    row(kShelfRecent, {}, "Recent", 0, settings_.shelf.recent.size(), false);
    row(kShelfPoses, {}, "Poses", 0, settings_.shelf.poses.size(), false);
    const ImVec2 after = ImGui::GetCursorScreenPos();
    shelf_rows_at_ = Rect{first.x, first.y, width, after.y - first.y};
    EtchH(list, first.x + px(8), first.x + width - px(8), after.y + px(4));
    ImGui::Dummy(ImVec2(width, px(9)));
  }
  row(-1, {}, "Every clip", 0, browser_matching_, false);
  for (int s = 0; s < kClipSections && static_cast<size_t>(s) < browser_trees_.size(); ++s) {
    const std::vector<ClipFolderNode>& tree = browser_trees_[static_cast<size_t>(s)];
    if (tree.empty() && browser_section_matches_[s] == 0) continue;
    row(s, {}, SectionLabel(static_cast<ClipSection>(s)), 0, browser_section_matches_[s], !tree.empty());
    if (browser_unfolded_.count(FoldKey(s, {})) == 0) continue;
    int folded_at = INT_MAX;   // the depth of a folded folder: what is deeper after it is not shown
    for (size_t i = 0; i < tree.size(); ++i) {
      const ClipFolderNode& node = tree[i];
      if (node.depth > folded_at) continue;
      folded_at = INT_MAX;
      const bool parent = i + 1 < tree.size() && tree[i + 1].depth > node.depth;
      const std::vector<size_t>& matches = browser_matches_[static_cast<size_t>(s)];
      row(s, node.path, node.label, node.depth + 1, i < matches.size() ? matches[i] : node.clips, parent);
      if (parent && browser_unfolded_.count(FoldKey(s, node.path)) == 0) folded_at = node.depth;
    }
  }
}

void DirectorUi::DrawClipRows(float width) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  if (browser_rows_.empty()) {
    const bool narrowed = browser_fit_ < 2 && (!browser_rig_.rigs.empty() || !browser_rig_.dofs.empty());
    const char* note = anims_.reading                          ? "Finding the level's clips\xE2\x80\xA6"
                       : anims_.read && anims_.shown.empty()   ? "No clips were found. Find again once the level has loaded."
                       : !anim_filter_.empty() || !browser_chips_.empty() ? "No clip here has those words in its name."
                       : narrowed                              ? "No clip here fits all of him. And partial, or Every rig, shows more."
                                                               : "No clips here.";
    Note(fonts_.body, at.x + px(8), at.y + px(8), width - px(16), note);
    return;
  }
  const float height = px(40);
  bool asked = false;   // one clip's travel is asked of the host a frame: it reads the clip's data
  ImGuiListClipper clipper;
  clipper.Begin(static_cast<int>(browser_rows_.size()), height);
  while (clipper.Step()) {
    for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
      const size_t index = browser_rows_[static_cast<size_t>(r)];
      DrawClipRow(anims_.shown[index], index, r, width, height, &asked);
    }
  }
}

void DirectorUi::DrawClipRow(const AnimInfo& clip, size_t index, int r, float width, float height, bool* asked) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 row = ImGui::GetCursorScreenPos();
  ImGui::PushID(r);
  const bool clicked = ImGui::InvisibleButton("##clip", ImVec2(width, height), kOverlapped);
  ImGui::SetItemAllowOverlap();   // its star, at its right end, is a button of its own
  const bool hovered = ImGui::IsItemHovered();
  // Dragged onto an actor's row of the timeline, it goes there (DrawTimeline).
  if (ImGui::BeginDragDropSource()) {
    ImGui::SetDragDropPayload(kClipPayload, &index, sizeof(index));
    ImGui::TextUnformatted(TitleOf(clip.name).c_str());
    ImGui::EndDragDropSource();
  }
  const bool chosen = clip.id == browser_chosen_.id;
  RowPlate(list, ImVec2(row.x + px(2), row.y + px(1)), ImVec2(row.x + width - px(2), row.y + height - px(1)), chosen, hovered);
  // The star keeps it under Favourites (core/pose_shelf.h): lit when it is starred, there to click
  // under the pointer. What is written at the row's right end stays clear of it.
  const float star = px(26);
  const bool starred = IsFavourite(settings_.shelf, clip.name);
  const bool star_hovered = StarButton(clip.name, ImVec2(row.x + width - px(16), row.y + height * 0.5f), hovered || starred);
  if (hovered || star_hovered) NoteBox("star");
  const float right = row.x + width - star - px(4);
  std::string length = ClipLengthText(clip.sixtieths);
  if (length.empty()) length = ClipLength(clip.frames, clip.fps);
  const float length_width = length.empty() ? 0.0f : TextWidth(fonts_.caption, length) + px(10);
  DrawTextFit(list, fonts_.body, ImVec2(row.x + px(10), row.y + px(4)), right - row.x - px(10) - length_width,
              chosen ? color::Accent() : hovered ? color::kText : Hex(0xD0D0D0), TitleOf(clip.name));
  if (!length.empty()) {
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(right - TextWidth(fonts_.caption, length), row.y + px(6)),
                  color::kTextFaint, length.c_str());
  }
  // Under the name: whether it takes him somewhere, how it fits when not wholly, and its folder.
  int travels = TravelsOf(clip.name, false);
  if (travels == -1 && !*asked && clip.loaded) {
    *asked = true;
    travels = TravelsOf(clip.name, true);
  }
  const ClipFit fit = FitFor(clip);
  std::string tags = travels == 1 ? "travels" : travels == 0 ? "in place" : "";
  if (fit == ClipFit::Partial || fit == ClipFit::OtherRig || fit == ClipFit::Additive) tags += std::string(tags.empty() ? "" : " \xC2\xB7 ") + FitLabel(fit);
  const float tags_width = tags.empty() ? 0.0f : TextWidth(fonts_.caption, tags) + px(10);
  const float line_y = row.y + px(6) + fonts_.body->FontSize;
  if (!tags.empty()) {
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(right - TextWidth(fonts_.caption, tags), line_y),
                  travels == 1 ? color::Accent() : color::kTextFaint, tags.c_str());
  }
  DrawTextFit(list, fonts_.caption, ImVec2(row.x + px(10), line_y), right - row.x - px(10) - tags_width, color::kTextFaint,
              ClipFolder(clip.name));
  if (hovered && !star_hovered && !ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
    Tooltip(clip.name + "\nDrag it onto an actor's row of the timeline" + (starred ? "" : "; the star keeps it under Favourites"), {});
  }
  ImGui::PopID();
  ImGui::SetCursorScreenPos(ImVec2(row.x, row.y + height));
  if (clicked && !star_hovered) ChooseClip(clip);
}

// A clip's star, centred at `centre` (drawn only when `shown`): a click stars it or takes its star
// away, kept with the settings at once. True while the pointer is on it.
bool DirectorUi::StarButton(const std::string& clip, ImVec2 centre, bool shown) {
  const float size = px(24);
  const ImVec2 back = ImGui::GetCursorScreenPos();
  ImGui::SetCursorScreenPos(ImVec2(centre.x - size * 0.5f, centre.y - size * 0.5f));
  const bool clicked = ImGui::InvisibleButton("##star", ImVec2(size, size));
  const bool hovered = ImGui::IsItemHovered();
  ImGui::SetCursorScreenPos(back);
  const bool starred = IsFavourite(settings_.shelf, clip);
  if (shown || hovered) {
    DrawIcon(ImGui::GetWindowDrawList(), starred ? Icon::Star : Icon::StarOutline, centre, px(15),
             starred ? color::Accent() : hovered ? color::kText : color::kTextFaint);
  }
  if (hovered) Tooltip(starred ? "Take its star away" : "Star it: it is kept under Favourites, at the top of the folders", {});
  if (clicked) {
    Settings next = settings_;
    const bool now = ToggleFavourite(&next.shelf, clip);
    ChangeSettings(next);
    Notify(now ? TitleOf(clip) + " is starred: Favourites, at the top of the folders." : TitleOf(clip) + " is not starred now.",
           now ? 1 : 0);
  }
  return hovered;
}

void DirectorUi::ShowShelf(int which) {
  browser_section_ = which == 0 ? kShelfFavourites : which == 1 ? kShelfRecent : kShelfPoses;
  browser_folder_.clear();
}

// The shelf's rows (core/pose_shelf.h): the starred clips or the recent ones, as many as this level
// has, each as the list shows a clip; one it has not is greyed and says why. Or the poses: a click
// puts one on the actor at the playhead, held; one whose clip cannot be posed here is greyed, with why.
void DirectorUi::DrawShelfRows(float width) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  first_pose_at_ = Rect{};
  const std::string filter = FilterWithChips(anim_filter_, browser_chips_);
  const float height = px(40);
  if (browser_section_ == kShelfPoses) {
    const std::vector<Pose> poses = settings_.shelf.poses;   // a copy: a click changes the settings
    if (poses.empty()) {
      Note(fonts_.body, at.x + px(8), at.y + px(8), width - px(16),
           "No poses yet. Pick a performance on the timeline, put the playhead on the moment, and click Keep as a pose "
           "(the Actor page's Timing, beside Freeze frame).");
      return;
    }
    const Item* actor = BrowserActor(nullptr);
    const std::string who = actor ? actor->name : std::string("the actor");
    std::string removed;
    int drawn = 0;
    for (size_t i = 0; i < poses.size(); ++i) {
      const Pose& pose = poses[i];
      if (!ClipMatches(pose.name + ' ' + pose.clip + ' ' + TitleOf(pose.clip), filter)) continue;
      const ImVec2 row = ImGui::GetCursorScreenPos();
      ImGui::PushID(static_cast<int>(i));
      const bool clicked = ImGui::InvisibleButton("##pose", ImVec2(width, height), kOverlapped);
      ImGui::SetItemAllowOverlap();
      const bool hovered = ImGui::IsItemHovered();
      const std::string absent = ClipAbsence(pose.clip);
      RowPlate(list, ImVec2(row.x + px(2), row.y + px(1)), ImVec2(row.x + width - px(2), row.y + height - px(1)), false, hovered);
      const float right = row.x + width - px(34);
      DrawTextFit(list, fonts_.body, ImVec2(row.x + px(10), row.y + px(4)), right - row.x - px(10),
                  !absent.empty() ? color::kTextFaint : hovered ? color::kText : Hex(0xD0D0D0), pose.name);
      // Why it cannot be posed, in short: the part before the colon. All of it is in the tooltip.
      const std::string line = absent.empty() ? TitleOf(pose.clip) + Format(" at %.2f s", static_cast<double>(pose.moment) / 60.0)
                                              : absent.substr(0, absent.find(": "));
      DrawTextFit(list, fonts_.caption, ImVec2(row.x + px(10), row.y + px(6) + fonts_.body->FontSize), right - row.x - px(10),
                  color::kTextFaint, line);
      // Under the pointer, the way to take it off the shelf.
      bool remove_hovered = false;
      if (hovered || ImGui::IsMouseHoveringRect(ImVec2(right, row.y), ImVec2(row.x + width, row.y + height))) {
        if (IconButton("##remove-pose", Icon::Close, ImVec2(row.x + width - px(30), row.y + std::round((height - px(24)) * 0.5f)),
                       px(24), "Take " + pose.name + " off the shelf", {})) {
          removed = pose.name;
        }
        remove_hovered = ImGui::IsItemHovered();
      }
      if (hovered && !remove_hovered) {
        Tooltip(absent.empty() ? "Click to put " + pose.name + " on " + who + " at the playhead, held as a freeze frame"
                               : pose.name + ": " + absent,
                {});
      }
      ImGui::PopID();
      if (drawn == 0) first_pose_at_ = Rect{row.x, row.y, width, height};
      ++drawn;
      ImGui::SetCursorScreenPos(ImVec2(row.x, row.y + height));
      if (clicked && !remove_hovered) PutPose(pose, 0);
    }
    ImGui::Dummy(ImVec2(0, 0));
    if (drawn == 0) Note(fonts_.body, at.x + px(8), at.y + px(8), width - px(16), "No pose here has those words in its name.");
    if (!removed.empty()) {
      Settings next = settings_;
      RemovePose(&next.shelf, removed);
      ChangeSettings(next);
      Notify("Took the pose " + removed + " off the shelf.");
    }
    return;
  }
  const bool favourites = browser_section_ == kShelfFavourites;
  const std::vector<std::string> clips = favourites ? settings_.shelf.favourites : settings_.shelf.recent;
  if (clips.empty()) {
    Note(fonts_.body, at.x + px(8), at.y + px(8), width - px(16),
         favourites ? "No starred clips yet. The star at the right of a clip keeps it here."
                    : "The clips put on an actor's track show here, the last first.");
    return;
  }
  if (browser_index_for_ != anims_version_) {
    browser_index_for_ = anims_version_;
    browser_index_.clear();
    for (size_t i = 0; i < anims_.shown.size(); ++i) browser_index_.emplace(anims_.shown[i].name, i);
  }
  bool asked = false;
  int drawn = 0;
  for (size_t i = 0; i < clips.size(); ++i) {
    const std::string& path = clips[i];
    if (!ClipMatches(path + ' ' + TitleOf(path), filter)) continue;
    const auto found = browser_index_.find(path);
    if (found != browser_index_.end() && found->second < anims_.shown.size()) {
      DrawClipRow(anims_.shown[found->second], found->second, static_cast<int>(i), width, height, &asked);
      ++drawn;
      continue;
    }
    // Not among this level's clips: greyed, and why; its star stays, to be taken away.
    const ImVec2 row = ImGui::GetCursorScreenPos();
    ImGui::PushID(static_cast<int>(i));
    ImGui::InvisibleButton("##absent", ImVec2(width, height), kOverlapped);
    ImGui::SetItemAllowOverlap();
    const bool hovered = ImGui::IsItemHovered();
    RowPlate(list, ImVec2(row.x + px(2), row.y + px(1)), ImVec2(row.x + width - px(2), row.y + height - px(1)), false, hovered);
    const bool star_hovered = StarButton(path, ImVec2(row.x + width - px(16), row.y + height * 0.5f), favourites || hovered);
    if (hovered || star_hovered) NoteBox("star");
    const float right = row.x + width - px(30);
    DrawTextFit(list, fonts_.body, ImVec2(row.x + px(10), row.y + px(4)), right - row.x - px(10), color::kTextFaint, TitleOf(path));
    const std::string why = anims_.read ? "Not in this level" : "The level's clips are not read yet";
    DrawTextFit(list, fonts_.caption, ImVec2(row.x + px(10), row.y + px(6) + fonts_.body->FontSize), right - row.x - px(10),
                color::kTextFaint, why);
    if (hovered && !star_hovered) Tooltip(path + "\n" + why + ": it cannot be put on an actor here", {});
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(row.x, row.y + height));
    ++drawn;
  }
  ImGui::Dummy(ImVec2(0, 0));
  if (drawn == 0) Note(fonts_.body, at.x + px(8), at.y + px(8), width - px(16), "No clip here has those words in its name.");
}

void DirectorUi::DrawChosenClip(ImVec2 min, ImVec2 max) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  if (browser_chosen_.id == 0) {
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(min.x + px(2), min.y + px(14)), color::kTextFaint,
                  "Choose a clip, then play it on the actor or put it on his track.");
    return;
  }
  uint64_t soldier = 0;
  const Item* actor = BrowserActor(&soldier);
  const bool playable = browser_chosen_.loaded && soldier != 0;
  const std::string who = actor ? actor->name : std::string("the actor");
  // Two buttons at the right: on his track at the playhead, and played on him now.
  const float button = px(32);
  const ImVec2 play_at(max.x - button, min.y + px(6));
  const ImVec2 add_at(play_at.x - button - px(6), play_at.y);
  if (IconButton("##clip-to-timeline", Icon::Plus, add_at, button,
                 actor ? "Put it on " + who + "'s track at the playhead: it plays when the film does" : "Add an actor first", {})) {
    PutClipOnTimeline(browser_chosen_);
  }
  const int first = list->VtxBuffer.Size;
  if (IconButton("##clip-play", Icon::Play, play_at, button,
                 playable ? "Play it on " + who + " now, from his mark"
                          : !browser_chosen_.loaded ? "Its animation is not loaded: it cannot be played"
                                                    : "No soldier of the level plays the actor",
                 {}) &&
      playable) {
    host_->StagePlayClip(soldier, browser_chosen_.name);
    Notify(who + " plays " + TitleOf(browser_chosen_.name) + ".", 1);
  }
  if (!playable) Fade(list, first, 0.45f);

  const float text_width = add_at.x - min.x - px(14);
  DrawTextFit(list, fonts_.body, ImVec2(min.x + px(2), min.y + px(4)), text_width, color::kText, TitleOf(browser_chosen_.name));
  std::string length = ClipLengthText(browser_chosen_.sixtieths);
  if (length.empty()) length = ClipLength(browser_chosen_.frames, browser_chosen_.fps);
  const int travels = TravelsOf(browser_chosen_.name, browser_chosen_.loaded);
  std::string facts = length;
  const auto add = [&](const std::string& part) {
    if (!part.empty()) facts += (facts.empty() ? "" : "   ") + part;
  };
  add(travels == 1 ? "travels" : travels == 0 ? "in place" : "");
  if (!browser_rig_.rigs.empty() || !browser_rig_.dofs.empty()) add(FitLabel(FitFor(browser_chosen_)));
  if (ClipLoops(browser_chosen_.name)) add("starts over");
  add(ClipFolder(browser_chosen_.name));
  DrawTextFit(list, fonts_.caption, ImVec2(min.x + px(2), min.y + px(8) + fonts_.body->FontSize), text_width, color::kTextFaint,
              facts);
  if (ImGui::IsMouseHoveringRect(min, ImVec2(add_at.x, max.y))) Tooltip(browser_chosen_.name, {});
}

}  // namespace bf6d::ui
