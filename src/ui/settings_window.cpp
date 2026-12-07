// The Settings window: the keys, each one changeable, and the editor's own settings. A window of
// its own over the workspace, like the animation browser.

#include <algorithm>
#include <cctype>
#include <cmath>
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

// The sizes the editor can be, as shares of the size it takes by itself.
const Choice kSizes[] = {
    {0.75f, "75%", "Smaller: more of the picture at a low resolution"},
    {0.9f, "90%", "A little smaller"},
    {1.0f, "100%", "The size the editor takes by itself at this window size"},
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
  std::string error;
  if (!host_->SetSettings(settings_, &error)) Notify("Settings work now but are not kept for next time: " + error, 2);
  settings_revision_ = host_->SettingsRevision();   // the editor's own change: nothing to take back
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
                  current ? color::kAccent : hovered ? color::kText : color::kTextDim, page.name);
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
    const ImU32 colour = keys_note_level_ == 2 ? color::kAccent : keys_note_level_ == 1 ? color::kText : color::kTextDim;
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
      DrawTextFit(list, fonts_.caption, ImVec2(min.x + px(9), text_y), max.x - min.x - px(14), color::kAccent,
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

void DirectorUi::DrawEditorPage(const Rect& area) {
  ImGui::SetCursorScreenPos(ImVec2(area.x, area.y));
  ImGui::BeginChild("##editor-settings", ImVec2(area.w, area.h), false, ImGuiWindowFlags_NoBackground);
  // The rows of the properties pages, at this page's width.
  const float page_width = row_width_;
  const float page_share = label_share_;
  row_width_ = ImGui::GetContentRegionAvail().x;
  label_share_ = 0.3f;

  const int chosen = ChoiceField("Editor size", kSizes, kSizeCount, settings_.interface_size);
  if (chosen >= 0 && kSizes[chosen].value != settings_.interface_size) {
    Settings next = settings_;
    next.interface_size = kSizes[chosen].value;
    ChangeSettings(next);
  }
  const ImVec2 at = ImGui::GetCursorScreenPos();
  Note(fonts_.caption, at.x, at.y + px(6), row_width_,
       "The editor grows and shrinks with the game's window by itself; this makes it larger or smaller than that. "
       "Smaller leaves more room for the picture at a low resolution.");

  // The camera's label on the picture (user, 2026-12-06: "make the ? camera status ? Optional
  // Please!"), and the editor's small motions.
  ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y + px(18)));
  bool label = settings_.camera_label;
  if (ToggleField("Camera label", &label)) {
    Settings next = settings_;
    next.camera_label = label;
    ChangeSettings(next);
  }
  ImVec2 here = ImGui::GetCursorScreenPos();
  Note(fonts_.caption, here.x, here.y, row_width_,
       "The camera's name and field of view in the top left corner of the picture. Also in the View menu.");

  ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y + px(18)));
  bool motion = settings_.motion;
  if (ToggleField("Animations", &motion)) {
    Settings next = settings_;
    next.motion = motion;
    ChangeSettings(next);
  }
  here = ImGui::GetCursorScreenPos();
  Note(fonts_.caption, here.x, here.y, row_width_,
       "Pages, tabs, switches and menus move and fade for a moment as they change. Off, they change at once.");

  row_width_ = page_width;
  label_share_ = page_share;
  ImGui::EndChild();
}

}  // namespace bf6d::ui
