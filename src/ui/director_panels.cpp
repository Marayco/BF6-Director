// The three panels around the picture: the outliner, the properties, the timeline.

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

using Page = DirectorUi::Page;

ImVec2 Min(const Rect& r) { return ImVec2(r.x, r.y); }
ImVec2 Max(const Rect& r) { return ImVec2(r.right(), r.bottom()); }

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

// A key: a small lit diamond with a dark rim, so it reads on any lane.
void KeyDiamond(ImDrawList* list, ImVec2 c, float r, ImU32 fill) {
  list->AddQuadFilled(ImVec2(c.x, c.y - r - 1), ImVec2(c.x + r + 1, c.y), ImVec2(c.x, c.y + r + 1), ImVec2(c.x - r - 1, c.y),
                      Hex(0x080808));
  list->AddQuadFilled(ImVec2(c.x, c.y - r + 1), ImVec2(c.x + r - 1, c.y), ImVec2(c.x, c.y + r - 1), ImVec2(c.x - r + 1, c.y), fill);
  list->AddTriangleFilled(ImVec2(c.x, c.y - r + 1), ImVec2(c.x + r - 1, c.y), ImVec2(c.x - r + 1, c.y), Hex(0xFFFFFF, 46));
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

// Faint text that wraps inside the current column.
void Note(ImFont* font, float x, float y, float width, const char* text) {
  ImGui::SetCursorScreenPos(ImVec2(x, y));
  ImGui::PushFont(font);
  ImGui::PushStyleColor(ImGuiCol_Text, color::kTextFaint);
  ImGui::PushTextWrapPos(x + width - ImGui::GetWindowPos().x);
  ImGui::TextUnformatted(text);
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
  ImGui::PopFont();
}

std::string KeyCount(size_t keys) {
  if (keys == 0) return "No keys";
  return keys == 1 ? "1 key" : std::to_string(keys) + " keys";
}

// What each page shows. A row appears only when the host can reach its value; a row that
// `needs` a switch is dimmed while that switch is off.
struct KnobRow {
  Page page;
  const char* section;
  Knob knob;
  const char* label;
  float low;
  float high;
  const char* format;   // null: a switch
  Knob needs;
};

constexpr Knob kNone = Knob::Count;
const KnobRow kRows[] = {
    {Page::Camera, "Lens", Knob::CameraFov, "Field of view", 5.0f, 150.0f, "%.0f\xC2\xB0", kNone},
    {Page::Camera, "Lens", Knob::CameraRoll, "Roll", -180.0f, 180.0f, "%.1f\xC2\xB0", kNone},
    {Page::Camera, "Flight", Knob::FlySpeed, "Fly speed", 0.5f, 50.0f, "%.1f m/s", kNone},
    {Page::Look, "Picture", Knob::LookBrightness, "Brightness", -1.0f, 1.0f, "%+.2f", kNone},
    {Page::Look, "Picture", Knob::LookFade, "Fade to black", 0.0f, 1.0f, "%.2f", kNone},
    {Page::Look, "Exposure", Knob::LookExposureFixed, "Fixed exposure", 0, 0, nullptr, kNone},
    {Page::Look, "Exposure", Knob::LookExposure, "Exposure", -6.0f, 6.0f, "%+.1f EV", Knob::LookExposureFixed},
    {Page::Look, "Depth of field", Knob::LookDof, "Depth of field", 0, 0, nullptr, kNone},
    {Page::Look, "Depth of field", Knob::LookDofFocus, "Focus distance", 0.1f, 200.0f, "%.1f m", Knob::LookDof},
    {Page::Look, "Depth of field", Knob::LookDofBlur, "Blur", 0.0f, 2.0f, "%.2f", Knob::LookDof},
    {Page::Look, "Lens effects", Knob::LookBloom, "Bloom", 0, 0, nullptr, kNone},
    {Page::Look, "Lens effects", Knob::LookVignette, "Vignette", 0, 0, nullptr, kNone},
    {Page::Look, "Lens effects", Knob::LookGrain, "Film grain", 0, 0, nullptr, kNone},
    {Page::World, "Time", Knob::WorldFrozen, "Frozen", 0, 0, nullptr, kNone},
    {Page::World, "Time", Knob::WorldSpeed, "Speed", 0.0f, 2.0f, "%.2f\xC3\x97", kNone},
};

}  // namespace

// --- left: the outliner ----------------------------------------------------------------------

bool DirectorUi::SectionHeader(const char* title, bool with_add, const char* add_tip) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float width = ImGui::GetContentRegionAvail().x;
  const float height = px(34);
  ImDrawList* list = ImGui::GetWindowDrawList();
  DrawTextFit(list, fonts_.caption, ImVec2(at.x + px(14), at.y + px(13)), width - px(52), color::kTextFaint, title);
  bool clicked = false;
  if (with_add) {
    clicked = IconButton(title, Icon::Plus, ImVec2(at.x + width - px(34), at.y + px(6)), px(24), add_tip, {});
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + height));
  ImGui::Dummy(ImVec2(width, 0));
  return clicked;
}

void DirectorUi::DrawOutliner() {
  const Rect& panel = layout_.left;
  if (panel.w <= 0 || panel.h <= 0) return;
  PanelBody(ImGui::GetWindowDrawList(), panel, true);

  ImGui::SetCursorScreenPos(Min(panel));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
  ImGui::BeginChild("##outliner", ImVec2(panel.w - 1, panel.h), false);
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float width = ImGui::GetContentRegionAvail().x;
  const int fps = std::max(1, doc_->film().fps);
  const Item* in_use = Camera();

  // Cameras.
  if (SectionHeader("Cameras", true, "Add a camera")) RunAction("add-camera");
  int cameras = 0;
  for (const Item& item : doc_->shot().items) cameras += item.kind == ItemKind::Camera ? 1 : 0;
  int remove = 0;
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Camera) continue;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = px(42);
    ImGui::PushID(item.id);
    if (ImGui::InvisibleButton("##camera", ImVec2(width, height))) {
      doc_->Select(item.id);
      page_ = Page::Camera;
    }
    ImGui::SetItemAllowOverlap();
    const bool hovered = ImGui::IsMouseHoveringRect(at, ImVec2(at.x + width, at.y + height));
    const bool current = in_use && item.id == in_use->id;
    RowPlate(list, ImVec2(at.x + px(6), at.y + px(1)), ImVec2(at.x + width - px(6), at.y + height - px(1)), current, hovered);
    TapeStrip(list, ImVec2(at.x + px(14), at.y + px(10)), ImVec2(at.x + px(19), at.y + height - px(10)), Tape(item.tape),
              px(1.5f));
    DrawIcon(list, Icon::Camera, ImVec2(at.x + px(36), at.y + height * 0.5f), px(17), current ? color::kText : color::kTextDim);
    const float text_x = at.x + px(54);
    const float room = width - (text_x - at.x) - (hovered && cameras > 1 ? px(40) : px(12));
    DrawTextFit(list, fonts_.body, ImVec2(text_x, at.y + px(5)), room, current ? color::kText : Hex(0xD0D0D0), item.name);
    DrawTextFit(list, fonts_.caption, ImVec2(text_x, at.y + px(6) + fonts_.body->FontSize + px(1)), room, color::kTextFaint,
                KeyCount(item.keys.size()));
    if (hovered && cameras > 1) {
      if (IconButton("remove", Icon::Close, ImVec2(at.x + width - px(36), at.y + std::round((height - px(24)) * 0.5f)), px(24),
                     "Remove " + item.name, {})) {
        remove = item.id;
      }
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + height));
    ImGui::Dummy(ImVec2(width, 0));
  }
  if (remove) RemoveCamera(remove);

  // The keys of the camera in use.
  ImGui::Dummy(ImVec2(width, px(8)));
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    EtchH(list, at.x + px(14), at.x + width - px(14), at.y);
  }
  in_use = Camera();
  if (!in_use) {
    ImGui::EndChild();
    ImGui::PopStyleVar();
    return;
  }
  const std::string heading = "Keys of " + in_use->name;
  SectionHeader(heading.c_str(), false, nullptr);
  const Item camera = *in_use;   // a copy: removing a key below changes the document
  int remove_key = -1;
  for (size_t i = 0; i < camera.keys.size(); ++i) {
    const int frame = camera.keys[i];
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = px(30);
    ImGui::PushID(frame);
    if (ImGui::InvisibleButton("##key", ImVec2(width, height))) {
      StopPlayback();
      doc_->SetPlayhead(frame);
    }
    ImGui::SetItemAllowOverlap();
    const bool hovered = ImGui::IsMouseHoveringRect(at, ImVec2(at.x + width, at.y + height));
    const bool here = frame == doc_->playhead();
    RowPlate(list, ImVec2(at.x + px(6), at.y + px(1)), ImVec2(at.x + width - px(6), at.y + height - px(1)), here, hovered);
    if (here) {
      // Where you are: a lit amber bar.
      const ImVec2 bar_min(at.x + px(6), at.y + px(8));
      const ImVec2 bar_max(at.x + px(9), at.y + height - px(8));
      Glow(list, bar_min, bar_max, px(1.5f), px(5), color::kAccent, 70);
      list->AddRectFilled(bar_min, bar_max, color::kAccent, px(1.5f));
    }
    KeyDiamond(list, ImVec2(at.x + px(24), at.y + height * 0.5f), px(5), Tape(camera.tape));
    const std::string number = std::to_string(i + 1);
    list->AddText(fonts_.caption, fonts_.caption->FontSize,
                  ImVec2(at.x + px(36), at.y + std::round((height - fonts_.caption->FontSize) * 0.5f)), color::kTextFaint,
                  number.c_str());
    list->AddText(fonts_.body, fonts_.body->FontSize,
                  ImVec2(at.x + px(54), at.y + std::round((height - fonts_.body->FontSize) * 0.5f)),
                  here ? color::kText : Hex(0xD0D0D0), FormatTimecode(frame, fps).c_str());
    if (hovered) {
      if (IconButton("remove", Icon::Close, ImVec2(at.x + width - px(34), at.y + std::round((height - px(22)) * 0.5f)), px(22),
                     "Remove this key", "Del")) {
        remove_key = frame;
      }
    } else if (i < camera.views.size()) {
      const std::string lens = Format("%.0f\xC2\xB0", camera.views[i].fov);
      list->AddText(fonts_.caption, fonts_.caption->FontSize,
                    ImVec2(at.x + width - px(16) - TextWidth(fonts_.caption, lens),
                           at.y + std::round((height - fonts_.caption->FontSize) * 0.5f)),
                    color::kTextFaint, lens.c_str());
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + height));
    ImGui::Dummy(ImVec2(width, 0));
  }
  if (remove_key >= 0) {
    if (doc_->RemoveKey(camera.id, remove_key)) Notify("Key removed. Ctrl+Z brings it back.", 1);
  }
  if (camera.keys.empty()) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    Note(fonts_.caption, at.x + px(14), at.y + px(2), width - px(28),
         "No keys yet. Tab flies the camera: find a view and click the middle mouse button, or come back with Tab "
         "and press K.");
  }
  ImGui::Dummy(ImVec2(width, px(12)));
  ImGui::EndChild();
  ImGui::PopStyleVar();
}

// --- right: properties -----------------------------------------------------------------------

float DirectorUi::PageStrip(ImVec2 pos, float width) {
  struct Tab {
    Page page;
    Icon icon;
    const char* label;
  };
  static const Tab tabs[] = {{Page::Camera, Icon::Camera, "Camera"}, {Page::Look, Icon::Look, "Look"}, {Page::World, Icon::World, "World"}};
  const float height = px(32);
  const float cell = std::floor(width / 3.0f);
  ImDrawList* list = ImGui::GetWindowDrawList();
  Recessed(list, pos, ImVec2(pos.x + cell * 3.0f, pos.y + height), px(7), color::kInset);
  for (int i = 0; i < 3; ++i) {
    const Tab& tab = tabs[i];
    const ImVec2 min(pos.x + cell * static_cast<float>(i), pos.y);
    ImGui::SetCursorScreenPos(min);
    ImGui::PushID(i);
    const bool clicked = ImGui::InvisibleButton("##page", ImVec2(cell, height));
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    if (clicked) page_ = tab.page;
    const bool on = page_ == tab.page;
    if (on) {
      const ImVec2 thumb_min(min.x + px(2), min.y + px(2));
      const ImVec2 thumb_max(min.x + cell - px(2), min.y + height - px(2));
      SoftShadow(list, thumb_min, thumb_max, px(5), px(3), 130);
      Raised(list, thumb_min, thumb_max, px(5), Hex(0x505050), Hex(0x3E3E3E));
    }
    const ImU32 colour = on || hovered ? color::kText : color::kTextDim;
    const float label_width = TextWidth(fonts_.body, tab.label);
    const float icon = px(15);
    const float total = icon + px(7) + label_width;
    const float x = std::round(min.x + (cell - total) * 0.5f);
    DrawIcon(list, tab.icon, ImVec2(x + icon * 0.5f, min.y + height * 0.5f), icon, on ? color::kAccent : colour);
    list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(x + icon + px(7), min.y + std::round((height - fonts_.body->FontSize) * 0.5f)),
                  colour, tab.label);
  }
  return height;
}

// A section of a page: a groove, its title, and a reset that puts the game's own values back.
bool DirectorUi::Section(const char* title, bool with_reset) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  ImDrawList* list = ImGui::GetWindowDrawList();
  EtchH(list, at.x, at.x + row_width_, at.y + px(10));
  list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(at.x, at.y + px(20)), color::kTextFaint, title);
  bool clicked = false;
  if (with_reset) {
    const char* label = "Reset";
    const float width = TextWidth(fonts_.caption, label) + px(12);
    const ImVec2 min(at.x + row_width_ - width, at.y + px(16));
    ImGui::SetCursorScreenPos(min);
    ImGui::PushID(title);
    clicked = ImGui::InvisibleButton("##reset", ImVec2(width, fonts_.caption->FontSize + px(8)));
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    if (hovered) list->AddRectFilled(min, ImVec2(min.x + width, min.y + fonts_.caption->FontSize + px(8)), color::kRaised, px(4));
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(min.x + px(6), min.y + px(4)),
                  hovered ? color::kText : color::kTextFaint, label);
    if (hovered) Tooltip(std::string("Put the game's own ") + title + " back", {});
  }
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(44)));
  ImGui::Dummy(ImVec2(row_width_, 0));
  return clicked;
}

// Draws the label and leaves the cursor at the control, with the control's width set.
void DirectorUi::RowLabel(const char* label) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float label_width = std::round(row_width_ * 0.42f);
  DrawTextFit(ImGui::GetWindowDrawList(), fonts_.body, ImVec2(at.x, at.y + std::round((px(28) - fonts_.body->FontSize) * 0.5f)),
              label_width - px(8), color::kTextDim, label);
  ImGui::SetCursorScreenPos(ImVec2(at.x + label_width, at.y));
  ImGui::SetNextItemWidth(row_width_ - label_width);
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
  ImGui::PopID();
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float t = std::max(0.0f, std::min(1.0f, (*value - low) / (high - low)));
  // The value is read as text. How far along its range it is shows as a lit line in a groove
  // along the bottom of the well, where it can never run through the digits.
  Recessed(list, box_min, box_max, px(5), hovered || active ? color::kInsetHover : color::kInset);
  const float inset = px(6);
  const float groove_y = box_max.y - px(6);
  const float groove_h = std::max(2.0f, px(2));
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

void DirectorUi::DrawPage(Page page) {
  ImDrawList* list = ImGui::GetWindowDrawList();

  if (page == Page::Camera) {
    const Item* camera = Camera();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (!camera) {
      Note(fonts_.body, at.x, at.y, row_width_, "No camera. Add one with the plus in the outliner.");
      return;
    }
    // Header: tape and name, then how many keys it has.
    TapeStrip(list, ImVec2(at.x, at.y + px(4)), ImVec2(at.x + px(5), at.y + px(46)), Tape(camera->tape), px(1.5f));
    ImGui::PushFont(fonts_.title);
    std::string name = camera->name;
    const int id = camera->id;
    const std::string old_name = camera->name;
    if (TitleField("##name", &name, ImVec2(at.x + px(12), at.y + px(1)), row_width_ - px(12), px(30), px(6), px(5)) &&
        !name.empty()) {
      if (Item* item = doc_->EditItem(id, "Rename " + old_name, "name")) item->name = name;
    }
    if (ImGui::IsItemDeactivated()) doc_->EndGesture();
    ImGui::PopFont();
    if (const Item* now = Camera()) {
      list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(at.x + px(18), at.y + px(32)), color::kTextFaint,
                    KeyCount(now->keys.size()).c_str());
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(52)));
    ImGui::Dummy(ImVec2(row_width_, 0));
  }

  bool any = false;
  const char* section = nullptr;
  for (const KnobRow& row : kRows) {
    if (row.page != page || !host_->Has(row.knob)) continue;
    if (!section || std::strcmp(section, row.section) != 0) {
      section = row.section;
      if (Section(section, true)) {
        for (const KnobRow& other : kRows) {
          if (other.page == page && std::strcmp(other.section, section) == 0 && host_->Has(other.knob)) host_->Reset(other.knob);
        }
      }
    }
    any = true;
    const bool live = row.needs == kNone || (host_->Has(row.needs) && host_->Get(row.needs) > 0.5f);
    const int first = list->VtxBuffer.Size;
    ImGui::BeginDisabled(!live);
    if (row.format) {
      float value = host_->Get(row.knob);
      if (SliderField(row.label, &value, row.low, row.high, Format(row.format, value))) host_->Set(row.knob, value);
    } else {
      bool on = host_->Get(row.knob) > 0.5f;
      if (ToggleField(row.label, &on)) host_->Set(row.knob, on ? 1.0f : 0.0f);
    }
    ImGui::EndDisabled();
    if (!live) Fade(list, first, 0.4f);
  }
  if (!any && page != Page::Camera) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    Note(fonts_.body, at.x, at.y + px(6), row_width_,
         page == Page::Look ? "None of the game's picture settings can be reached yet."
                            : "None of the world's settings can be reached yet.");
  }
}

void DirectorUi::DrawProperties() {
  const Rect& panel = layout_.right;
  if (panel.w <= 0 || panel.h <= 0) return;
  PanelBody(ImGui::GetWindowDrawList(), panel, false);

  // The page strip stays put; the page under it scrolls.
  const float pad = px(14);
  const float strip_y = panel.y + px(12);
  const float strip = PageStrip(ImVec2(panel.x + pad, strip_y), panel.w - pad * 2);
  const float top = strip_y + strip + px(4);
  if (panel.bottom() - top < px(40)) return;

  ImGui::SetCursorScreenPos(ImVec2(panel.x + 1, top));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
  ImGui::BeginChild("##properties", ImVec2(panel.w - 1, panel.bottom() - top), false);
  row_width_ = panel.w - 1 - pad * 2 - (ImGui::GetScrollMaxY() > 0 ? ImGui::GetStyle().ScrollbarSize : 0.0f);
  ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x + pad, ImGui::GetCursorScreenPos().y + px(10)));
  ImGui::BeginGroup();
  ImGui::PushID(static_cast<int>(page_));
  DrawPage(page_);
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
  const bool playing = doc_->playing();
  const GroupButton transport[] = {{"to-start", Icon::ToStart},
                                   {"step-back", Icon::StepBack},
                                   {"play", playing ? Icon::Pause : Icon::Play, playing, color::kGo},
                                   {"step-forward", Icon::StepForward},
                                   {"to-end", Icon::ToEnd}};
  x += ButtonGroup(ImVec2(x, by), px(31), button, transport, 5) + px(14);

  // The timecode: lit digits behind glass, set into the bar.
  {
    const float slate_height = std::max(14.0f, px(18));
    const std::string now = FormatTimecode(doc_->playhead(), fps);
    const float well_w = SlateWidth(now, slate_height) + px(20);
    const ImVec2 well_min(x, by);
    const ImVec2 well_max(x + well_w, by + button);
    const ImU32 lit = color::kAccent;
    Recessed(list, well_min, well_max, px(5), Hex(0x0C0C0C));
    DrawSlate(list, ImVec2(x + px(10), by + std::round((button - slate_height) * 0.5f)), slate_height, now, lit,
              Blend(Hex(0x0C0C0C), lit, 0.08f), WithAlpha(lit, 34));
    x += well_w + px(10);
  }

  // The length, typed as timecode, frames or seconds.
  {
    const char* of = "of";
    list->AddText(fonts_.caption, fonts_.caption->FontSize,
                  ImVec2(x, area.y + std::round((strip - fonts_.caption->FontSize) * 0.5f)), color::kTextFaint, of);
    x += TextWidth(fonts_.caption, of) + px(8);
    if (!length_active_) strncpy_s(length_text_, FormatTimecode(shot.length, fps).c_str(), _TRUNCATE);
    const float width = TextWidth(fonts_.body, "00:00:00:00") + px(18);
    const ImVec2 well_min(x, by);
    const ImVec2 well_max(x + width, by + button);
    Recessed(list, well_min, well_max, px(5),
             length_active_ || ImGui::IsMouseHoveringRect(well_min, well_max) ? color::kInsetHover : color::kInset);
    ImGui::SetCursorScreenPos(well_min);
    PushWellStyle(px(8), button);
    ImGui::PushStyleColor(ImGuiCol_Text, color::kTextDim);
    ImGui::SetNextItemWidth(width);
    ImGui::InputText("##length", length_text_, sizeof(length_text_), ImGuiInputTextFlags_AutoSelectAll);
    ImGui::PopStyleColor();
    PopWellStyle();
    length_active_ = ImGui::IsItemActive();
    if (length_active_) FocusRim(list, well_min, well_max, px(5));
    if (ImGui::IsItemHovered() && !length_active_) Tooltip("Length of the film: timecode, frames (600) or seconds (10.0)", {});
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      int64_t frames = 0;
      int last_key = -1;
      for (const Item& item : shot.items) {
        if (!item.keys.empty()) last_key = std::max(last_key, item.keys.back());
      }
      if (!ParseTimecode(length_text_, fps, &frames) || frames < 1 || frames > static_cast<int64_t>(fps) * 60 * 60) {
        Notify("That is not a length. Type timecode (00:00:10:00), frames (600) or seconds (10.0).", 2);
      } else if (frames <= last_key) {
        Notify("A key is at " + FormatTimecode(last_key, fps) + ". Move or remove it first.", 2);
      } else if (frames != shot.length) {
        doc_->EditShot("Change length")->length = static_cast<int>(frames);
        doc_->SetPlayhead(doc_->playhead());
      }
    }
  }

  // Key button, right: what K does here.
  {
    const int state = KeyState();
    const char* label = state == 3 ? "Remove key" : state == 2 ? "Update key" : "Add key";
    const Item* camera = Camera();
    const float cap = KeyCap(list, ImVec2(0, 0), "K", false);
    const float width = TextWidth(fonts_.body, "Remove key") + cap + px(48);
    const ImVec2 key_min(area.right() - px(10) - width, by);
    const ImVec2 key_max(area.right() - px(10), by + button);
    ImGui::SetCursorScreenPos(key_min);
    const bool clicked = ImGui::InvisibleButton("##key", ImVec2(width, button));
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    const int first = list->VtxBuffer.Size;
    SoftShadow(list, key_min, key_max, px(6), px(3), 120);
    ButtonFace(list, key_min, key_max, px(6), held ? Face::Held : hovered && state ? Face::Hover : Face::Rest);
    const float nudge = held ? Pixel() : 0.0f;
    DrawIcon(list, Icon::Key, ImVec2(key_min.x + px(15), key_min.y + button * 0.5f + nudge), px(13),
             camera ? Tape(camera->tape) : color::kTextFaint);
    list->AddText(fonts_.body, fonts_.body->FontSize,
                  ImVec2(key_min.x + px(28), key_min.y + std::round((button - fonts_.body->FontSize) * 0.5f) + nudge),
                  state ? color::kText : color::kTextFaint, label);
    KeyCap(list, ImVec2(key_max.x - cap - px(6), key_min.y + std::round((button - fonts_.caption->FontSize - px(4)) * 0.5f) + nudge), "K");
    if (!state) Fade(list, first, 0.55f);
    if (hovered) {
      Tooltip(state == 0   ? "Add a camera first"
              : state == 1 ? "Key the camera here with what it sees now"
              : state == 2 ? "The view has changed: key it anew here"
                           : "This key is what the camera sees: remove it",
              {});
    }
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
  const float length = static_cast<float>(std::max(1, shot.length - 1));
  const auto time_x = [&](double frame) { return std::round(lane_x + lane_w * static_cast<float>(frame) / length); };
  const auto frame_x = [&](int frame) { return time_x(static_cast<double>(frame)); };
  const auto x_frame = [&](float mouse_x) {
    return std::max(0, std::min(shot.length - 1, static_cast<int>(std::round((mouse_x - lane_x) / lane_w * length))));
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
    // Whole seconds unless the film is short enough to show single frames.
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
    for (int frame = 0; frame < shot.length; frame += std::max(1, minor)) {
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
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(area.x + px(14), body_top + px(5)), color::kTextFaint, "Cameras");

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
  const float row = px(30);
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const Item* in_use = Camera();
  for (const Item& item : shot.items) {
    if (item.kind != ItemKind::Camera) continue;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool current = in_use && item.id == in_use->id;
    ImGui::PushID(item.id);
    if (ImGui::InvisibleButton("##head", ImVec2(header, row))) doc_->Select(item.id);
    const bool head_hovered = ImGui::IsItemHovered();
    ImGui::SameLine(0, 0);
    ImGui::InvisibleButton("##lane", ImVec2(area.w - header, row));
    const bool lane_hovered = ImGui::IsItemHovered();
    // The key under the pointer, if any: it can be picked up and dragged to a new time.
    int under = -1;
    if (lane_hovered || ImGui::IsItemActivated()) {
      float best = px(7);
      for (const int key : item.keys) {
        const float distance = std::fabs(frame_x(key) - mouse.x);
        if (distance <= best) {
          best = distance;
          under = key;
        }
      }
    }
    if (ImGui::IsItemActivated()) {
      doc_->Select(item.id);
      StopPlayback();
      if (under >= 0) {
        drag_item_ = item.id;
        drag_key_ = under;
      }
    }
    if (ImGui::IsItemActive()) {
      StopPlayback();
      if (drag_item_ == item.id) {
        const int target = x_frame(mouse.x);
        if (target != drag_key_ && doc_->MoveKey(item.id, drag_key_, target, "drag-key")) drag_key_ = target;
        doc_->SetPlayhead(drag_key_);
      } else {
        doc_->SetPlayhead(x_frame(mouse.x));
      }
    }
    if (ImGui::IsItemDeactivated() && drag_item_ == item.id) {
      doc_->EndGesture();
      drag_item_ = 0;
    }
    const bool dragging = drag_item_ == item.id;
    if ((under >= 0 && lane_hovered) || dragging) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
      if (!dragging) Tooltip("Drag to retime this key", {});
    }
    ImGui::PopID();

    // The name plate, on the panel.
    RowPlate(rows, ImVec2(at.x + px(6), at.y + px(1)), ImVec2(at.x + header - px(6), at.y + row - px(1)), current,
             head_hovered || lane_hovered);
    TapeStrip(rows, ImVec2(at.x + px(14), at.y + px(8)), ImVec2(at.x + px(19), at.y + row - px(8)), Tape(item.tape), px(1.5f));
    DrawIcon(rows, Icon::Camera, ImVec2(at.x + px(34), at.y + row * 0.5f), px(15), current ? color::kText : color::kTextDim);
    DrawTextFit(rows, fonts_.body, ImVec2(at.x + px(50), at.y + std::round((row - fonts_.body->FontSize) * 0.5f)),
                header - px(62), current ? color::kText : Hex(0xC8C8C8), item.name);

    // The lane, in the well.
    const ImVec2 lane_min(area.x + header + Pixel(), at.y);
    const ImVec2 lane_max(area.right(), at.y + row);
    if (current) {
      rows->AddRectFilled(lane_min, lane_max, Hex(0x1D1D1D));
    } else if (head_hovered || lane_hovered) {
      rows->AddRectFilled(lane_min, lane_max, Hex(0x181818));
    }
    HLine(rows, lane_min.x, lane_max.x, at.y + row - Pixel(), Hex(0x0B0B0B));

    // Where the camera moves: a band from its first key to its last.
    const float cy = at.y + row * 0.5f;
    if (item.keys.size() >= 2) {
      const float x0 = frame_x(item.keys.front());
      const float x1 = frame_x(item.keys.back());
      rows->AddRectFilled(ImVec2(x0, cy - px(2)), ImVec2(x1, cy + px(2)), Tape(item.tape, current ? 120u : 70u), px(2));
    }
    for (const int key : item.keys) {
      const bool here = key == doc_->playhead() && current;
      const bool lifted = dragging && key == drag_key_;
      const float r = lifted || (key == under && lane_hovered) ? px(6.5f) : px(5.5f);
      KeyDiamond(rows, ImVec2(frame_x(key), cy), r, here || lifted ? color::kText : Tape(item.tape));
    }
  }

  // Playhead through the rows.
  const float head_x = time_x(doc_->time());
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
