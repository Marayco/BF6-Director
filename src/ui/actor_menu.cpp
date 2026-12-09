// An actor's own menu and what it offers beyond the Actor page. A right click on an actor in the
// picture, or on his row in the outliner or the timeline, opens a small menu beside the pointer
// with what can be done to him: rename, show or hide, perform, walk, record a take; a copy of him
// beside him; his performances copied and put on another; all of them moved in time; another kind
// of soldier for him; a pose of the shelf put on him; remove. Every edit is one undo step
// (core/actor_copy.h does the sums, core/film.h Document keeps the steps).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "core/actor_copy.h"
#include "core/anim_names.h"
#include "core/motion.h"
#include "core/performance.h"
#include "core/pose_shelf.h"
#include "core/timecode.h"
#include "core/walk_plan.h"
#include "imgui_internal.h"
#include "ui/director_ui.h"
#include "ui/ui_parts.h"

namespace bf6d::ui {
namespace {

constexpr const char* kMenuPopup = "##actor-menu";
// A right press let go this soon, where it began, is a click: the menu. Held longer or moved, it was
// the free camera's flight (the right button flies the camera everywhere in the picture).
constexpr double kRightClickSeconds = 0.35;
// A level cue's or clip's being there is asked again after this, never at every frame.
constexpr double kAskAgainSeconds = 2.0;

const Item* ActorIn(const Shot& shot, int item_id) {
  for (const Item& item : shot.items) {
    if (item.id == item_id && item.kind == ItemKind::Actor) return &item;
  }
  return nullptr;
}

std::string Seconds(int frames, int fps) {
  char text[32];
  std::snprintf(text, sizeof(text), "%.2f s", static_cast<double>(frames) / std::max(1, fps));
  return text;
}

std::string Count(size_t n, const char* one, const char* many) {
  return n == 1 ? std::string("1 ") + one : std::to_string(n) + " " + many;
}

}  // namespace

// --- the menu ----------------------------------------------------------------------------------

void DirectorUi::OpenActorMenu(int item_id, ImVec2 at) {
  if (!ActorIn(doc_->shot(), item_id)) return;
  // He is picked, so the menu's actions (which act on the picked actor) are his; among several
  // picked he stays one of them, so Duplicate copies them all.
  if (!picks_.count(item_id)) PickActor(item_id, false);
  actor_ = item_id;
  actor_menu_item_ = item_id;
  actor_menu_at_ = at;
  actor_menu_request_ = true;
}

void DirectorUi::DrawActorMenu() {
  actor_menu_rect_ = Rect{};
  if (actor_menu_request_) {
    actor_menu_request_ = false;
    ImGui::OpenPopup(kMenuPopup);
    actor_menu_in_ = settings_.motion ? 0.0f : 1.0f;
  }
  const Item* found = ActorIn(doc_->shot(), actor_menu_item_);
  if (!ImGui::IsPopupOpen(kMenuPopup)) {
    actor_menu_shown_ = 0;
    return;
  }
  // Beside the pointer, opening away from the nearer edges, so all of it is on the screen.
  const ImVec2 pivot(actor_menu_at_.x > in_->width * 0.62f ? 1.0f : 0.0f, actor_menu_at_.y > in_->height * 0.5f ? 1.0f : 0.0f);
  ImGui::SetNextWindowPos(ImVec2(actor_menu_at_.x + (pivot.x > 0 ? -px(2) : px(2)), actor_menu_at_.y), ImGuiCond_Appearing, pivot);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(6), px(6)));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(10), px(4)));
  ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, px(7));
  const bool shown = ImGui::BeginPopup(kMenuPopup);
  ImGui::PopStyleVar(3);
  if (!shown) {
    actor_menu_shown_ = 0;
    return;
  }
  if (!found) {   // an undo took him away while it was open
    ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    actor_menu_shown_ = 0;
    return;
  }
  actor_menu_shown_ = found->id;
  actor_menu_in_ = std::min(1.0f, actor_menu_in_ + (in_ ? std::max(0.0f, in_->dt) : 1.0f) / 0.12f);
  // Copies: the edits below change the document he lies in.
  const Item actor = *found;
  const int id = actor.id;
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(18), px(8)));
  ImGui::PushFont(fonts_.body);
  ImGui::Dummy(ImVec2(px(230), 0));   // no narrower than the top bar's menus
  // Whose menu it is: his name, and who plays him.
  {
    const ActorInfo* info = ActorInfoOf(id);
    const std::string who = actor.name + (info ? ", " + info->name : std::string());
    ImGui::PushFont(fonts_.caption);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(color::kTextFaint));
    ImGui::TextUnformatted(who.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
  }
  if (MenuRow("Rename")) {
    rename_actor_ = id;
    page_ = Page::Actor;
    panels_.right = true;
  }
  NoteBox("menu:rename");
  if (MenuRow("Visible", nullptr, !actor.hidden)) {
    if (Item* edit = doc_->EditItem(id, actor.hidden ? "Show actor" : "Hide actor")) edit->hidden = !actor.hidden;
    host_->Recast();
  }
  NoteBox("menu:visible");
  ImGui::Separator();
  if (MenuRow("Perform...")) {
    page_ = Page::Actor;
    panels_.right = true;
    if (!settings_.perform_open) {
      Settings next = settings_;
      next.perform_open = true;
      ChangeSettings(next);
    }
  }
  NoteBox("menu:perform");
  MenuAction("draw-walk", walk_actor_ == id ? "Stop drawing his walk" : "Draw a walk", walk_actor_ == id);
  NoteBox("menu:walk");
  MenuAction("record-take", "Record a take", false, host_->CanRecord());
  NoteBox("menu:take");
  ImGui::Separator();
  MenuAction("duplicate-actor", picks_.size() > 1 ? "Duplicate the picked actors" : "Duplicate");
  NoteBox("menu:duplicate");
  {
    const Action* copy = FindAction("copy-performances");
    const std::string keys = copy ? ShortcutText(*copy) : std::string();
    if (MenuRow("Copy his performances", keys.empty() ? nullptr : keys.c_str(), false, !actor.clips.empty())) {
      CopyPerformances(id, true);
    }
    NoteBox("menu:copy");
    const Action* paste = FindAction("paste-performances");
    const std::string paste_keys = paste ? ShortcutText(*paste) : std::string();
    const std::string label = copied_clips_.empty() ? std::string("Paste performances")
                                                    : "Paste " + Count(copied_clips_.size(), "performance", "performances") + " here";
    if (MenuRow(label.c_str(), paste_keys.empty() ? nullptr : paste_keys.c_str(), false, !copied_clips_.empty())) {
      PastePerformances(id);
    }
    NoteBox("menu:paste");
  }
  if (MenuRow("Move in time...", nullptr, false, FirstStart(actor) >= 0)) OpenActorTime(id);
  NoteBox("menu:time");
  // Another kind of soldier: the kinds the level's spawners make, his own ticked.
  // (Its row's box is noted after EndMenu, which gives the row back as the last item drawn.)
  if (ImGui::BeginMenu("Recast as")) {
    recast_kinds_ = host_->SoldierKinds();
    if (recast_kinds_.empty()) MenuRow("No kinds of soldier read yet", nullptr, false, false);
    for (size_t i = 0; i < recast_kinds_.size(); ++i) {
      const SoldierKind& kind = recast_kinds_[i];
      const bool his = !actor.kit.empty() && kind.kit == actor.kit;
      ImGui::PushID(static_cast<int>(i));
      if (MenuRow(kind.name.c_str(), nullptr, his, kind.ready || his) && !his) RecastActor(id, kind);
      NoteBox("recast:" + std::to_string(i));
      ImGui::PopID();
    }
    ImGui::EndMenu();
  }
  NoteBox("menu:recast");
  // The shelf's poses (core/pose_shelf.h), each put on him at the playhead as a freeze frame. One
  // whose clip cannot be posed here is greyed, and says why.
  if (BeginMenuRow("Put a pose", !settings_.shelf.poses.empty())) {
    for (size_t i = 0; i < settings_.shelf.poses.size(); ++i) {
      const Pose pose = settings_.shelf.poses[i];
      const std::string absent = ClipAbsence(pose.clip);
      ImGui::PushID(static_cast<int>(i));
      if (MenuRow(pose.name.c_str(), nullptr, false, absent.empty())) PutPose(pose, id);
      NoteBox("pose:" + std::to_string(i));
      if (!absent.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) Tooltip(absent, {});
      ImGui::PopID();
    }
    ImGui::EndMenu();
  }
  NoteBox("menu:pose");
  ImGui::Separator();
  if (MenuRow(("Remove " + actor.name).c_str())) {
    if (following_) EndFollowing(true);
    RemoveActor(id);
  }
  NoteBox("menu:remove");
  ImGui::PopFont();
  ImGui::PopStyleVar();
  {
    const ImVec2 pos = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();
    actor_menu_rect_ = Rect{pos.x, pos.y, size.x, size.y};
  }
  if (actor_menu_in_ < 1.0f) Fade(ImGui::GetWindowDrawList(), 0, EaseOut(actor_menu_in_));
  ImGui::EndPopup();
}

// --- a copy of him ------------------------------------------------------------------------------

void DirectorUi::DuplicateActors() {
  std::vector<int> ids;
  for (const Item& item : doc_->shot().items) {
    if (item.kind == ItemKind::Actor && picks_.count(item.id)) ids.push_back(item.id);
  }
  if (ids.empty() && ShownActor() != 0) ids.push_back(ShownActor());
  if (ids.empty()) {
    Notify("Add an actor first: his copy is set down beside him.", 2);
    return;
  }
  // The ones that can be copied: of a kind (one of the level's own soldiers is never made again),
  // and standing somewhere.
  std::vector<Item> sources;
  std::string refused;
  for (const int id : ids) {
    const Item* found = ActorIn(doc_->shot(), id);
    if (!found) continue;
    Item source = *found;
    if (source.kit.empty()) {
      refused = source.name + " is one of the level's own soldiers: a copy needs a kind of soldier. Recast him "
                              "first (right-click him), or add an actor with +.";
      continue;
    }
    if (!source.marked) {
      float feet[3];
      if (!ActorFeet(source, feet)) {
        refused = source.name + " stands nowhere yet: drag him in the picture first.";
        continue;
      }
      for (int i = 0; i < 3; ++i) source.position[i] = feet[i];
      source.marked = true;
    }
    sources.push_back(std::move(source));
  }
  if (sources.empty()) {
    Notify(refused, 2);
    return;
  }
  // All the copies are one undo step.
  const char* label = sources.size() > 1 ? "Duplicate actors" : "Duplicate actor";
  std::vector<int> made;
  for (const Item& source : sources) {
    Item copy = CopyOfActor(source, BesideOffset(source));
    float floor = 0;
    if (FloorUnder(copy.position, &floor)) copy.position[1] = floor;   // beside him, on the floor there
    copy.name = FreeActorName(doc_->shot());
    made.push_back(doc_->AddCopy(copy, label, "duplicate-actors"));
  }
  doc_->EndGesture();
  host_->MarksChanged();   // the copies' soldiers are made on their marks (the cast keeper)
  host_->Recast();
  actors_ = host_->Actors();
  picks_.clear();
  for (const int id : made) picks_.insert(id);
  actor_ = made.front();
  actor_focus_ = true;
  page_ = Page::Actor;
  panels_.right = true;
  const Item* first = ActorIn(doc_->shot(), made.front());
  Notify(made.size() == 1 && first
             ? first->name + " is a copy of " + sources.front().name + ", beside him: his soldier is made on that mark."
             : std::to_string(made.size()) + " copies, each beside the one it copies. Ctrl+Z takes them away.",
         1);
  if (!refused.empty()) Notify(refused, 2);
}

// --- his performances copied and put on another ---------------------------------------------------

int DirectorUi::picked_clip_first() const {
  if (clip_item_ == 0 || clip_index_ < 0) return -1;
  return clip_last_ >= 0 ? std::min(clip_index_, clip_last_) : clip_index_;
}

int DirectorUi::picked_clip_last() const {
  if (clip_item_ == 0 || clip_index_ < 0) return -1;
  return clip_last_ >= 0 ? std::max(clip_index_, clip_last_) : clip_index_;
}

void DirectorUi::CopyPerformances(int item_id, bool all) {
  int id = item_id;
  int first = -1, last = -1;
  if (id == 0 && !all && clip_focus_ && clip_item_ != 0) {
    id = clip_item_;
    first = picked_clip_first();
    last = picked_clip_last();
  }
  if (id == 0) id = picks_.size() == 1 ? *picks_.begin() : ShownActor();
  const Item* actor = ActorIn(doc_->shot(), id);
  if (!actor) {
    Notify("Pick an actor's performances on the timeline first: Ctrl+C copies them.", 2);
    return;
  }
  if (actor->clips.empty()) {
    Notify(actor->name + " has no performances to copy.", 2);
    return;
  }
  if (first < 0 || all) {
    first = 0;
    last = static_cast<int>(actor->clips.size()) - 1;
  }
  std::vector<Clip> copied = CopyClips(actor->clips, first, last);
  if (copied.empty()) return;
  copied_clips_ = std::move(copied);
  copied_from_ = actor->name;
  Notify("Copied " + Count(copied_clips_.size(), "performance", "performances") + " of " + actor->name +
             ": Ctrl+V puts them on the picked actor at the playhead.",
         1);
}

void DirectorUi::PastePerformances(int item_id) {
  if (copied_clips_.empty()) {
    Notify("Copy performances first: pick them on the timeline (Shift+click for a run) and press Ctrl+C.", 2);
    return;
  }
  int id = item_id;
  if (id == 0) id = picks_.size() == 1 ? *picks_.begin() : ShownActor();
  const Item* actor = ActorIn(doc_->shot(), id);
  if (!actor) {
    Notify("Add an actor first: the performances go on his track.", 2);
    return;
  }
  const int fps = std::max(1, doc_->film().fps);
  const int at = doc_->playhead();
  // The shot grows to hold the whole run, as it does for a walk: nothing pasted is cut at its end.
  const int length = std::max(doc_->shot().length, at + CopiedSpan(copied_clips_));
  std::vector<Clip> clips = actor->clips;
  std::vector<int> placed;
  const int count = PasteClips(&clips, copied_clips_, at, length, &placed);
  const std::string name = actor->name;
  if (count == 0) {
    Notify("There is no room on " + name + "'s track at the playhead. Move the playhead to a gap.", 2);
    return;
  }
  const bool grows = length > doc_->shot().length;
  if (Item* edit = doc_->EditItem(id, "Paste performances", "paste-performances")) edit->clips = std::move(clips);
  if (grows) {
    if (Shot* shot = doc_->EditShot("Paste performances", "paste-performances")) shot->length = length;
  }
  doc_->EndGesture();
  // The run put there is picked, so it can be moved or copied on again at once.
  int low = -1, high = -1;
  for (const int index : placed) {
    if (index < 0) continue;
    low = low < 0 ? index : std::min(low, index);
    high = std::max(high, index);
  }
  clip_item_ = id;
  clip_index_ = low;
  clip_last_ = high - low + 1 == count ? high : -1;   // a run only when nothing of his own is in it
  clip_focus_ = true;
  walk_focus_ = false;
  actor_focus_ = false;
  panels_.timeline = true;
  if (static_cast<size_t>(count) == copied_clips_.size()) {
    Notify("Pasted " + Count(copied_clips_.size(), "performance", "performances") + " on " + name + " from " +
               FormatTimecode(at, fps) + ".",
           1);
  } else {
    Notify("Pasted " + std::to_string(count) + " of " + std::to_string(copied_clips_.size()) + " on " + name +
               ": the others found no room on his track.",
           2);
  }
}

// --- moved in time -----------------------------------------------------------------------------

void DirectorUi::ShiftActor(int item_id, int frames, const char* gesture) {
  const Item* actor = ActorIn(doc_->shot(), item_id);
  if (!actor || frames == 0) return;
  Item moved = *actor;
  if (ShiftPerformances(&moved, frames) == 0) return;
  const int fps = std::max(1, doc_->film().fps);
  const int end = std::max(ClipsEnd(moved.clips), WalksEnd(WalkBlocksOf(moved, fps, MeasuredGaits())));
  const char* step = gesture && *gesture ? gesture : "shift-actor";
  const char* label = "Move performances in time";
  if (Item* edit = doc_->EditItem(item_id, label, step)) {
    edit->clips = std::move(moved.clips);
    edit->walks = std::move(moved.walks);
  }
  // The shot grows with them, as it does with a walk drawn longer.
  if (end > doc_->shot().length) {
    if (Shot* shot = doc_->EditShot(label, step)) shot->length = end;
  }
  if (step != gesture) doc_->EndGesture();
  host_->MarksChanged();   // where he stands at a time follows his walks
}

void DirectorUi::OpenActorTime(int item_id) {
  if (!ActorIn(doc_->shot(), item_id)) return;
  time_item_ = item_id;
  time_open_ = true;
  time_focus_ = true;
}

// A small window: when his first performance or walk begins, dragged or typed, and steps of a frame
// and a second either way. All of what he does goes with it, as it is.
void DirectorUi::DrawActorTime() {
  if (!time_open_) return;
  const Item* actor = ActorIn(doc_->shot(), time_item_);
  if (!actor) {
    time_open_ = false;
    return;
  }
  const int fps = std::max(1, doc_->film().fps);
  const int id = actor->id;
  const std::string name = actor->name;
  const int first = FirstStart(*actor);
  const float width = px(360);
  const float height = px(46) + px(10) + px(24) + px(36) + px(38) + px(30) + px(14);
  const ImVec2 anchor((layout_.left.w > 0 ? layout_.left.right() : 0.0f) + px(10) + width, layout_.picture.y + px(10));
  Rect content;
  const bool focus = time_focus_;
  time_focus_ = false;
  if (BeginPopOut("##actor-time", "Move in time", ImVec2(width, height), ImVec2(width, height), &time_open_, focus, &content,
                  &anchor)) {
    ImDrawList* list = ImGui::GetWindowDrawList();
    DrawTextFit(list, fonts_.caption, ImVec2(content.x, content.y + px(2)), content.w, color::kTextFaint,
                "All of " + name + "'s performances and walks, together.");
    // When the first of them begins: a field dragged sideways, or double-clicked to type.
    const ImVec2 field(content.x, content.y + px(24));
    float seconds = first < 0 ? 0.0f : static_cast<float>(first) / static_cast<float>(fps);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, px(5));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(8), std::round((px(28) - fonts_.body->FontSize) * 0.5f)));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, color::kInset);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, color::kInsetHover);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, color::kInsetHover);
    ImGui::PushFont(fonts_.body);
    ImGui::SetCursorScreenPos(field);
    ImGui::SetNextItemWidth(content.w);
    const bool changed = ImGui::DragFloat("##begins", &seconds, 0.01f, 0.0f, 3600.0f, "Begins at %.2f s");
    const bool done = ImGui::IsItemDeactivatedAfterEdit();
    NoteBox("time:field");
    if (ImGui::IsItemHovered() && !ImGui::IsItemActive()) {
      Tooltip("Drag sideways to move all of what " + name + " does, or double-click to type when it begins", {});
    }
    ImGui::PopFont();
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(2);
    if (changed && first >= 0) {
      const int target = std::max(0, static_cast<int>(std::lround(seconds * static_cast<float>(fps))));
      if (target != first) {
        time_dragging_ = true;
        ShiftActor(id, target - first, "actor-time");
      }
    }
    if (done || (time_dragging_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left))) {
      time_dragging_ = false;
      doc_->EndGesture();
    }
    // Steps: a second and a frame earlier, a frame and a second later.
    struct Nudge {
      const char* id;
      const char* label;
      int frames;
      const char* box;
    };
    const Nudge nudges[4] = {{"##earlier-second", "-1 s", -fps, "time:-1s"}, {"##earlier-frame", "-1 frame", -1, "time:-1f"},
                             {"##later-frame", "+1 frame", 1, "time:+1f"}, {"##later-second", "+1 s", fps, "time:+1s"}};
    const float gap = px(6);
    const float cell = std::floor((content.w - gap * 3) / 4);
    const float row_y = field.y + px(36);
    for (int i = 0; i < 4; ++i) {
      const float x = content.x + (cell + gap) * static_cast<float>(i);
      const std::string tip = std::string(nudges[i].frames < 0 ? "Earlier by " : "Later by ") +
                              (std::abs(nudges[i].frames) == 1 ? "a frame" : "a second");
      const bool pressed = TextButton(nudges[i].id, nudges[i].label, ImVec2(x, row_y), ImVec2(x + cell, row_y + px(30)), tip);
      boxes_[nudges[i].box] = Rect{x, row_y, cell, px(30)};
      if (pressed) {
        if (nudges[i].frames < 0 && first <= 0) {
          Notify(name + " begins at the film's start already.");
        } else {
          ShiftActor(id, nudges[i].frames, "");
        }
      }
    }
    const std::string where = first < 0 ? std::string("He does nothing on the timeline yet.")
                                        : "Begins at " + FormatTimecode(first, fps) + ". Each change is one undo step.";
    DrawTextFit(list, fonts_.caption, ImVec2(content.x, row_y + px(40)), content.w, color::kTextFaint, where);
  }
  EndPopOut();
}

// --- another kind of soldier -------------------------------------------------------------------

void DirectorUi::RecastActor(int item_id, const SoldierKind& kind) {
  const Item* actor = ActorIn(doc_->shot(), item_id);
  if (!actor || kind.kit.empty() || actor->kit == kind.kit) return;
  // The keeper makes a soldier only for an actor with a mark: one who has none gets one where his
  // soldier stands.
  float feet[3];
  const bool marked = actor->marked;
  if (!marked && !ActorFeet(*actor, feet)) {
    Notify(actor->name + " stands nowhere yet: drag him in the picture first.", 2);
    return;
  }
  const std::string name = actor->name;
  if (Item* edit = doc_->EditItem(item_id, "Recast actor")) {
    edit->kit = kind.kit;
    if (!marked) {
      for (int i = 0; i < 3; ++i) edit->position[i] = feet[i];
      edit->marked = true;
    }
  }
  host_->LetGoOfSoldier(item_id);
  host_->MarksChanged();
  actors_ = host_->Actors();
  Notify(name + " is played by a new " + kind.name + ": his mark, his performances and his walks stay his.", 1);
}

// --- poses ---------------------------------------------------------------------------------------

std::string DirectorUi::ClipAbsence(const std::string& label) {
  const double now = ImGui::GetTime();
  const auto known = clip_absence_.find(label);
  if (known != clip_absence_.end() && now - known->second.second < kAskAgainSeconds) return known->second.first;
  std::string why;
  if (IsClipPath(label)) {
    // From the browser's whole list while it is open, else asked of the host for this clip alone.
    bool found = false, loaded = false, listed = false;
    if (anims_all_ && anims_.read) {
      listed = true;
      for (const AnimInfo& clip : anims_.shown) {
        if (clip.name != label) continue;
        found = true;
        loaded = clip.loaded;
        break;
      }
    } else {
      const AnimListing asked = host_->Animations(label, 8);
      listed = asked.read || !asked.shown.empty();
      for (const AnimInfo& clip : asked.shown) {
        if (clip.name != label) continue;
        found = true;
        loaded = clip.loaded;
      }
    }
    if (listed && !found) {
      why = "Not in this level: none of its clips is " + TitleOf(label);
    } else if (found && !loaded) {
      why = "Not in the level's memory now: the game has not loaded " + TitleOf(label) + " here";
    }
  } else {
    const StageNow stage = host_->StageState();
    if (stage.can && !stage.ready) {
      why = "The level's cues are not read yet: Read the level's cues on the Actor page";
    } else if (stage.can) {
      const std::vector<StageCue> cues = host_->StageCues();
      if (std::none_of(cues.begin(), cues.end(), [&](const StageCue& cue) { return cue.name == label; })) {
        why = "Not among this level's cues";
      }
    }
  }
  clip_absence_[label] = {why, now};
  return why;
}

bool DirectorUi::PoseAtPlayhead(Pose* pose) const {
  const Item* actor = ActorIn(doc_->shot(), clip_item_);
  if (!actor || clip_index_ < 0 || clip_index_ >= static_cast<int>(actor->clips.size())) return false;
  const Clip& clip = actor->clips[static_cast<size_t>(clip_index_)];
  pose->clip = clip.label;
  // The moment of it the playhead shows (before it, where it begins; after it, where it ends).
  pose->moment = clip.hold ? clip.in : SixtiethsInto(clip, static_cast<double>(doc_->playhead()), std::max(1, doc_->film().fps));
  pose->name.clear();
  return !pose->clip.empty();
}

void DirectorUi::OpenKeepPose() {
  Pose pose;
  if (!PoseAtPlayhead(&pose)) {
    Notify("Pick a performance on the timeline first: the pose is the moment of it at the playhead.", 2);
    return;
  }
  keep_pose_ = pose;
  keep_pose_name_ = NextPoseName(settings_.shelf);
  keep_pose_open_ = true;
  keep_pose_focus_ = true;
}

// A small window: the moment being kept, and its name; Enter or Keep pose keeps it on the shelf.
void DirectorUi::DrawKeepPose() {
  if (!keep_pose_open_) return;
  const float width = px(380);
  const float height = px(46) + px(10) + px(24) + px(38) + px(24) + px(36) + px(14);
  const ImVec2 anchor((layout_.left.w > 0 ? layout_.left.right() : 0.0f) + px(10) + width, layout_.picture.y + px(10));
  Rect content;
  const bool focus = keep_pose_focus_;
  keep_pose_focus_ = false;
  bool keep = false;
  if (BeginPopOut("##keep-pose", "Keep a pose", ImVec2(width, height), ImVec2(width, height), &keep_pose_open_, focus, &content,
                  &anchor)) {
    ImDrawList* list = ImGui::GetWindowDrawList();
    DrawTextFit(list, fonts_.caption, ImVec2(content.x, content.y + px(2)), content.w, color::kTextFaint,
                TitleOf(keep_pose_.clip) + Format(" at %.2f s, for any actor to hold", static_cast<double>(keep_pose_.moment) / 60.0));
    // Its name, in a well that has the keyboard from the start.
    const ImVec2 min(content.x, content.y + px(24));
    const ImVec2 max(content.right(), min.y + px(30));
    const bool active = ImGui::GetActiveID() == ImGui::GetID("##pose-name");
    Recessed(list, min, max, px(6), active || ImGui::IsMouseHoveringRect(min, max) ? color::kInsetHover : color::kInset);
    if (active) FocusRim(list, min, max, px(6));
    ImGui::SetCursorScreenPos(min);
    PushWellStyle(px(8), px(30));
    ImGui::SetNextItemWidth(content.w);
    if (focus) ImGui::SetKeyboardFocusHere();
    ImGui::PushFont(fonts_.body);
    if (InputString("##pose-name", &keep_pose_name_, ImGuiInputTextFlags_EnterReturnsTrue)) keep = true;
    ImGui::PopFont();
    PopWellStyle();
    const bool replaces = FindPose(settings_.shelf, keep_pose_name_) != nullptr;
    DrawTextFit(list, fonts_.caption, ImVec2(content.x, max.y + px(6)), content.w, replaces ? color::Accent() : color::kTextFaint,
                replaces ? "A pose of that name is on the shelf: this one takes its place."
                         : "It goes on the animation browser's shelf, under Poses.");
    const char* label = "Keep pose";
    const float button = std::max(px(110), DialogButtonWidth(label));
    if (DialogButton(label, ImVec2(content.right() - button, max.y + px(30)), button, 1)) keep = true;
    NoteBox("keep-pose");
  }
  EndPopOut();
  if (!keep) return;
  Settings next = settings_;
  Pose pose = keep_pose_;
  pose.name = keep_pose_name_;
  int index = -1;
  if (!KeepPose(&next.shelf, pose, &index)) {
    Notify("The shelf is full: take a pose off it first (the animation browser's Poses).", 2);
    return;
  }
  const std::string kept = next.shelf.poses[static_cast<size_t>(index)].name;
  ChangeSettings(next);
  keep_pose_open_ = false;
  Notify("Kept the pose " + kept + ": the animation browser's Poses, or an actor's menu, put it on any actor.", 1);
}

void DirectorUi::PutPose(const Pose& pose, int item_id) {
  const Item* actor = item_id != 0 ? ActorIn(doc_->shot(), item_id) : BrowserActor(nullptr);
  if (!actor) {
    Notify("Add an actor first: the pose goes on his track.", 2);
    return;
  }
  const std::string absent = ClipAbsence(pose.clip);
  if (!absent.empty()) {
    Notify(pose.name + ": " + absent + ".", 2);
    return;
  }
  const int fps = std::max(1, doc_->film().fps);
  const int at = doc_->playhead();
  std::vector<Clip> clips = actor->clips;
  const int index = PlaceClip(&clips, HeldClip(pose, at, static_cast<int>(std::lround(kPoseSeconds * static_cast<float>(fps)))),
                              doc_->shot().length);
  const std::string name = actor->name;
  const int id = actor->id;
  if (index < 0) {
    Notify("There is no room on " + name + "'s track at the playhead. Move the playhead to a gap.", 2);
    return;
  }
  if (Item* edit = doc_->EditItem(id, "Put pose")) edit->clips = std::move(clips);
  clip_item_ = id;
  clip_index_ = index;
  clip_last_ = -1;
  clip_focus_ = true;
  walk_focus_ = false;
  panels_.timeline = true;
  Notify(name + " holds " + pose.name + " from " + FormatTimecode(at, fps) + ".", 1);
}

void DirectorUi::NoteRecentClip(const std::string& label) {
  if (!IsClipPath(label)) return;   // the browser's clips; a level's cue is on the Perform list
  Settings next = settings_;
  NoteRecent(&next.shelf, label);
  if (next.shelf != settings_.shelf) ChangeSettings(next);
}

}  // namespace bf6d::ui
