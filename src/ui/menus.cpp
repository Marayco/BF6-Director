// The menus at the left of the top bar: File, Edit, View, Timeline, Effects, Settings, Help.
// Every item is an action of the registry (director_ui.cpp BuildActions), so a menu, the
// palette, the shortcut sheet and the keys always agree on what a thing is called and does.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>

#include "core/motion.h"
#include "core/time_control.h"
#include "imgui_internal.h"
#include "ui/director_ui.h"

namespace bf6d::ui {
namespace {

constexpr const char* kMenus[] = {"File", "Edit", "View", "Timeline", "Effects", "Settings", "Help"};
constexpr int kMenuCount = static_cast<int>(sizeof(kMenus) / sizeof(kMenus[0]));

}  // namespace

float DirectorUi::DrawMenuBar(ImVec2 pos, float height) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  float x = pos.x;
  int open_now = -1;
  for (int i = 0; i < kMenuCount; ++i) {
    const char* name = kMenus[i];
    const float width = TextWidth(fonts_.body, name) + px(18);
    const ImVec2 min(x, pos.y);
    const ImVec2 max(x + width, pos.y + height);
    char popup[32];
    std::snprintf(popup, sizeof(popup), "##menu-%s", name);
    ImGui::SetCursorScreenPos(min);
    ImGui::PushID(i);
    const bool clicked = ImGui::InvisibleButton("##menu", ImVec2(width, height));
    const bool pressed = ImGui::IsItemActivated();
    // While a menu is open the bar's other items are behind it; the pointer sliding along the
    // bar opens the menu it is over, as in any program.
    const bool over = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup);
    ImGui::PopID();
    // A press on the open menu's own name closes it (the press outside it already has) and
    // the click that follows must not open it again.
    if (pressed && menu_open_ == i) menu_closing_ = i;
    if (clicked) {
      if (menu_closing_ == i) {
        menu_closing_ = -1;
      } else {
        ImGui::OpenPopup(popup);
      }
    } else if (over && menu_open_ >= 0 && menu_open_ != i) {
      ImGui::OpenPopup(popup);
    }
    const bool open = ImGui::IsPopupOpen(popup);
    if (open || over) ButtonFace(list, min, max, px(5), open ? Face::Held : Face::Hover);
    list->AddText(fonts_.body, fonts_.body->FontSize,
                  ImVec2(min.x + px(9), std::round(min.y + (height - fonts_.body->FontSize) * 0.5f)),
                  open || over ? color::kText : Hex(0xD0D0D0), name);

    // A menu hangs from the bar's lower edge under its name, as from any program's menu bar.
    ImGui::SetNextWindowPos(ImVec2(min.x, layout_.top.bottom()));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(6), px(6)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(10), px(4)));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, px(7));
    const bool shown = ImGui::BeginPopup(popup);
    ImGui::PopStyleVar(3);
    if (shown) {
      open_now = i;
      // A menu fades in as it opens, the whole of it: its window is its own draw list.
      if (menu_shown_ != i) {
        menu_shown_ = i;
        menu_in_ = settings_.motion ? 0.0f : 1.0f;
      }
      menu_in_ = std::min(1.0f, menu_in_ + (in_ ? std::max(0.0f, in_->dt) : 1.0f) / 0.12f);
      ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(18), px(8)));
      ImGui::PushFont(fonts_.body);
      ImGui::Dummy(ImVec2(px(230), 0));   // no narrower than this, so short menus do not look cramped
      DrawMenu(i);
      ImGui::PopFont();
      ImGui::PopStyleVar();
      if (menu_in_ < 1.0f) Fade(ImGui::GetWindowDrawList(), 0, EaseOut(menu_in_));
      ImGui::EndPopup();
    }
    x += width + px(2);
  }
  if (open_now < 0) menu_shown_ = -1;
  menu_open_ = open_now;
  return x;
}

bool DirectorUi::MenuAction(const char* id, const char* label, bool checked, bool enabled) {
  const Action* action = FindAction(id);
  if (!action) return false;
  const std::string shortcut = ShortcutText(*action);
  const bool chosen = MenuRow(label ? label : action->title.c_str(), shortcut.empty() ? nullptr : shortcut.c_str(), checked, enabled);
  if (chosen) action->run();
  return chosen;
}

bool DirectorUi::MenuRow(const char* label, const char* keys, bool checked, bool enabled) {
  if (!enabled) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
  const bool chosen = ImGui::MenuItem(label, keys, checked, enabled);
  if (!enabled) ImGui::PopStyleColor();
  return chosen;
}

bool DirectorUi::BeginMenuRow(const char* label, bool enabled) {
  // The colour is given back before what the menu shows is drawn: its rows are not greyed by it.
  if (!enabled) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
  const bool open = ImGui::BeginMenu(label, enabled);
  if (!enabled) ImGui::PopStyleColor();
  return open;
}

void DirectorUi::DrawMenu(int menu) {
  switch (menu) {
    case 0: {   // File
      MenuAction("new-film");
      MenuAction("open-film", "Open a film...");
      MenuAction("save-film");
      MenuAction("save-film-as", "Save the film as...");
      ImGui::Separator();
      MenuAction("show-films");
      ImGui::Separator();
      const StillNow still = host_->StillState();
      MenuAction("export-still", still.busy ? "Taking a still..." : "Export still...", false, still.can);
      MenuAction("show-stills");
      const VideoNow video = host_->VideoState();
      MenuAction("export-video", video.busy ? "Exporting a video..." : "Export video...", false, video.can && !video.busy);
      MenuAction("show-videos");
      if (host_->HasWindow()) {
        ImGui::Separator();
        MenuAction("close-game");
      }
      break;
    }
    case 1: {   // Edit
      const std::string undo = doc_->CanUndo() ? "Undo " + doc_->UndoLabel() : std::string("Undo");
      const std::string redo = doc_->CanRedo() ? "Redo " + doc_->RedoLabel() : std::string("Redo");
      MenuAction("undo", undo.c_str(), false, doc_->CanUndo());
      MenuAction("redo", redo.c_str(), false, doc_->CanRedo());
      ImGui::Separator();
      const int state = KeyState();
      MenuAction("key", state == 3 ? "Remove the key at the playhead" : state == 2 ? "Update the key at the playhead"
                                                                                  : "Key the camera at the playhead",
                 false, state != 0);
      MenuAction("unkey", nullptr, false, state >= 2);
      ImGui::Separator();
      MenuAction("add-camera");
      MenuAction("remove-camera");
      if (host_->CanLight()) {
        ImGui::Separator();
        MenuAction("add-light", picking_light_ ? "Stop picking a light" : "Add a light...", picking_light_);
      }
      if (host_->CanVehicle()) {
        if (!host_->CanLight()) ImGui::Separator();
        MenuAction("add-vehicle", vehicle_picker_open_ ? "Close the vehicle picker" : "Add a vehicle...", vehicle_picker_open_);
      }
      break;
    }
    case 2: {   // View
      MenuAction("toggle-left", "Outliner", panels_.left);
      MenuAction("toggle-timeline", "Timeline", panels_.timeline);
      MenuAction("toggle-right", "Properties", panels_.right);
      ImGui::Separator();
      MenuAction("camera-monitor", "Camera monitor", camera_monitor_);
      MenuAction("guides", "Framing guides", guides_);
      MenuAction("camera-label", "Camera label", settings_.camera_label);
      MenuAction("aspect");
      ImGui::Separator();
      MenuAction("page-camera", "Camera page", panels_.right && page_ == Page::Camera);
      MenuAction("page-look", "Look page", panels_.right && page_ == Page::Look);
      MenuAction("page-world", "World page", panels_.right && page_ == Page::World);
      MenuAction("page-light", "Light page", panels_.right && page_ == Page::Light);
      MenuAction("page-actor", "Actor page", panels_.right && page_ == Page::Actor);
      MenuAction("page-vehicle", "Vehicle page", panels_.right && page_ == Page::Vehicle);
      if (host_->HasWindow()) {
        ImGui::Separator();
        MenuAction("full-screen", "Full screen", window_.full_screen);
      }
      break;
    }
    case 3: {   // Timeline
      const bool cine = CinematicCamera(doc_->shot(), doc_->selected_id()) != nullptr;
      MenuAction("cinematic", doc_->cinematic() ? "Stop cinematic" : "Play cinematic", false, cine || doc_->cinematic());
      MenuAction("play", doc_->playing() ? "Pause" : "Play");
      const RamPreviewNow ram = host_->RamPreviewState();
      MenuAction("ram-preview", ram.snap.caching ? "Stop RAM preview cache" : "Cache RAM preview", ram.snap.caching, ram.can);
      MenuAction("record", "Record a take", false, host_->CanRecord());
      ImGui::Separator();
      MenuAction("workspace-in");
      MenuAction("workspace-out");
      MenuAction("workspace-clear", nullptr, false, settings_.video.range == ExportRange::Custom);
      ImGui::Separator();
      MenuAction("to-start");
      MenuAction("to-end");
      MenuAction("prev-key");
      MenuAction("next-key");
      MenuAction("step-back");
      MenuAction("step-forward");
      ImGui::Separator();
      const bool frozen = host_->Has(Knob::WorldFrozen) && host_->Get(Knob::WorldFrozen) > 0.5f;
      MenuAction("freeze", "World frozen", frozen, host_->Has(Knob::WorldFrozen));
      break;
    }
    case 4: {   // Effects
      MenuAction("look-game", "Look: the game's own");
      MenuAction("look-natural", "Look: natural");
      MenuAction("look-film", "Look: film");
      ImGui::Separator();
      for (const char* id : {"exposure-settings", "dof-settings", "bloom-settings", "vignette-settings", "grain-settings"}) {
        const Action* action = FindAction(id);
        if (!action) continue;
        const std::string label = action->title + "...";
        MenuAction(id, label.c_str());
      }
      ImGui::Separator();
      const bool canvas = host_->Has(Knob::WorldCanvas) && host_->Get(Knob::WorldCanvas) > 0.5f;
      const bool interface = host_->Has(Knob::WorldInterface) && host_->Get(Knob::WorldInterface) > 0.5f;
      MenuAction("canvas", "Blank canvas", canvas, host_->Has(Knob::WorldCanvas));
      MenuAction("interface", "The game's interface", interface, host_->Has(Knob::WorldInterface));
      break;
    }
    case 5: {   // Settings
      MenuAction("settings-keys", "Keys...");
      MenuAction("settings", "Settings...");
      break;
    }
    case 6: {   // Help
      MenuAction("shortcuts", "Keyboard shortcuts");
      MenuAction("palette", "Search actions");
      break;
    }
    default:
      break;
  }
}

}  // namespace bf6d::ui
