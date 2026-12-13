// A vehicle's Explode cues (core/vehicle_cue.h): the Vehicle page's Explosion section (a button
// that puts one at the playhead, and a row for each) and a burst on the vehicle's lane at each
// cue's frame.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "core/drive_plan.h"
#include "core/performance.h"
#include "core/vehicle_engine.h"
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

void DirectorUi::DrawReactionQuestion() {
  const bool opening = reaction_doc_ != doc_->serial() || reaction_shot_ != doc_->shot_index();
  if (opening || reaction_revision_ != doc_->revision()) {
    reaction_ = {};
    reaction_scan_ = true;
  }
  if (!reaction_scan_ && !reaction_.actor) return;
  if (!opening && (doc_->playing() || panels_.clean || walk_actor_ || drive_vehicle_ ||
                   close_question_ || unsaved_question_ || film_dialog_ != FilmDialog::None ||
                   export_open_ || still_open_ || palette_open_ || vehicle_picker_open_ ||
                   catalog_open_ || settings_window_open_ || host_->VideoState().busy)) return;
  if (reaction_scan_ && !reaction_.actor) {
    if (!opening && (ImGui::IsMouseDown(0) || ImGui::IsAnyItemActive())) return;
    reaction_doc_ = doc_->serial();
    reaction_shot_ = doc_->shot_index();
    reaction_revision_ = doc_->revision();
    reaction_scan_ = false;
    // Seed existing pairs silently on open. A new pairing can come from moving
    // either path as well as adding or retiming a burst. Never scan on seeks.
    decltype(reaction_seen_) present;
    const int fps = std::max(1, doc_->film().fps);
    const auto& items = doc_->shot().items;
    std::shared_ptr<const DriveTracks> tracks;
    for (const Item& vehicle : items) {
      if (vehicle.kind != ItemKind::Vehicle || vehicle.hidden) continue;
      const int frame = FirstExplodeFrame(vehicle.cues);
      if (frame < 0 || frame >= doc_->shot().length) continue;
      if (!tracks) tracks = host_->DriveTracksNow(*doc_);
      const auto track = tracks ? TrackOf(*tracks, vehicle.id) : nullptr;
      const VehiclePose pose = track ? TrackAt(*track, frame) : VehiclePose{};
      const float* origin = track ? pose.position : vehicle.position;
      PlanSource source = host_->CameraRigSource();
      source.fps = fps;
      source.carried = {};
      for (const Item& actor : items) {
        if (actor.kind != ItemKind::Actor || !actor.marked || actor.hidden || actor.locked) continue;
        const auto where = PlannedSubject(actor, frame, source);
        if (!where.known) continue;
        const auto& place = where.place;
        const float x = origin[0] - place.position[0], z = origin[2] - place.position[2];
        if (!(std::hypot(x, origin[1] - place.position[1], z) <= kBlastRange)) continue;
        const std::array<int, 3> key{vehicle.id, frame, actor.id};
        present.insert(key);
        if (opening || reaction_seen_.count(key) || DeathAt(actor, frame) || ClipAt(actor.clips, frame) >= 0) continue;
        if (reaction_.actor) {
          present.erase(key);   // offer the next actor after this answer
          continue;
        }
        const float forward = -x * std::sin(place.heading) - z * std::cos(place.heading);
        const float right = x * std::cos(place.heading) - z * std::sin(place.heading);
        const std::string prefix = "AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_";
        const std::string desired = prefix + (right > std::fabs(forward) ? "R090_01" :
                                               forward < 0 ? "Back_01" : "Front_01");
        StageCue cue;
        for (const auto& candidate : host_->StageCues()) {
          if (candidate.name == desired) { cue = candidate; break; }
          if (candidate.name == prefix + "Front_01") cue = candidate;
        }
        if (cue.name.empty()) continue;
        const int end = frame + std::max(1, static_cast<int>(std::lround((cue.seconds > 0 ? cue.seconds : 2) * fps)));
        if (end > doc_->shot().length || std::any_of(actor.clips.begin(), actor.clips.end(),
            [&](const Clip& clip) { return clip.start >= frame && clip.start < end; })) continue;
        reaction_ = {actor.id, frame, actor.name + " near " + vehicle.name + " at " + FormatTimecode(frame, fps), cue};
        reaction_scan_ = true;
      }
    }
    reaction_seen_.swap(present);
  }
  if (!reaction_.actor) return;
  const Rect panel = BeginDialog("##reaction-question", px(540), px(150));
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float pad = px(20);
  DrawTextFit(list, fonts_.title, ImVec2(panel.x + pad, panel.y + pad), panel.w - pad * 2, color::kText,
              "Would you like to add an explosion animation?");
  DrawTextFit(list, fonts_.body, ImVec2(panel.x + pad, panel.y + pad + fonts_.title->FontSize + px(10)),
              panel.w - pad * 2, color::kTextDim, reaction_.detail);
  const float y = panel.bottom() - pad - px(32);
  const float yes = DialogButtonWidth("Add animation"), no = DialogButtonWidth("No");
  const float x = panel.right() - pad - yes;
  const bool add = DialogButton("Add animation", ImVec2(x, y), yes, 1);
  NoteBox("reaction-add");
  const bool skip = DialogButton("No", ImVec2(x - px(10) - no, y), no, 0);
  NoteBox("reaction-skip");
  ImGui::End();
  if (add) AddClip(reaction_.actor, reaction_.cue, reaction_.frame);
  if (add || skip) reaction_ = {};
}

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
  if (TurnsRotors(vehicle.kit)) {
    ImGui::SetCursorScreenPos(at);
    if (!vehicle.drives.empty() || vehicle.spin_out >= 0) {
      const int frame = playhead;
      const auto blocks = DriveBlocks(vehicle, fps);
      const bool within = !blocks.empty() && frame >= blocks.front().start && frame < DrivesEnd(blocks);
      const bool remove = vehicle.spin_out == frame || (!within && vehicle.spin_out >= 0);
      const ImVec2 spin_pos = ImGui::GetCursorScreenPos();
      const std::string text = remove ? "Remove spin out" : vehicle.spin_out >= 0 ? "Move spin out here" : "Spin out here";
      if (TextButton("##spin-out", text.c_str(), spin_pos, ImVec2(spin_pos.x + row_width_, spin_pos.y + px(30)),
                     remove ? "Restore the original flight" : "Spiral down from the playhead and explode on impact.")) {
        if (within || remove) {
          if (Item* edit = doc_->EditItem(vehicle.id, text)) edit->spin_out = remove ? -1 : frame;
          doc_->EndGesture();
        } else Notify("Move the playhead onto the helicopter flight first.");
      }
      NoteBox("spin-out");
      ImGui::SetCursorScreenPos(ImVec2(spin_pos.x, spin_pos.y + px(35)));
      if (vehicle.spin_out >= 0 && !remove) {
        const std::string label = "Remove spin out at frame " + std::to_string(vehicle.spin_out);
        if (TextButton("##remove-spin", label.c_str(), ImVec2(spin_pos.x, spin_pos.y + px(35)),
                       ImVec2(spin_pos.x + row_width_, spin_pos.y + px(63)), "Restore the original flight")) {
          if (Item* edit = doc_->EditItem(vehicle.id, "Remove spin out")) edit->spin_out = -1;
          doc_->EndGesture();
        }
        ImGui::SetCursorScreenPos(ImVec2(spin_pos.x, spin_pos.y + px(68)));
      }
    }
    at = ImGui::GetCursorScreenPos();
  }
  const float row = px(28);
  const float button = px(24);
  const float here_w = std::ceil(TextWidth(fonts_.body, "Here") + px(18));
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

void DirectorUi::RemovePickedCue() {
  if (cue_item_ == 0 || cue_index_ < 0) return;
  const Item* found = VehicleItemOf(*doc_, cue_item_);
  if (!found || cue_index_ >= static_cast<int>(found->cues.size())) {
    cue_item_ = 0;
    cue_index_ = -1;
    cue_focus_ = false;
    return;
  }
  const int frame = found->cues[static_cast<size_t>(cue_index_)].frame;
  if (Item* edit = doc_->EditItem(cue_item_, "Remove an explosion")) {
    edit->cues.erase(std::remove_if(edit->cues.begin(), edit->cues.end(),
                                    [&](const VehicleCue& one) { return one.frame == frame; }),
                     edit->cues.end());
    doc_->EndGesture();
  }
  cue_item_ = 0;
  cue_index_ = -1;
  cue_focus_ = false;
}

bool DirectorUi::CueMarkInput(const Item& item, float lane_x, float lane_w, float span, bool hovered, bool activated, bool active,
                              bool deactivated) {
  if (item.cues.empty() && cue_drag_item_ != item.id) return false;
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const int fps = std::max(1, doc_->film().fps);
  const auto x_of = [&](int frame) { return std::round(lane_x + lane_w * static_cast<float>(frame) / span); };
  const auto frame_of = [&](float x) { return static_cast<int>(std::round((x - lane_x) / lane_w * span)); };
  if (activated) {
    int under = -1;
    float nearest = px(8);
    for (size_t i = 0; i < item.cues.size(); ++i) {
      const float distance = std::fabs(mouse.x - x_of(item.cues[i].frame));
      if (distance > nearest) continue;
      nearest = distance;
      under = static_cast<int>(i);
    }
    if (under >= 0) {
      const VehicleCue& cue = item.cues[static_cast<size_t>(under)];
      StopPlayback();
      cue_item_ = item.id;
      cue_index_ = under;
      cue_focus_ = true;
      cue_drag_item_ = item.id;
      cue_drag_frame_ = cue.frame;
      cue_drag_grab_ = frame_of(mouse.x) - cue.frame;
      cue_dragged_ = false;
      gait_key_focus_ = false;
      drive_focus_ = false;
      walk_focus_ = false;
      clip_focus_ = false;
      actor_focus_ = false;
      key_focus_ = false;
      vehicle_focus_ = false;
      vehicle_ = item.id;
      page_ = Page::Vehicle;
      panels_.right = true;
    }
  }
  const bool owns_lane = cue_drag_item_ == item.id;
  if (cue_drag_item_ == item.id && active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, px(3))) {
    cue_dragged_ = true;
    const bool snap = !ImGui::GetIO().KeyAlt;
    const double reach = static_cast<double>(px(8)) * span / std::max(1.0f, lane_w);
    int wanted = frame_of(mouse.x) - cue_drag_grab_;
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
      for (size_t i = 0; i < edit->cues.size(); ++i) {
        if (edit->cues[i].frame == wanted) cue_index_ = static_cast<int>(i);
      }
    }
  }
  if (cue_drag_item_ == item.id && active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
  if (owns_lane && (deactivated || !active)) {
    if (deactivated && !cue_dragged_ && hovered) doc_->SetPlayhead(cue_drag_frame_);
    doc_->EndGesture();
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
  return owns_lane;
}

void DirectorUi::DrawCueMarks(ImDrawList* rows, const Item& item, float top, float row, float lane_x, float lane_w, float span,
                              bool hovered) {
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const float middle = std::round(top + row * 0.5f);
  for (size_t i = 0; i < item.cues.size(); ++i) {
    const float x = std::round(lane_x + lane_w * static_cast<float>(item.cues[i].frame) / span);
    const float reach = px(8);
    boxes_["cue:" + std::to_string(item.id) + ":" + std::to_string(i)] =
        Rect{x - reach, middle - reach, 2 * reach, 2 * reach};
    const bool lit = hovered && std::fabs(mouse.x - x) <= reach;
    const bool picked = cue_focus_ && cue_item_ == item.id && cue_index_ == static_cast<int>(i);
    // Match the explosion icon in the vehicle panel, centred on the event.
    const float size = lit || picked ? px(16) : px(14);
    DrawIcon(rows, Icon::Star, ImVec2(x, middle), size + 3 * Pixel(), picked ? color::kText : Hex(0x24160C));
    DrawIcon(rows, Icon::Star, ImVec2(x, middle), size, lit ? Hex(0xFFD08A) : kBurst);
    if (lit && !cue_drag_item_) Tooltip("Explosion at " + FormatTimecode(item.cues[i].frame, doc_->film().fps),
                                       "Click to seek, drag to retime");
  }
}

}  // namespace bf6d::ui
