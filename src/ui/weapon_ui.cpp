// An actor's weapon (core/weapon_names.h): the Actor page's Weapon row, a box that says what the
// film gives him and opens a short list: his kit's own, empty hands, and the game's weapons by
// kind, each kind a menu of its own.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "core/weapon_names.h"
#include "ui/director_ui.h"
#include "ui/ui_parts.h"

namespace bf6d::ui {

void DirectorUi::DrawWeapon(int item_id, const std::string& name) {
  const Item* item = nullptr;
  for (const Item& one : doc_->shot().items) {
    if (one.id == item_id) item = &one;
  }
  if (!item) return;
  const std::string choice = item->weapon;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  RowLabel("Weapon");
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(at.x + row_width_, box_min.y + px(28));
  ImGui::PushID("weapon");
  const bool clicked = ImGui::InvisibleButton("##box", ImVec2(std::max(1.0f, box_max.x - box_min.x), px(28)));
  const bool hovered = ImGui::IsItemHovered();
  NoteBox("weapon");
  ImDrawList* list = ImGui::GetWindowDrawList();
  const bool open = ImGui::IsPopupOpen("##weapon-list");
  Recessed(list, box_min, box_max, px(5), hovered || open ? color::kInsetHover : color::kInset);
  DrawTextFit(list, fonts_.body, ImVec2(box_min.x + px(8), box_min.y + std::round((px(28) - fonts_.body->FontSize) * 0.5f)),
              box_max.x - box_min.x - px(30), choice.empty() ? color::kTextDim : color::kText, WeaponChoiceLabel(choice));
  const ImVec2 tip(box_max.x - px(13), box_min.y + px(14));
  list->AddTriangleFilled(ImVec2(tip.x - px(4), tip.y - px(2)), ImVec2(tip.x + px(4), tip.y - px(2)), ImVec2(tip.x, tip.y + px(3)),
                          hovered || open ? color::kText : color::kTextDim);
  if (hovered && !open) Tooltip("What " + name + " holds: one of the game's weapons, his kit's own, or nothing", {});
  if (clicked) {
    weapons_ = host_->Weapons();
    ImGui::OpenPopup("##weapon-list");
  }
  ImGui::SetNextWindowPos(ImVec2(box_min.x, box_max.y + px(4)));
  ImGui::SetNextWindowSizeConstraints(ImVec2(box_max.x - box_min.x, 0), ImVec2(px(420), px(420)));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(6), px(6)));
  ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, px(7));
  if (ImGui::BeginPopup("##weapon-list")) {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(18), px(8)));
    ImGui::PushFont(fonts_.body);
    bool chose = false;
    std::string chosen;
    if (MenuRow("Kit's own", nullptr, choice.empty())) {
      chose = true;
    }
    NoteBox("weapon:kit");
    if (MenuRow("Unarmed", nullptr, choice == kUnarmed)) {
      chose = true;
      chosen = kUnarmed;
    }
    NoteBox("weapon:none");
    ImGui::Separator();
    if (weapons_.empty()) MenuRow("The game has no weapons loaded here", nullptr, false, false);
    for (int g = 0; g < kWeaponGroups; ++g) {
      const WeaponGroup group = static_cast<WeaponGroup>(g);
      const std::vector<std::string> of = WeaponsOf(weapons_, group, false);
      if (of.empty()) continue;
      const bool has = std::any_of(of.begin(), of.end(), [&](const std::string& path) { return SameWeapon(path, choice); });
      const std::string title = std::string(WeaponGroupTitle(group)) + (has ? "  (" + WeaponLabel(choice) + ")" : "");
      ImGui::PushID(g);
      if (BeginMenuRow(title.c_str())) {
        for (size_t i = 0; i < of.size(); ++i) {
          ImGui::PushID(static_cast<int>(i));
          if (MenuRow(WeaponLabel(of[i]).c_str(), nullptr, SameWeapon(of[i], choice))) {
            chose = true;
            chosen = of[i];
          }
          NoteBox("weapon-item:" + std::to_string(g) + ":" + std::to_string(i));
          ImGui::PopID();
        }
        ImGui::EndMenu();
      }
      NoteBox("weapon-group:" + std::to_string(g));
      ImGui::PopID();
    }
    ImGui::PopFont();
    ImGui::PopStyleVar();
    if (chose && !SameWeapon(chosen, choice)) {
      const std::string label = chosen.empty() ? "Actor's own weapon" : chosen == kUnarmed ? "Disarm actor" : "Give actor a weapon";
      if (Item* edit = doc_->EditItem(item_id, label)) edit->weapon = chosen;
      Notify(chosen.empty()          ? name + " gets his kit's own weapon back."
             : chosen == kUnarmed ? name + " puts everything away."
                                  : name + " gets the " + WeaponLabel(chosen) + ".");
    }
    ImGui::EndPopup();
  }
  ImGui::PopStyleVar(2);
  ImGui::PopID();
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(34)));
  ImGui::Dummy(ImVec2(row_width_, 0));
}

}  // namespace bf6d::ui