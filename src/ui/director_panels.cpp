// The three panels around the picture: the shot list, the properties, the timeline.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/timecode.h"
#include "imgui_internal.h"
#include "ui/director_ui.h"

namespace bf6d::ui {
namespace {

ImVec2 Min(const Rect& r) { return ImVec2(r.x, r.y); }
ImVec2 Max(const Rect& r) { return ImVec2(r.right(), r.bottom()); }

Icon KindIcon(ItemKind kind) {
  switch (kind) {
    case ItemKind::Actor: return Icon::Actor;
    case ItemKind::Vehicle: return Icon::Vehicle;
    case ItemKind::Camera: return Icon::Camera;
    default: return Icon::World;
  }
}

const char* KindName(ItemKind kind) {
  switch (kind) {
    case ItemKind::Actor: return "Actor";
    case ItemKind::Vehicle: return "Vehicle";
    case ItemKind::Camera: return "Camera";
    default: return "World";
  }
}

std::string Format(const char* format, double value) {
  char text[48];
  std::snprintf(text, sizeof(text), format, value);
  return text;
}

bool InputString(const char* id, std::string* text, ImGuiInputTextFlags flags = 0) {
  char buffer[256];
  strncpy_s(buffer, text->c_str(), _TRUNCATE);
  if (!ImGui::InputText(id, buffer, sizeof(buffer), flags)) return false;
  *text = buffer;
  return true;
}

// A stock text input placed inside a well the editor has drawn: no frame of its own, the
// text centred on the well's height.
void PushWellStyle(float pad_x, float height) {
  for (const ImGuiCol slot : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive}) {
    ImGui::PushStyleColor(slot, ImVec4(0, 0, 0, 0));
  }
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(pad_x, std::round((height - ImGui::GetFontSize()) * 0.5f)));
}

void PopWellStyle() {
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(3);
}

// The well that has the keyboard: an amber rim.
void FocusRim(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding) {
  list->AddRect(min, max, WithAlpha(color::kAccent, 170), rounding, 0, Pixel());
}

// A name set in the title face. It reads as a heading; its well shows when it is pointed at
// or being typed in, which is what says it can be edited.
bool TitleField(const char* id, std::string* text, ImVec2 pos, float width, float height, float pad, float rounding) {
  const ImVec2 max(pos.x + width, pos.y + height);
  ImDrawList* list = ImGui::GetWindowDrawList();
  const bool active = ImGui::GetActiveID() == ImGui::GetID(id);
  if (active || ImGui::IsMouseHoveringRect(pos, max)) {
    Recessed(list, pos, max, rounding, active ? color::kInsetHover : color::kInset);
  }
  if (active) FocusRim(list, pos, max, rounding);
  ImGui::SetCursorScreenPos(pos);
  PushWellStyle(pad, height);
  ImGui::SetNextItemWidth(width);
  const bool changed = InputString(id, text);
  PopWellStyle();
  return changed;
}

// A strip of mark tape: lit from above like everything else.
void TapeStrip(ImDrawList* list, ImVec2 min, ImVec2 max, ImU32 tape, float rounding) {
  FillV(list, min, max, Shade(tape, 1.12f), Shade(tape, 0.82f), rounding);
}

// A panel body: shaded from the top, with a seam along the side that faces the picture.
void PanelBody(ImDrawList* list, const Rect& panel, bool seam_right) {
  FillV(list, Min(panel), Max(panel), color::kPanelTop, color::kPanelBottom);
  const float seam = Pixel();
  if (seam_right) {
    VLine(list, panel.right() - seam, panel.y, panel.bottom(), color::kSeam);
    VLine(list, panel.right() - seam * 2, panel.y, panel.bottom(), Hex(0xFFFFFF, 9));
  } else {
    VLine(list, panel.x, panel.y, panel.bottom(), color::kSeam);
    VLine(list, panel.x + seam, panel.y, panel.bottom(), Hex(0xFFFFFF, 9));
  }
}

}  // namespace

// --- left: shots, and what is in the shot --------------------------------------------------------

bool DirectorUi::SectionHeader(const char* title, bool with_add, const char* add_tip) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float width = ImGui::GetContentRegionAvail().x;
  const float height = px(34);
  ImDrawList* list = ImGui::GetWindowDrawList();
  list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(at.x + px(14), at.y + px(13)), color::kTextFaint, title);
  bool clicked = false;
  if (with_add) {
    clicked = IconButton(title, Icon::Plus, ImVec2(at.x + width - px(34), at.y + px(6)), px(24), add_tip, {});
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + height));
  ImGui::Dummy(ImVec2(width, 0));
  return clicked;
}

void DirectorUi::DrawLeft() {
  const Rect& panel = layout_.left;
  if (panel.w <= 0 || panel.h <= 0) return;
  PanelBody(ImGui::GetWindowDrawList(), panel, true);

  ImGui::SetCursorScreenPos(Min(panel));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
  ImGui::BeginChild("##left", ImVec2(panel.w - 1, panel.h), false);
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float width = ImGui::GetContentRegionAvail().x;
  const Film& film = doc_->film();

  if (SectionHeader("Shots", true, "New shot")) RunAction("new-shot");
  for (size_t i = 0; i < film.shots.size(); ++i) {
    const Shot& shot = film.shots[i];
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = px(30);
    ImGui::PushID(shot.id);
    if (ImGui::InvisibleButton("##shot", ImVec2(width, height))) {
      StopPlayback();
      doc_->SelectShot(static_cast<int>(i));
    }
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    const bool current = static_cast<int>(i) == doc_->shot_index();
    RowPlate(list, ImVec2(at.x + px(6), at.y + px(1)), ImVec2(at.x + width - px(6), at.y + height - px(1)), current, hovered);
    if (current) {
      // Where you are: a lit amber bar.
      const ImVec2 bar_min(at.x + px(6), at.y + px(7));
      const ImVec2 bar_max(at.x + px(9), at.y + height - px(7));
      Glow(list, bar_min, bar_max, px(1.5f), px(5), color::kAccent, 70);
      list->AddRectFilled(bar_min, bar_max, color::kAccent, px(1.5f));
    }
    const float text_y = at.y + std::round((height - fonts_.body->FontSize) * 0.5f);
    const std::string number = std::to_string(i + 1);
    list->AddText(fonts_.caption, fonts_.caption->FontSize,
                  ImVec2(at.x + px(30) - TextWidth(fonts_.caption, number), at.y + std::round((height - fonts_.caption->FontSize) * 0.5f)),
                  color::kTextFaint, number.c_str());
    const std::string length = Format("%.1f s", static_cast<double>(shot.length) / std::max(1, film.fps));
    const float length_width = TextWidth(fonts_.caption, length);
    DrawTextFit(list, fonts_.body, ImVec2(at.x + px(40), text_y), width - px(40) - length_width - px(28),
                current ? color::kText : color::kTextDim, shot.name);
    list->AddText(fonts_.caption, fonts_.caption->FontSize,
                  ImVec2(at.x + width - px(14) - length_width, at.y + std::round((height - fonts_.caption->FontSize) * 0.5f)),
                  color::kTextFaint, length.c_str());
  }

  ImGui::Dummy(ImVec2(width, px(8)));
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    EtchH(list, at.x + px(14), at.x + width - px(14), at.y);
  }
  if (SectionHeader("In this shot", true, "Add to this shot")) ImGui::OpenPopup("##add");

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(6), px(6)));
  if (ImGui::BeginPopup("##add")) {
    const struct {
      Icon icon;
      const char* label;
      const char* action;
    } entries[] = {{Icon::Actor, "Actor", "add-actor"}, {Icon::Vehicle, "Vehicle", "add-vehicle"}, {Icon::Camera, "Camera", "add-camera"}};
    ImDrawList* popup = ImGui::GetWindowDrawList();
    for (const auto& entry : entries) {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      const ImVec2 size(px(170), px(30));
      if (ImGui::InvisibleButton(entry.label, size)) {
        RunAction(entry.action);
        ImGui::CloseCurrentPopup();
      }
      const bool hovered = ImGui::IsItemHovered();
      if (hovered) {
        Raised(popup, at, ImVec2(at.x + size.x, at.y + size.y), px(5), Hex(0x444444), Hex(0x383838));
      }
      DrawIcon(popup, entry.icon, ImVec2(at.x + px(16), at.y + size.y * 0.5f), px(16), hovered ? color::kText : color::kTextDim);
      popup->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(at.x + px(34), at.y + std::round((size.y - fonts_.body->FontSize) * 0.5f)),
                     color::kText, entry.label);
    }
    ImGui::EndPopup();
  }
  ImGui::PopStyleVar();

  int toggle_hidden = 0;
  int toggle_locked = 0;
  for (const Item& item : doc_->shot().items) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = px(44);
    ImGui::PushID(item.id);
    if (ImGui::InvisibleButton("##item", ImVec2(width, height))) doc_->Select(item.id);
    ImGui::SetItemAllowOverlap();
    const bool row_hovered = ImGui::IsMouseHoveringRect(at, ImVec2(at.x + width, at.y + height));
    const bool current = item.id == doc_->selected_id();
    RowPlate(list, ImVec2(at.x + px(6), at.y + px(1)), ImVec2(at.x + width - px(6), at.y + height - px(1)), current, row_hovered);
    // The strip of tape that identifies it everywhere.
    TapeStrip(list, ImVec2(at.x + px(14), at.y + px(10)), ImVec2(at.x + px(19), at.y + height - px(10)),
              Tape(item.tape, item.hidden ? 110u : 255u), px(1.5f));
    const ImU32 name_colour = item.hidden ? color::kTextFaint : current ? color::kText : Hex(0xD0D0D0);
    DrawIcon(list, KindIcon(item.kind), ImVec2(at.x + px(36), at.y + height * 0.5f), px(17),
             item.hidden ? color::kTextFaint : color::kTextDim);
    const float text_x = at.x + px(54);
    const float buttons = row_hovered || item.hidden || item.locked ? px(58) : px(10);
    DrawTextFit(list, fonts_.body, ImVec2(text_x, at.y + px(6)), width - (text_x - at.x) - buttons, name_colour, item.name);
    DrawTextFit(list, fonts_.caption, ImVec2(text_x, at.y + px(6) + fonts_.body->FontSize + px(2)),
                width - (text_x - at.x) - buttons, color::kTextFaint, item.detail);
    if (row_hovered || item.locked) {
      if (IconButton("lock", item.locked ? Icon::Lock : Icon::Unlock, ImVec2(at.x + width - px(34), at.y + px(10)), px(24),
                     item.locked ? "Unlock" : "Lock so it cannot be changed", {}, item.locked)) {
        toggle_locked = item.id;
      }
    }
    if (row_hovered || item.hidden) {
      if (IconButton("eye", item.hidden ? Icon::EyeOff : Icon::Eye, ImVec2(at.x + width - px(60), at.y + px(10)), px(24),
                     item.hidden ? "Show in the shot" : "Hide from the shot", {}, item.hidden)) {
        toggle_hidden = item.id;
      }
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + height));
    ImGui::Dummy(ImVec2(width, 0));
  }
  if (toggle_hidden) {
    if (Item* item = doc_->EditItem(toggle_hidden, "Show or hide")) item->hidden = !item->hidden;
  }
  if (toggle_locked) {
    if (Item* item = doc_->EditItem(toggle_locked, "Lock or unlock")) item->locked = !item->locked;
  }

  bool only_world = true;
  for (const Item& item : doc_->shot().items) only_world = only_world && item.kind == ItemKind::World;
  if (only_world) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(at.x + px(14), at.y + px(10)));
    ImGui::PushFont(fonts_.caption);
    ImGui::PushStyleColor(ImGuiCol_Text, color::kTextFaint);
    ImGui::PushTextWrapPos(at.x + width - px(14) - ImGui::GetWindowPos().x);
    ImGui::TextUnformatted("This shot is empty. Use the plus above to add an actor, a vehicle or a camera.");
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::PopFont();
  }
  ImGui::Dummy(ImVec2(width, px(12)));
  ImGui::EndChild();
  ImGui::PopStyleVar();
}

// --- right: properties -----------------------------------------------------------------------

void DirectorUi::Section(const char* title) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  ImDrawList* list = ImGui::GetWindowDrawList();
  EtchH(list, at.x, at.x + row_width_, at.y + px(10));
  list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(at.x, at.y + px(20)), color::kTextFaint, title);
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(44)));
  ImGui::Dummy(ImVec2(row_width_, 0));
}

// Draws the label and leaves the cursor at the control, with the control's width set.
void DirectorUi::RowLabel(const char* label) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float label_width = std::round(row_width_ * 0.40f);
  DrawTextFit(ImGui::GetWindowDrawList(), fonts_.body, ImVec2(at.x, at.y + std::round((px(28) - fonts_.body->FontSize) * 0.5f)),
              label_width - px(8), color::kTextDim, label);
  ImGui::SetCursorScreenPos(ImVec2(at.x + label_width, at.y));
  ImGui::SetNextItemWidth(row_width_ - label_width);
}

// A text field as a well: recessed into the panel, the text and the caret inside it.
bool DirectorUi::WellText(const char* id, std::string* text, float width, float height) {
  const ImVec2 min = ImGui::GetCursorScreenPos();
  const ImVec2 max(min.x + width, min.y + height);
  ImDrawList* list = ImGui::GetWindowDrawList();
  Recessed(list, min, max, px(5), ImGui::IsMouseHoveringRect(min, max) ? color::kInsetHover : color::kInset);
  PushWellStyle(px(8), height);
  ImGui::SetNextItemWidth(width);
  const bool changed = InputString(id, text);
  PopWellStyle();
  if (ImGui::IsItemActive()) FocusRim(list, min, max, px(5));
  return changed;
}

// A number in a well. Drag it sideways to change it, double-click to type. `tag` is a short
// name shown at its left (an axis letter), with the value then set to the right.
bool DirectorUi::NumberWell(const char* id, ImVec2 pos, float width, float* value, float speed, float low, float high,
                            const char* format, const char* tag, ImU32 tag_colour) {
  const float height = px(28);
  const ImVec2 max(pos.x + width, pos.y + height);
  const float tag_width = tag ? TextWidth(fonts_.caption, tag) + px(12) : 0.0f;
  const auto clamp = [low, high](float v) { return std::max(low, std::min(high, v)); };
  ImDrawList* list = ImGui::GetWindowDrawList();
  ImGui::PushID(id);
  const ImGuiID item = ImGui::GetID("##number");
  bool changed = false;
  if (editing_id_ == item) {
    Recessed(list, pos, max, px(5), color::kInsetHover);
    ImGui::SetCursorScreenPos(ImVec2(pos.x + tag_width, pos.y));
    PushWellStyle(px(8), height);
    ImGui::SetNextItemWidth(width - tag_width);
    if (edit_focus_) {
      ImGui::SetKeyboardFocusHere();
      edit_focus_ = false;
    }
    const bool enter = ImGui::InputText("##edit", edit_text_, sizeof(edit_text_),
                                        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll |
                                            ImGuiInputTextFlags_CharsDecimal);
    PopWellStyle();
    FocusRim(list, pos, max, px(5));
    if (enter || ImGui::IsItemDeactivated()) {
      char* end = nullptr;
      const float typed = clamp(static_cast<float>(std::strtod(edit_text_, &end)));
      if (end != edit_text_ && typed != *value) {
        *value = typed;
        changed = true;
      }
      editing_id_ = 0;
    }
  } else {
    ImGui::SetCursorScreenPos(pos);
    ImGui::InvisibleButton("##number", ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const float delta = ImGui::GetIO().MouseDelta.x;
    if (active && delta != 0) {
      *value = clamp(*value + delta * speed);
      changed = true;
    }
    if (ImGui::IsItemDeactivated()) doc_->EndGesture();
    if (hovered && ImGui::IsMouseDoubleClicked(0)) {
      editing_id_ = item;
      edit_focus_ = true;
      std::snprintf(edit_text_, sizeof(edit_text_), "%.2f", static_cast<double>(*value));
    }
    if (hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    Recessed(list, pos, max, px(5), hovered || active ? color::kInsetHover : color::kInset);
    if (active) FocusRim(list, pos, max, px(5));
    char text[48];
    std::snprintf(text, sizeof(text), format, static_cast<double>(*value));
    const float text_y = pos.y + std::round((height - fonts_.body->FontSize) * 0.5f);
    list->PushClipRect(ImVec2(pos.x + tag_width, pos.y), ImVec2(max.x - px(4), max.y), true);
    const float text_x = tag ? std::max(pos.x + tag_width + px(2), max.x - px(8) - TextWidth(fonts_.body, text)) : pos.x + px(8);
    list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(text_x, text_y), color::kText, text);
    list->PopClipRect();
    if (hovered && !active) Tooltip("Drag sideways to change. Double-click to type.", {});
  }
  if (tag) {
    list->AddText(fonts_.caption, fonts_.caption->FontSize,
                  ImVec2(pos.x + px(8), pos.y + std::round((height - fonts_.caption->FontSize) * 0.5f)), tag_colour, tag);
  }
  ImGui::PopID();
  return changed;
}

bool DirectorUi::FloatField(const char* label, float* value, float speed, float low, float high, const char* format) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  RowLabel(label);
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const bool changed = NumberWell(label, box_min, row_width_ - (box_min.x - at.x), value, speed, low, high, format,
                                  nullptr, 0);
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34)));
  ImGui::Dummy(ImVec2(row_width_, 0));
  return changed;
}

bool DirectorUi::SliderField(const char* label, float* value, float low, float high, const std::string& text) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  RowLabel(label);
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const float width = row_width_ - (box_min.x - at.x);
  const ImVec2 box_max(box_min.x + width, box_min.y + px(28));
  ImGui::PushID(label);
  ImGui::InvisibleButton("##slider", ImVec2(width, px(28)));
  const bool active = ImGui::IsItemActive();
  const bool hovered = ImGui::IsItemHovered();
  bool changed = false;
  if (active) {
    const float t = std::max(0.0f, std::min(1.0f, (ImGui::GetIO().MousePos.x - box_min.x) / std::max(1.0f, width)));
    const float next = low + (high - low) * t;
    if (next != *value) {
      *value = next;
      changed = true;
    }
  }
  if (ImGui::IsItemDeactivated()) doc_->EndGesture();
  ImGui::PopID();
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float t = std::max(0.0f, std::min(1.0f, (*value - low) / (high - low)));
  // The value is read as text. How far along its range it is shows as a lit line in a groove
  // along the bottom of the well, where it can never run through the digits.
  Recessed(list, box_min, box_max, px(5), hovered || active ? color::kInsetHover : color::kInset);
  const float inset = px(6);
  const float groove_y = box_max.y - px(6);
  const float groove_h = px(2);
  const ImVec2 groove_min(box_min.x + inset, groove_y);
  const ImVec2 groove_max(box_max.x - inset, groove_y + groove_h);
  list->AddRectFilled(groove_min, groove_max, color::kSeam, groove_h * 0.5f);
  if (t > 0) {
    const ImVec2 lit_max(groove_min.x + std::max(groove_h, (groove_max.x - groove_min.x) * t), groove_max.y);
    const ImU32 lit = active ? color::kAccent : hovered ? color::kText : color::kTextDim;
    if (active) Glow(list, groove_min, lit_max, groove_h * 0.5f, px(4), color::kAccent, 60);
    list->AddRectFilled(groove_min, lit_max, lit, groove_h * 0.5f);
  }
  list->AddText(fonts_.body, fonts_.body->FontSize,
                ImVec2(box_min.x + px(8), box_min.y + std::round((px(28) - px(6) - fonts_.body->FontSize) * 0.5f)), color::kText,
                text.c_str());
  if (hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34)));
  ImGui::Dummy(ImVec2(row_width_, 0));
  return changed;
}

bool DirectorUi::ToggleField(const char* label, bool* value) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  RowLabel(label);
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  ImGui::PushID(label);
  const float width = px(40);
  const float height = px(22);
  const ImVec2 sw_min(box_min.x, box_min.y + px(3));
  const ImVec2 sw_max(sw_min.x + width, sw_min.y + height);
  ImGui::SetCursorScreenPos(sw_min);
  const bool clicked = ImGui::InvisibleButton("##toggle", ImVec2(width, height));
  const bool hovered = ImGui::IsItemHovered();
  ImGui::PopID();
  if (clicked) *value = !*value;
  ImDrawList* list = ImGui::GetWindowDrawList();
  // A slot with a knob in it. On, the slot is lit.
  if (*value) Glow(list, sw_min, sw_max, height * 0.5f, px(5), color::kAccent, 45);
  Recessed(list, sw_min, sw_max, height * 0.5f, *value ? Shade(color::kAccent, 0.78f) : color::kInset);
  const float radius = height * 0.5f - px(3);
  const ImVec2 knob(*value ? sw_max.x - height * 0.5f : sw_min.x + height * 0.5f, sw_min.y + height * 0.5f);
  list->AddCircleFilled(ImVec2(knob.x, knob.y + px(1)), radius + Pixel(), Hex(0x000000, 130), 24);
  list->AddCircleFilled(knob, radius, *value ? Hex(0xF4F4F4) : hovered ? Hex(0xC4C4C4) : Hex(0xA6A6A6), 24);
  list->AddCircleFilled(ImVec2(knob.x, knob.y - radius * 0.35f), radius * 0.45f, Hex(0xFFFFFF, *value ? 70u : 40u), 16);
  list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(sw_max.x + px(10), box_min.y + std::round((px(28) - fonts_.body->FontSize) * 0.5f)),
                color::kTextDim, *value ? "On" : "Off");
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34)));
  ImGui::Dummy(ImVec2(row_width_, 0));
  return clicked;
}

bool DirectorUi::TextField(const char* label, std::string* value) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  RowLabel(label);
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  ImGui::PushID(label);
  const bool changed = WellText("##text", value, row_width_ - (box_min.x - at.x), px(28));
  if (ImGui::IsItemDeactivated()) doc_->EndGesture();
  ImGui::PopID();
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34)));
  ImGui::Dummy(ImVec2(row_width_, 0));
  return changed;
}

// One of a few: a recessed track, and a raised thumb on the one that is chosen.
int DirectorUi::Segmented(const char* label, const std::vector<std::string>& options, int current) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  RowLabel(label);
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const float width = row_width_ - (box_min.x - at.x);
  const float cell = std::floor(width / static_cast<float>(options.size()));
  ImDrawList* list = ImGui::GetWindowDrawList();
  Recessed(list, box_min, ImVec2(box_min.x + cell * static_cast<float>(options.size()), box_min.y + px(28)), px(6), color::kInset);
  int picked = -1;
  ImGui::PushID(label);
  for (size_t i = 0; i < options.size(); ++i) {
    const ImVec2 cell_min(box_min.x + cell * static_cast<float>(i), box_min.y);
    ImGui::SetCursorScreenPos(cell_min);
    ImGui::PushID(static_cast<int>(i));
    if (ImGui::InvisibleButton("##cell", ImVec2(cell, px(28)))) picked = static_cast<int>(i);
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    const bool on = static_cast<int>(i) == current;
    if (on) {
      const ImVec2 thumb_min(cell_min.x + px(2), cell_min.y + px(2));
      const ImVec2 thumb_max(cell_min.x + cell - px(2), cell_min.y + px(26));
      SoftShadow(list, thumb_min, thumb_max, px(4), px(3), 130);
      Raised(list, thumb_min, thumb_max, px(4), Hex(0x505050), Hex(0x3E3E3E));
    }
    list->AddText(fonts_.body, fonts_.body->FontSize,
                  ImVec2(cell_min.x + std::round((cell - TextWidth(fonts_.body, options[i])) * 0.5f),
                         cell_min.y + std::round((px(28) - fonts_.body->FontSize) * 0.5f)),
                  on || hovered ? color::kText : color::kTextDim, options[i].c_str());
  }
  ImGui::PopID();
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34)));
  ImGui::Dummy(ImVec2(row_width_, 0));
  return picked;
}

void DirectorUi::InspectItem(const Item& shown) {
  // Work on a copy: an edit may reallocate nothing, but reading through one snapshot of the
  // values keeps every control of this frame consistent.
  const Item item = shown;
  ImDrawList* list = ImGui::GetWindowDrawList();

  // Header: tape, kind, name.
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    TapeStrip(list, ImVec2(at.x, at.y + px(4)), ImVec2(at.x + px(5), at.y + px(46)), Tape(item.tape), px(1.5f));
    DrawIcon(list, KindIcon(item.kind), ImVec2(at.x + px(24), at.y + px(16)), px(18), color::kTextDim);
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(at.x + px(16), at.y + px(32)), color::kTextFaint, KindName(item.kind));
    ImGui::PushFont(fonts_.title);
    std::string name = item.name;
    if (TitleField("##name", &name, ImVec2(at.x + px(36), at.y + px(1)), row_width_ - px(36), px(30), px(6), px(5)) &&
        !name.empty()) {
      doc_->EditSelected("Rename " + item.name, "name")->name = name;
    }
    if (ImGui::IsItemDeactivated()) doc_->EndGesture();
    ImGui::PopFont();
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(52)));
    ImGui::Dummy(ImVec2(row_width_, 0));
  }
  if (item.locked) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    Recessed(list, at, ImVec2(at.x + row_width_, at.y + px(30)), px(5), color::kInset);
    DrawIcon(list, Icon::Lock, ImVec2(at.x + px(15), at.y + px(15)), px(14), color::kTextDim);
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(at.x + px(30), at.y + std::round((px(30) - fonts_.caption->FontSize) * 0.5f)),
                  color::kTextDim, "Locked. Unlock it in the shot list to edit.");
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(36)));
    ImGui::Dummy(ImVec2(row_width_, 0));
  }
  ImGui::BeginDisabled(item.locked);

  std::string detail = item.detail;
  if (TextField("Note", &detail)) doc_->EditSelected("Change note", "detail")->detail = detail;

  if (item.kind == ItemKind::Actor || item.kind == ItemKind::Vehicle) {
    Section("Mark");
    static const char* axes[3] = {"Position X", "Position Y", "Position Z"};
    for (int axis = 0; axis < 3; ++axis) {
      float value = item.position[axis];
      if (FloatField(axes[axis], &value, 0.05f, -100000.0f, 100000.0f, "%.2f m")) {
        doc_->EditSelected("Move " + item.name, axes[axis])->position[axis] = value;
      }
    }
    float heading = item.heading;
    if (SliderField("Heading", &heading, 0.0f, 360.0f, Format("%.0f\xC2\xB0", heading))) {
      doc_->EditSelected("Turn " + item.name, "heading")->heading = heading;
    }
    Section("Performance");
    std::string animation = item.animation;
    if (TextField(item.kind == ItemKind::Actor ? "Animation" : "Manoeuvre", &animation)) {
      doc_->EditSelected("Change animation", "animation")->animation = animation;
    }
    float speed = item.speed;
    if (SliderField("Speed", &speed, 0.0f, 3.0f, Format("%.2f\xC3\x97", speed))) {
      doc_->EditSelected("Change speed", "speed")->speed = speed;
    }
  } else if (item.kind == ItemKind::Camera) {
    Section("Lens");
    static const float presets[] = {24.0f, 35.0f, 50.0f, 85.0f, 135.0f};
    int current = -1;
    for (int i = 0; i < 5; ++i) {
      if (std::fabs(item.focal_mm - presets[i]) < 0.5f) current = i;
    }
    const int picked = Segmented("Prime", {"24", "35", "50", "85", "135"}, current);
    if (picked >= 0) doc_->EditSelected("Change focal length")->focal_mm = presets[picked];
    float focal = item.focal_mm;
    if (SliderField("Focal length", &focal, 12.0f, 200.0f, Format("%.0f mm", focal))) {
      doc_->EditSelected("Change focal length", "focal")->focal_mm = std::round(focal);
    }
    float aperture = item.aperture;
    if (SliderField("Aperture", &aperture, 1.2f, 22.0f, Format("f/%.1f", aperture))) {
      doc_->EditSelected("Change aperture", "aperture")->aperture = aperture;
    }
    float focus = item.focus_m;
    if (FloatField("Focus distance", &focus, 0.05f, 0.1f, 5000.0f, "%.2f m")) {
      doc_->EditSelected("Change focus", "focus")->focus_m = focus;
    }
    Section("Movement");
    float shake = item.shake;
    if (SliderField("Handheld shake", &shake, 0.0f, 1.0f, Format("%.0f%%", shake * 100.0f))) {
      doc_->EditSelected("Change shake", "shake")->shake = shake;
    }
  } else {
    Section("Light and air");
    float hours = item.time_of_day;
    char clock[16];
    std::snprintf(clock, sizeof(clock), "%02d:%02d", static_cast<int>(hours) % 24,
                  static_cast<int>((hours - std::floor(hours)) * 60.0f));
    if (SliderField("Time of day", &hours, 0.0f, 24.0f, clock)) {
      doc_->EditSelected("Change time of day", "tod")->time_of_day = hours;
    }
    float fog = item.fog;
    if (SliderField("Haze", &fog, 0.0f, 1.0f, Format("%.0f%%", fog * 100.0f))) {
      doc_->EditSelected("Change haze", "fog")->fog = fog;
    }
    Section("Time and screen");
    float time_scale = item.time_scale;
    if (SliderField("Time scale", &time_scale, 0.05f, 2.0f, Format("%.2f\xC3\x97", time_scale))) {
      doc_->EditSelected("Change time scale", "timescale")->time_scale = time_scale;
    }
    bool hud = item.hud;
    if (ToggleField("Game HUD", &hud)) doc_->EditSelected("Show or hide the game HUD")->hud = hud;
  }
  ImGui::EndDisabled();

  if (!item.clips.empty()) {
    Section(item.kind == ItemKind::Camera ? "Moves in this shot" : "Does in this shot");
    const int fps = doc_->film().fps;
    for (const Clip& clip : item.clips) {
      const ImVec2 at = ImGui::GetCursorScreenPos();
      ImGui::PushID(&clip);
      if (ImGui::InvisibleButton("##clip", ImVec2(row_width_, px(26)))) {
        StopPlayback();
        doc_->SetPlayhead(clip.start);
      }
      const bool hovered = ImGui::IsItemHovered();
      if (hovered) Tooltip("Go to the start of this", {});
      ImGui::PopID();
      RowPlate(list, at, ImVec2(at.x + row_width_, at.y + px(26)), false, hovered);
      const std::string span = FormatTimecode(clip.start, fps).substr(6) + " to " + FormatTimecode(clip.start + clip.length, fps).substr(6);
      const float span_width = TextWidth(fonts_.caption, span);
      TapeStrip(list, ImVec2(at.x + px(6), at.y + px(9)), ImVec2(at.x + px(14), at.y + px(17)), Tape(item.tape, 200), px(2));
      DrawTextFit(list, fonts_.body, ImVec2(at.x + px(22), at.y + std::round((px(26) - fonts_.body->FontSize) * 0.5f)),
                  row_width_ - px(36) - span_width, color::kText, clip.label);
      list->AddText(fonts_.caption, fonts_.caption->FontSize,
                    ImVec2(at.x + row_width_ - px(6) - span_width, at.y + std::round((px(26) - fonts_.caption->FontSize) * 0.5f)),
                    color::kTextFaint, span.c_str());
    }
  }
}

void DirectorUi::InspectShot() {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const Shot shot = doc_->shot();
  const Film& film = doc_->film();
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    DrawIcon(list, Icon::Shot, ImVec2(at.x + px(12), at.y + px(16)), px(20), color::kTextDim);
    char where[48];
    std::snprintf(where, sizeof(where), "Shot %d of %d", doc_->shot_index() + 1, static_cast<int>(film.shots.size()));
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(at.x + px(4), at.y + px(32)), color::kTextFaint, where);
    ImGui::PushFont(fonts_.title);
    std::string name = shot.name;
    if (TitleField("##shotname", &name, ImVec2(at.x + px(26), at.y + px(1)), row_width_ - px(26), px(30), px(6), px(5)) &&
        !name.empty()) {
      doc_->EditShot("Rename shot", "shotname")->name = name;
    }
    if (ImGui::IsItemDeactivated()) doc_->EndGesture();
    ImGui::PopFont();
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(52)));
    ImGui::Dummy(ImVec2(row_width_, 0));
  }

  // Length, typed as timecode, frames or seconds.
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    RowLabel("Length");
    if (!length_active_) strncpy_s(length_text_, FormatTimecode(shot.length, film.fps).c_str(), _TRUNCATE);
    {
      const ImVec2 well_min = ImGui::GetCursorScreenPos();
      const ImVec2 well_max(at.x + row_width_, well_min.y + px(28));
      Recessed(list, well_min, well_max, px(5),
               length_active_ || ImGui::IsMouseHoveringRect(well_min, well_max) ? color::kInsetHover : color::kInset);
      PushWellStyle(px(8), px(28));
      ImGui::SetNextItemWidth(well_max.x - well_min.x);
      ImGui::InputText("##length", length_text_, sizeof(length_text_), ImGuiInputTextFlags_AutoSelectAll);
      PopWellStyle();
      length_active_ = ImGui::IsItemActive();
      if (length_active_) FocusRim(list, well_min, well_max, px(5));
    }
    if (ImGui::IsItemHovered()) Tooltip("Timecode, frames (240) or seconds (10.0)", {});
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      int64_t frames = 0;
      if (ParseTimecode(length_text_, film.fps, &frames) && frames >= 1 && frames <= 24 * 60 * 60 * 60) {
        doc_->EditShot("Change shot length")->length = static_cast<int>(frames);
        doc_->SetPlayhead(doc_->playhead());
      } else {
        Notify("That is not a length. Type timecode (00:00:10:00), frames (240) or seconds (10.0).", 2);
      }
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34)));
    ImGui::Dummy(ImVec2(row_width_, 0));
  }
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(at.x, at.y + px(4)), color::kTextDim, "Direction");
    const ImVec2 box_min(at.x, at.y + px(28));
    const ImVec2 box_size(row_width_, px(84));
    ImGui::SetCursorScreenPos(box_min);
    if (note_editing_) {
      char note[512];
      strncpy_s(note, shot.note.c_str(), _TRUNCATE);
      const ImVec2 box_max(box_min.x + box_size.x, box_min.y + box_size.y);
      Recessed(list, box_min, box_max, px(5), color::kInsetHover);
      FocusRim(list, box_min, box_max, px(5));
      for (const ImGuiCol slot : {ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive}) {
        ImGui::PushStyleColor(slot, ImVec4(0, 0, 0, 0));
      }
      ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(px(8), px(7)));
      if (note_focus_) {
        ImGui::SetKeyboardFocusHere();
        note_focus_ = false;
      }
      if (ImGui::InputTextMultiline("##note", note, sizeof(note), box_size)) {
        doc_->EditShot("Change direction", "note")->note = note;
      }
      ImGui::PopStyleVar();
      ImGui::PopStyleColor(3);
      if (ImGui::IsItemDeactivated()) {
        doc_->EndGesture();
        note_editing_ = false;
      }
    } else {
      // Read as wrapped text; a click turns it into the editor.
      if (ImGui::InvisibleButton("##noteview", box_size)) {
        note_editing_ = true;
        note_focus_ = true;
      }
      const bool hovered = ImGui::IsItemHovered();
      if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
      Recessed(list, box_min, ImVec2(box_min.x + box_size.x, box_min.y + box_size.y), px(5),
               hovered ? color::kInsetHover : color::kInset);
      list->PushClipRect(box_min, ImVec2(box_min.x + box_size.x, box_min.y + box_size.y - px(5)), true);
      if (shot.note.empty()) {
        list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(box_min.x + px(8), box_min.y + px(7)), color::kTextFaint,
                      "What happens in this shot", nullptr, box_size.x - px(16));
      } else {
        list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(box_min.x + px(8), box_min.y + px(7)), color::kText,
                      shot.note.c_str(), nullptr, box_size.x - px(16));
      }
      list->PopClipRect();
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(120)));
    ImGui::Dummy(ImVec2(row_width_, 0));
  }

  Section("Film");
  std::string title = film.title;
  if (TextField("Title", &title)) doc_->EditFilm("Rename film", "title")->title = title;
  static const int rates[] = {24, 25, 30, 60};
  int current = -1;
  for (int i = 0; i < 4; ++i) {
    if (film.fps == rates[i]) current = i;
  }
  const int picked = Segmented("Frame rate", {"24", "25", "30", "60"}, current);
  if (picked >= 0 && picked != current) doc_->EditFilm("Change frame rate")->fps = rates[picked];

  Section("In this shot");
  int counts[4] = {0, 0, 0, 0};
  for (const Item& item : shot.items) ++counts[static_cast<int>(item.kind)];
  char summary[128];
  std::snprintf(summary, sizeof(summary), "%d actors, %d vehicles, %d cameras", counts[0], counts[1], counts[2]);
  const ImVec2 at = ImGui::GetCursorScreenPos();
  list->AddText(fonts_.body, fonts_.body->FontSize, at, color::kText, summary);
  ImGui::PushFont(fonts_.caption);
  ImGui::PushStyleColor(ImGuiCol_Text, color::kTextFaint);
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(26)));
  ImGui::PushTextWrapPos(at.x + row_width_ - ImGui::GetWindowPos().x);
  ImGui::TextUnformatted("Click one in the list, in the picture or on its track to edit it.");
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
  ImGui::PopFont();
}

void DirectorUi::DrawInspector() {
  const Rect& panel = layout_.right;
  if (panel.w <= 0 || panel.h <= 0) return;
  PanelBody(ImGui::GetWindowDrawList(), panel, false);

  ImGui::SetCursorScreenPos(ImVec2(panel.x + 1, panel.y));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
  ImGui::BeginChild("##inspector", ImVec2(panel.w - 1, panel.h), false);
  const float pad = px(16);
  row_width_ = panel.w - 1 - pad * 2 - (ImGui::GetScrollMaxY() > 0 ? ImGui::GetStyle().ScrollbarSize : 0.0f);
  ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x + pad, ImGui::GetCursorScreenPos().y + px(14)));
  ImGui::BeginGroup();
  ImGui::PushID(doc_->selected_id() * 1000 + doc_->shot_index());
  if (const Item* item = doc_->selected()) {
    InspectItem(*item);
  } else {
    InspectShot();
  }
  ImGui::PopID();
  ImGui::Dummy(ImVec2(row_width_, px(16)));
  ImGui::EndGroup();
  ImGui::EndChild();
  ImGui::PopStyleVar();
}

// --- timeline --------------------------------------------------------------------------------

void DirectorUi::DrawTimeline() {
  const Rect& area = layout_.timeline;
  if (area.h <= 0) return;
  ImDrawList* list = ImGui::GetWindowDrawList();
  const Shot& shot = doc_->shot();
  const int fps = std::max(1, doc_->film().fps);
  list->AddRectFilled(Min(area), Max(area), color::kInset);

  // Transport strip: stays when the timeline is collapsed. It is a bar like the one at the
  // top: shaded, with a seam above it and light caught along its upper edge.
  const float strip = std::min(px(40), area.h);
  FillV(list, Min(area), ImVec2(area.right(), area.y + strip), color::kBarTop, color::kBarBottom);
  HLine(list, area.x, area.right(), area.y, color::kSeam);
  HLine(list, area.x, area.right(), area.y + Pixel(), Hex(0xFFFFFF, 14));
  const float button = px(28);
  const float by = area.y + std::round((strip - button) * 0.5f);
  float x = area.x + px(10);
  const GroupButton transport[] = {{"to-start", Icon::ToStart},
                                   {"step-back", Icon::StepBack},
                                   {"play", playing_ ? Icon::Pause : Icon::Play, playing_, color::kGo},
                                   {"step-forward", Icon::StepForward},
                                   {"to-end", Icon::ToEnd}};
  x += ButtonGroup(ImVec2(x, by), px(31), button, transport, 5) + px(14);

  // The timecode: lit digits behind glass, set into the bar.
  {
    const float slate_height = px(18);
    const std::string now = FormatTimecode(doc_->playhead(), fps);
    const float well_w = SlateWidth(now, slate_height) + px(20);
    const ImVec2 well_min(x, by);
    const ImVec2 well_max(x + well_w, by + button);
    const ImU32 lit = recording_ ? color::kRecord : color::kAccent;
    Recessed(list, well_min, well_max, px(5), Hex(0x0C0C0C));
    DrawSlate(list, ImVec2(x + px(10), by + std::round((button - slate_height) * 0.5f)), slate_height, now, lit,
              Blend(Hex(0x0C0C0C), lit, 0.09f), lit);
    x += well_w + px(12);
    const std::string total = "of " + FormatTimecode(shot.length, fps);
    list->AddText(fonts_.caption, fonts_.caption->FontSize,
                  ImVec2(x, area.y + std::round((strip - fonts_.caption->FontSize) * 0.5f)), color::kTextFaint, total.c_str());
  }

  // Key button, right.
  {
    const Item* item = doc_->selected();
    const bool on_key = item && std::binary_search(item->keys.begin(), item->keys.end(), doc_->playhead());
    const std::string label = on_key ? "Remove key" : "Add key";
    const float cap = KeyCap(list, ImVec2(0, 0), "K", false);
    const float width = TextWidth(fonts_.body, label) + cap + px(48);
    const ImVec2 key_min(area.right() - px(10) - width, by);
    const ImVec2 key_max(area.right() - px(10), by + button);
    ImGui::SetCursorScreenPos(key_min);
    const bool clicked = ImGui::InvisibleButton("##key", ImVec2(width, button));
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    const int first = list->VtxBuffer.Size;
    SoftShadow(list, key_min, key_max, px(6), px(3), 120);
    ButtonFace(list, key_min, key_max, px(6), held ? Face::Held : hovered && item ? Face::Hover : Face::Rest);
    const float nudge = held ? Pixel() : 0.0f;
    DrawIcon(list, Icon::Key, ImVec2(key_min.x + px(15), key_min.y + button * 0.5f + nudge), px(13),
             item ? Tape(item->tape) : color::kTextFaint);
    list->AddText(fonts_.body, fonts_.body->FontSize,
                  ImVec2(key_min.x + px(28), key_min.y + std::round((button - fonts_.body->FontSize) * 0.5f) + nudge),
                  item ? color::kText : color::kTextFaint, label.c_str());
    KeyCap(list, ImVec2(key_max.x - cap - px(6), key_min.y + std::round((button - fonts_.caption->FontSize - px(4)) * 0.5f) + nudge), "K");
    if (!item) Fade(list, first, 0.55f);
    if (hovered && !item) Tooltip("Select something in the shot first", {});
    if (clicked) RunAction("key");
  }

  const float body_top = area.y + strip;
  const float body_height = area.h - strip;
  if (body_height < px(40)) return;

  // Tracks.
  const float header = layout_.left.w > 0 ? layout_.left.w : px(230);
  const float ruler = px(24);
  const float lane_x = area.x + header + px(12);
  const float lane_w = std::max(px(40), area.right() - px(18) - lane_x);
  const float length = static_cast<float>(std::max(1, shot.length));
  const auto frame_x = [&](int frame) { return std::round(lane_x + lane_w * static_cast<float>(frame) / length); };
  const auto x_frame = [&](float mouse_x) {
    return static_cast<int>(std::round((mouse_x - lane_x) / lane_w * length));
  };

  // The track names stand on a panel; the lanes lie below it, in the well, with the strip
  // above and the names beside them throwing a little shadow in.
  FillV(list, ImVec2(area.x, body_top), ImVec2(area.x + header, area.bottom()), color::kPanelTop, color::kPanelBottom);
  FillV(list, ImVec2(area.x + header, body_top), ImVec2(area.right(), body_top + ruler), Hex(0x1E1E1E), color::kBase);
  HLine(list, area.x, area.right(), body_top, color::kSeam);
  EdgeShadow(list, ImVec2(area.x, body_top + Pixel()), ImVec2(area.right(), body_top + px(7)), Side::Top, 70);
  HLine(list, area.x, area.right(), body_top + ruler, color::kSeam);
  VLine(list, area.x + header, body_top, area.bottom(), color::kSeam);
  VLine(list, area.x + header - Pixel(), body_top, area.bottom(), Hex(0xFFFFFF, 9));

  // Ruler: labels at a step that keeps them apart.
  {
    const float per_frame = lane_w / length;
    // Whole seconds unless the shot is short enough to show single frames.
    const int steps[] = {1, 2, 5, 10, fps, fps * 2, fps * 5, fps * 10, fps * 30, fps * 60, fps * 300};
    int step = steps[10];
    const bool show_frames = static_cast<float>(fps) * per_frame >= px(360);
    for (const int candidate : steps) {
      if (candidate < fps && !show_frames) continue;
      if (candidate > 0 && static_cast<float>(candidate) * per_frame >= px(64)) {
        step = candidate;
        break;
      }
    }
    const int minor = step % 4 == 0 && static_cast<float>(step / 4) * per_frame >= px(7) ? step / 4 : step % 2 == 0 ? step / 2 : step;
    for (int frame = 0; frame <= shot.length; frame += std::max(1, minor)) {
      const bool major = frame % step == 0;
      const float tx = frame_x(frame);
      VLine(list, tx, body_top + ruler - (major ? px(9) : px(4)), body_top + ruler, major ? color::kLineStrong : color::kLine);
      if (major && tx < lane_x + lane_w - px(30)) {
        char label[24];
        if (step % fps == 0) {
          std::snprintf(label, sizeof(label), "%d s", frame / fps);
        } else {
          std::snprintf(label, sizeof(label), "%d:%02d", frame / fps, frame % fps);
        }
        list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(tx + px(5), body_top + px(3)), color::kTextFaint, label);
      }
    }
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(area.x + px(14), body_top + px(5)), color::kTextFaint, "Tracks");

    // Scrub by dragging in the ruler.
    ImGui::SetCursorScreenPos(ImVec2(area.x + header, body_top));
    ImGui::InvisibleButton("##ruler", ImVec2(area.w - header, ruler));
    if (ImGui::IsItemActive()) {
      StopPlayback();
      doc_->SetPlayhead(x_frame(ImGui::GetIO().MousePos.x));
    }
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
  }

  // Rows scroll; the ruler does not.
  const float rows_top = body_top + ruler + 1;
  const float rows_height = area.bottom() - rows_top;
  ImGui::SetCursorScreenPos(ImVec2(area.x, rows_top));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
  ImGui::BeginChild("##tracks", ImVec2(area.w, rows_height), false);
  ImDrawList* rows = ImGui::GetWindowDrawList();
  const float row = px(28);
  for (const Item& item : shot.items) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool current = item.id == doc_->selected_id();
    ImGui::PushID(item.id);
    if (ImGui::InvisibleButton("##head", ImVec2(header, row))) doc_->Select(item.id);
    const bool head_hovered = ImGui::IsItemHovered();
    ImGui::SameLine(0, 0);
    ImGui::InvisibleButton("##lane", ImVec2(area.w - header, row));
    if (ImGui::IsItemActivated()) doc_->Select(item.id);
    if (ImGui::IsItemActive()) {
      StopPlayback();
      doc_->SetPlayhead(x_frame(ImGui::GetIO().MousePos.x));
    }
    const bool lane_hovered = ImGui::IsItemHovered();
    ImGui::PopID();

    // The name plate, on the panel.
    RowPlate(rows, ImVec2(at.x + px(6), at.y + px(1)), ImVec2(at.x + header - px(6), at.y + row - px(1)), current,
             head_hovered || lane_hovered);
    TapeStrip(rows, ImVec2(at.x + px(14), at.y + px(8)), ImVec2(at.x + px(19), at.y + row - px(8)),
              Tape(item.tape, item.hidden ? 110u : 255u), px(1.5f));
    DrawIcon(rows, KindIcon(item.kind), ImVec2(at.x + px(34), at.y + row * 0.5f), px(15), item.hidden ? color::kTextFaint : color::kTextDim);
    DrawTextFit(rows, fonts_.body, ImVec2(at.x + px(50), at.y + std::round((row - fonts_.body->FontSize) * 0.5f)),
                header - px(62), item.hidden ? color::kTextFaint : current ? color::kText : Hex(0xC8C8C8), item.name);

    // The lane, in the well.
    const ImVec2 lane_min(area.x + header + Pixel(), at.y);
    const ImVec2 lane_max(area.right(), at.y + row);
    if (current) {
      rows->AddRectFilled(lane_min, lane_max, Hex(0x1D1D1D));
    } else if (head_hovered || lane_hovered) {
      rows->AddRectFilled(lane_min, lane_max, Hex(0x181818));
    }
    HLine(rows, lane_min.x, lane_max.x, at.y + row - Pixel(), Hex(0x0B0B0B));

    const uint32_t strength = item.hidden ? 70u : 255u;
    for (const Clip& clip : item.clips) {
      // A clip is a block lying in the lane: its tape colour, darkened, lit along the top.
      const float x0 = frame_x(clip.start);
      const float x1 = std::max(x0 + px(4), frame_x(clip.start + clip.length) - 1);
      const ImVec2 clip_min(x0, at.y + px(5));
      const ImVec2 clip_max(x1, at.y + row - px(5));
      const ImU32 tape = Tape(item.tape);
      const int first = rows->VtxBuffer.Size;
      SoftShadow(rows, clip_min, clip_max, px(3), px(2), 110);
      Raised(rows, clip_min, clip_max, px(3), Blend(Hex(0x2A2A2A), tape, 0.42f), Blend(Hex(0x202020), tape, 0.30f));
      rows->AddRectFilled(clip_min, ImVec2(x0 + px(3), clip_max.y), tape, px(3), ImDrawFlags_RoundCornersLeft);
      rows->PushClipRect(ImVec2(x0, at.y), ImVec2(x1 - px(4), at.y + row), true);
      rows->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(x0 + px(9), at.y + std::round((row - fonts_.caption->FontSize) * 0.5f)),
                    color::kText, clip.label.c_str());
      rows->PopClipRect();
      if (strength != 255u) Fade(rows, first, static_cast<float>(strength) / 255.0f);
    }
    for (const int key : item.keys) {
      // A key is a small lit diamond with a dark rim, so it reads on a clip and on the lane.
      const ImVec2 c(frame_x(key), at.y + row * 0.5f);
      const float r = px(5);
      const bool here = key == doc_->playhead() && current;
      const ImU32 fill = here ? color::kText : Tape(item.tape, item.hidden ? 130u : 255u);
      rows->AddQuadFilled(ImVec2(c.x, c.y - r - 1), ImVec2(c.x + r + 1, c.y), ImVec2(c.x, c.y + r + 1), ImVec2(c.x - r - 1, c.y),
                          Hex(0x080808));
      rows->AddQuadFilled(ImVec2(c.x, c.y - r + 1), ImVec2(c.x + r - 1, c.y), ImVec2(c.x, c.y + r - 1), ImVec2(c.x - r + 1, c.y), fill);
      rows->AddTriangleFilled(ImVec2(c.x, c.y - r + 1), ImVec2(c.x + r - 1, c.y), ImVec2(c.x - r + 1, c.y), Hex(0xFFFFFF, 46));
    }
  }
  // Playhead through the rows.
  const float head_x = frame_x(doc_->playhead());
  const ImVec2 clip_min = ImGui::GetWindowPos();
  const float head_w = std::max(1.0f, std::round(s_));
  rows->PushClipRect(ImVec2(area.x + header, clip_min.y), ImVec2(area.right(), clip_min.y + rows_height), true);
  rows->AddRectFilled(ImVec2(head_x - head_w * 2.5f, clip_min.y), ImVec2(head_x + head_w * 2.5f, clip_min.y + rows_height),
                      WithAlpha(color::kAccent, 26));
  rows->AddLine(ImVec2(head_x, clip_min.y), ImVec2(head_x, clip_min.y + rows_height), color::kAccent, head_w);
  rows->PopClipRect();
  ImGui::EndChild();
  ImGui::PopStyleVar();

  // Playhead cap in the ruler.
  list->AddLine(ImVec2(head_x, body_top + px(4)), ImVec2(head_x, rows_top), color::kAccent, head_w);
  const float cap = px(6);
  Glow(list, ImVec2(head_x - cap, body_top + px(3)), ImVec2(head_x + cap, body_top + px(14)), px(2), px(6), color::kAccent, 60);
  const ImVec2 points[5] = {{head_x - cap, body_top + px(3)},
                            {head_x + cap, body_top + px(3)},
                            {head_x + cap, body_top + px(11)},
                            {head_x, body_top + px(18)},
                            {head_x - cap, body_top + px(11)}};
  list->AddConvexPolyFilled(points, 5, color::kAccent);
  list->AddLine(ImVec2(head_x - cap + Pixel(), body_top + px(3) + Pixel() * 0.5f),
                ImVec2(head_x + cap - Pixel(), body_top + px(3) + Pixel() * 0.5f), Hex(0xFFFFFF, 110), Pixel());
}

}  // namespace bf6d::ui
