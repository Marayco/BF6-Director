// A vehicle's Explode cues (core/vehicle_cue.h): the Vehicle page's Explosion section (a button
// that puts one at the playhead, and a row for each) and a burst on the vehicle's lane at each
// cue's frame.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "core/timecode.h"
#include "core/timeline_snap.h"
#include "core/vehicle_cue.h"
#include "ui/director_ui.h"
#include "ui/ui_parts.h"

namespace bf6d::ui {

namespace {

const Item* VehicleItemOf(const Document& doc, int id) {
  for (const Item& item : doc.shot().items) {
    if (item.id == id && item.kind == ItemKind::Vehicle) return &item;
  }
  return nullptr;
}

constexpr ImU32 kBurst = IM_COL32(0xF2, 0x8C, 0x28, 0xFF);

}  // namespace

void DirectorUi::DrawCueSection(int item_id) {
  const Item* found = VehicleItemOf(*doc_, item_id);
  if (!found) return;
  const Item vehicle = *found;   // a copy: the edits below change the document it lies in
  const int fps = std::max(1, doc_->film().fps);
  const int playhead = doc_->playhead();
  Section("Explosion", false);
  ImDrawList* list = ImGui::GetWindowDrawList();
  ImVec2 at = ImGui::GetCursorScreenPos();
  if (vehicle.cues.empty()) {
    Note(fonts_.caption, at.x, at.y, row_width_,
         "Blows it up at the playhead, as the game does. Before that frame it is whole again.");
    at.y += px(34);
    ImGui::SetCursorScreenPos(at);
  }
  const bool already = std::any_of(vehicle.cues.begin(), vehicle.cues.end(), [&](const VehicleCue& cue) { return cue.frame == playhead; });
  ImGui::PushID("cue-add");
  const bool explode = TextButton("##cue-explode", "Explode here", ImVec2(at.x, at.y + px(4)), ImVec2(at.x + row_width_, at.y + px(34)),
                                  already ? std::string("It already explodes at this frame")
                                          : "It blows up at " + FormatTimecode(playhead, fps) + " and stays a wreck after it");
  NoteBox("cue-explode");
  if (explode && !already) {
    Item* edit = doc_->EditItem(item_id, "Add an explosion");
    edit->cues.push_back(VehicleCue{playhead, VehicleCueKind::Explode});
    SettleVehicleCues(&edit->cues);
    doc_->EndGesture();
  }
  ImGui::PopID();
  at.y += px(42);
  const float row = px(28);
  const float button = px(24);
  const float here_w = px(46);
  for (size_t i = 0; i < vehicle.cues.size(); ++i) {
    const VehicleCue& cue = vehicle.cues[i];
    ImGui::PushID(static_cast<int>(i));
    const float right = at.x + row_width_;
    const ImVec2 row_min(at.x, at.y), row_max(right, at.y + row - px(2));
    ImGui::SetCursorScreenPos(row_min);
    // A click on the row takes the playhead there.
    const bool clicked = ImGui::InvisibleButton("##cue-row", ImVec2(std::max(1.0f, row_width_ - button - here_w - px(10)), row - px(2)));
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) Tooltip("Click to go to this explosion", {});
    if (clicked) {
      StopPlayback();
      doc_->SetPlayhead(cue.frame);
    }
    RowPlate(list, row_min, row_max, false, hovered);
    DrawIcon(list, Icon::Star, ImVec2(at.x + px(14), at.y + (row - px(2)) * 0.5f), px(12), kBurst);
    char text[64];
    std::snprintf(text, sizeof(text), "Explodes at %s", FormatTimecode(cue.frame, fps).c_str());
    DrawTextFit(list, fonts_.body, ImVec2(at.x + px(28), at.y + std::round((row - px(2) - fonts_.body->FontSize) * 0.5f)),
                row_width_ - px(28) - button - here_w - px(14), hovered ? color::kText : Hex(0xC8C8C8), text);
    const float top = at.y + std::round((row - px(2) - button) * 0.5f);
    // Here: this cue moved to the playhead.
    const ImVec2 here_min(right - button - here_w - px(4), top), here_max(right - button - px(4), top + button);
    const bool here = TextButton("##cue-here", "Here", here_min, here_max, "Move this explosion to the playhead");
    NoteBox("cue-here:" + std::to_string(i));
    if (here && cue.frame != playhead) {
      Item* edit = doc_->EditItem(item_id, "Move an explosion");
      for (VehicleCue& one : edit->cues) {
        if (one.frame == cue.frame) one.frame = playhead;
      }
      SettleVehicleCues(&edit->cues);
      doc_->EndGesture();
      ImGui::PopID();
      break;
    }
    const bool remove = IconButton("##cue-remove", Icon::Close, ImVec2(right - button, top), button, "Remove this explosion", {});
    NoteBox("cue-remove:" + std::to_string(i));
    if (remove) {
      Item* edit = doc_->EditItem(item_id, "Remove an explosion");
      const int frame = cue.frame;
      edit->cues.erase(std::remove_if(edit->cues.begin(), edit->cues.end(), [&](const VehicleCue& one) { return one.frame == frame; }),
                       edit->cues.end());
      doc_->EndGesture();
      ImGui::PopID();
      break;
    }
    ImGui::PopID();
    at.y += row;
  }
  ImGui::SetCursorScreenPos(at);
  ImGui::Dummy(ImVec2(row_width_, px(6)));
}

bool DirectorUi::CueMarkInput(const Item& item, float lane_x, float lane_w, float span, bool hovered, bool activated, bool active,
                              bool deactivated) {
  if (item.cues.empty() && cue_drag_item_ != item.id) return false;
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const int fps = std::max(1, doc_->film().fps);
  const auto x_of = [&](int frame) { return std::round(lane_x + lane_w * static_cast<float>(frame) / span); };
  const auto frame_of = [&](float x) { return static_cast<int>(std::round((x - lane_x) / lane_w * span)); };
  if (activated) {
    for (const VehicleCue& cue : item.cues) {
      if (std::fabs(mouse.x - x_of(cue.frame)) > px(8)) continue;
      StopPlayback();
      doc_->SetPlayhead(cue.frame);
      cue_drag_item_ = item.id;
      cue_drag_frame_ = cue.frame;
      drive_focus_ = false;
      walk_focus_ = false;
      clip_focus_ = false;
      actor_focus_ = false;
      key_focus_ = false;
      vehicle_ = item.id;
      page_ = Page::Vehicle;
      panels_.right = true;
      break;
    }
  }
  if (cue_drag_item_ == item.id && active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, px(3))) {
    const bool snap = !ImGui::GetIO().KeyAlt;
    const double reach = static_cast<double>(px(8)) * span / std::max(1.0f, lane_w);
    int wanted = frame_of(mouse.x);
    if (snap) {
      const std::vector<int> edges = SnapEdges(doc_->shot(), doc_->playhead(), fps, item.id, -1, -1, -1);
      wanted = SnapFrame(wanted, edges, reach, &snap_line_);
    }
    wanted = std::clamp(wanted, 0, std::max(0, doc_->shot().length));
    const bool taken = std::any_of(item.cues.begin(), item.cues.end(), [&](const VehicleCue& cue) {
      return cue.frame == wanted && cue.frame != cue_drag_frame_;
    });
    if (wanted != cue_drag_frame_ && !taken) {
      Item* edit = doc_->EditItem(item.id, "Move an explosion", "drag-cue");
      for (VehicleCue& cue : edit->cues) {
        if (cue.frame == cue_drag_frame_) cue.frame = wanted;
      }
      SettleVehicleCues(&edit->cues);
      cue_drag_frame_ = wanted;
    }
  }
  if (cue_drag_item_ == item.id && active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
  if (cue_drag_item_ == item.id && (deactivated || !active)) {
    if (deactivated) doc_->EndGesture();
    cue_drag_item_ = 0;
  }
  if (hovered && cue_drag_item_ == 0) {
    for (const VehicleCue& cue : item.cues) {
      if (std::fabs(mouse.x - x_of(cue.frame)) <= px(8)) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        break;
      }
    }
  }
  return cue_drag_item_ == item.id;
}

void DirectorUi::DrawCueMarks(ImDrawList* rows, const Item& item, float top, float row, float lane_x, float lane_w, float span,
                              bool hovered) {
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const float middle = std::round(top + row * 0.5f);
  for (size_t i = 0; i < item.cues.size(); ++i) {
    const float x = std::round(lane_x + lane_w * static_cast<float>(item.cues[i].frame) / span);
    const float reach = px(7);
    boxes_["cue:" + std::to_string(item.id) + ":" + std::to_string(i)] = Rect{x - reach, middle - reach, reach * 2, reach * 2};
    const bool lit = hovered && std::fabs(mouse.x - x) <= reach && std::fabs(mouse.y - middle) <= reach;
    // The wreck's stretch, from the first cue on, a thin line along the lane's foot; and the burst: two squares
    // turned, an eight-point star. A second cue does nothing more (a wreck is a wreck): dimmer.
    if (i == 0) {
      rows->AddRectFilled(ImVec2(x, top + row - px(4)), ImVec2(std::max(x + px(2), lane_x + lane_w), top + row - px(2)),
                          WithAlpha(kBurst, 150));
    }
    const float r = lit ? px(8) : px(6.5f);
    rows->AddQuadFilled(ImVec2(x - r, middle), ImVec2(x, middle - r), ImVec2(x + r, middle), ImVec2(x, middle + r), kBurst);
    const float q = r * 0.72f;
    rows->AddQuadFilled(ImVec2(x - q, middle - q), ImVec2(x + q, middle - q), ImVec2(x + q, middle + q), ImVec2(x - q, middle + q),
                        Hex(0xFFD08A));
    rows->AddCircleFilled(ImVec2(x, middle), r * 0.28f, Hex(0x3A1A00));
    if (lit) Tooltip("Explodes here: drag it to move it", {});
  }
}

}  // namespace bf6d::ui
