// The Settings window: the keys, each one changeable, and the editor's own settings. A window of
// its own over the workspace, like the animation browser.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "imgui_internal.h"
#include "ui/director_ui.h"
#include "ui/ui_parts.h"

namespace bf6d::ui {
namespace {

// The sections of the Keys page, in the order the keymap lists its bindings.
struct ScopeText {
  KeyScope scope;
  const char* title;
  const char* note;
};
const ScopeText kScopes[] = {
    {KeyScope::Director, "Anywhere", "Over the editor and while flying."},
    {KeyScope::Flight, "While flying", "Hold the right mouse button to fly; these work then."},
    {KeyScope::Editor, "In the editor", "Over the editor, while no text field has the keyboard."},
};

// The sizes the editor can be, as shares of the size Windows gives apps on the game's screen
// (Display > Scale; core/settings_io.h EditorScaleFor).
const Choice kSizes[] = {
    {0.75f, "75%", "Smaller: more of the picture at a low resolution"},
    {0.9f, "90%", "A little smaller"},
    {1.0f, "100%", "The size Windows gives apps on this screen"},
    {1.15f, "115%", "A little larger"},
    {1.3f, "130%", "Larger"},
    {1.5f, "150%", "Largest: for a big screen seen from afar"},
};
constexpr int kSizeCount = static_cast<int>(sizeof(kSizes) / sizeof(kSizes[0]));

std::string Lower(std::string text) {
  for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

// Whether the search asks for a binding: its title or one of its keys holds the words.
bool Wanted(const KeyBinding& binding, const std::string& filter) {
  if (filter.empty()) return true;
  const std::string words = Lower(filter);
  if (Lower(binding.title).find(words) != std::string::npos) return true;
  for (const Chord& chord : binding.chords) {
    if (chord.key != 0 && Lower(ChordText(chord)).find(words) != std::string::npos) return true;
  }
  return false;
}

bool ModifierKey(int key) { return key == 0x10 || key == 0x11 || key == 0x12 || (key >= 0xA0 && key <= 0xA5); }

// Why a key cannot be given to a binding (core/keymap.h CanBind), in the words of the Keys page.
std::string WhyNot(const KeyBinding& binding, const Chord& chord) {
  if (chord.key == 0x5B || chord.key == 0x5C) return "The Windows keys belong to Windows.";
  if (ModifierKey(chord.key)) return "Ctrl, Shift and Alt on their own only fly. Hold one with another key.";
  if (chord.key == 0x09 && binding.scope == KeyScope::Editor) {
    return "Tab moves between the editor's text boxes, so it cannot be one of the editor's keys.";
  }
  return ChordText(chord) + " cannot be used here.";
}

}  // namespace

void DirectorUi::OpenSettingsWindow(SettingsPage page) {
  settings_window_open_ = true;
  settings_window_focus_ = true;
  settings_page_ = page;
  palette_open_ = false;
  shortcuts_open_ = false;
}

void DirectorUi::CaptureKey(const std::string& id, int slot) {
  const KeyBinding* binding = settings_.keys.Find(id);
  if (!binding || slot < 0 || slot > 1) return;
  capturing_key_ = id;
  capturing_slot_ = slot;
  reset_keys_armed_ = false;
  keys_note_ = "Press the new key for " + binding->title + ". Esc gives up.";
  keys_note_level_ = 0;
}

void DirectorUi::StopCapture() {
  if (capturing_key_.empty()) return;
  capturing_key_.clear();
  if (keys_note_level_ == 0) keys_note_.clear();
}

void DirectorUi::FollowSettings() {
  const uint64_t revision = host_->SettingsRevision();
  if (revision == settings_revision_) return;
  settings_revision_ = revision;
  settings_ = host_->GetSettings();
  ApplyKeys();
}

void DirectorUi::ApplyKeys() {
  for (Action& action : actions_) {
    if (const KeyBinding* binding = settings_.keys.Find(action.id)) {
      action.chords[0] = binding->chords[0];
      action.chords[1] = binding->chords[1];
    }
  }
}

void DirectorUi::ChangeSettings(const Settings& settings) {
  settings_ = settings;
  SetAccent(settings_.accent);   // the rest of this frame is drawn in it already
  std::string error;
  if (!host_->SetSettings(settings_, &error)) Notify("Settings work now but are not kept for next time: " + error, 2);
  // The host's revision is not taken as seen: a change made elsewhere (a command) while this one
  // was written would be missed. The next frame reads the settings back from the host instead,
  // which holds the latest: this change, or the one after it.
  ApplyKeys();
}

void DirectorUi::ReadCapturedKey() {
  if (capturing_key_.empty()) return;
  if (!settings_window_open_ || settings_page_ != SettingsPage::Keys) {
    StopCapture();
    return;
  }
  Chord chord;
  if (!host_->PressedChord(&chord)) return;
  if (chord.key == 0x1B) {   // Esc can never be a key of its own: it gives up
    StopCapture();
    return;
  }
  const KeyBinding* binding = settings_.keys.Find(capturing_key_);
  if (!binding) {
    StopCapture();
    return;
  }
  // A key held to fly is held on its own: the modifiers pressed with it are not part of it.
  if (binding->held && !ModifierKey(chord.key)) chord.ctrl = chord.shift = chord.alt = false;
  if (!CanBind(*binding, chord)) {
    keys_note_ = WhyNot(*binding, chord);   // and the wait goes on
    keys_note_level_ = 2;
    return;
  }
  Settings next = settings_;
  std::string taken;
  const std::string title = binding->title;
  next.keys.Set(capturing_key_, capturing_slot_, chord, &taken);
  captured_vk_ = chord.key;
  StopCapture();
  ChangeSettings(next);
  if (const KeyBinding* from = taken.empty() ? nullptr : settings_.keys.Find(taken)) {
    // One press does one thing: the key left the binding that had it.
    const bool none_left = from->chords[0].key == 0 && from->chords[1].key == 0;
    keys_note_ = title + ": " + ChordText(chord) + " (taken from " + from->title +
                 (none_left ? ", which has no key now)." : ").");
    keys_note_level_ = 2;
  } else {
    keys_note_ = title + ": " + ChordText(chord) + ".";
    keys_note_level_ = 1;
  }
}

// --- the window ------------------------------------------------------------------------------

void DirectorUi::DrawSettingsWindow() {
  if (!settings_window_open_) {
    StopCapture();
    reset_keys_armed_ = false;
    return;
  }
  Rect area;
  const bool room = BeginPopOut("##settings", "Settings", ImVec2(px(820), px(620)), ImVec2(px(560), px(380)),
                                &settings_window_open_, settings_window_focus_, &area);
  settings_window_focus_ = false;
  if (!room) {
    EndPopOut();
    return;
  }
  ImDrawList* list = ImGui::GetWindowDrawList();

  // The pages, down the left.
  struct PageText {
    SettingsPage page;
    const char* name;
  };
  static const PageText kPages[] = {{SettingsPage::Keys, "Keys"}, {SettingsPage::Editor, "Editor"}};
  const float pages = std::round(std::min(px(160), area.w * 0.26f));
  const float row = px(32);
  float y = area.y;
  for (const PageText& page : kPages) {
    ImGui::SetCursorScreenPos(ImVec2(area.x, y));
    ImGui::PushID(page.name);
    const bool clicked = ImGui::InvisibleButton("##page", ImVec2(pages, row));
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    const bool current = settings_page_ == page.page;
    RowPlate(list, ImVec2(area.x, y + px(1)), ImVec2(area.x + pages, y + row - px(1)), current, hovered);
    list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(area.x + px(12), y + std::round((row - fonts_.body->FontSize) * 0.5f)),
                  current ? color::Accent() : hovered ? color::kText : color::kTextDim, page.name);
    if (clicked && !current) {
      settings_page_ = page.page;
      StopCapture();
      reset_keys_armed_ = false;
    }
    y += row + px(2);
  }
  EtchV(list, area.x + pages + px(10), area.y, area.bottom());

  const float page_x = area.x + pages + px(22);
  const Rect page_area{page_x, area.y, area.right() - page_x, area.h};
  if (settings_page_ == SettingsPage::Keys) {
    DrawKeysPage(page_area);
  } else {
    DrawEditorPage(page_area);
  }
  EndPopOut();
}

void DirectorUi::DrawKeysPage(const Rect& area) {
  ImDrawList* list = ImGui::GetWindowDrawList();

  // The search, across the top.
  {
    const ImVec2 min(area.x, area.y);
    const float height = px(30);
    const ImVec2 max(area.right(), min.y + height);
    const bool active = ImGui::GetActiveID() == ImGui::GetID("##keys-search");
    Recessed(list, min, max, px(6), active || ImGui::IsMouseHoveringRect(min, max) ? color::kInsetHover : color::kInset);
    if (active) FocusRim(list, min, max, px(6));
    DrawIcon(list, Icon::Search, ImVec2(min.x + px(16), min.y + height * 0.5f), px(14), color::kTextDim);
    if (keys_filter_[0] == 0 && !active) {
      list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(min.x + px(30), min.y + std::round((height - fonts_.body->FontSize) * 0.5f)),
                    color::kTextFaint, "Search: fly, play, save, F3\xE2\x80\xA6");
    }
    ImGui::SetCursorScreenPos(ImVec2(min.x + px(22), min.y));
    PushWellStyle(px(8), height);
    ImGui::SetNextItemWidth(area.w - px(22));
    ImGui::InputText("##keys-search", keys_filter_, sizeof(keys_filter_));
    PopWellStyle();
  }

  // Along the bottom: what the last change did, and putting every key back.
  const float strip = px(40);
  const float list_top = area.y + px(40);
  const float list_bottom = area.bottom() - strip - px(8);
  {
    const float y = area.bottom() - px(32);
    const char* reset = reset_keys_armed_ ? "Press again to reset##every-key" : "Reset every key##every-key";
    const float width = DialogButtonWidth(reset);
    if (DialogButton(reset, ImVec2(area.right() - width, y), width, reset_keys_armed_ ? 2 : 0)) {
      if (reset_keys_armed_) {
        Settings next = settings_;
        next.keys.ResetAll();
        StopCapture();
        ChangeSettings(next);
        keys_note_ = "Every key is back to MGSV Director's.";
        keys_note_level_ = 1;
        reset_keys_armed_ = false;
      } else {
        reset_keys_armed_ = true;
      }
    }
    if (ImGui::IsItemHovered()) Tooltip("Puts every key back to MGSV Director's keys", "");
    const ImU32 colour = keys_note_level_ == 2 ? color::Accent() : keys_note_level_ == 1 ? color::kText : color::kTextDim;
    const std::string note =
        keys_note_.empty() ? std::string("Click a key, then press the new one. The \xC3\x97 beside a key takes it away.")
                           : keys_note_;
    DrawTextFit(list, fonts_.body, ImVec2(area.x, y + std::round((px(32) - fonts_.body->FontSize) * 0.5f)),
                area.w - width - px(16), keys_note_.empty() ? color::kTextFaint : colour, note);
  }

  if (list_bottom - list_top < px(40)) return;
  const ImVec2 lane_min(area.x, list_top);
  const ImVec2 lane_max(area.right(), list_bottom);
  Recessed(list, lane_min, lane_max, px(6), color::kInset);
  ImGui::SetCursorScreenPos(ImVec2(lane_min.x + px(6), lane_min.y + px(6)));
  ImGui::BeginChild("##keys", ImVec2(lane_max.x - lane_min.x - px(12), lane_max.y - lane_min.y - px(12)), false,
                    ImGuiWindowFlags_NoBackground);
  const float width = ImGui::GetContentRegionAvail().x;
  ImDrawList* rows = ImGui::GetWindowDrawList();
  bool clicked_a_key = false;
  bool any = false;
  for (const ScopeText& scope : kScopes) {
    bool header = false;
    for (const KeyBinding& binding : settings_.keys.bindings()) {
      if (binding.scope != scope.scope || !Wanted(binding, keys_filter_)) continue;
      if (!header) {
        // The section's name and where its keys work.
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float top = any ? px(12) : px(2);
        rows->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(at.x + px(8), at.y + top), color::kText, scope.title);
        const float title_width = TextWidth(fonts_.body, scope.title);
        DrawTextFit(rows, fonts_.caption, ImVec2(at.x + px(8) + title_width + px(10), at.y + top + px(2)),
                    width - title_width - px(26), color::kTextFaint, scope.note);
        ImGui::Dummy(ImVec2(width, top + fonts_.body->FontSize + px(8)));
        header = true;
        any = true;
      }
      clicked_a_key = DrawKeyRow(binding, width) || clicked_a_key;
    }
  }
  if (!any) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    Note(fonts_.body, at.x + px(8), at.y + px(8), width - px(16), "No key does that. Try other words.");
  }
  ImGui::EndChild();
  // A click anywhere else gives up waiting for a key. (Read on the release, as the slots' own
  // clicks are, so that a click on the slot that waits ends the wait rather than starting it
  // again.)
  if (!capturing_key_.empty() && !clicked_a_key && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) StopCapture();
}

bool DirectorUi::DrawKeyRow(const KeyBinding& binding, float width) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float height = px(34);
  const float slot_width = std::round(std::min(px(150), std::max(px(104), width * 0.22f)));
  const float reset_width = px(56);
  const float slots_x = at.x + width - reset_width - slot_width * 2 - px(8);
  const bool row_hovered = ImGui::IsMouseHoveringRect(at, ImVec2(at.x + width, at.y + height)) && ImGui::IsWindowHovered();
  const bool waiting = capturing_key_ == binding.id;
  if (row_hovered || waiting) list->AddRectFilled(ImVec2(at.x + px(2), at.y + px(1)), ImVec2(at.x + width - px(2), at.y + height - px(1)),
                                                  color::kRaised, px(5));
  DrawTextFit(list, fonts_.body, ImVec2(at.x + px(10), at.y + std::round((height - fonts_.body->FontSize) * 0.5f)),
              slots_x - at.x - px(18), row_hovered || waiting ? color::kText : color::kTextDim, binding.title);

  bool clicked_a_key = false;
  ImGui::PushID(binding.id.c_str());
  for (int slot = 0; slot < 2; ++slot) {
    const Chord chord = binding.chords[slot];
    const ImVec2 min(slots_x + (slot_width + px(4)) * static_cast<float>(slot), at.y + px(3));
    const ImVec2 max(min.x + slot_width, at.y + height - px(3));
    const bool this_one = waiting && capturing_slot_ == slot;
    // A key has a cross at its right end that takes it away; the rest of the slot waits for a
    // new key. (The right mouse button flies the camera in the game, so it cannot be used here.)
    const bool can_clear = chord.key != 0 && !this_one;
    const float cross = can_clear ? px(24) : 0.0f;
    const bool slot_hovered = ImGui::IsMouseHoveringRect(min, max) && ImGui::IsWindowHovered();
    ImGui::PushID(slot);
    ImGui::SetCursorScreenPos(min);
    const bool clicked = ImGui::InvisibleButton("##slot", ImVec2(max.x - min.x - cross, max.y - min.y));
    const bool hovered = ImGui::IsItemHovered();
    bool cleared = false;
    bool cross_hovered = false;
    if (can_clear) {
      ImGui::SetCursorScreenPos(ImVec2(max.x - cross, min.y));
      cleared = ImGui::InvisibleButton("##clear", ImVec2(cross, max.y - min.y));
      cross_hovered = ImGui::IsItemHovered();
    }
    ImGui::PopID();
    Recessed(list, min, max, px(5), slot_hovered || this_one ? color::kInsetHover : color::kInset);
    const float text_y = min.y + std::round((max.y - min.y - fonts_.caption->FontSize) * 0.5f);
    if (this_one) {
      FocusRim(list, min, max, px(5));
      DrawTextFit(list, fonts_.caption, ImVec2(min.x + px(9), text_y), max.x - min.x - px(14), color::Accent(),
                  "Press a key\xE2\x80\xA6");
    } else if (chord.key != 0) {
      KeyCap(list, ImVec2(min.x + px(6), text_y - px(3)), ChordText(chord));
      if (slot_hovered) {
        const ImVec2 c(max.x - cross * 0.5f, (min.y + max.y) * 0.5f);
        DrawIcon(list, Icon::Close, c, px(12), cross_hovered ? color::kText : color::kTextFaint);
      }
    } else {
      list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(min.x + px(9), text_y),
                    hovered ? color::kTextDim : WithAlpha(color::kTextFaint, 120), hovered ? "Add a key" : "\xE2\x80\x93");
    }
    if (cross_hovered) {
      Tooltip("Takes " + ChordText(chord) + " away", "");
    } else if (hovered && !this_one) {
      Tooltip(chord.key != 0 ? "Click, then press the new key" : "Click, then press a key", "");
    }
    if (cleared) {
      clicked_a_key = true;
      Settings next = settings_;
      next.keys.Clear(binding.id, slot);
      StopCapture();
      ChangeSettings(next);
      keys_note_ = binding.title + ": " + ChordText(chord) + " taken away.";
      keys_note_level_ = 1;
    } else if (clicked) {
      clicked_a_key = true;
      if (this_one) {
        StopCapture();
      } else {
        CaptureKey(binding.id, slot);
      }
    }
  }

  // Back to the default, when it is not at it.
  if (!settings_.keys.IsDefault(binding.id)) {
    const float caption_height = fonts_.caption->FontSize + px(8);
    if (CaptionButton("##reset", "Reset", ImVec2(at.x + width - px(4), at.y + std::round((height - caption_height) * 0.5f)),
                      "Back to MGSV Director's key")) {
      Settings next = settings_;
      next.keys.Reset(binding.id);
      StopCapture();
      ChangeSettings(next);
      keys_note_ = binding.title + ": back to " + ChordText(settings_.keys.Get(binding.id)) + ".";
      keys_note_level_ = 1;
      clicked_a_key = true;
    }
  }
  ImGui::PopID();
  ImGui::SetCursorScreenPos(at);
  ImGui::Dummy(ImVec2(width, height));
  return clicked_a_key;
}

bool DirectorUi::AccentField(const char* label, uint32_t* rgb) {
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float height = px(28);
  RowLabel(label);
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const float width = row_width_ - (box_min.x - at.x);
  const float cell = px(34);
  const float well_w = cell * static_cast<float>(kAccentChoiceCount);
  const float field_w = px(108);
  const float gap = px(10);
  // The field takes a line of its own under the swatches when the two do not fit side by side.
  const bool below = well_w + gap + field_w > width;
  ImDrawList* list = ImGui::GetWindowDrawList();
  bool changed = false;
  ImGui::PushID(label);

  // The swatches, in one well. The chosen one stands on a raised face that slides to the one
  // clicked, as in a row of choices; a colour of one's own raises none.
  Recessed(list, box_min, ImVec2(box_min.x + well_w, box_min.y + height), px(5), color::kInset);
  int chosen = -1;
  float hover[kAccentChoiceCount] = {};
  for (int i = 0; i < kAccentChoiceCount; ++i) {
    if (kAccentChoices[i].rgb == *rgb) chosen = i;
    ImGui::SetCursorScreenPos(ImVec2(box_min.x + cell * static_cast<float>(i), box_min.y));
    ImGui::PushID(i);
    if (ImGui::InvisibleButton("##swatch", ImVec2(cell, height)) && kAccentChoices[i].rgb != *rgb) {
      *rgb = kAccentChoices[i].rgb;
      changed = true;
    }
    const bool hovered = ImGui::IsItemHovered();
    hover[i] = Eased(ImGui::GetItemID(), hovered ? 1.0f : 0.0f, 0.1f);
    ImGui::PopID();
    if (hovered) Tooltip(i == 0 ? std::string(kAccentChoices[i].name) + ", the editor's own" : kAccentChoices[i].name, {});
  }
  if (changed) {
    for (int i = 0; i < kAccentChoiceCount; ++i) {
      if (kAccentChoices[i].rgb == *rgb) chosen = i;
    }
  }
  if (chosen >= 0) {
    const float face_at = Eased(ImGui::GetID("##face"), static_cast<float>(chosen), 0.16f);
    const float left = box_min.x + cell * face_at;
    const ImVec2 thumb_min(std::round(left + px(2)), box_min.y + px(2));
    const ImVec2 thumb_max(std::round(left + cell - px(2)), box_min.y + height - px(2));
    SoftShadow(list, thumb_min, thumb_max, px(4), px(3), 120);
    Raised(list, thumb_min, thumb_max, px(4), Hex(0x505050), Hex(0x3E3E3E));
  }
  for (int i = 0; i < kAccentChoiceCount; ++i) {
    const ImVec2 centre(box_min.x + cell * (static_cast<float>(i) + 0.5f), box_min.y + height * 0.5f);
    ImVec2 min;
    ImVec2 max;
    Swatch(list, centre, px(8), kAccentChoices[i].rgb, &min, &max);
    if (hover[i] > 0.004f) {
      list->AddRect(ImVec2(min.x - px(3), min.y - px(3)), ImVec2(max.x + px(3), max.y + px(3)),
                    WithAlpha(color::kText, static_cast<uint32_t>(110.0f * hover[i])), px(6), 0, Pixel());
    }
  }

  // The field for a colour of one's own: a chip of the colour, then # and its six digits.
  const ImVec2 f_min = below ? ImVec2(box_min.x, box_min.y + height + px(6)) : ImVec2(box_min.x + well_w + gap, box_min.y);
  const ImVec2 f_max(f_min.x + field_w, f_min.y + height);
  const ImGuiID field_id = ImGui::GetID("##hex");
  const bool active = ImGui::GetActiveID() == field_id;
  if (!active) std::snprintf(accent_hex_, sizeof(accent_hex_), "%06X", static_cast<unsigned>(*rgb & 0xFFFFFFu));
  uint32_t typed = *rgb;
  const bool whole = std::strlen(accent_hex_) == 6 && ParseAccent(accent_hex_, &typed);
  const bool hovered_field = ImGui::IsMouseHoveringRect(f_min, f_max) && ImGui::IsWindowHovered();
  Recessed(list, f_min, f_max, px(5), active || hovered_field ? color::kInsetHover : color::kInset);
  if (active) FocusRim(list, f_min, f_max, px(5));
  const float chip_x = f_min.x + px(8) + px(6);
  Swatch(list, ImVec2(chip_x, f_min.y + height * 0.5f), px(6), whole ? typed : *rgb);
  const float text_y = f_min.y + std::round((height - fonts_.body->FontSize) * 0.5f);
  const float hash_x = chip_x + px(6) + px(8);
  list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(hash_x, text_y), color::kTextFaint, "#");
  const float digits_x = hash_x + TextWidth(fonts_.body, "#") + px(1);
  ImGui::SetCursorScreenPos(ImVec2(digits_x, f_min.y));
  PushWellStyle(0, height);
  ImGui::PushStyleColor(ImGuiCol_Text, chosen < 0 || active ? color::kText : color::kTextDim);
  ImGui::SetNextItemWidth(f_max.x - digits_x - px(4));
  if (ImGui::InputText("##hex", accent_hex_, sizeof(accent_hex_),
                       ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_CharsUppercase |
                           ImGuiInputTextFlags_AutoSelectAll)) {
    uint32_t value = 0;
    if (std::strlen(accent_hex_) == 6 && ParseAccent(accent_hex_, &value) && value != *rgb) {
      *rgb = value;
      changed = true;
    }
  }
  ImGui::PopStyleColor();
  PopWellStyle();
  if (hovered_field && !active) Tooltip("A colour of your own: six hex digits, as #RRGGBB", {});

  ImGui::PopID();
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34) + (below ? height + px(6) : 0.0f)));
  ImGui::Dummy(ImVec2(row_width_, 0));
  return changed;
}

void DirectorUi::DrawEditorPage(const Rect& area) {
  ImGui::SetCursorScreenPos(ImVec2(area.x, area.y));
  ImGui::BeginChild("##editor-settings", ImVec2(area.w, area.h), false, ImGuiWindowFlags_NoBackground);
  // The rows of the properties pages, at this page's width.
  const float page_width = row_width_;
  const float page_share = label_share_;
  row_width_ = ImGui::GetContentRegionAvail().x;
  label_share_ = 0.3f;

  // The size: six choices and, at the end of their row, a number of one's own. The choices give up
  // the field's room; their label stays as wide as the other rows' labels.
  const ImVec2 size_at = ImGui::GetCursorScreenPos();
  const float full_width = row_width_;
  const float field_w = px(66);
  const float field_gap = px(10);
  const float label_width = std::round(full_width * label_share_);
  // A size that is none of the choices lights none of them.
  float lit = NAN;
  for (const Choice& choice : kSizes) {
    if (std::fabs(choice.value - settings_.interface_size) < 0.005f) lit = choice.value;
  }
  row_width_ = full_width - field_w - field_gap;
  label_share_ = label_width / std::max(1.0f, row_width_);
  const int chosen = ChoiceField("Editor size", kSizes, kSizeCount, lit);
  row_width_ = full_width;
  label_share_ = 0.3f;
  if (chosen >= 0 && kSizes[chosen].value != settings_.interface_size) {
    Settings next = settings_;
    next.interface_size = kSizes[chosen].value;
    ChangeSettings(next);
  }
  const ImVec2 at = ImGui::GetCursorScreenPos();
  {
    ImDrawList* list = ImGui::GetWindowDrawList();
    const float height = px(28);
    const ImVec2 f_min(size_at.x + full_width - field_w, size_at.y);
    const ImVec2 f_max(f_min.x + field_w, f_min.y + height);
    const bool active = ImGui::GetActiveID() == ImGui::GetID("##size");
    if (!active) strncpy_s(size_text_, InterfaceSizeText(settings_.interface_size).c_str(), _TRUNCATE);
    const bool hovered = ImGui::IsMouseHoveringRect(f_min, f_max) && ImGui::IsWindowHovered();
    Recessed(list, f_min, f_max, px(5), active || hovered ? color::kInsetHover : color::kInset);
    if (active) FocusRim(list, f_min, f_max, px(5));
    const float sign_w = TextWidth(fonts_.body, "%");
    list->AddText(fonts_.body, fonts_.body->FontSize,
                  ImVec2(f_max.x - px(8) - sign_w, f_min.y + std::round((height - fonts_.body->FontSize) * 0.5f)),
                  color::kTextFaint, "%");
    ImGui::SetCursorScreenPos(f_min);
    PushWellStyle(px(8), height);
    // Lit when it is a number of one's own; dim when it only repeats the choice that is lit.
    ImGui::PushStyleColor(ImGuiCol_Text, std::isnan(lit) || active ? color::kText : color::kTextDim);
    ImGui::SetNextItemWidth(field_w - px(12) - sign_w);
    ImGui::InputText("##size", size_text_, sizeof(size_text_), ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_AutoSelectAll);
    ImGui::PopStyleColor();
    PopWellStyle();
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      float size = 0;
      if (!InterfaceSizeFromText(size_text_, &size)) {
        Notify("That is not a size. Type a percentage from " + InterfaceSizeText(kInterfaceSizeLeast) + " to " +
                   InterfaceSizeText(kInterfaceSizeMost) + ".",
               2);
      } else if (size != settings_.interface_size) {
        Settings next = settings_;
        next.interface_size = size;
        ChangeSettings(next);
      }
    }
    if (hovered && !active) {
      Tooltip("A size of your own: " + InterfaceSizeText(kInterfaceSizeLeast) + " to " + InterfaceSizeText(kInterfaceSizeMost) +
                  " percent",
              {});
    }
    ImGui::SetCursorScreenPos(at);
  }
  Note(fonts_.caption, at.x, at.y + px(6), row_width_,
       "The editor is the size Windows gives apps on the game's screen (Display > Scale), in a window as at full "
       "screen; this makes it larger or smaller than that: one of the six, or a percentage of your own. A window too "
       "small to hold it makes it smaller, down to where its words can still be read. Drag a panel's inner edge to "
       "size the panel; a double click on the edge gives it back the size it takes by itself.");

  // The accent.
  ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y + px(18)));
  uint32_t accent = settings_.accent;
  if (AccentField("Accent", &accent)) {
    Settings next = settings_;
    next.accent = accent;
    ChangeSettings(next);
  }
  ImVec2 here = ImGui::GetCursorScreenPos();
  switch (FitOf(settings_.accent)) {
    case AccentFit::Fine:
      Note(fonts_.caption, here.x, here.y, row_width_,
           "The colour of where you are: the page and the option chosen, the playhead and its timecode. Red and green "
           "keep their own meanings.");
      break;
    case AccentFit::LikeGrey:
      Note(fonts_.caption, here.x, here.y, row_width_, "Close to the editor's greys: what is chosen would hardly stand out.",
           color::kText);
      break;
    case AccentFit::LikeRecord:
      Note(fonts_.caption, here.x, here.y, row_width_,
           "Close to the red that means recording and removal: the two could be mistaken.", color::kText);
      break;
    case AccentFit::LikeGo:
      Note(fonts_.caption, here.x, here.y, row_width_, "Close to the green that means go and done: the two could be mistaken.",
           color::kText);
      break;
    case AccentFit::Dark:
      Note(fonts_.caption, here.x, here.y, row_width_, "Hard to read on a chosen tab: a lighter colour reads better.",
           color::kText);
      break;
  }

  // The camera's label on the picture, and the editor's small motions.
  ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y + px(18)));
  bool label = settings_.camera_label;
  if (ToggleField("Camera label", &label)) {
    Settings next = settings_;
    next.camera_label = label;
    ChangeSettings(next);
  }
  here = ImGui::GetCursorScreenPos();
  Note(fonts_.caption, here.x, here.y, row_width_,
       "The camera's name and field of view in the top left corner of the picture. Also in the View menu.");

  ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y + px(18)));
  static const Choice kPathModes[] = {
      {0.0f, "On selected", nullptr}, {1.0f, "On always", nullptr}, {2.0f, "On always transparent", nullptr}};
  Rect path_choices;
  const int path_mode = ChoiceField("Path overlays", kPathModes, 3, static_cast<float>(settings_.path_overlays), &path_choices);
  boxes_["settings:path-overlays"] = path_choices;
  if (path_mode >= 0) {
    Settings next = settings_;
    next.path_overlays = static_cast<PathOverlayMode>(path_mode);
    ChangeSettings(next);
  }

  ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y + px(18)));
  bool motion = settings_.motion;
  if (ToggleField("Animations", &motion)) {
    Settings next = settings_;
    next.motion = motion;
    ChangeSettings(next);
  }
  here = ImGui::GetCursorScreenPos();
  Note(fonts_.caption, here.x, here.y, row_width_,
       "Pages, tabs, switches and menus move and fade for a moment as they change, and windows pop out of "
       "what opened them. Off, they change at once.");

  ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y + px(18)));
  bool follow = settings_.turn_follows_mouse;
  if (ToggleField("R turns with the mouse", &follow)) {
    Settings next = settings_;
    next.turn_follows_mouse = follow;
    ChangeSettings(next);
  }
  here = ImGui::GetCursorScreenPos();
  Note(fonts_.caption, here.x, here.y, row_width_,
       follow ? "R turns the picked actors as the mouse goes sideways, no click needed. R or a click keeps the "
                "turn, Esc puts them back."
              : "R switches a drag in the picture from moving the picked actors to turning them, and back.");

  row_width_ = page_width;
  label_share_ = page_share;
  ImGui::EndChild();
}

}  // namespace bf6d::ui
