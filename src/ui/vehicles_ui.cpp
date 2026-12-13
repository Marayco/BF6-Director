// The film's vehicles in the editor (plugin/vehicles.h). The Vehicles' + in the outliner opens a
// small picker beside it with a tab for each kind of vehicle: the tab's models, the chosen one's
// versions as chips, and Place. The vehicle placed is in the film at once, made by the game, and
// goes where the pointer is on the ground until a click, as a new actor does. In the picture each
// vehicle has a ring and a tick the way it faces; a drag moves it along the ground, or turns it
// while R turns things, and R turns the one taken last with the mouse. A vehicle with drives
// (drive_tool.cpp) is drawn where its track has it at the playhead, its mark dim where it sets off;
// a drag moves the mark and its drives together, or with Alt held the mark alone.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "core/cast.h"
#include "core/drive_plan.h"
#include "core/portrait.h"
#include "core/vehicle_engine.h"
#include "core/vehicle_kinds.h"
#include "imgui_internal.h"
#include "ui/director_ui.h"
#include "ui/ui_parts.h"

namespace bf6d::ui {
namespace {

constexpr float kTickMetres = 1.6f;       // its front's tick reaches this far out the way it faces
constexpr float kReachMetres = 2.4f;      // a press this near its upright middle takes it
constexpr float kGroundMargin = 0.3f;     // or one on its ground, this far around it
constexpr float kUprightMetres = 2.6f;    // how high that middle reaches
constexpr float kFrameMetres = 14.0f;     // a double click in the outliner brings the camera this far
constexpr float kFarthest = 400.0f;
constexpr double kKindsReadSeconds = 2.0;
constexpr int kRowsShown = 7;             // the picker's rows of models before they scroll
constexpr int kRowsLeast = 4;
constexpr char kPlaceVehicleGesture[] = "place-vehicle";
constexpr char kTurnVehicleGesture[] = "turn-vehicle";   // R: turned with the mouse
constexpr char kDragVehicleGesture[] = "drag-vehicle";   // moved or turned by a drag in the picture
constexpr float kPi = 3.14159265f;

std::string Metres(float metres) {
  if (metres < 0) return {};
  return metres < 10.0f ? Format("%.1f m", metres) : Format("%.0f m", metres);
}

float Degrees(float degrees) {
  degrees = std::fmod(degrees, 360.0f);
  return degrees < 0 ? degrees + 360.0f : degrees;
}

// "M1 Abrams (Team), in place" / ", being made" / ", not made".
std::string StateText(const Item& item, const FilmVehicleNow& now) {
  std::string text = VehicleLabel(item.kit);
  if (item.hidden) return text + ", hidden";
  if (now.waiting) return text + (now.made ? ", waiting at its last place" : ", waiting for room");
  if (now.stuck) return text + ", in the level's way";
  if (!now.looked) return text;
  if (now.made) return text + (now.placed ? ", in place" : ", moving into place");
  if (now.failed) return text + ", not made";
  return text + ", being made";
}

float Radians(float degrees) { return degrees * kPi / 180.0f; }

// Whether a vehicle faces otherwise than `degrees`.
bool TurnedFrom(const Item& item, float degrees) { return std::fabs(std::remainder(item.heading - degrees, 360.0f)) > 0.001f; }

// The film's shown vehicle, other than `item`, whose ground `item` would meet at `position` turned
// `degrees` (core/vehicle_kinds VehiclesOverlap); null for none.
const Item* InTheWay(const Shot& shot, const Item& item, const float position[3], float degrees) {
  const VehicleSize size = VehicleSizeOf(item.kit);
  for (const Item& other : shot.items) {
    if (other.kind != ItemKind::Vehicle || other.hidden || other.id == item.id) continue;
    if (VehiclesOverlap(position, Radians(degrees), size, other.position, Radians(other.heading), VehicleSizeOf(other.kit))) {
      return &other;
    }
  }
  return nullptr;
}

// Whether two lists of drives set off at the same frames through the same points.
bool SamePaths(const std::vector<Drive>& a, const std::vector<Drive>& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i].start != b[i].start || a[i].points != b[i].points) return false;
  }
  return true;
}

// A strip of mark tape, as the outliner's other rows have.
void TapeStrip(ImDrawList* list, ImVec2 min, ImVec2 max, ImU32 tape, float rounding) {
  FillV(list, min, max, Shade(tape, 1.12f), Shade(tape, 0.82f), rounding);
}

// Fallback vehicle silhouette inside the picker's preview card when no studio thumbnail is packed for a model.
void VehicleSilhouette(ImDrawList* list, ImVec2 min, ImVec2 max, VehicleGroup group, ImU32 colour) {
  const float w = max.x - min.x, h = max.y - min.y;
  const float cx = min.x + w * 0.5f, cy = min.y + h * 0.50f;
  list->PushClipRect(min, max, true);
  if (group == VehicleGroup::Helicopters) {
    list->AddLine(ImVec2(cx - w * 0.34f, cy - h * 0.22f), ImVec2(cx + w * 0.34f, cy - h * 0.22f), colour, 3.0f);
    list->AddLine(ImVec2(cx, cy - h * 0.22f), ImVec2(cx, cy - h * 0.08f), colour, 3.0f);
    list->AddRectFilled(ImVec2(cx - w * 0.16f, cy - h * 0.08f), ImVec2(cx + w * 0.18f, cy + h * 0.14f), colour, h * 0.10f);
    list->AddLine(ImVec2(cx - w * 0.15f, cy), ImVec2(cx - w * 0.36f, cy - h * 0.04f), colour, 5.0f);
    list->AddCircle(ImVec2(cx - w * 0.36f, cy - h * 0.06f), h * 0.08f, colour, 16, 2.0f);
    list->AddLine(ImVec2(cx - w * 0.12f, cy + h * 0.20f), ImVec2(cx + w * 0.16f, cy + h * 0.20f), colour, 2.5f);
  } else if (group == VehicleGroup::Jets) {
    const ImVec2 body[4] = {ImVec2(cx + w * 0.34f, cy), ImVec2(cx - w * 0.28f, cy - h * 0.10f),
                            ImVec2(cx - w * 0.34f, cy), ImVec2(cx - w * 0.28f, cy + h * 0.10f)};
    list->AddConvexPolyFilled(body, 4, colour);
    const ImVec2 wing[3] = {ImVec2(cx + w * 0.06f, cy), ImVec2(cx - w * 0.14f, cy - h * 0.28f),
                            ImVec2(cx - w * 0.20f, cy)};
    list->AddConvexPolyFilled(wing, 3, colour);
    const ImVec2 wing2[3] = {ImVec2(cx + w * 0.06f, cy), ImVec2(cx - w * 0.14f, cy + h * 0.28f),
                             ImVec2(cx - w * 0.20f, cy)};
    list->AddConvexPolyFilled(wing2, 3, colour);
  } else if (group == VehicleGroup::Tanks) {
    list->AddRectFilled(ImVec2(cx - w * 0.28f, cy + h * 0.02f), ImVec2(cx + w * 0.26f, cy + h * 0.20f), colour, h * 0.09f);
    list->AddRectFilled(ImVec2(cx - w * 0.16f, cy - h * 0.12f), ImVec2(cx + w * 0.12f, cy + h * 0.04f), colour, h * 0.05f);
    list->AddLine(ImVec2(cx + w * 0.10f, cy - h * 0.05f), ImVec2(cx + w * 0.34f, cy - h * 0.08f), colour, 4.0f);
  } else {
    list->AddRectFilled(ImVec2(cx - w * 0.26f, cy - h * 0.04f), ImVec2(cx + w * 0.26f, cy + h * 0.14f), colour, h * 0.06f);
    list->AddRectFilled(ImVec2(cx - w * 0.14f, cy - h * 0.18f), ImVec2(cx + w * 0.12f, cy - h * 0.02f), colour, h * 0.05f);
    list->AddCircleFilled(ImVec2(cx - w * 0.16f, cy + h * 0.15f), h * 0.09f, colour, 20);
    list->AddCircleFilled(ImVec2(cx + w * 0.16f, cy + h * 0.15f), h * 0.09f, colour, 20);
  }
  list->PopClipRect();
}

}  // namespace

int DirectorUi::ShownVehicle() const {
  int shown = 0;
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Vehicle) continue;
    if (shown == 0 || item.id == vehicle_) shown = item.id;
    if (item.id == vehicle_) break;
  }
  return shown;
}

// --- the picker --------------------------------------------------------------------------------

void DirectorUi::OpenVehiclePicker() {
  if (!host_->CanVehicle()) {
    Notify("Vehicles cannot be made here.", 2);
    return;
  }
  CameraView view;
  if (!host_->View(&view)) {
    Notify("Turn the free camera on first (F8): a vehicle is placed in the picture.", 2);
    return;
  }
  std::vector<VehicleKind> kinds = host_->VehicleKinds();
  vehicle_kinds_at_ = ImGui::GetTime();
  if (kinds.empty()) {
    Notify("The game's vehicles cannot be read yet. Try again in a moment.", 2);
    return;
  }
  vehicle_kinds_ = std::move(kinds);
  if (catalog_open_) CloseCatalog();
  if (placing_) EndPlacing(false);
  if (placing_vehicle_) EndPlacingVehicle(false);
  if (picking_light_) EndPickingLight();
  if (vehicle_following_) EndVehicleFollowing(true);
  palette_open_ = false;
  menu_open_ = -1;
  // The tab shown last, unless it has nothing: then the first that has something.
  if (ModelsOf(vehicle_kinds_, static_cast<VehicleGroup>(vehicle_tab_)).empty()) {
    for (int tab = 0; tab < kVehicleGroups; ++tab) {
      if (!ModelsOf(vehicle_kinds_, static_cast<VehicleGroup>(tab)).empty()) {
        vehicle_tab_ = tab;
        vehicle_model_ = 0;
        vehicle_version_ = 0;
        break;
      }
    }
  }
  vehicle_picker_open_ = true;
  vehicle_picker_age_ = 0;
  vehicle_scroll_to_ = true;
}

void DirectorUi::CloseVehiclePicker() {
  if (!vehicle_picker_open_) return;
  vehicle_picker_open_ = false;
  vehicle_picker_rect_ = Rect{};
  vehicle_models_rect_ = Rect{};
  vehicle_models_scroll_ = 0;
}

Rect DirectorUi::vehicle_row(int item_id) const {
  const auto found = vehicle_rows_.find(item_id);
  return found == vehicle_rows_.end() ? Rect{} : found->second;
}

void DirectorUi::ChooseVehicle(int tab, int model, int version) {
  vehicle_tab_ = std::max(0, std::min(kVehicleGroups - 1, tab));
  vehicle_model_ = std::max(0, model);
  vehicle_version_ = std::max(0, version);
  vehicle_scroll_to_ = true;
}

void DirectorUi::DrawVehiclePicker() {
  if (!vehicle_picker_open_) return;
  // A film that plays has the camera: the picker gives way, as the catalog does.
  if (doc_->playing()) {
    CloseVehiclePicker();
    return;
  }
  const double now = ImGui::GetTime();
  if (now - vehicle_kinds_at_ > kKindsReadSeconds) {
    std::vector<VehicleKind> kinds = host_->VehicleKinds();
    if (!kinds.empty()) vehicle_kinds_ = std::move(kinds);
    vehicle_kinds_at_ = now;
  }
  if (vehicle_kinds_.empty()) {
    CloseVehiclePicker();
    return;
  }
  const bool first = vehicle_picker_age_ == 0;
  vehicle_picker_age_ += std::max(in_->dt, 1e-4f);

  vehicle_tab_ = std::max(0, std::min(kVehicleGroups - 1, vehicle_tab_));
  std::vector<VehicleModel> models = ModelsOf(vehicle_kinds_, static_cast<VehicleGroup>(vehicle_tab_));
  const int count = static_cast<int>(models.size());
  vehicle_model_ = count == 0 ? 0 : std::max(0, std::min(count - 1, vehicle_model_));
  const VehicleModel* model = count == 0 ? nullptr : &models[static_cast<size_t>(vehicle_model_)];
  const int versions = model ? static_cast<int>(model->versions.size()) : 0;
  vehicle_version_ = versions == 0 ? 0 : std::max(0, std::min(versions - 1, vehicle_version_));
  const VehicleKind* chosen = model && versions > 0 ? &model->versions[static_cast<size_t>(vehicle_version_)] : nullptr;

  // Its keys, while nothing is being typed: Left and Right the tabs, Up and Down the models, Enter
  // places, Esc goes back.
  bool place = false;
  if (!ImGui::GetIO().WantTextInput) {
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      CloseVehiclePicker();
      return;
    }
    if (chosen && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) place = true;
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true) && vehicle_tab_ + 1 < kVehicleGroups) ChooseVehicle(vehicle_tab_ + 1, 0, 0);
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true) && vehicle_tab_ > 0) ChooseVehicle(vehicle_tab_ - 1, 0, 0);
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true) && vehicle_model_ + 1 < count) ChooseVehicle(vehicle_tab_, vehicle_model_ + 1, 0);
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true) && vehicle_model_ > 0) ChooseVehicle(vehicle_tab_, vehicle_model_ - 1, 0);
  }

  // How big it is: as tall as the most rows of models a tab has (up to kRowsShown, then they scroll)
  // and the most lines of versions a model has, so that it keeps its size from tab to tab.
  const float width = px(300);
  const float inner = width - px(28);
  const float tab_h = px(28);
  const float row_h = px(28);
  const float chip_h = fonts_.caption->FontSize + px(10);
  const float chip_gap = px(6);
  const auto chip_width = [&](const std::string& text) { return std::round(TextWidth(fonts_.caption, text) + px(18)); };
  const auto chip_lines = [&](const VehicleModel& m) {
    int lines = 1;
    float x = 0;
    for (const VehicleKind& kind : m.versions) {
      const float w = std::min(inner, chip_width(kind.version));
      if (x > 0 && x + w > inner) {
        ++lines;
        x = 0;
      }
      x += w + chip_gap;
    }
    return lines;
  };
  int most_models = 0;
  int most_lines = 1;
  for (int tab = 0; tab < kVehicleGroups; ++tab) {
    const std::vector<VehicleModel> of = ModelsOf(vehicle_kinds_, static_cast<VehicleGroup>(tab));
    most_models = std::max(most_models, static_cast<int>(of.size()));
    for (const VehicleModel& m : of) most_lines = std::max(most_lines, chip_lines(m));
  }
  const int rows_shown = std::max(kRowsLeast, std::min(kRowsShown, most_models));
  const float rows_h = static_cast<float>(rows_shown) * row_h;
  const float preview_h = std::round(inner * static_cast<float>(kVehiclePreviewHeight) / static_cast<float>(kVehiclePreviewWidth));
  const float chips_h = static_cast<float>(most_lines) * (chip_h + chip_gap) - chip_gap;
  const float caption_h = fonts_.caption->FontSize + px(6);
  const float buttons_h = px(32);
  const float content_h = tab_h + px(10) + rows_h + px(10) + preview_h + px(10) + caption_h + chips_h + px(14) + buttons_h;
  const float height = px(46) + px(10) + content_h + px(14);
  const float top = layout_.picture.y + px(10);
  const ImVec2 anchor((layout_.left.w > 0 ? layout_.left.right() : 0.0f) + px(10) + width, top);

  bool open = true;
  Rect content;
  if (BeginPopOut("##vehicles", "Place a vehicle", ImVec2(width, height), ImVec2(width, height), &open, first, &content,
                  &anchor, nullptr)) {
    ImDrawList* list = ImGui::GetWindowDrawList();
    vehicle_picker_rect_ = Rect{ImGui::GetWindowPos().x, ImGui::GetWindowPos().y, ImGui::GetWindowSize().x, ImGui::GetWindowSize().y};

    // --- the tabs: a word each, the one shown raised; a tab with nothing in this game is dim ---
    {
      float words[kVehicleGroups] = {};
      for (int i = 0; i < kVehicleGroups; ++i) words[i] = TextWidth(fonts_.caption, VehicleGroupTab(static_cast<VehicleGroup>(i)));
      const std::vector<float> cells = TabCells(words, kVehicleGroups, inner, px(14), px(4));
      const ImVec2 at(content.x, content.y);
      Recessed(list, at, ImVec2(at.x + inner, at.y + tab_h), px(6), color::kInset);
      float x = at.x;
      for (int i = 0; i < kVehicleGroups; ++i) {
        const float cell = cells[static_cast<size_t>(i)];
        const VehicleGroup group = static_cast<VehicleGroup>(i);
        const bool empty = ModelsOf(vehicle_kinds_, group).empty();
        ImGui::SetCursorScreenPos(ImVec2(x, at.y));
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##vehicle-tab", ImVec2(std::max(1.0f, cell), tab_h)) && i != vehicle_tab_) {
          ChooseVehicle(i, 0, 0);
        }
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) Tooltip(std::string(VehicleGroupTitle(group)) + (empty ? ": none in this game's catalog" : ""), {});
        ImGui::PopID();
        const bool shown = i == vehicle_tab_;
        if (shown) {
          const ImVec2 face_min(std::round(x + px(2)), at.y + px(2));
          const ImVec2 face_max(std::round(x + cell - px(2)), at.y + tab_h - px(2));
          SoftShadow(list, face_min, face_max, px(4), px(3), 130);
          Raised(list, face_min, face_max, px(4), Hex(0x505050), Hex(0x3E3E3E));
        }
        const ImU32 colour = shown ? color::Accent() : empty ? color::kTextFaint : hovered ? color::kText : color::kTextDim;
        const float room = std::max(0.0f, cell - px(4));
        const float word = std::min(words[i], room);
        DrawTextFit(list, fonts_.caption,
                    ImVec2(std::round(x + (cell - word) * 0.5f), at.y + std::round((tab_h - fonts_.caption->FontSize) * 0.5f)),
                    room, colour, VehicleGroupTab(group));
        x += cell;
      }
    }

    // --- the tab's models, a row each: a click chooses one, a double click places its plain version ---
    const float rows_y = content.y + tab_h + px(10);
    ImGui::SetCursorScreenPos(ImVec2(content.x, rows_y));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, px(6));
    ImGui::BeginChild("##vehicle-models", ImVec2(inner, rows_h), false,
                      ImGuiWindowFlags_NoBackground |
                          (count > rows_shown ? 0 : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse));
    ImGui::PopStyleVar();
    vehicle_models_rect_ = Rect{ImGui::GetWindowPos().x, ImGui::GetWindowPos().y, ImGui::GetWindowSize().x, ImGui::GetWindowSize().y};
    {
      ImDrawList* rows = ImGui::GetWindowDrawList();
      const float row_w = inner - (count > rows_shown ? px(10) : 0.0f);
      int twice = -1;
      for (int i = 0; i < count; ++i) {
        const VehicleModel& m = models[static_cast<size_t>(i)];
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##vehicle-model", ImVec2(row_w, row_h)) && i != vehicle_model_) ChooseVehicle(vehicle_tab_, i, 0);
        const bool hovered = ImGui::IsItemHovered();
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) twice = i;
        ImGui::PopID();
        const bool current = i == vehicle_model_;
        RowPlate(rows, ImVec2(at.x, at.y + px(1)), ImVec2(at.x + row_w, at.y + row_h - px(1)), current, hovered);
        const Icon model_icon = m.versions.empty() ? Icon::Vehicle : VehicleIcon(m.versions.front().path);
        DrawIcon(rows, model_icon, ImVec2(at.x + px(15), at.y + row_h * 0.5f), px(15),
                 current ? color::Accent() : color::kTextDim);
        const std::string aside = m.versions.size() == 1 ? std::string() : std::to_string(m.versions.size()) + " versions";
        const float aside_w = aside.empty() ? 0.0f : TextWidth(fonts_.caption, aside) + px(10);
        DrawTextFit(rows, fonts_.body, ImVec2(at.x + px(30), at.y + std::round((row_h - fonts_.body->FontSize) * 0.5f)),
                    row_w - px(36) - aside_w, current ? color::kText : Hex(0xD0D0D0), m.title);
        if (!aside.empty()) {
          rows->AddText(fonts_.caption, fonts_.caption->FontSize,
                        ImVec2(at.x + row_w - px(8) - TextWidth(fonts_.caption, aside),
                               at.y + std::round((row_h - fonts_.caption->FontSize) * 0.5f)),
                        color::kTextFaint, aside.c_str());
        }
      }
      if (count == 0) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const std::string none =
            std::string("No ") + VehicleGroupTitle(static_cast<VehicleGroup>(vehicle_tab_)) + " in the game's catalog here.";
        Note(fonts_.caption, at.x + px(4), at.y + px(6), inner - px(8), none.c_str());
      }
      // The one chosen comes into view when it was just chosen (by a key, a tab, a command, or the
      // picker opening), and only then: done at every frame, it held the list there against the wheel
      // and the scrollbar, and the rows past the seventh could not be reached but by the keys.
      if (vehicle_scroll_to_ && count > rows_shown) {
        const float row_top = static_cast<float>(vehicle_model_) * row_h;
        if (row_top < ImGui::GetScrollY()) {
          ImGui::SetScrollY(row_top);
        } else if (row_top + row_h > ImGui::GetScrollY() + rows_h) {
          ImGui::SetScrollY(row_top + row_h - rows_h);
        }
      }
      vehicle_scroll_to_ = false;
      if (twice >= 0) {
        ChooseVehicle(vehicle_tab_, twice, 0);
        place = true;
        model = &models[static_cast<size_t>(twice)];
        chosen = model->versions.empty() ? nullptr : &model->versions.front();
      }
      vehicle_models_scroll_ = ImGui::GetScrollY();
    }
    ImGui::EndChild();

    // --- studio preview of the chosen vehicle (pre-made sheet, matching "Select your actor") ---
    const float preview_y = rows_y + rows_h + px(10);
    {
      const ImVec2 pmin(content.x, preview_y);
      const ImVec2 pmax(content.x + inner, preview_y + preview_h);
      Recessed(list, pmin, pmax, px(6), Hex(0x141414));
      const ImVec2 face_min(pmin.x + Pixel(), pmin.y + Pixel());
      const ImVec2 face_max(pmax.x - Pixel(), pmax.y - Pixel());
      float uv0[2], uv1[2];
      if (chosen && in_->vehicle_previews && VehiclePreviewCell(chosen->preview, uv0, uv1)) {
        list->AddImageRounded(in_->vehicle_previews, face_min, face_max, ImVec2(uv0[0], uv0[1]), ImVec2(uv1[0], uv1[1]),
                              IM_COL32_WHITE, px(5));
      } else if (model) {
        VehicleSilhouette(list, face_min, face_max, model->group, Hex(0x323232));
      }
      if (chosen && model) {
        const float scrim_h = fonts_.caption->FontSize + px(12);
        list->AddRectFilledMultiColor(ImVec2(face_min.x, face_max.y - scrim_h), face_max, Hex(0x0B0B0B, 0),
                                      Hex(0x0B0B0B, 0), Hex(0x0B0B0B, 210), Hex(0x0B0B0B, 210));
        const VehicleSize sz = VehicleSizeOf(chosen->path);
        char dims_buf[32];
        std::snprintf(dims_buf, sizeof(dims_buf), "%.1f x %.1f m", sz.length, sz.width);
        const std::string dims = dims_buf;
        const float dims_w = TextWidth(fonts_.caption, dims);
        const float label_y = face_max.y - fonts_.caption->FontSize - px(5);
        DrawTextFit(list, fonts_.caption, ImVec2(face_min.x + px(8), label_y),
                    std::max(1.0f, inner - dims_w - px(22)), color::kText, model->title);
        list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(face_max.x - px(8) - dims_w, label_y),
                      color::kTextDim, dims.c_str());
      }
      list->AddRect(pmin, pmax, Hex(0x383838), px(6), 0, Pixel());
    }

    // --- the chosen model's versions, as chips ---
    float y = preview_y + preview_h + px(10);
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(content.x, y), color::kTextFaint, "Version");
    y += caption_h;
    if (model) {
      float x = content.x;
      for (int i = 0; i < static_cast<int>(model->versions.size()); ++i) {
        const VehicleKind& kind = model->versions[static_cast<size_t>(i)];
        const float w = std::min(inner, chip_width(kind.version));
        if (x > content.x && x + w > content.x + inner) {
          x = content.x;
          y += chip_h + chip_gap;
        }
        const ImVec2 min(x, y), max(x + w, y + chip_h);
        ImGui::SetCursorScreenPos(min);
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##vehicle-version", ImVec2(w, chip_h))) {
          vehicle_version_ = i;
          chosen = &kind;
        }
        const bool hovered = ImGui::IsItemHovered();
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
          vehicle_version_ = i;
          chosen = &kind;
          place = true;
        }
        if (hovered) Tooltip(VehicleLabel(kind.path) + ": double-click to place it", {});
        ImGui::PopID();
        const bool on = i == vehicle_version_;
        Recessed(list, min, max, chip_h * 0.5f, on ? Hex(0x2A2A2A) : hovered ? Hex(0x262626) : Hex(0x1C1C1C));
        if (on) list->AddRect(min, max, color::Accent(), chip_h * 0.5f, 0, std::max(1.0f, px(1.5f)));
        DrawTextFit(list, fonts_.caption, ImVec2(min.x + px(9), min.y + std::round((chip_h - fonts_.caption->FontSize) * 0.5f)),
                    w - px(18), on ? color::Accent() : hovered ? color::kText : color::kTextDim, kind.version);
        x += w + chip_gap;
      }
    }

    // --- Back and Place, at the foot ---
    const float button_y = content.bottom() - buttons_h + px(4);
    const float back = DialogButtonWidth("Back");
    if (DialogButton("Back", ImVec2(content.x, button_y), back, 0)) open = false;
    if (open && DialogButton("Place", ImVec2(content.x + back + px(8), button_y), inner - back - px(8), 1, chosen != nullptr)) {
      place = true;
    }
    if (place && chosen) {
      const VehicleKind kind = *chosen;   // the picker closes, and its lists with it
      EndPopOut();
      CloseVehiclePicker();
      PlaceVehicle(kind);
      return;
    }
  }
  EndPopOut();
  if (!open) CloseVehiclePicker();
}

// --- placing --------------------------------------------------------------------------------------

void DirectorUi::PlaceVehicle(const VehicleKind& kind) {
  CameraView view;
  if (monitor_.w <= 0 || monitor_.h <= 0 || !host_->View(&view)) {
    Notify("The free camera is off: there is no picture to place a vehicle in.", 2);
    return;
  }
  if (vehicle_following_) EndVehicleFollowing(true);   // before the step that adds this one begins
  if (placing_vehicle_) EndPlacingVehicle(false);
  if (drive_vehicle_ != 0) EndDriveTool(true);   // drive_tool.cpp: the drive drawn so far stays
  StopPlayback();
  std::vector<std::string> taken;
  for (const Item& item : doc_->shot().items) {
    if (item.kind == ItemKind::Vehicle) taken.push_back(item.name);
  }
  // Where it starts before the pointer moves it: on the ground a little under the middle of the
  // picture, else twelve metres ahead. Side on to the camera, its front to the right of the picture.
  const float aspect = monitor_.w / monitor_.h;
  float place[3];
  bool grounded = false;
  if (!PlaceAt(view, aspect, 0.5f, 0.62f, GuessedGround(view), place, &grounded)) {
    place[0] = view.position[0] - std::sin(view.yaw) * 12.0f;
    place[1] = GuessedGround(view);
    place[2] = view.position[2] - std::cos(view.yaw) * 12.0f;
    float floor = 0;
    if (FloorUnder(place, &floor)) place[1] = floor;
  }
  const std::string name = NewVehicleName(taken, kind.title);
  // Added and carried in one undo step, which the click that puts it down ends. The selection stays on
  // the camera it was on: the picture is seen through the selected camera.
  const int id = doc_->AddItem(ItemKind::Vehicle, name, kPlaceVehicleGesture, false);
  if (Item* item = doc_->EditItem(id, "Add vehicle", kPlaceVehicleGesture)) {
    item->kit = kind.path;
    item->detail = kind.version;
    for (int i = 0; i < 3; ++i) item->position[i] = place[i];
    item->heading = Degrees((view.yaw - kPi * 0.5f) * 180.0f / kPi);
  }
  placing_vehicle_ = id;
  vehicle_ = id;
  vehicle_focus_ = true;
  walk_focus_ = false;   // Delete is the vehicle's now
  drive_focus_ = false;
  page_ = Page::Vehicle;
  panels_.right = true;
  vehicles_open_ = true;
  Notify(name + " (" + kind.version + ") is being made. Point at the ground and click where it is to stand; Esc gives up.");
}

void DirectorUi::EndPlacingVehicle(bool keep) {
  if (!placing_vehicle_) return;
  if (vehicle_following_) EndVehicleFollowing(true);   // nothing turns while one is carried: no step of its own
  const int item_id = placing_vehicle_;
  placing_vehicle_ = 0;
  const auto in_film = [&] {
    return std::any_of(doc_->shot().items.begin(), doc_->shot().items.end(),
                       [&](const Item& item) { return item.id == item_id && item.kind == ItemKind::Vehicle; });
  };
  std::string why = "No new vehicle.";
  if (keep) {
    // Never put down inside another of the film's vehicles (the click refuses that; anything else that
    // ends the carrying there gives it up).
    for (const Item& item : doc_->shot().items) {
      if (item.id != item_id || item.kind != ItemKind::Vehicle) continue;
      if (const Item* other = InTheWay(doc_->shot(), item, item.position, item.heading)) {
        why = item.name + " would have stood inside " + other->name + ": not placed.";
        keep = false;
      }
    }
  }
  if (keep) {
    doc_->EndGesture();
    if (!in_film()) return;
    vehicle_ = item_id;
    vehicle_focus_ = true;   // R turns it, Delete removes it
    walk_focus_ = false;
    for (const Item& item : doc_->shot().items) {
      if (item.id == item_id) Notify(item.name + " is placed. Drag it in the picture to move it, R turns it.", 1);
    }
    return;
  }
  // Given up: the film is as it was before it, with nothing of it to undo or redo, and what there was
  // to redo before it is there again (unless another edit came in between, as below).
  doc_->AbandonGesture(kPlaceVehicleGesture);
  if (in_film()) {
    Shot* shot = doc_->EditShot("Remove vehicle");
    shot->items.erase(std::remove_if(shot->items.begin(), shot->items.end(),
                                     [&](const Item& item) { return item.id == item_id && item.kind == ItemKind::Vehicle; }),
                      shot->items.end());
  }
  Notify(why);
}

void DirectorUi::MoveVehicle(int item_id, const float position[3], const char* label, const char* gesture) {
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(position[i])) return;
  }
  Item* item = doc_->EditItem(item_id, label, gesture);
  if (!item) return;
  for (int i = 0; i < 3; ++i) item->position[i] = position[i];
}

void DirectorUi::TurnVehicle(int item_id, float degrees, const char* label, const char* gesture) {
  if (!std::isfinite(degrees)) return;
  Item* item = doc_->EditItem(item_id, label, gesture);
  if (!item) return;
  item->heading = Degrees(degrees);
}

void DirectorUi::RemoveVehicle(int item_id) {
  if (item_id == placing_vehicle_) {
    EndPlacingVehicle(false);
    return;
  }
  std::string name;
  for (const Item& item : doc_->shot().items) {
    if (item.id == item_id && item.kind == ItemKind::Vehicle) name = item.name;
  }
  if (name.empty()) return;
  if (vehicle_following_) EndVehicleFollowing(true);
  if (drive_vehicle_ == item_id) EndDriveTool(true);   // its drive being drawn goes with it
  Shot* shot = doc_->EditShot("Remove vehicle");
  shot->items.erase(std::remove_if(shot->items.begin(), shot->items.end(),
                                   [&](const Item& item) { return item.id == item_id && item.kind == ItemKind::Vehicle; }),
                    shot->items.end());
  vehicle_focus_ = false;
  Notify("Removed " + name + ": the game takes it away. Ctrl+Z brings it back.", 1);
}

void DirectorUi::ToggleVehicleTurning() {
  const int shown = ShownVehicle();
  const Item* item = nullptr;
  for (const Item& one : doc_->shot().items) {
    if (one.id == shown) item = &one;
  }
  if (!item) return;
  if (!settings_.turn_follows_mouse) {
    turning_ = !turning_;
    Notify(turning_ ? "Turning: drag " + item->name + " sideways to turn it. R moves it again."
                    : "Moving: drag " + item->name + " to move it.");
    return;
  }
  if (vehicle_following_) {
    EndVehicleFollowing(true);
    return;
  }
  // One carried by the pointer is put down first: Esc gives it up whole, and nothing of it would be left
  // turning. It is named, not the one shown: another vehicle's row can be clicked while it is carried.
  if (placing_vehicle_) {
    std::string carried = "the vehicle";
    for (const Item& one : doc_->shot().items) {
      if (one.id == placing_vehicle_ && one.kind == ItemKind::Vehicle) carried = one.name;
    }
    Notify("Click to put " + carried + " down first; then R turns it.");
    return;
  }
  vehicle_following_ = true;
  vehicle_follow_id_ = item->id;
  vehicle_drag_moved_ = false;
  vehicle_dragged_ = 0;
  vehicle_drag_degrees_ = item->heading;
  vehicle_drag_x_ = ImGui::GetIO().MousePos.x;
  vehicle_follow_last_x_ = vehicle_drag_x_;
}

void DirectorUi::EndVehicleFollowing(bool keep) {
  if (!vehicle_following_) return;
  vehicle_following_ = false;
  const int id = vehicle_follow_id_;
  vehicle_follow_id_ = 0;
  if (!vehicle_drag_moved_) return;   // not turned yet: there is no step of the turn's to end
  vehicle_drag_moved_ = false;
  const auto find = [&]() -> const Item* {
    for (const Item& item : doc_->shot().items) {
      if (item.id == id && item.kind == ItemKind::Vehicle) return &item;
    }
    return nullptr;
  };
  if (keep) {
    // Turned into another of the film's vehicles: given up, as Esc does.
    if (const Item* item = find()) {
      if (const Item* other = InTheWay(doc_->shot(), *item, item->position, item->heading)) {
        Notify(item->name + " would turn into " + other->name + ": the game wrecks vehicles made inside each other. Turned back.", 2);
        keep = false;
      }
    }
  }
  if (keep) {
    doc_->EndGesture();
    return;
  }
  // Given up: the turn's step is dropped, with nothing of it left to redo and what there was to redo
  // before it given back. An edit in between ends that step and the turn goes on in a new one (it is
  // written every frame), so a part of it can be left under that edit: the vehicle is turned back from
  // that too, in a step of its own.
  doc_->AbandonGesture(kTurnVehicleGesture);
  if (const Item* item = find(); item && TurnedFrom(*item, vehicle_drag_degrees_)) {
    TurnVehicle(id, vehicle_drag_degrees_, "Turn vehicle", kTurnVehicleGesture);
    doc_->EndGesture();
  }
}

// --- the outliner and the page ---------------------------------------------------------------------

// The film's vehicles in the outliner: a click shows one on the Vehicle page, a double click also
// brings the camera to it.
void DirectorUi::DrawVehicleList(ImDrawList* list, float width) {
  vehicle_rows_.clear();
  if (!host_->CanVehicle()) {
    bool any = false;
    for (const Item& item : doc_->shot().items) any = any || item.kind == ItemKind::Vehicle;
    if (!any) return;   // a host without vehicles lists those of a film made where there were some
  }
  ImGui::Dummy(ImVec2(width, px(8)));
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    EtchH(list, at.x + px(14), at.x + width - px(14), at.y);
  }
  int vehicles = 0;
  for (const Item& item : doc_->shot().items) vehicles += item.kind == ItemKind::Vehicle ? 1 : 0;
  const std::string count = vehicles == 0 ? "None" : vehicles == 1 ? "1 vehicle" : std::to_string(vehicles) + " vehicles";
  if (FoldHeader("Vehicles", &vehicles_open_, count, true,
                 vehicle_picker_open_ ? "Close the vehicle picker" : "Add a vehicle: a tank, a helicopter, a jet...")) {
    if (vehicle_picker_open_) {
      CloseVehiclePicker();
    } else {
      OpenVehiclePicker();
    }
  }
  if (!vehicles_open_) return;
  int remove = 0;
  int framed = 0;
  bool any = false;
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Vehicle) continue;
    any = true;
    const FilmVehicleNow now = host_->FilmVehicle(item.id);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = px(42);
    vehicle_rows_[item.id] = Rect{at.x, at.y, width, height};
    ImGui::PushID(item.id);
    if (ImGui::InvisibleButton("##vehicle", ImVec2(width, height))) {
      vehicle_ = item.id;
      vehicle_focus_ = true;
      walk_focus_ = false;   // Delete is the vehicle's now
      page_ = Page::Vehicle;
      panels_.right = true;
    }
    ImGui::SetItemAllowOverlap();
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) framed = item.id;
    const bool hovered = ImGui::IsMouseHoveringRect(at, ImVec2(at.x + width, at.y + height));
    const bool current = item.id == vehicle_ && page_ == Page::Vehicle;
    RowPlate(list, ImVec2(at.x + px(6), at.y + px(1)), ImVec2(at.x + width - px(6), at.y + height - px(1)), current, hovered);
    TapeStrip(list, ImVec2(at.x + px(14), at.y + px(10)), ImVec2(at.x + px(19), at.y + height - px(10)), Tape(item.tape),
              px(1.5f));
    // Lit while it stands in the level, faint while hidden or not made.
    const ImU32 icon = item.hidden || (now.looked && !now.made) ? color::kTextFaint : current ? color::Accent() : color::kTextDim;
    DrawIcon(list, VehicleIcon(item.kit), ImVec2(at.x + px(36), at.y + height * 0.5f), px(17), icon);
    const std::string distance = !hovered ? Metres(now.distance) : std::string();
    const float distance_width = distance.empty() ? 0.0f : TextWidth(fonts_.caption, distance) + px(8);
    const float text_x = at.x + px(54);
    const float room = width - (text_x - at.x) - (hovered ? px(40) : px(14)) - distance_width;
    const ImU32 name_colour = item.hidden || now.failed ? color::kTextFaint : current ? color::kText : Hex(0xD0D0D0);
    DrawTextFit(list, fonts_.body, ImVec2(text_x, at.y + px(5)), room, name_colour, item.name);
    std::string caption = item.detail.empty() ? std::string("Standard") : item.detail;
    if (item.hidden) {
      caption += ", hidden";
    } else if (now.failed) {
      caption += ", not made";
    } else if (now.looked && !now.made) {
      caption += ", being made";
    }
    DrawTextFit(list, fonts_.caption, ImVec2(text_x, at.y + px(6) + fonts_.body->FontSize + px(1)), room, color::kTextFaint,
                caption);
    if (!distance.empty()) {
      list->AddText(fonts_.caption, fonts_.caption->FontSize,
                    ImVec2(at.x + width - px(14) - TextWidth(fonts_.caption, distance),
                           at.y + std::round((height - fonts_.caption->FontSize) * 0.5f)),
                    color::kTextFaint, distance.c_str());
    }
    if (hovered) {
      if (IconButton("remove", Icon::Close, ImVec2(at.x + width - px(36), at.y + std::round((height - px(24)) * 0.5f)), px(24),
                     "Remove " + item.name + " from the film", {})) {
        remove = item.id;
      }
      if (!ImGui::IsItemHovered()) Tooltip(item.name + ": click to show it, double-click to bring the camera to it", {});
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + height));
    ImGui::Dummy(ImVec2(width, 0));
  }
  if (!any) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    Note(fonts_.caption, at.x + px(14), at.y + px(2), width - px(28),
         "No vehicles yet. Click + to place a tank, a helicopter, a jet or a car of the game's in the picture.");
    ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y));
  }
  // Last: both change what the rows were drawn from.
  if (framed != 0) {
    for (const Item& item : doc_->shot().items) {
      if (item.id != framed) continue;
      const float middle[3] = {item.position[0], item.position[1] + 1.2f, item.position[2]};
      const std::string name = item.name;
      if (!host_->FramePoint(middle, kFrameMetres)) Notify("The camera cannot be brought to " + name + " now.", 2);
      break;
    }
  }
  if (remove) RemoveVehicle(remove);
}

// The vehicle chosen in the outliner (the first, if none is): what it is, which version, where it
// stands and the way it faces, whether it is in the picture, and Remove.
void DirectorUi::DrawVehiclePage() {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const int shown_id = ShownVehicle();
  const Item* chosen = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.id == shown_id) chosen = &item;
  }
  if (!chosen) {
    Note(fonts_.body, at.x, at.y, row_width_,
         host_->CanVehicle()
             ? "No vehicles yet. Add one and place it in the picture: the game makes it and the film keeps it where "
               "it is put, turned the way it is turned."
             : "Vehicles cannot be made here.");
    if (host_->CanVehicle()) {
      const ImVec2 button_at = ImGui::GetCursorScreenPos();
      if (TextButton("##add-vehicle", vehicle_picker_open_ ? "Close the picker" : "Add a vehicle",
                     ImVec2(button_at.x, button_at.y + px(8)), ImVec2(button_at.x + row_width_, button_at.y + px(38)),
                     "Tanks, helicopters, jets, cars and guns of the game's")) {
        if (vehicle_picker_open_) {
          CloseVehiclePicker();
        } else {
          OpenVehiclePicker();
        }
      }
      ImGui::SetCursorScreenPos(ImVec2(button_at.x, button_at.y + px(46)));
      ImGui::Dummy(ImVec2(row_width_, 0));
    }
    return;
  }
  // Copies: the edits below change the document the item lies in.
  const Item item = *chosen;
  const FilmVehicleNow now = host_->FilmVehicle(item.id);

  list->AddText(fonts_.title, fonts_.title->FontSize, ImVec2(at.x, at.y + px(2)), color::kText, item.name.c_str());
  std::string caption = StateText(item, now);
  if (now.distance >= 0) caption += ", " + Metres(now.distance) + " away";
  DrawTextFit(list, fonts_.caption, ImVec2(at.x, at.y + px(30)), row_width_, color::kTextFaint, caption);
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(52)));
  ImGui::Dummy(ImVec2(row_width_, 0));

  bool visible = !item.hidden;
  if (ToggleField("Visible", &visible)) {
    if (Item* edit = doc_->EditItem(item.id, visible ? "Show vehicle" : "Hide vehicle")) edit->hidden = !visible;
  }
  if (TurnsRotors(item.kit)) {
    bool engine = item.engine;
    if (ToggleField("Engine", &engine)) {
      if (Item* edit = doc_->EditItem(item.id, engine ? "Start engine" : "Stop engine")) edit->engine = engine;
    }
  }

  // Its version: the other versions of its model, as chips; another one is made in its place.
  if (vehicle_kinds_.empty() || ImGui::GetTime() - vehicle_kinds_at_ > kKindsReadSeconds) {
    std::vector<VehicleKind> kinds = host_->VehicleKinds();
    if (!kinds.empty()) vehicle_kinds_ = std::move(kinds);
    vehicle_kinds_at_ = ImGui::GetTime();
  }
  VehicleKind own;
  if (ParseVehicleKind(item.kit, &own)) {
    const std::vector<VehicleModel> models = ModelsOf(vehicle_kinds_, own.group);
    const VehicleModel* model = nullptr;
    for (const VehicleModel& m : models) {
      if (m.model == own.model) model = &m;
    }
    if (model && model->versions.size() > 1) {
      Section("Version", false);
      const ImVec2 chips_at = ImGui::GetCursorScreenPos();
      const float chip_h = fonts_.caption->FontSize + px(10);
      const float gap = px(6);
      float x = chips_at.x, y = chips_at.y + px(2);
      std::string swap;
      for (size_t i = 0; i < model->versions.size(); ++i) {
        const VehicleKind& kind = model->versions[i];
        const float w = std::min(row_width_, std::round(TextWidth(fonts_.caption, kind.version) + px(18)));
        if (x > chips_at.x && x + w > chips_at.x + row_width_) {
          x = chips_at.x;
          y += chip_h + gap;
        }
        const ImVec2 min(x, y), max(x + w, y + chip_h);
        ImGui::SetCursorScreenPos(min);
        ImGui::PushID(static_cast<int>(i));
        const bool on = kind.path == item.kit;
        if (ImGui::InvisibleButton("##own-version", ImVec2(w, chip_h)) && !on) swap = kind.path;
        const bool hovered = ImGui::IsItemHovered();
        if (hovered && !on) Tooltip("Make it the " + kind.version + " version: the game makes that one in its place", {});
        ImGui::PopID();
        Recessed(list, min, max, chip_h * 0.5f, on ? Hex(0x2A2A2A) : hovered ? Hex(0x262626) : Hex(0x1C1C1C));
        if (on) list->AddRect(min, max, color::Accent(), chip_h * 0.5f, 0, std::max(1.0f, px(1.5f)));
        DrawTextFit(list, fonts_.caption, ImVec2(min.x + px(9), min.y + std::round((chip_h - fonts_.caption->FontSize) * 0.5f)),
                    w - px(18), on ? color::Accent() : hovered ? color::kText : color::kTextDim, kind.version);
        x += w + gap;
      }
      ImGui::SetCursorScreenPos(ImVec2(chips_at.x, y + chip_h + px(6)));
      ImGui::Dummy(ImVec2(row_width_, 0));
      if (!swap.empty()) {
        VehicleKind to;
        if (Item* edit = doc_->EditItem(item.id, "Change vehicle version")) {
          edit->kit = swap;
          if (ParseVehicleKind(swap, &to)) edit->detail = to.version;
        }
      }
    }
  }

  // Where it stands: X, Y and Z, each a field dragged sideways or double-clicked to type; the way it
  // faces the same way.
  Section("Place", false);
  {
    const ImVec2 note_at = ImGui::GetCursorScreenPos();
    Note(fonts_.caption, note_at.x, note_at.y, row_width_,
         item.drives.empty() ? "Drag it in the picture to move it; R turns it with the mouse. It stays where it is put."
                             : "Where it sets off. Drag it in the picture to move it with its drives, Alt held to move this "
                               "alone; R turns it with the mouse.");
    ImGui::Dummy(ImVec2(row_width_, px(6)));
  }
  float position[3] = {item.position[0], item.position[1], item.position[2]};
  float degrees = Degrees(item.heading);
  {
    const ImVec2 fields_at = ImGui::GetCursorScreenPos();
    const float gap = px(6);
    const float width = std::floor((row_width_ - gap * 2) / 3);
    const char* axes[3] = {"X %.2f", "Y %.2f", "Z %.2f"};
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, px(5));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(8), std::round((px(28) - fonts_.body->FontSize) * 0.5f)));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, color::kInset);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, color::kInsetHover);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, color::kInsetHover);
    ImGui::PushFont(fonts_.body);
    bool changed = false, done = false, height_changed = false;
    for (int i = 0; i < 3; ++i) {
      ImGui::SetCursorScreenPos(ImVec2(fields_at.x + (width + gap) * static_cast<float>(i), fields_at.y));
      ImGui::SetNextItemWidth(width);
      ImGui::PushID(i);
      const bool one = ImGui::DragFloat("##vehicle-axis", &position[i], 0.05f, 0.0f, 0.0f, axes[i]);
      changed = one || changed;
      height_changed = (one && i == 1) || height_changed;
      done = ImGui::IsItemDeactivatedAfterEdit() || done;
      if (ImGui::IsItemHovered() && !ImGui::IsItemActive()) {
        Tooltip(i == 1 ? "The ground it stands on. Drag sideways for another, or double-click to type"
                       : "Drag sideways, or double-click to type",
                {});
      }
      ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(ImVec2(fields_at.x, fields_at.y + px(34)));
    ImGui::SetNextItemWidth(row_width_);
    const bool turned = ImGui::DragFloat("##vehicle-heading", &degrees, 0.5f, 0.0f, 0.0f, "Heading %.0f\xC2\xB0");
    const bool turn_done = ImGui::IsItemDeactivatedAfterEdit();
    if (ImGui::IsItemHovered() && !ImGui::IsItemActive()) Tooltip("Drag sideways to turn it, or double-click to type", {});
    ImGui::PopFont();
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(2);
    char gesture[32];
    std::snprintf(gesture, sizeof(gesture), "vehicle-%d", item.id);
    // Moved along the ground it stands on the ground under where it goes; a height given by hand is
    // kept while it is dragged, and becomes the ground under it when let go of.
    float floor = 0;
    if (changed && !height_changed && FloorUnder(position, &floor)) position[1] = floor;
    if (changed) MoveVehicle(item.id, position, "Move vehicle", gesture);
    if (done) {
      if (FloorUnder(position, &floor) && std::fabs(floor - position[1]) > 0.001f) {
        position[1] = floor;
        MoveVehicle(item.id, position, "Move vehicle", gesture);
      }
      doc_->EndGesture();
    }
    if (turned) TurnVehicle(item.id, degrees, "Turn vehicle", gesture);
    if (turn_done) doc_->EndGesture();
    ImGui::SetCursorScreenPos(ImVec2(fields_at.x, fields_at.y + px(68)));
    ImGui::Dummy(ImVec2(row_width_, 0));
  }

  // Where it goes (drive_tool.cpp): its drives or flights, drawn in the picture; a gun has none.
  DrawDriveSection(item.id);
  // What happens to it on the timeline: Explode (vehicle_cue_ui.cpp).
  DrawCueSection(item.id);

  // How the game keeps it, when there is something to say.
  std::string note;
  if (const Item* other = InTheWay(doc_->shot(), item, item.position, item.heading)) {
    note = "Here it would stand inside " + other->name + ", and the game wrecks vehicles made inside each other: " +
           (now.made ? "it waits at its last clear place." : "it is made once this place is clear.") +
           " Move it or turn it clear.";
  } else if (now.failed && !now.note.empty()) {
    note = "The game did not make it: " + now.note + ".";
  } else if ((now.made || now.stuck) && !now.note.empty()) {
    // What the keeper has to say of one that stands (plugin/vehicles.cpp): "the game keeps it 18 cm
    // off its place: something there is in its way".
    note = now.note + ".";
    note[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(note[0])));
  } else if (now.crew > 0) {
    note = std::to_string(now.crew) + (now.crew == 1 ? " soldier" : " soldiers") +
           " of the level got into it; the director took them out again.";
  }
  if (!note.empty()) {
    const ImVec2 note_at = ImGui::GetCursorScreenPos();
    Note(fonts_.caption, note_at.x, note_at.y + px(8), row_width_, note.c_str());
    ImGui::SetCursorScreenPos(ImVec2(note_at.x, ImGui::GetCursorScreenPos().y + px(4)));
    ImGui::Dummy(ImVec2(row_width_, 0));
  }

  // Refresh (a wreck, or one a blast threw over, replaced by a new one). There is no Remove button:
  // the Delete key and the remove-vehicle action stay.
  const ImVec2 button_at = ImGui::GetCursorScreenPos();
  if (TextButton("##remake-vehicle", "Refresh", ImVec2(button_at.x, button_at.y + px(10)),
                 ImVec2(button_at.x + row_width_, button_at.y + px(40)),
                 "A new one in its place: for one that was wrecked or knocked over")) {
    if (now.made && !item.hidden) {
      host_->RemakeVehicle(item.id);
      Notify(item.name + " is refreshed.", 1);
    } else {
      Notify(item.name + " is not made just now: nothing to refresh.", 2);
    }
  }
  ImGui::SetCursorScreenPos(ImVec2(button_at.x, button_at.y + px(48)));
  ImGui::Dummy(ImVec2(row_width_, 0));
}

// --- the picture -------------------------------------------------------------------------------------

bool DirectorUi::VehiclesInPicture(ImDrawList* list, const CameraView& view, float aspect, float u, float v, bool hovered,
                                   bool flying, bool over_actor, bool over_walk_point) {
  const auto at = [&](const float world[3], ImVec2* out) {
    float pu = 0, pv = 0;
    if (!PictureOf(view, aspect, world, &pu, &pv)) return false;
    *out = ImVec2(monitor_.x + pu * monitor_.w, monitor_.y + pv * monitor_.h);
    return true;
  };
  const auto find = [&](int id) -> const Item* {
    for (const Item& item : doc_->shot().items) {
      if (item.id == id && item.kind == ItemKind::Vehicle) return &item;
    }
    return nullptr;
  };
  // One carried or dragged that an undo took out of the film: that is over. So is a turn with the mouse
  // whose vehicle is gone, or is no longer the one shown (another was clicked): the turn is kept.
  // Given up as such, so the undo's cut of the gesture ends (core/film.h AbandonGesture): nothing of it
  // is left to give up.
  if (placing_vehicle_ && !find(placing_vehicle_)) {
    placing_vehicle_ = 0;
    doc_->AbandonGesture(kPlaceVehicleGesture);
  }
  if (vehicle_dragged_ && !find(vehicle_dragged_)) {
    vehicle_dragged_ = 0;
    doc_->AbandonGesture(kDragVehicleGesture);
  }
  if (vehicle_following_ && (!find(vehicle_follow_id_) || ShownVehicle() != vehicle_follow_id_)) EndVehicleFollowing(true);

  const ImGuiIO& io = ImGui::GetIO();
  float origin[3], direction[3];
  RayThrough(view, aspect, u, v, origin, direction);
  const int shown = page_ == Page::Vehicle && panels_.right ? ShownVehicle() : 0;
  int under = 0;
  float under_along = 1e30f;
  bool under_aloft = false;     // the one under the pointer was taken up in the air, on its flight
  float under_height = 0;       // and at this height
  // Where a vehicle with drives is at the playhead: on its track (core/drive_plan.h; the floor under it, or
  // in the air the height it flies), else on its mark. `held`: it stopped where it would run into something.
  const std::shared_ptr<const DriveTracks> tracks = host_->DriveTracksNow(*doc_);
  const double time = doc_->time();
  const auto pose_of = [&](const Item& item, float place[3], float* radians, bool* held) {
    for (int i = 0; i < 3; ++i) place[i] = item.position[i];
    *radians = Radians(item.heading);
    *held = false;
    if (!tracks || item.drives.empty()) return false;
    const std::shared_ptr<const DriveTrack> track = TrackOf(*tracks, item.id);
    if (!track || track->poses.empty()) return false;
    const VehiclePose pose = TrackAt(*track, time);
    place[0] = pose.position[0];
    place[1] = pose.position[1] - kVehicleRest;
    place[2] = pose.position[2];
    *radians = pose.heading;
    *held = track->clash.frame >= 0 && time >= track->clash.frame;
    return true;
  };
  const auto note = [&](const std::string& name, const float world[3]) {
    ImVec2 middle;
    if (at(world, &middle)) boxes_[name] = Rect{middle.x - px(3), middle.y - px(3), px(6), px(6)};
  };
  // The ground a vehicle covers at `place` turned `h` (its real size, core/vehicle_kinds VehicleSize), with a
  // tick out of its front.
  const auto footprint = [&](const Item& item, const float place[3], float h, ImU32 colour, float width, float edge) {
    const VehicleSize size = VehicleSizeOf(item.kit);
    float corners[8];
    VehicleFootprint(place, h, size, corners);
    // Each side in short pieces, so that a side partly behind the camera is drawn where it can be.
    constexpr int kPieces = 10;
    for (int side = 0; side < 4; ++side) {
      const float* a = corners + side * 2;
      const float* b = corners + ((side + 1) % 4) * 2;
      for (int i = 0; i < kPieces; ++i) {
        const float t0 = static_cast<float>(i) / kPieces, t1 = static_cast<float>(i + 1) / kPieces;
        const float p0[3] = {a[0] + (b[0] - a[0]) * t0, place[1], a[1] + (b[1] - a[1]) * t0};
        const float p1[3] = {a[0] + (b[0] - a[0]) * t1, place[1], a[1] + (b[1] - a[1]) * t1};
        ImVec2 s0, s1;
        if (!at(p0, &s0) || !at(p1, &s1)) continue;
        if (edge > 0) list->AddLine(s0, s1, IM_COL32(0, 0, 0, 110), edge);
        list->AddLine(s0, s1, colour, width);
      }
    }
    const float fx = -std::sin(h), fz = -std::cos(h);
    const float front = size.length * 0.5f;
    const float inner[3] = {place[0] + fx * front, place[1], place[2] + fz * front};
    const float outer[3] = {place[0] + fx * (front + kTickMetres), place[1], place[2] + fz * (front + kTickMetres)};
    ImVec2 from, to;
    if (at(inner, &from) && at(outer, &to)) {
      if (edge > 0) list->AddLine(from, to, IM_COL32(0, 0, 0, 110), edge);
      list->AddLine(from, to, colour, width);
    }
  };
  // Whether the pointer is on a vehicle at `place` turned `h`: on its ground or near its upright middle, and
  // how far along the line of sight.
  const auto hit_at = [&](const Item& item, const float place[3], float h, float* along) {
    const float apart = DistanceToUpright(origin, direction, place, kUprightMetres, along);
    bool hit = apart <= kReachMetres;
    if (direction[1] < -1e-4f) {
      const float t = (place[1] - origin[1]) / direction[1];
      const float ground[3] = {origin[0] + direction[0] * t, place[1], origin[2] + direction[2] * t};
      if (t > 0 && OnVehicleFootprint(ground, place, h, VehicleSizeOf(item.kit), kGroundMargin)) {
        if (!hit || t < *along) *along = t;
        hit = true;
      }
    }
    return hit;
  };
  // Each vehicle where it is at the playhead: lit when it is the one shown, carried or dragged, red where
  // it would stand inside another of the film's (the game wrecks vehicles made inside each other) or where
  // its drive stopped it; its name over the lit one. One on a drive leaves its mark dim where it sets off.
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Vehicle || item.hidden) continue;
    const bool lit = item.id == shown || item.id == placing_vehicle_ || item.id == vehicle_dragged_ || item.id == drive_vehicle_;
    const bool blocked = InTheWay(doc_->shot(), item, item.position, item.heading) != nullptr;
    float place[3];
    float h = 0;
    bool held = false;
    const bool tracked = pose_of(item, place, &h, &held);
    const float off = std::hypot(place[0] - item.position[0], place[2] - item.position[2]);
    const bool away = tracked && (off > 0.05f || std::fabs(place[1] - item.position[1]) > 0.05f ||
                                  std::fabs(std::remainder(h - Radians(item.heading), 2.0f * kPi)) > 0.01f);
    const bool red = blocked || held;
    const ImU32 colour = red ? color::kRecord : lit ? color::Accent() : WithAlpha(Tape(item.tape), 170);
    if (away) {
      // Its mark, where it sets off: a thin faint outline.
      footprint(item, item.position, Radians(item.heading), blocked ? WithAlpha(color::kRecord, 150) : IM_COL32(255, 255, 255, lit ? 90 : 55),
                std::max(1.0f, px(1.0f)), 0.0f);
    }
    footprint(item, place, h, colour, px(lit || red ? 2.0f : 1.25f), px(lit || red ? 4.0f : 3.0f));
    note("vehicle:" + std::to_string(item.id), place);
    if (tracked) note("vehicle-mark:" + std::to_string(item.id), item.position);
    if (lit) {
      const float roof[3] = {place[0], place[1] + 3.4f, place[2]};
      ImVec2 top;
      if (at(roof, &top)) {
        const float width = TextWidth(fonts_.caption, item.name) + px(14);
        const ImVec2 chip_min(std::round(top.x - width * 0.5f), std::round(top.y - fonts_.caption->FontSize - px(10)));
        const ImVec2 chip_max(chip_min.x + width, chip_min.y + fonts_.caption->FontSize + px(8));
        Glass(list, chip_min, chip_max, px(4), 200);
        list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(chip_min.x + px(7), chip_min.y + px(4)), color::kText,
                      item.name.c_str());
      }
    }
    // The one under the pointer: the nearest to the camera of those it points at, where it is now or on its
    // mark.
    if (hovered && !flying && item.id != placing_vehicle_) {
      float along = 0;
      if (hit_at(item, place, h, &along) && along < under_along) {
        under = item.id;
        under_along = along;
        // Up in the air on its flight it is dragged along the height it is at, so it stays under the pointer.
        under_aloft = away && place[1] - item.position[1] > 1.0f;
        under_height = place[1];
      }
      if (away && hit_at(item, item.position, Radians(item.heading), &along) && along < under_along) {
        under = item.id;
        under_along = along;
        under_aloft = false;
      }
    }
  }

  const auto chip = [&](const std::string& text) {
    const float width = TextWidth(fonts_.caption, text) + px(14);
    const ImVec2 chip_min(monitor_.x + px(10), monitor_.y + monitor_.h - fonts_.caption->FontSize - px(18));
    const ImVec2 chip_max(chip_min.x + width, chip_min.y + fonts_.caption->FontSize + px(8));
    Glass(list, chip_min, chip_max, px(4), 200);
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(chip_min.x + px(7), chip_min.y + px(4)), color::Accent(),
                  text.c_str());
  };

  // A new vehicle, carried by the pointer: where the pointer is on the ground, until a click.
  if (placing_vehicle_) {
    const Item* item = find(placing_vehicle_);
    const std::string name = item ? item->name : std::string("The vehicle");
    float place[3];
    bool grounded = false;
    const bool on = hovered && !flying && PlaceAt(view, aspect, u, v, GuessedGround(view), place, &grounded);
    if (on && item) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      const float dx = item->position[0] - place[0], dy = item->position[1] - place[1], dz = item->position[2] - place[2];
      if (dx * dx + dy * dy + dz * dz > 0.001f * 0.001f) MoveVehicle(placing_vehicle_, place, "Add vehicle", kPlaceVehicleGesture);
      const Item* moved = find(placing_vehicle_);
      const Item* other = moved ? InTheWay(doc_->shot(), *moved, moved->position, moved->heading) : nullptr;
      if (ImGui::IsItemActivated()) {
        if (other) {
          Notify(name + " would stand inside " + other->name + ": the game wrecks vehicles made inside each other. "
                 "Point somewhere clear.", 2);
        } else {
          EndPlacingVehicle(true);
        }
      }
      if (placing_vehicle_ && other) {
        chip("Inside " + other->name + ": point somewhere clear (Esc gives up)");
        return true;
      }
    }
    if (placing_vehicle_) {
      chip(name + (on || !hovered ? ": click to put it down (Esc gives up)" : ": point at the ground (Esc gives up)"));
    }
    return true;
  }

  // R with a vehicle taken last: it turns with the pointer, no button held.
  if (vehicle_following_) {
    const int id = vehicle_follow_id_;
    if (flying) {
      vehicle_drag_x_ += io.MousePos.x - vehicle_follow_last_x_;   // flying turns the camera, not it
    } else if (io.MousePos.x != vehicle_drag_x_ || vehicle_drag_moved_) {
      const float turn = -(io.MousePos.x - vehicle_drag_x_) / s_ * 0.5f;
      TurnVehicle(id, vehicle_drag_degrees_ + turn, "Turn vehicle", kTurnVehicleGesture);
      vehicle_drag_moved_ = true;
    }
    vehicle_follow_last_x_ = io.MousePos.x;
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    chip("Turning with the mouse (R or a click keeps it, Esc puts it back)");
    if (hovered && !flying && ImGui::IsItemActivated()) {
      EndVehicleFollowing(true);
      return true;
    }
    return false;
  }

  bool took = false;
  // An actor under the pointer has the click, and so has a walk or a drive: a point of one (walk_tool.cpp
  // and drive_tool.cpp drag it), or the ground anywhere while one is drawn (each click is a point of it).
  const bool walks_click =
      over_walk_point || walk_actor_ != 0 || drive_vehicle_ != 0 || (hovered && !flying && DrivePointUnder(view, aspect, u, v));
  // A press on a vehicle takes it: shown on its page, and dragged along the ground (or turned, while R
  // turns things).
  if (ImGui::IsItemActivated() && !flying && under && !over_actor && !walks_click) {
    const Item* item = find(under);
    vehicle_ = under;
    if (!io.KeyCtrl) picks_.clear();
    vehicle_focus_ = true;
    walk_focus_ = false;   // Delete is the vehicle's now
    drive_focus_ = false;
    page_ = Page::Vehicle;
    panels_.right = true;
    took = true;
    if (item) {
      for (int i = 0; i < 3; ++i) vehicle_drag_from_[i] = item->position[i];
      vehicle_drag_degrees_ = item->heading;
      // Its drives go where the drag takes it (with Alt held they stay).
      vehicle_drag_drives_ = item->drives;
      // Where on the ground it was taken, even for a turn: a drag that turns it can become one that moves
      // it, and from a place left over from an earlier drag it jumped. Taken up in the air on its flight:
      // where on the level it flies at, so that it stays under the pointer.
      vehicle_drag_aloft_ = under_aloft;
      bool grounded = false;
      const bool on_ground =
          under_aloft ? GroundAt(view, aspect, u, v, under_height, kFarthest, vehicle_drag_origin_)
                      : PlaceAt(view, aspect, u, v, item->position[1], vehicle_drag_origin_, &grounded) ||
                            GroundAt(view, aspect, u, v, item->position[1], kFarthest, vehicle_drag_origin_);
      if (!on_ground) {
        for (int i = 0; i < 3; ++i) vehicle_drag_origin_[i] = item->position[i];
      }
      const bool grabbed = turning_ || on_ground;
      if (grabbed) {
        vehicle_dragged_ = under;
        vehicle_drag_x_ = io.MousePos.x;
        vehicle_drag_moved_ = false;
      }
    }
  }
  if (vehicle_dragged_) {
    took = true;
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, px(3))) {
      if (turning_) {
        const float turn = -(io.MousePos.x - vehicle_drag_x_) / s_ * 0.5f;
        TurnVehicle(vehicle_dragged_, vehicle_drag_degrees_ + turn, "Turn vehicle", kDragVehicleGesture);
        vehicle_drag_moved_ = true;
      } else {
        float now[3];
        bool grounded = false;
        const bool on = vehicle_drag_aloft_
                            ? GroundAt(view, aspect, u, v, vehicle_drag_origin_[1], kFarthest, now)
                            : PlaceAt(view, aspect, u, v, vehicle_drag_origin_[1], now, &grounded) ||
                                  GroundAt(view, aspect, u, v, vehicle_drag_origin_[1], kFarthest, now);
        if (on) {
          float to[3] = {vehicle_drag_from_[0] + now[0] - vehicle_drag_origin_[0],
                         vehicle_drag_from_[1] + now[1] - vehicle_drag_origin_[1],
                         vehicle_drag_from_[2] + now[2] - vehicle_drag_origin_[2]};
          float floor = 0;
          if (FloorUnder(to, &floor)) to[1] = floor;
          MoveVehicle(vehicle_dragged_, to, "Move vehicle", kDragVehicleGesture);
          // Its drives with it, in the same step: every point by as much as its mark (a point on the ground
          // onto the floor where it goes). With Alt held its mark moves alone and they stay as they were.
          if (!vehicle_drag_drives_.empty()) {
            if (const Item* item = find(vehicle_dragged_)) {
              const float by[3] = {to[0] - vehicle_drag_from_[0], to[1] - vehicle_drag_from_[1], to[2] - vehicle_drag_from_[2]};
              std::vector<Drive> drives = io.KeyAlt ? vehicle_drag_drives_ : DrivesMovedBy(*item, vehicle_drag_drives_, by);
              if (!SamePaths(drives, item->drives)) StoreDrives(vehicle_dragged_, std::move(drives), "Move vehicle", kDragVehicleGesture);
            }
          }
          vehicle_drag_moved_ = true;
        }
      }
    }
    if (!ImGui::IsItemActive()) {
      if (vehicle_drag_moved_) {
        // Let go inside another of the film's vehicles: back where the drag began, with no step left of
        // the drag and what Ctrl+Y had before it given back (Document::AbandonGesture). Put back in a step
        // of its own, it was one that changed nothing and ended what there was to redo.
        std::string inside;
        if (const Item* item = find(vehicle_dragged_)) {
          if (const Item* other = InTheWay(doc_->shot(), *item, item->position, item->heading)) {
            inside = item->name + " would stand inside " + other->name;
          }
        }
        if (!inside.empty()) {
          Notify(inside + ": the game wrecks vehicles made inside each other. Put back.", 2);
          doc_->AbandonGesture(kDragVehicleGesture);
          // A drag another edit split keeps what went before that edit: put back from that as well.
          if (const Item* item = find(vehicle_dragged_)) {
            const float dx = item->position[0] - vehicle_drag_from_[0], dy = item->position[1] - vehicle_drag_from_[1],
                        dz = item->position[2] - vehicle_drag_from_[2];
            if (dx * dx + dy * dy + dz * dz > 0.001f * 0.001f || TurnedFrom(*item, vehicle_drag_degrees_)) {
              MoveVehicle(vehicle_dragged_, vehicle_drag_from_, "Move vehicle", kDragVehicleGesture);
              TurnVehicle(vehicle_dragged_, vehicle_drag_degrees_, "Move vehicle", kDragVehicleGesture);
            }
          }
          // And its drives where they were.
          if (const Item* item = find(vehicle_dragged_); item && !SamePaths(item->drives, vehicle_drag_drives_)) {
            StoreDrives(vehicle_dragged_, vehicle_drag_drives_, "Move vehicle", kDragVehicleGesture);
          }
        }
        doc_->EndGesture();
      }
      vehicle_dragged_ = 0;
      vehicle_drag_moved_ = false;
      vehicle_drag_aloft_ = false;
      vehicle_drag_drives_.clear();
    }
    ImGui::SetMouseCursor(turning_ ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeAll);
  } else if (under && !over_actor && !walks_click && !flying && !dragging_) {
    ImGui::SetMouseCursor(turning_ ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_Hand);
    for (const Item& item : doc_->shot().items) {
      if (item.id != under) continue;
      Tooltip(item.name + (turning_ ? ": drag sideways to turn it" : ": drag to move it, R turns it"), {});
    }
  }
  return took;
}

}  // namespace bf6d::ui
