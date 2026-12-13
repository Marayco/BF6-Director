// An actor's walks in the editor (core/walk.h, core/walk_plan.h): drawn on the ground in the
// picture, put down point by point with the walk tool, and shown as bars on his timeline track.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "core/cast.h"
#include "core/timeline_snap.h"
#include "core/walk_plan.h"
#include "ui/director_ui.h"
#include "ui/ui_parts.h"

namespace bf6d::ui {
namespace {

constexpr const char* kDrawGesture = "draw-walk";
constexpr const char* kPointGesture = "drag-walk-point";
constexpr const char* kBarGesture = "drag-walk";

const char* GaitTitle(Gait gait) { return gait == Gait::Run ? "Run" : gait == Gait::Crouch ? "Crouch" : "Walk"; }

// "Walk 12.0 m, 7.1 s"; a take by its name: "Take 3 12.0 m, 7.1 s".
std::string WalkText(const Walk& walk, const WalkBlock& block) {
  char text[96];
  std::snprintf(text, sizeof(text), "%s %.1f m, %.1f s", IsTake(walk) ? walk.name.c_str() : GaitTitle(walk.gait),
                block.metres, block.seconds);
  return text;
}

// Where `walk` (by its path and gait) is among `walks` once they were settled; `was` when it is
// not found.
int IndexOfWalk(const std::vector<Walk>& walks, const Walk& walk, int was) {
  for (size_t i = 0; i < walks.size(); ++i) {
    if (walks[i].gait == walk.gait && walks[i].points == walk.points && walks[i].name == walk.name &&
        walks[i].take.size() == walk.take.size()) {
      return static_cast<int>(i);
    }
  }
  return was;
}

}  // namespace

void DirectorUi::StoreWalks(int item_id, std::vector<Walk> walks, const char* label, const char* gesture) {
  const Item* actor = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.id == item_id && item.kind == ItemKind::Actor) actor = &item;
  }
  if (!actor) return;
  const int fps = std::max(1, doc_->film().fps);
  SettleWalks(&walks, MarkOf(*actor), MarkHeading(*actor), fps, MeasuredGaits());
  Item copy = *actor;
  copy.walks = walks;
  const int end = WalksEnd(WalkBlocksOf(copy, fps, MeasuredGaits()));
  // The walks and the shot's length in one undo step: a gesture of its own when none was given.
  const char* step = gesture && *gesture ? gesture : "store-walks";
  if (Item* edit = doc_->EditItem(item_id, label, step)) edit->walks = std::move(walks);
  // The shot grows with the walks ("it shows on the timeline as the path gets longer").
  if (end > doc_->shot().length) {
    if (Shot* shot = doc_->EditShot(label, step)) shot->length = end;
  }
  if (step != gesture) doc_->EndGesture();
  // The tool's own change: FollowDrawnWalk takes the walk drawn as it now is.
  walk_revision_ = doc_->revision();
  host_->MarksChanged();
}

void DirectorUi::FollowDrawnWalk() {
  if (walk_drawn_ < 0) return;
  const Item* actor = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.id == walk_actor_ && item.kind == ItemKind::Actor) actor = &item;
  }
  const int count = actor ? static_cast<int>(actor->walks.size()) : 0;
  int found = -1;
  if (doc_->revision() == walk_revision_) {
    // Nothing but the tool wrote since: its index holds.
    found = walk_drawn_ < count ? walk_drawn_ : -1;
  } else if (actor) {
    const auto same = [&](const Walk& w) {
      return w.gait == drawn_walk_.gait && w.points == drawn_walk_.points && w.name == drawn_walk_.name &&
             w.take.size() == drawn_walk_.take.size();
    };
    found = walk_drawn_ < count && same(actor->walks[static_cast<size_t>(walk_drawn_)])
                ? walk_drawn_
                : IndexOfWalk(actor->walks, drawn_walk_, -1);
  }
  if (found != walk_drawn_ && walk_item_ == walk_actor_ && walk_index_ == walk_drawn_) {
    walk_index_ = found;
    if (found < 0) walk_point_ = -1;
  }
  walk_drawn_ = found;
  walk_revision_ = doc_->revision();
  if (found >= 0) drawn_walk_ = actor->walks[static_cast<size_t>(found)];
}

void DirectorUi::StartWalkTool(int item_id) {
  const Item* actor = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.id == item_id && item.kind == ItemKind::Actor) actor = &item;
  }
  if (!actor) return;
  if (!actor->marked) {
    Notify("Place " + actor->name + " first: a walk sets off from his mark.", 2);
    return;
  }
  if (placing_) return;
  EndWalkTool();
  EndDriveTool(true);   // drive_tool.cpp: one tool at a time
  StopPlayback();
  PickActor(item_id, false);
  walk_actor_ = item_id;
  walk_drawn_ = -1;
  Notify("Click the ground for each point of " + actor->name + "'s walk. Esc, Enter or a right click ends it.");
}

void DirectorUi::ExtendWalk(int item_id, int walk_index) {
  const Item* actor = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.id == item_id && item.kind == ItemKind::Actor) actor = &item;
  }
  if (!actor || walk_index < 0 || walk_index >= static_cast<int>(actor->walks.size())) return;
  if (IsTake(actor->walks[static_cast<size_t>(walk_index)])) return;
  if (placing_) return;
  const Walk target = actor->walks[static_cast<size_t>(walk_index)];
  const std::string name = actor->name;
  EndWalkTool();
  EndDriveTool(true);
  StopPlayback();
  PickActor(item_id, false);
  walk_actor_ = item_id;
  walk_drawn_ = walk_index;
  drawn_walk_ = target;
  walk_revision_ = doc_->revision();
  walk_gait_ = target.gait;
  walk_item_ = item_id;
  walk_index_ = walk_index;
  walk_point_ = static_cast<int>(target.points.size()) - 1;
  walk_focus_ = true;
  drive_focus_ = false;
  Notify("Click the ground to extend " + name + "'s walk. Esc, Enter or a right click ends it.");
}

void DirectorUi::EndWalkTool() {
  if (walk_actor_ != 0 && walk_drawn_ >= 0) doc_->EndGesture();
  walk_actor_ = 0;
  walk_drawn_ = -1;
}

void DirectorUi::RemovePickedWalk() {
  FollowDrawnWalk();
  const Item* actor = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.id == walk_item_ && item.kind == ItemKind::Actor) actor = &item;
  }
  walk_focus_ = false;
  if (!actor || walk_index_ < 0 || walk_index_ >= static_cast<int>(actor->walks.size())) return;
  std::vector<Walk> walks = actor->walks;
  Walk& walk = walks[static_cast<size_t>(walk_index_)];
  if (walk_point_ >= 0 && walk_point_ < static_cast<int>(walk.points.size()) && walk.points.size() > 1) {
    walk.points.erase(walk.points.begin() + walk_point_);
    const int left = static_cast<int>(walk.points.size());
    StoreWalks(walk_item_, std::move(walks), "Remove walk point", "");
    // While the walk is being drawn, Delete again takes back the point before.
    const bool drawn = walk_actor_ == walk_item_ && walk_drawn_ == walk_index_;
    walk_point_ = drawn ? left - 1 : -1;
    walk_focus_ = drawn;
    return;
  }
  walks.erase(walks.begin() + walk_index_);
  StoreWalks(walk_item_, std::move(walks), "Remove walk", "");
  if (walk_actor_ == walk_item_) {
    if (walk_drawn_ == walk_index_) {
      walk_drawn_ = -1;
    } else if (walk_drawn_ > walk_index_) {
      --walk_drawn_;
    }
  }
  walk_index_ = -1;
  walk_point_ = -1;
}

void DirectorUi::DrawWalksInPicture(ImDrawList* list, const CameraView& view, float aspect) {
  const PathOverlayMode mode = settings_.path_overlays;
  const auto at = [&](const WalkPoint& world, ImVec2* out) {
    float u = 0, v = 0;
    if (!PictureOf(view, aspect, world.data(), &u, &v)) return false;
    *out = ImVec2(monitor_.x + u * monitor_.w, monitor_.y + v * monitor_.h);
    return true;
  };
  const int fps = std::max(1, doc_->film().fps);
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Actor || item.hidden || item.walks.empty() || !item.marked) continue;
    const bool selected = picks_.count(item.id) > 0 || item.id == walk_actor_;
    if (mode == PathOverlayMode::Selected && !selected) continue;
    const int first_vertex = list->VtxBuffer.Size;
    const std::vector<WalkBlock> blocks = WalkBlocksOf(item, fps, MeasuredGaits());
    for (size_t w = 0; w < item.walks.size(); ++w) {
      const Walk& walk = item.walks[w];
      const bool picked = selected && item.id == walk_item_ && static_cast<int>(w) == walk_index_;
      // A run is drawn bolder than a walk.
      const float width = px(walk.gait == Gait::Run ? 3.0f : 2.0f);
      const ImU32 tint = selected ? color::Accent() : IM_COL32_WHITE;
      const ImU32 line = picked ? tint : WithAlpha(tint, 200);
      // The path he walks (its corners rounded as the walk's curve says), in runs of what is in view.
      auto path = PathOfWalk(walk, blocks[w]);
      path.insert(path.begin(), blocks[w].from);
      GlowPath(list, ProjectPath(view, aspect, monitor_, path), line, width, selected, s_);
      // The dots: where he goes through, the last one larger (where the walk ends).
      for (size_t p = 0; p < walk.points.size(); ++p) {
        ImVec2 here;
        if (!at(walk.points[p], &here)) continue;
        const bool end = p + 1 == walk.points.size();
        const bool chosen = picked && static_cast<int>(p) == walk_point_;
        const float r = px(end ? 5.0f : 3.5f) + (chosen ? px(1.5f) : 0.0f);
        boxes_["walk-point:" + std::to_string(item.id) + ":" + std::to_string(w) + ":" + std::to_string(p)] =
            Rect{here.x - r, here.y - r, 2 * r, 2 * r};
        list->AddCircleFilled(here, r + px(1.5f), IM_COL32(0, 0, 0, 140), 16);
        list->AddCircleFilled(here, r, chosen ? IM_COL32(255, 255, 255, 255) : line, 16);
      }
    }
    if (mode == PathOverlayMode::Transparent && !selected) FadePathVertices(list, first_vertex);
  }
}

bool DirectorUi::WalkInput(ImDrawList* list, const CameraView& view, float aspect, float u, float v, bool hovered,
                           bool flying) {
  const ImGuiIO& io = ImGui::GetIO();
  const int fps = std::max(1, doc_->film().fps);
  // The walk tool's actor gone (removed, undone) or no longer placed: the tool is off.
  const Item* drawing = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.id == walk_actor_ && item.kind == ItemKind::Actor && item.marked) drawing = &item;
  }
  if (walk_actor_ != 0 && !drawing) EndWalkTool();
  FollowDrawnWalk();

  // A point of a picked actor's walk under the pointer: picked, and dragged along the ground. Picked as
  // the vehicles see it (director_ui.cpp), so a point they leave the click to is always taken here.
  const auto point_under = [&](int* item_id, WalkPick* pick) { return WalkPointUnder(view, aspect, u, v, item_id, pick); };
  bool took = false;
  if (ImGui::IsItemActivated() && !flying) {
    int item_id = 0;
    WalkPick pick;
    if (point_under(&item_id, &pick)) {
      walk_item_ = item_id;
      walk_index_ = pick.walk;
      walk_point_ = pick.point;
      walk_focus_ = true;
      drive_focus_ = false;
      walk_dragging_ = true;
      took = true;
    } else if (drawing) {
      // A point added where the pointer is on the ground: the first one makes the walk, from the
      // playhead (or where the walk before it ends).
      float place[3];
      bool grounded = false;
      if (hovered && PlaceAt(view, aspect, u, v, drawing->position[1], place, &grounded)) {
        const WalkPoint point{place[0], place[1], place[2]};
        std::vector<Walk> walks = drawing->walks;
        if (walk_drawn_ < 0) {
          Walk walk;
          walk.start = doc_->playhead();
          walk.gait = walk_gait_;
          walk.points = {point};
          walk_drawn_ = PlaceWalk(&walks, walk, MarkOf(*drawing), MarkHeading(*drawing), fps, MeasuredGaits());
        } else {
          walks[static_cast<size_t>(walk_drawn_)].points.push_back(point);
        }
        StoreWalks(drawing->id, std::move(walks), "Draw walk", kDrawGesture);
        // The point just put down is the one picked: Delete takes it back.
        walk_item_ = drawing->id;
        walk_index_ = walk_drawn_;
        walk_point_ = static_cast<int>(drawing->walks[static_cast<size_t>(walk_drawn_)].points.size()) - 1;
        drawn_walk_ = drawing->walks[static_cast<size_t>(walk_drawn_)];
        walk_focus_ = true;
        drive_focus_ = false;
      }
      took = true;
    }
  }
  if (walk_dragging_ && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, px(3))) {
    for (const Item& item : doc_->shot().items) {
      if (item.id != walk_item_ || walk_index_ < 0 || walk_index_ >= static_cast<int>(item.walks.size())) continue;
      const Walk& walk = item.walks[static_cast<size_t>(walk_index_)];
      if (walk_point_ < 0 || walk_point_ >= static_cast<int>(walk.points.size())) continue;
      float place[3];
      bool grounded = false;
      const WalkPoint& was = walk.points[static_cast<size_t>(walk_point_)];
      if (PlaceAt(view, aspect, u, v, was[1], place, &grounded)) {
        std::vector<Walk> walks = item.walks;
        walks[static_cast<size_t>(walk_index_)].points[static_cast<size_t>(walk_point_)] = {place[0], place[1], place[2]};
        StoreWalks(item.id, std::move(walks), "Move walk point", kPointGesture);
      }
      break;
    }
  }
  if (walk_dragging_ && !ImGui::IsItemActive()) {
    walk_dragging_ = false;
    doc_->EndGesture();
    took = true;
  }
  if (walk_dragging_) took = true;

  // Hover: the hand over a point; with the tool on, the next leg drawn faint to the pointer.
  if (hovered && !flying && !walk_dragging_) {
    int item_id = 0;
    WalkPick pick;
    if (point_under(&item_id, &pick)) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      Tooltip("Walk point: drag to move it, Delete removes it", {});
    } else if (drawing) {
      float place[3];
      bool grounded = false;
      if (PlaceAt(view, aspect, u, v, drawing->position[1], place, &grounded)) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        // From the end of the walk drawn, or where a walk from the playhead would set off.
        WalkPoint from = MarkOf(*drawing);
        if (walk_drawn_ >= 0) {
          from = drawing->walks[static_cast<size_t>(walk_drawn_)].points.back();
        } else {
          const std::vector<WalkBlock> blocks = WalkBlocksOf(*drawing, fps, MeasuredGaits());
          for (size_t i = 0; i < blocks.size(); ++i) {
            // Where that walk (or take) leaves him.
            if (drawing->walks[i].start <= doc_->playhead()) {
              from = StandOf(*drawing, static_cast<double>(blocks[i].start) + blocks[i].frames, fps, MeasuredGaits()).position;
            }
          }
        }
        float fu = 0, fv = 0, tu = 0, tv = 0;
        if (PictureOf(view, aspect, from.data(), &fu, &fv) && PictureOf(view, aspect, place, &tu, &tv)) {
          const ImVec2 a(monitor_.x + fu * monitor_.w, monitor_.y + fv * monitor_.h);
          const ImVec2 b(monitor_.x + tu * monitor_.w, monitor_.y + tv * monitor_.h);
          list->AddLine(a, b, WithAlpha(color::Accent(), 110), px(1.5f));
          list->AddCircle(b, px(5), color::Accent(), 16, px(1.5f));
        }
      }
    }
  }

  if (drawing) {
    took = true;   // nobody is picked or dragged while a walk is drawn
    // A right click (not a drag of the camera) ends it, as in a strategy game.
    // Not the button held to fly with the keys, the mouse still (2026-12-10, found on the drive tool).
    const bool right_click = hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
                             io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Right] < px(4) * px(4) &&
                             io.MouseDownDurationPrev[ImGuiMouseButton_Right] < 0.30f;
    if (right_click) EndWalkTool();
  }
  return took;
}

void DirectorUi::DrawWalkTool(ImDrawList* list) {
  FollowDrawnWalk();
  const Item* drawing = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.id == walk_actor_ && item.kind == ItemKind::Actor && item.marked) drawing = &item;
  }
  // The tool's small pop-up in the picture's corner: whose walk, Walk or Run, and Done.
  if (drawing) {
    const float h = px(30);
    const float pad = px(8);
    const std::string title = drawing->name + "'s walk";
    const float title_w = TextWidth(fonts_.caption, title);
    const float button_w = px(52);
    const float width = pad + title_w + pad + button_w * 4 + px(4) * 3 + pad;
    const ImVec2 box_min(monitor_.x + px(10), monitor_.y + monitor_.h - h - pad * 2 - px(8));
    const ImVec2 box_max(box_min.x + width, box_min.y + h + pad * 2);
    Glass(list, box_min, box_max, px(6), 215);
    list->AddText(fonts_.caption, fonts_.caption->FontSize,
                  ImVec2(box_min.x + pad, std::round(box_min.y + pad + (h - fonts_.caption->FontSize) * 0.5f)), color::kText,
                  title.c_str());
    float x = box_min.x + pad + title_w + pad;
    const auto choice = [&](const char* id, const char* label, bool lit) {
      const ImVec2 min(x, box_min.y + pad), max(x + button_w, box_min.y + pad + h);
      x += button_w + px(4);
      if (lit) list->AddRectFilled(min, max, WithAlpha(color::Accent(), 90), px(4));
      return TextButton(id, label, min, max, {});
    };
    if (choice("##walk-gait-walk", "Walk", walk_gait_ == Gait::Walk)) walk_gait_ = Gait::Walk;
    if (choice("##walk-gait-run", "Run", walk_gait_ == Gait::Run)) walk_gait_ = Gait::Run;
    if (choice("##walk-gait-crouch", "Crouch", walk_gait_ == Gait::Crouch)) walk_gait_ = Gait::Crouch;
    const bool done = choice("##walk-done", "Done", false);
    // The gait of the walk being drawn follows the choice.
    if (walk_drawn_ >= 0 && drawing->walks[static_cast<size_t>(walk_drawn_)].gait != walk_gait_) {
      std::vector<Walk> walks = drawing->walks;
      walks[static_cast<size_t>(walk_drawn_)].gait = walk_gait_;
      StoreWalks(drawing->id, std::move(walks), "Draw walk", kDrawGesture);
    }
    const bool enter = !ImGui::GetIO().WantTextInput &&
                       (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
    if (done || enter) EndWalkTool();
  }
}

void DirectorUi::DrawWalkSection(int item_id, const std::string& name) {
  record_take_at_ = Rect{};
  FollowDrawnWalk();
  const Item* actor = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.id == item_id && item.kind == ItemKind::Actor) actor = &item;
  }
  if (!actor) return;
  Section("Walk", false);
  ImDrawList* list = ImGui::GetWindowDrawList();
  const int fps = std::max(1, doc_->film().fps);
  ImVec2 at = ImGui::GetCursorScreenPos();
  const bool drawing = walk_actor_ == item_id;
  const float half = std::floor((row_width_ - px(6)) * 0.5f);
  if (TextButton("##walk-tool", drawing ? "Done drawing" : "Draw a walk", ImVec2(at.x, at.y + px(4)),
                 ImVec2(at.x + half, at.y + px(34)),
                 drawing ? std::string("Ends the walk being drawn")
                         : "Click the ground for each point of " + name + "'s walk, from the playhead")) {
    if (drawing) {
      EndWalkTool();
    } else {
      StartWalkTool(item_id);
    }
  }
  // A take: the person plays in first person, and the way they go is his from the playhead.
  record_take_at_ = Rect{at.x + row_width_ - half, at.y + px(4), half, px(30)};
  if (TextButton("##record-take", "Record a take", ImVec2(at.x + row_width_ - half, at.y + px(4)),
                 ImVec2(at.x + row_width_, at.y + px(34)),
                 "You take " + name + "'s place in first person: the way you go becomes his, from the playhead. F6 ends it")) {
    StartActorTake(item_id);
  }
  at.y += px(42);
  const std::vector<WalkBlock> blocks = WalkBlocksOf(*actor, fps, MeasuredGaits());
  const float row = px(28);
  int shaped = -1;   // a walk whose Curve or Pace was moved this frame
  Walk shaped_walk;
  const char* shaped_label = "";
  for (size_t i = 0; i < actor->walks.size() && i < blocks.size(); ++i) {
    const Walk& walk = actor->walks[i];
    ImGui::PushID(static_cast<int>(i));
    const bool picked = walk_item_ == item_id && walk_index_ == static_cast<int>(i);
    const bool open = picked || actor->walks.size() == 1;
    const float button = px(24);
    const float ext_w =
        IsTake(walk) ? 0.0f : std::ceil(std::max(TextWidth(fonts_.body, "Extend"), TextWidth(fonts_.body, "Done")) + px(18));
    const float right = at.x + row_width_;
    const float actions_w = button + (ext_w > 0.0f ? ext_w + px(4) : 0.0f);
    // Each walk a row of its own as wide as the page, its name and what it covers, Extend and X at its end.
    // A click on the row picks the walk.
    const ImVec2 row_min(at.x, at.y), row_max(right, at.y + row - px(2));
    ImGui::SetCursorScreenPos(row_min);
    const bool row_clicked = ImGui::InvisibleButton("##walk-row", ImVec2(std::max(1.0f, row_width_ - actions_w - px(4)), row - px(2)));
    const bool row_hovered = ImGui::IsItemHovered();
    if (row_hovered) Tooltip(IsTake(walk) ? "Pick this take" : "Pick this walk: its gait, curve and pace show under it", {});
    if (row_clicked) {
      walk_item_ = item_id;
      walk_index_ = static_cast<int>(i);
      walk_point_ = -1;
      walk_focus_ = true;
    }
    RowPlate(list, row_min, row_max, picked && actor->walks.size() > 1, row_hovered);
    const std::string title = IsTake(walk) ? walk.name : "Walk " + std::to_string(i + 1);
    const float text_y = at.y + std::round((row - px(2) - fonts_.body->FontSize) * 0.5f);
    const float title_w = std::min(TextWidth(fonts_.body, title), row_width_ * 0.35f);
    DrawTextFit(list, fonts_.body, ImVec2(at.x + px(8), text_y), title_w, open ? color::kText : color::kTextDim, title);
    char text[96];
    std::snprintf(text, sizeof(text), "%.1f m, %.1f s, from %d", blocks[i].metres, blocks[i].seconds, walk.start);
    DrawTextFit(list, fonts_.caption,
                ImVec2(at.x + px(8) + title_w + px(8), at.y + std::round((row - px(2) - fonts_.caption->FontSize) * 0.5f)),
                std::max(0.0f, right - actions_w - (at.x + px(8) + title_w + px(8)) - px(6)), color::kTextFaint, text);
    const float btn_top = at.y + std::round((row - px(2) - button) * 0.5f);
    if (!IsTake(walk)) {
      const bool extending_this = walk_actor_ == item_id && walk_drawn_ == static_cast<int>(i);
      const ImVec2 ext_min(right - button - ext_w - px(4), btn_top);
      const ImVec2 ext_max(right - button - px(4), btn_top + button);
      const bool extend = TextButton("##extend-walk", extending_this ? "Done" : "Extend", ext_min, ext_max,
                                     extending_this ? "Finish extending this walk"
                                                    : "Click the ground to add more points to the end of this walk");
      NoteBox("walk:extend:" + std::to_string(i));
      if (extend) {
        if (extending_this) {
          EndWalkTool();
        } else {
          ExtendWalk(item_id, static_cast<int>(i));
        }
      }
    }
    if (IconButton("##remove-walk", Icon::Close, ImVec2(right - button, btn_top), button,
                   IsTake(walk) ? "Remove this take" : "Remove this walk", {})) {
      walk_item_ = item_id;
      walk_index_ = static_cast<int>(i);
      walk_point_ = -1;
      RemovePickedWalk();
      ImGui::PopID();
      break;
    }
    at.y += row + px(2);
    // Walk, run or crouch: one lit, as the rest of the editor's rows of choices.
    if (open && !IsTake(walk)) {
      ImGui::SetCursorScreenPos(at);
      static const Choice kGaits[] = {{0.0f, "Walk", "He walks"}, {1.0f, "Run", "He runs"}, {2.0f, "Crouch", "He moves crouched"}};
      // A key diamond before the label: it keys the gait at the playhead, so that he changes from
      // walking to crouching to running along the walk. The row shows the gait at the playhead;
      // with keys, a gait chosen is keyed there, as a property with keyframes takes a value at the
      // time it is set; without, it is the walk's own.
      const int fps_here = std::max(1, doc_->film().fps);
      const int into = doc_->playhead() - walk.start;
      const bool inside = into >= 1 && into < blocks[i].frames;
      const bool keyed = !walk.gait_keys.empty();
      const bool key_here = std::any_of(walk.gait_keys.begin(), walk.gait_keys.end(), [&](const GaitKey& key) { return key.at == into; });
      const Gait now = keyed && into >= 0 ? GaitAtSeconds(walk, static_cast<double>(into) / fps_here, fps_here) : walk.gait;
      const float diamond = px(20);
      const ImVec2 diamond_min(at.x, at.y + std::round((px(28) - diamond) * 0.5f));
      ImGui::SetCursorScreenPos(diamond_min);
      const bool diamond_hit = ImGui::InvisibleButton("##gait-key", ImVec2(diamond, diamond));
      const bool diamond_hovered = ImGui::IsItemHovered();
      NoteBox("walk:gait-key");
      {
        const ImVec2 c(diamond_min.x + diamond * 0.5f, diamond_min.y + diamond * 0.5f);
        const float r = px(diamond_hovered ? 6.5f : 5.5f);
        const ImU32 tint = key_here ? color::Accent() : keyed ? WithAlpha(color::Accent(), 200) : (diamond_hovered ? color::kText : color::kTextDim);
        const ImVec2 pts[4] = {ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y)};
        if (key_here) {
          list->AddConvexPolyFilled(pts, 4, tint);
        } else {
          list->AddPolyline(pts, 4, tint, ImDrawFlags_Closed, std::max(1.0f, px(1.4f)));
        }
        if (diamond_hovered) {
          Tooltip(key_here ? "A gait key is here: click to take it away"
                           : inside ? "Key the gait here: from this frame on he goes in the gait chosen, until the next key"
                                    : "Put the playhead inside the walk, past its first frame, to key the gait there",
                  {});
        }
      }
      ImGui::SetCursorScreenPos(at);
      label_indent_ = diamond + px(6);
      Rect gait_well;
      const int gait = ChoiceField("Gait", kGaits, 3, static_cast<float>(static_cast<int>(now)), &gait_well);
      boxes_["walk:gait-well"] = gait_well;
      label_indent_ = 0;
      const Gait chosen = gait == 1 ? Gait::Run : gait == 2 ? Gait::Crouch : Gait::Walk;
      std::vector<Walk> walks = actor->walks;
      bool changed = false;
      if (diamond_hit) {
        if (key_here) {
          auto& keys = walks[i].gait_keys;
          keys.erase(std::remove_if(keys.begin(), keys.end(), [&](const GaitKey& key) { return key.at == into; }), keys.end());
          changed = true;
        } else if (inside) {
          walks[i].gait_keys.push_back(GaitKey{into, now});
          changed = true;
        } else {
          Notify("Put the playhead inside " + actor->name + "'s walk, past its first frame: the gait is keyed there.", 2);
        }
      } else if (gait >= 0 && chosen != now) {
        if (keyed && inside) {
          walks[i].gait_keys.push_back(GaitKey{into, chosen});   // a key at this frame says it, or a new one
          changed = true;
        } else if (!keyed || into < 1) {
          walks[i].gait = chosen;
          // The walk being drawn: the tool's choice follows (it would put the old gait back).
          if (walk_actor_ == item_id && walk_drawn_ == static_cast<int>(i)) walk_gait_ = chosen;
          changed = true;
        } else {
          Notify("Put the playhead inside the walk to change its gait from there.", 2);
        }
      }
      if (changed) {
        SettleGaitKeys(&walks[i].gait_keys);
        StoreWalks(item_id, std::move(walks), diamond_hit ? "Key walk gait" : "Change walk", "");
        ImGui::PopID();
        break;
      }
      at = ImGui::GetCursorScreenPos();
    }
    // How round its corners are and how fast he goes: for the walk picked, or the only one.
    if (open && !IsTake(walk)) {
      ImGui::SetCursorScreenPos(at);
      float curve = walk.curve;
      char shown[48];
      if (curve < 0.005f) {
        std::snprintf(shown, sizeof(shown), "Straight");
      } else {
        std::snprintf(shown, sizeof(shown), "%d%%", static_cast<int>(std::lround(curve * 100.0f)));
      }
      const bool curved = SliderField("Curve", &curve, 0.0f, 1.0f, shown);
      float pace = walk.pace;
      // Of the gait he is in at the playhead: the pace is a share of each gait's own speed, so it
      // reads in m/s of the gait there.
      const int rate = std::max(1, doc_->film().fps);
      const int into_walk = std::clamp(doc_->playhead() - walk.start, 0, std::max(0, blocks[i].frames - 1));
      const Gait here = GaitAtSeconds(walk, static_cast<double>(into_walk) / rate, rate);
      const double speed = static_cast<double>(MeasuredGaits()[here].speed) * ClampedPace(pace);
      if (pace > kFastestPace - 0.005f) {
        std::snprintf(shown, sizeof(shown), "%s's own, %.1f m/s", GaitTitle(here), speed);
      } else {
        std::snprintf(shown, sizeof(shown), "%d%%, %s %.1f m/s", static_cast<int>(std::lround(pace * 100.0f)), GaitTitle(here), speed);
      }
      const bool paced = SliderField("Pace", &pace, kSlowestPace, kFastestPace, shown);
      if (curved || paced) {
        shaped = static_cast<int>(i);
        shaped_walk = walk;
        shaped_walk.curve = std::round(std::clamp(curve, 0.0f, 1.0f) * 100.0f) / 100.0f;
        shaped_walk.pace = std::round(ClampedPace(pace) * 100.0f) / 100.0f;
        shaped_label = curved ? "Curve walk" : "Change walk pace";
      }
      at = ImGui::GetCursorScreenPos();
    }
    ImGui::PopID();
  }
  // Stored after the rows are drawn, so that none of them is left out for a frame.
  if (shaped >= 0 && shaped < static_cast<int>(actor->walks.size())) {
    std::vector<Walk> walks = actor->walks;
    walks[static_cast<size_t>(shaped)] = shaped_walk;
    walk_shaping_ = true;
    StoreWalks(item_id, std::move(walks), shaped_label, "shape-walk");
  }
  // A Curve or Pace drag is one undo step: it ends when the button is let go.
  if (walk_shaping_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    walk_shaping_ = false;
    doc_->EndGesture();
  }
  ImGui::SetCursorScreenPos(at);
  ImGui::Dummy(ImVec2(row_width_, px(6)));
}

bool DirectorUi::WalkBarInput(const Item& item, bool clip_under, float lane_x, float lane_w, float span, bool hovered,
                              bool activated, bool active, bool deactivated) {
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const int fps = std::max(1, doc_->film().fps);
  const auto frame_of = [&](float x) { return static_cast<int>(std::round((x - lane_x) / lane_w * span)); };
  const auto x_of = [&](double frame) { return lane_x + lane_w * static_cast<float>(frame) / span; };
  if (activated && !clip_under && !item.walks.empty()) {
    const std::vector<WalkBlock> blocks = WalkBlocksOf(item, fps, MeasuredGaits());
    for (size_t i = 0; i < blocks.size(); ++i) {
      const float x0 = x_of(blocks[i].start), x1 = std::max(x0 + px(3), x_of(blocks[i].start + blocks[i].frames));
      if (mouse.x < x0 - Pixel() || mouse.x > x1) continue;
      PickActor(item.id, false);
      StopPlayback();
      walk_item_ = item.id;
      walk_index_ = static_cast<int>(i);
      walk_point_ = -1;
      walk_focus_ = true;   // Delete is the walk's now
      drive_focus_ = false;
      clip_focus_ = false;
      actor_focus_ = false;
      key_focus_ = false;
      walk_bar_item_ = item.id;
      walk_bar_grab_ = frame_of(mouse.x) - blocks[i].start;
      break;
    }
  }
  const bool mine = walk_bar_item_ == item.id && walk_index_ >= 0 && walk_index_ < static_cast<int>(item.walks.size());
  if (mine && active) {
    std::vector<Walk> walks = item.walks;
    // Kept inside the shot as it is: a bar dragged past its end would make it longer, and the
    // timeline under the pointer with it, without end.
    const std::vector<WalkBlock> blocks = WalkBlocksOf(item, fps, MeasuredGaits());
    const int frames = blocks[static_cast<size_t>(walk_index_)].frames;
    // Near a clip's or another walk's edge, a camera key, the playhead or an end of the film, it lands
    // on it (core/timeline_snap.h); Alt held: where the pointer says.
    int wanted = frame_of(mouse.x) - walk_bar_grab_;
    if (!ImGui::GetIO().KeyAlt) {
      const double reach = static_cast<double>(px(8)) * span / std::max(1.0f, lane_w);
      wanted = SnapBlock(wanted, frames, SnapEdges(doc_->shot(), doc_->playhead(), fps, item.id, -1, walk_index_), reach,
                         &snap_line_);
    }
    const int start = std::clamp(wanted, 0, std::max(0, doc_->shot().length - frames));
    if (start != walks[static_cast<size_t>(walk_index_)].start) {
      const Walk moved = walks[static_cast<size_t>(walk_index_)];
      walks[static_cast<size_t>(walk_index_)].start = start;
      StoreWalks(item.id, std::move(walks), "Move walk", kBarGesture);
      // Settled, it may have gone before or after another: it stays the one picked.
      for (const Item& now : doc_->shot().items) {
        if (now.id == item.id) walk_index_ = IndexOfWalk(now.walks, moved, walk_index_);
      }
    }
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  }
  if (walk_bar_item_ == item.id && (deactivated || !active)) {
    if (deactivated) doc_->EndGesture();
    walk_bar_item_ = 0;
  }
  if (hovered && !clip_under && walk_bar_item_ == 0 && !item.walks.empty()) {
    const std::vector<WalkBlock> blocks = WalkBlocksOf(item, fps, MeasuredGaits());
    for (size_t i = 0; i < blocks.size(); ++i) {
      const float x0 = x_of(blocks[i].start), x1 = x_of(blocks[i].start + blocks[i].frames);
      if (mouse.x < x0 - Pixel() || mouse.x > x1) continue;
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      Tooltip(WalkText(item.walks[i], blocks[i]) + ". Drag to move it, Delete removes it.", {});
    }
  }
  return walk_bar_item_ == item.id;
}

void DirectorUi::DrawWalkBars(ImDrawList* rows, const Item& item, float top, float row, float lane_x, float lane_w, float span,
                              bool hovered, bool gait_row_open) {
  if (item.walks.empty()) return;
  const int fps = std::max(1, doc_->film().fps);
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const auto x_of = [&](double frame) { return std::round(lane_x + lane_w * static_cast<float>(frame) / span); };
  const std::vector<WalkBlock> blocks = WalkBlocksOf(item, fps, MeasuredGaits());
  const ImU32 tape = Tape(item.tape);
  for (size_t i = 0; i < blocks.size(); ++i) {
    const bool picked = walk_item_ == item.id && walk_index_ == static_cast<int>(i);
    const ImVec2 min(x_of(blocks[i].start), top + px(4));
    const ImVec2 max(std::max(min.x + px(3), x_of(blocks[i].start + blocks[i].frames)), top + row - px(5));
    const bool lit = picked || (hovered && mouse.x >= min.x && mouse.x <= max.x);
    // Set apart from a performance: darker, ringed in the actor's tape, with a line along it for the path.
    SoftShadow(rows, min, max, px(4), px(3), 90);
    FillV(rows, min, max, Blend(Hex(0x1E1E1E), tape, lit ? 0.30f : 0.18f), Blend(Hex(0x161616), tape, lit ? 0.22f : 0.12f), px(4));
    rows->AddRect(min, max, picked ? color::Accent() : Blend(Hex(0x080808), tape, 0.55f), px(4), 0,
                  picked ? std::max(1.0f, px(1.5f)) : Pixel());
    const float mid = std::round((min.y + max.y) * 0.5f);
    // Where its gait changes (core/walk.h GaitKey): a small diamond on the bar at each key.
    for (size_t k = 0; k < item.walks[i].gait_keys.size(); ++k) {
      const float x = x_of(blocks[i].start + item.walks[i].gait_keys[k].at);
      if (x < min.x || x > max.x) continue;
      const float r = px(gait_row_open ? 2.5f : 4.0f);
      const float cy = max.y - px(6);
      const ImVec2 pts[4] = {ImVec2(x, cy - r), ImVec2(x + r, cy), ImVec2(x, cy + r), ImVec2(x - r, cy)};
      rows->AddConvexPolyFilled(pts, 4, gait_row_open ? WithAlpha(color::Accent(), 92) : color::Accent());
      if (!gait_row_open) rows->AddPolyline(pts, 4, IM_COL32(0, 0, 0, 160), ImDrawFlags_Closed, Pixel());
      boxes_["walk-gait-key:" + std::to_string(item.id) + ":" + std::to_string(i) + ":" + std::to_string(k)] =
          Rect{x - r, cy - r, r * 2, r * 2};
    }
    if (max.x - min.x > px(30)) {
      rows->PushClipRect(ImVec2(min.x + px(2), min.y), ImVec2(max.x - px(3), max.y), true);
      rows->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(min.x + px(7), std::round(mid - fonts_.caption->FontSize * 0.5f - px(2))),
                    lit ? color::kText : Hex(0xDADADA), WalkText(item.walks[i], blocks[i]).c_str());
      rows->PopClipRect();
    }
  }
}

// The row under an actor's track for his walks' gait keys (core/walk.h GaitKey): a diamond at each key, its gait
// written beside it, and the gait each walk sets off in at its start. A click picks a key and takes the
// playhead there, a drag moves it along its walk, a right click chooses its gait, Delete takes it away.
void DirectorUi::GaitKeyRow(ImDrawList* rows, const Item& item, float left, float header, float width, float row,
                            float lane_x, float lane_w, float span) {
  const int fps = std::max(1, doc_->film().fps);
  const ImGuiIO& io = ImGui::GetIO();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float height = std::round(row * 0.8f);
  ImGui::PushID("gait-keys");
  ImGui::InvisibleButton("##head", ImVec2(header, height));
  ImGui::SameLine(0, 0);
  const bool clicked = ImGui::InvisibleButton("##lane", ImVec2(std::max(1.0f, width - header), height));
  const bool hovered = ImGui::IsItemHovered();
  const bool activated = ImGui::IsItemActivated();
  const bool active = ImGui::IsItemActive();
  const bool deactivated = ImGui::IsItemDeactivated();
  const bool right_clicked = ImGui::IsItemClicked(ImGuiMouseButton_Right);
  const auto x_of = [&](double frame) { return std::round(lane_x + lane_w * static_cast<float>(frame) / span); };
  const auto frame_of = [&](float x) { return static_cast<int>(std::round((x - lane_x) / lane_w * span)); };
  const std::vector<WalkBlock> blocks = WalkBlocksOf(item, fps, MeasuredGaits());
  const float cy = std::round(at.y + height * 0.5f);
  const ImU32 tape = Tape(item.tape);

  // The name plate: indented under his, "Gait".
  const ImVec2 lane_min(left + header + Pixel(), at.y), lane_max(left + width, at.y + height);
  rows->AddRectFilled(lane_min, lane_max, Hex(0x141414));
  HLine(rows, lane_min.x, lane_max.x, at.y + height - Pixel(), Hex(0x0B0B0B));
  DrawTextFit(rows, fonts_.caption, ImVec2(left + px(50), std::round(cy - fonts_.caption->FontSize * 0.5f)), header - px(60),
              color::kTextDim, "Gait keys");

  // What is under the pointer: a key (its walk and frame in it).
  int under_walk = -1, under_at = 0;
  float nearest = px(7);
  const ImVec2 m = io.MousePos;
  for (size_t w = 0; w < item.walks.size() && w < blocks.size(); ++w) {
    for (const GaitKey& key : item.walks[w].gait_keys) {
      const float x = x_of(blocks[w].start + key.at);
      const float distance = std::fabs(m.x - x);
      if (distance <= nearest && std::fabs(m.y - cy) <= px(9)) {
        nearest = distance;
        under_walk = static_cast<int>(w);
        under_at = key.at;
      }
    }
  }
  if (activated) {
    StopPlayback();
    if (under_walk >= 0) {
      gait_key_item_ = item.id;
      gait_key_walk_ = under_walk;
      gait_key_at_ = under_at;
      gait_key_focus_ = true;
      gait_key_dragging_ = false;
      walk_focus_ = drive_focus_ = clip_focus_ = actor_focus_ = key_focus_ = false;
    } else {
      gait_key_item_ = 0;
      gait_key_focus_ = false;
      doc_->SetPlayhead(std::max(0, frame_of(m.x)));
    }
  }
  const bool mine = gait_key_item_ == item.id && gait_key_walk_ >= 0 && gait_key_walk_ < static_cast<int>(item.walks.size());
  if (active && mine && ImGui::IsMouseDragging(ImGuiMouseButton_Left, px(3))) {
    gait_key_dragging_ = true;
    // Moved along its walk: never onto its first frame or past its end, never onto another key.
    const Walk& walk = item.walks[static_cast<size_t>(gait_key_walk_)];
    const int frames = blocks[static_cast<size_t>(gait_key_walk_)].frames;
    const int wanted = std::clamp(frame_of(m.x) - walk.start, 1, std::max(1, frames - 1));
    const bool taken = std::any_of(walk.gait_keys.begin(), walk.gait_keys.end(), [&](const GaitKey& k) { return k.at == wanted; });
    if (wanted != gait_key_at_ && !taken) {
      std::vector<Walk> walks = item.walks;
      for (GaitKey& key : walks[static_cast<size_t>(gait_key_walk_)].gait_keys) {
        if (key.at == gait_key_at_) key.at = wanted;
      }
      SettleGaitKeys(&walks[static_cast<size_t>(gait_key_walk_)].gait_keys);
      gait_key_at_ = wanted;
      StoreWalks(item.id, std::move(walks), "Move gait key", "drag-gait-key");
    }
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
  } else if (active && !mine) {
    doc_->SetPlayhead(std::max(0, frame_of(m.x)));
  }
  if (deactivated) {
    if (gait_key_dragging_) {
      doc_->EndGesture();
    } else if (clicked && mine && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
      const ImVec2 delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, px(3));
      if (delta.x == 0 && delta.y == 0) {
        doc_->SetPlayhead(blocks[static_cast<size_t>(gait_key_walk_)].start + gait_key_at_);
      }
    }
    gait_key_dragging_ = false;
  }
  if (right_clicked && under_walk >= 0) {
    gait_key_item_ = item.id;
    gait_key_walk_ = under_walk;
    gait_key_at_ = under_at;
    gait_key_focus_ = true;
    ImGui::OpenPopup("##gait-key-menu");
  }
  if (ImGui::BeginPopup("##gait-key-menu")) {
    const int walk_index = gait_key_walk_;
    if (gait_key_item_ == item.id && walk_index >= 0 && walk_index < static_cast<int>(item.walks.size())) {
      const Walk& walk = item.walks[static_cast<size_t>(walk_index)];
      Gait now = walk.gait;
      for (const GaitKey& key : walk.gait_keys) {
        if (key.at == gait_key_at_) now = key.gait;
      }
      for (const Gait gait : {Gait::Walk, Gait::Run, Gait::Crouch}) {
        if (ImGui::MenuItem(gait == Gait::Run ? "Run" : gait == Gait::Crouch ? "Crouch" : "Walk", nullptr, now == gait) && now != gait) {
          std::vector<Walk> walks = item.walks;
          for (GaitKey& key : walks[static_cast<size_t>(walk_index)].gait_keys) {
            if (key.at == gait_key_at_) key.gait = gait;
          }
          StoreWalks(item.id, std::move(walks), "Change gait key", "");
        }
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Remove", "Del")) RemovePickedGaitKey();
    }
    ImGui::EndPopup();
  }
  if (hovered && under_walk >= 0 && !active) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    Tooltip("Click to jump to this gait key, drag to move it, right-click to change the gait, Delete removes it", {});
  }

  // The walks' stretches and their keys.
  rows->PushClipRect(lane_min, lane_max, true);
  for (size_t w = 0; w < item.walks.size() && w < blocks.size(); ++w) {
    const Walk& walk = item.walks[w];
    if (IsTake(walk)) continue;
    const float x0 = x_of(blocks[w].start), x1 = std::max(x0 + px(3), x_of(blocks[w].start + blocks[w].frames));
    rows->AddRectFilled(ImVec2(x0, at.y + px(2)), ImVec2(x1, at.y + height - px(3)), Blend(Hex(0x1A1A1A), tape, 0.14f), px(3));
    // How he sets off: the walk's own gait, written at its start.
    DrawTextFit(rows, fonts_.caption, ImVec2(x0 + px(4), std::round(at.y + px(1))), px(60), color::kTextFaint,
                walk.gait == Gait::Run ? "Run" : walk.gait == Gait::Crouch ? "Crouch" : "Walk");
    for (size_t k = 0; k < walk.gait_keys.size(); ++k) {
      const GaitKey& key = walk.gait_keys[k];
      const float x = x_of(blocks[w].start + key.at);
      const bool picked = gait_key_item_ == item.id && gait_key_walk_ == static_cast<int>(w) && gait_key_at_ == key.at;
      const bool lit = picked || (hovered && under_walk == static_cast<int>(w) && under_at == key.at);
      const float r = lit ? px(6.0f) : px(5.0f);
      if (picked) {
        const float rim = r + px(2.5f);
        rows->AddQuadFilled(ImVec2(x, cy - rim), ImVec2(x + rim, cy), ImVec2(x, cy + rim), ImVec2(x - rim, cy), color::Accent());
      }
      KeyDiamond(rows, ImVec2(x, cy), r, key.gait == Gait::Run ? Hex(0xE8E8E8) : key.gait == Gait::Crouch ? Hex(0x8A8A8A) : tape);
      DrawTextFit(rows, fonts_.caption, ImVec2(x + px(8), std::round(at.y + px(1))), px(60), lit ? color::kText : color::kTextDim,
                  key.gait == Gait::Run ? "Run" : key.gait == Gait::Crouch ? "Crouch" : "Walk");
      boxes_["gait-key:" + std::to_string(item.id) + ":" + std::to_string(w) + ":" + std::to_string(k)] =
          Rect{x - r, cy - r, r * 2, r * 2};
    }
  }
  rows->PopClipRect();
  ImGui::PopID();
}

void DirectorUi::RemovePickedGaitKey() {
  const Item* actor = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.id == gait_key_item_ && item.kind == ItemKind::Actor) actor = &item;
  }
  if (!actor || gait_key_walk_ < 0 || gait_key_walk_ >= static_cast<int>(actor->walks.size())) {
    gait_key_item_ = 0;
    gait_key_focus_ = false;
    return;
  }
  std::vector<Walk> walks = actor->walks;
  auto& keys = walks[static_cast<size_t>(gait_key_walk_)].gait_keys;
  const int at = gait_key_at_;
  keys.erase(std::remove_if(keys.begin(), keys.end(), [&](const GaitKey& k) { return k.at == at; }), keys.end());
  const int id = actor->id;
  gait_key_item_ = 0;
  gait_key_focus_ = false;
  StoreWalks(id, std::move(walks), "Remove gait key", "");
}

}  // namespace bf6d::ui
