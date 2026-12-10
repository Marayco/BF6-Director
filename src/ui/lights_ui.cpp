// The film's lights in the editor (core/light_track.h): one of the level's lamps or lights taken
// into the film, switched on and off at its keys. The outliner lists them, the Light page keys one,
// the picture shows where they are, and the timeline shows when the film has each one on.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "core/cast.h"
#include "core/light_track.h"
#include "core/timecode.h"
#include "ui/director_ui.h"
#include "ui/ui_parts.h"

namespace bf6d::ui {
namespace {

constexpr float kPickReachMetres = 60.0f;   // the level's lights offered while picking: this near the camera
constexpr size_t kPickMost = 96;            // and at most this many, the nearest
constexpr double kPickReadSeconds = 0.5;    // read again this often while picking (a lamp may go out)
constexpr float kMarkerReach = 0.022f;      // of the picture's height, around a marker
constexpr float kFrameMetres = 3.0f;        // a double click brings the camera this far from the light

// A strip of mark tape, as the outliner's other rows have (director_panels.cpp).
void TapeStrip(ImDrawList* list, ImVec2 min, ImVec2 max, ImU32 tape, float rounding) {
  FillV(list, min, max, Shade(tape, 1.12f), Shade(tape, 0.82f), rounding);
}

std::string LightDistance(float metres) {
  if (metres < 0) return {};
  return metres < 10.0f ? Format("%.1f m", metres) : Format("%.0f m", metres);
}

// "Lamp, on" / "Spot light, off, held by the film".
// Looked for and not there: a light the level has not (any more), or another level's.
bool Missing(const FilmLightNow& now) { return now.looked && !now.found; }

std::string NowText(LightKind kind, const FilmLightNow& now) {
  if (!now.looked) return LightKindTitle(kind);   // just added: the host has not looked yet
  if (!now.found) return std::string(LightKindTitle(kind)) + ", not found here";
  std::string text = std::string(LightKindTitle(kind)) + (now.on ? ", on" : ", off");
  if (now.shared) {
    text += ", held by another light of the film";
  } else if (now.held) {
    text += ", held by the film";
  }
  return text;
}

}  // namespace

int DirectorUi::ShownLight() const {
  int shown = 0;
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Light) continue;
    if (shown == 0 || item.id == light_) shown = item.id;
    if (item.id == light_) break;
  }
  return shown;
}

void DirectorUi::StartPickingLight() {
  if (!host_->CanLight()) {
    Notify("The level's lights cannot be reached here.", 2);
    return;
  }
  CameraView view;
  if (!host_->View(&view)) {
    Notify("Turn the free camera on first (F8): a light is picked in the picture.", 2);
    return;
  }
  if (placing_) EndPlacing(false);
  if (following_) EndFollowing(true);
  if (walk_actor_ != 0) EndWalkTool();
  if (drive_vehicle_ != 0) EndDriveTool(true);   // drive_tool.cpp: the drive drawn so far stays
  // vehicles_ui.cpp: the vehicles leave the picture's clicks to the lights while one is picked, so one
  // carried is put down, as Select your actor puts it down, and one turned with the mouse keeps its turn.
  if (placing_vehicle_) EndPlacingVehicle(true);
  if (vehicle_following_) EndVehicleFollowing(true);
  picking_light_ = true;
  light_under_ = 0;
  level_lights_at_ = -1;   // read in the next frame
  lights_open_ = true;   // the chip at the foot of the picture says what a click does
}

void DirectorUi::EndPickingLight() {
  picking_light_ = false;
  light_under_ = 0;
  level_lights_.clear();
}

void DirectorUi::AddLightFrom(const LightInfo& light) {
  if (light.item != 0) {
    for (const Item& item : doc_->shot().items) {
      if (item.id == light.item) Notify(item.name + " is that light already.");
    }
    light_ = light.item;
    page_ = Page::Light;
    panels_.right = true;
    return;
  }
  const auto used = [this](const std::string& name) {
    for (const Item& item : doc_->shot().items) {
      if (item.kind == ItemKind::Light && item.name == name) return true;
    }
    return false;
  };
  int number = 1;
  while (used("Light " + std::to_string(number))) ++number;
  const std::string name = "Light " + std::to_string(number);
  // The add and where the light is are one undo step. The selection stays on the camera it was on:
  // the picture is seen through the selected camera.
  const int id = doc_->AddItem(ItemKind::Light, name, "add-light", false);
  if (Item* item = doc_->EditItem(id, "Add light", "add-light")) {
    item->light = light.kind;
    for (int i = 0; i < 3; ++i) item->position[i] = light.position[i];
    item->detail = LightKindTitle(light.kind);
  }
  doc_->EndGesture();
  light_ = id;
  page_ = Page::Light;
  panels_.right = true;
  std::string kind = LightKindTitle(light.kind);   // "Spot light" -> "a spot light"
  if (!kind.empty()) kind[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(kind[0])));
  Notify(name + " added: a " + kind + ", " + (light.on ? "on" : "off") + " now. On or Off at the playhead keys it.", 1);
}

void DirectorUi::KeyShownLight(bool on) {
  const int shown = ShownLight();
  if (shown == 0) {
    Notify("Add a light first: the + of the Lights in the outliner.", 2);
    return;
  }
  // A playing film plays on, as a camera key does.
  if (doc_->KeyLight(shown, on)) {
    Notify(std::string(on ? "On" : "Off") + " at " + FormatTimecode(doc_->playhead(), std::max(1, doc_->film().fps)) + ".",
           1);
  } else {
    Notify(std::string("It is ") + (on ? "on" : "off") + " there already.");
  }
}

void DirectorUi::RemoveLight(int item_id) {
  const int before = doc_->selected_id();
  doc_->Select(item_id);
  const Item* item = doc_->selected();
  if (!item || item->kind != ItemKind::Light) {
    doc_->Select(before);
    return;
  }
  const std::string name = item->name;
  if (key_picks_.item == item_id) {
    ClearPicks(&key_picks_);
    key_focus_ = false;
  }
  doc_->RemoveSelected();   // the host gives it back to the level as soon as the film lets go of it
  if (before != item_id) doc_->Select(before);
  Notify("Removed " + name + ": it is as the level has it again. Ctrl+Z brings it back.", 1);
}

// The film's lights in the outliner: a click shows one on the Light page, a double click also brings
// the camera to it.
void DirectorUi::DrawLightList(ImDrawList* list, float width) {
  if (!host_->CanLight()) {
    bool any = false;
    for (const Item& item : doc_->shot().items) any = any || item.kind == ItemKind::Light;
    if (!any) return;   // a host without lights lists those of a film made where there were some
  }
  ImGui::Dummy(ImVec2(width, px(8)));
  {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    EtchH(list, at.x + px(14), at.x + width - px(14), at.y);
  }
  int lights = 0;
  for (const Item& item : doc_->shot().items) lights += item.kind == ItemKind::Light ? 1 : 0;
  const std::string count = lights == 0 ? "None" : lights == 1 ? "1 light" : std::to_string(lights) + " lights";
  if (FoldHeader("Lights", &lights_open_, count, true,
                 picking_light_ ? "Stop picking a light" : "Add a light: click one of the level's lights in the picture")) {
    if (picking_light_) {
      EndPickingLight();
    } else {
      StartPickingLight();
    }
  }
  if (!lights_open_) return;
  int remove = 0;
  int framed = 0;
  bool any = false;
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Light) continue;
    any = true;
    const FilmLightNow now = host_->FilmLight(item.id);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = px(42);
    ImGui::PushID(item.id);
    if (ImGui::InvisibleButton("##light", ImVec2(width, height))) {
      light_ = item.id;
      page_ = Page::Light;
      panels_.right = true;
    }
    ImGui::SetItemAllowOverlap();
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) framed = item.id;
    const bool hovered = ImGui::IsMouseHoveringRect(at, ImVec2(at.x + width, at.y + height));
    const bool current = item.id == light_ && page_ == Page::Light;
    RowPlate(list, ImVec2(at.x + px(6), at.y + px(1)), ImVec2(at.x + width - px(6), at.y + height - px(1)), current, hovered);
    TapeStrip(list, ImVec2(at.x + px(14), at.y + px(10)), ImVec2(at.x + px(19), at.y + height - px(10)), Tape(item.tape),
              px(1.5f));
    // The bulb lit while the light is on in the game, dark while off, faint when it is not here.
    const ImU32 bulb = Missing(now) ? WithAlpha(color::kTextDim, 90) : now.found && now.on ? color::Accent() : color::kTextDim;
    DrawIcon(list, Icon::Light, ImVec2(at.x + px(36), at.y + height * 0.5f), px(17), bulb);
    const std::string distance = !hovered ? LightDistance(now.distance) : std::string();
    const float distance_width = distance.empty() ? 0.0f : TextWidth(fonts_.caption, distance) + px(8);
    const float text_x = at.x + px(54);
    const float room = width - (text_x - at.x) - (hovered ? px(40) : px(14)) - distance_width;
    const ImU32 name_colour = Missing(now) || item.hidden ? color::kTextFaint : current ? color::kText : Hex(0xD0D0D0);
    DrawTextFit(list, fonts_.body, ImVec2(text_x, at.y + px(5)), room, name_colour, item.name);
    std::string caption = NowText(item.light, now);
    if (item.hidden) caption += ", left to the level";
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
         picking_light_ ? "Click a light in the picture: the lit dots are on, the dark ones off. Esc gives up."
                        : "No lights yet. Click + and then one of the level's lights in the picture to switch it on "
                          "and off in the film.");
    ImGui::SetCursorScreenPos(ImVec2(at.x, ImGui::GetCursorScreenPos().y));
  }
  // Last: both change what the rows were drawn from.
  if (framed != 0) {
    for (const Item& item : doc_->shot().items) {
      if (item.id != framed) continue;
      const std::string name = item.name;
      if (!host_->FramePoint(item.position, kFrameMetres)) Notify("The camera cannot be brought to " + name + " now.", 2);
      break;
    }
  }
  if (remove) RemoveLight(remove);
}

// The light chosen in the outliner (the first, if none is): what it is, whether the film switches it,
// how it is now, and its keys: on or off from each of them on, as the level has it before the first.
void DirectorUi::DrawLightPage() {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const int shown_id = ShownLight();
  const Item* chosen = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.id == shown_id) chosen = &item;
  }
  if (!chosen) {
    Note(fonts_.body, at.x, at.y, row_width_,
         host_->CanLight()
             ? "No lights yet. Click Add a light, then one of the level's lights in the picture: the film switches it on "
               "and off at its keys, and gives it back to the level as it was afterwards."
             : "The level's lights cannot be reached here.");
    if (host_->CanLight()) {
      const ImVec2 button_at = ImGui::GetCursorScreenPos();
      if (TextButton("##add-light", picking_light_ ? "Stop picking" : "Add a light", ImVec2(button_at.x, button_at.y + px(8)),
                     ImVec2(button_at.x + row_width_, button_at.y + px(38)),
                     picking_light_ ? "Stop picking a light" : "Shows the level's lights in the picture: click one to add it")) {
        if (picking_light_) {
          EndPickingLight();
        } else {
          StartPickingLight();
        }
      }
      ImGui::SetCursorScreenPos(ImVec2(button_at.x, button_at.y + px(46)));
      ImGui::Dummy(ImVec2(row_width_, 0));
    }
    return;
  }
  // Copies: the edits below change the document the item lies in.
  const Item item = *chosen;
  light_ = item.id;
  const int fps = std::max(1, doc_->film().fps);
  const FilmLightNow now = host_->FilmLight(item.id);

  list->AddText(fonts_.title, fonts_.title->FontSize, ImVec2(at.x, at.y + px(2)), color::kText, item.name.c_str());
  std::string caption = NowText(item.light, now);
  if (now.distance >= 0) caption += ", " + LightDistance(now.distance) + " away";
  DrawTextFit(list, fonts_.caption, ImVec2(at.x, at.y + px(30)), row_width_, color::kTextFaint, caption);
  ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + px(52)));
  ImGui::Dummy(ImVec2(row_width_, 0));

  bool follows = !item.hidden;
  if (ToggleField("Switched by film", &follows)) {
    if (Item* edit = doc_->EditItem(item.id, follows ? "Switch light by the film" : "Leave light to the level")) {
      edit->hidden = !follows;
    }
  }

  // At the playhead: on or off from here on, a key at the playhead (a new one, or the one there).
  Section("At the playhead", false);
  {
    static const Choice kSwitch[] = {
        {1.0f, "On", "On from the playhead until the next key"},
        {0.0f, "Off", "Off from the playhead until the next key"},
    };
    const int here = LightAt(item, doc_->playhead());
    const float value = here == kLightAsTheLevelHasIt ? std::nanf("") : static_cast<float>(here);
    const int clicked = ChoiceField("Light", kSwitch, 2, value);
    if (clicked >= 0) KeyShownLight(clicked == 0);
    const bool keyed = std::binary_search(item.keys.begin(), item.keys.end(), doc_->playhead());
    const ImVec2 note_at = ImGui::GetCursorScreenPos();
    const std::string note =
        here == kLightAsTheLevelHasIt
            ? "Before its first key the light is as the level has it."
            : keyed ? std::string("Keyed here, at ") + FormatTimecode(doc_->playhead(), fps) + "."
                    : std::string("As its key before the playhead says.");
    Note(fonts_.caption, note_at.x, note_at.y + px(2), row_width_, note.c_str());
    ImGui::SetCursorScreenPos(ImVec2(note_at.x, ImGui::GetCursorScreenPos().y + px(4)));
    ImGui::Dummy(ImVec2(row_width_, 0));
  }

  // Its keys: a click goes there, the x removes one.
  Section("Keys", false);
  int go_to = -1;
  int remove_key = -1;
  for (size_t i = 0; i < item.keys.size(); ++i) {
    const int frame = item.keys[i];
    const bool on = i >= item.switches.size() || item.switches[i] != 0;
    const ImVec2 row_at = ImGui::GetCursorScreenPos();
    const float height = px(30);
    ImGui::PushID(frame);
    if (ImGui::InvisibleButton("##light-key", ImVec2(row_width_, height))) go_to = frame;
    ImGui::SetItemAllowOverlap();
    const bool hovered = ImGui::IsMouseHoveringRect(row_at, ImVec2(row_at.x + row_width_, row_at.y + height));
    const bool here = frame == doc_->playhead();
    RowPlate(list, row_at, ImVec2(row_at.x + row_width_, row_at.y + height - px(1)), here, hovered);
    DrawIcon(list, Icon::Light, ImVec2(row_at.x + px(14), row_at.y + height * 0.5f), px(14),
             on ? color::Accent() : color::kTextFaint);
    list->AddText(fonts_.body, fonts_.body->FontSize,
                  ImVec2(row_at.x + px(30), row_at.y + std::round((height - fonts_.body->FontSize) * 0.5f)),
                  here ? color::kText : Hex(0xD0D0D0), FormatTimecode(frame, fps).c_str());
    const char* word = on ? "On" : "Off";
    const float word_x = row_at.x + row_width_ - (hovered ? px(40) : px(10)) - TextWidth(fonts_.body, word);
    list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(word_x, row_at.y + std::round((height - fonts_.body->FontSize) * 0.5f)),
                  on ? color::Accent() : color::kTextDim, word);
    if (hovered) {
      if (IconButton("remove", Icon::Close, ImVec2(row_at.x + row_width_ - px(30), row_at.y + std::round((height - px(22)) * 0.5f)),
                     px(22), "Remove this key", {})) {
        remove_key = frame;
      }
      if (!ImGui::IsItemHovered()) Tooltip("Click to go to this key", {});
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(row_at.x, row_at.y + height));
    ImGui::Dummy(ImVec2(row_width_, 0));
  }
  if (item.keys.empty()) {
    const ImVec2 note_at = ImGui::GetCursorScreenPos();
    Note(fonts_.caption, note_at.x, note_at.y + px(2), row_width_,
         "No keys yet: the light is as the level has it. Move the playhead and choose On or Off above.");
    ImGui::SetCursorScreenPos(ImVec2(note_at.x, ImGui::GetCursorScreenPos().y + px(4)));
    ImGui::Dummy(ImVec2(row_width_, 0));
  }

  // How the game keeps it, when there is something to say.
  if (Missing(now) || now.fights > 0) {
    const ImVec2 note_at = ImGui::GetCursorScreenPos();
    const std::string note =
        Missing(now) ? "The level has no " + std::string(LightKindTitle(item.light)) +
                         " where this one was: the film was made in another place, or the level changed."
                   : "The level switched it back " + std::to_string(now.fights) +
                         (now.fights == 1 ? " time" : " times") + " while the film held it; the film switched it again.";
    Note(fonts_.caption, note_at.x, note_at.y + px(8), row_width_, note.c_str());
    ImGui::SetCursorScreenPos(ImVec2(note_at.x, ImGui::GetCursorScreenPos().y + px(4)));
    ImGui::Dummy(ImVec2(row_width_, 0));
  }

  // Last: they change the light the page was drawn from.
  if (go_to >= 0) {
    StopPlayback();
    doc_->SetPlayhead(go_to);
  }
  if (remove_key >= 0 && doc_->RemoveKey(item.id, remove_key)) Notify("Key removed. Ctrl+Z brings it back.", 1);
}

// The level's lights as dots while the Lights' + picks one (lit ones in the accent, dark ones grey,
// those of the film ringed in their tape colour), and a ring at the light the Light page shows.
bool DirectorUi::LightsInPicture(ImDrawList* list, const CameraView& view, float aspect, bool hovered, bool flying) {
  const auto at = [&](const float world[3], ImVec2* out) {
    float u = 0, v = 0;
    if (!PictureOf(view, aspect, world, &u, &v)) return false;
    if (u < -0.05f || u > 1.05f || v < -0.05f || v > 1.05f) return false;
    *out = ImVec2(monitor_.x + u * monitor_.w, monitor_.y + v * monitor_.h);
    return true;
  };
  // The light the Light page shows: a ring around where it is, in its tape colour.
  if (page_ == Page::Light && panels_.right && !picking_light_) {
    for (const Item& item : doc_->shot().items) {
      if (item.id != ShownLight()) continue;
      ImVec2 centre;
      if (!at(item.position, &centre)) break;
      const float r = px(11);
      list->AddCircle(centre, r + px(1.5f), IM_COL32(0, 0, 0, 130), 32, px(3.5f));
      list->AddCircle(centre, r, Tape(item.tape), 32, px(2.0f));
      const FilmLightNow now = host_->FilmLight(item.id);
      DrawIcon(list, Icon::Light, centre, px(13), now.found && now.on ? color::Accent() : color::kTextDim);
      break;
    }
  }
  if (!picking_light_) return false;

  const double now_s = ImGui::GetTime();
  if (level_lights_at_ < 0 || now_s - level_lights_at_ >= kPickReadSeconds) {
    level_lights_ = host_->LevelLights(kPickReachMetres, kPickMost);
    level_lights_at_ = now_s;
  }
  // The one under the pointer: the nearest dot within reach, the nearer light of two on one spot.
  const ImGuiIO& io = ImGui::GetIO();
  const LightInfo* under = nullptr;
  float best = kMarkerReach * monitor_.h;
  for (const LightInfo& light : level_lights_) {
    ImVec2 centre;
    if (!at(light.position, &centre)) continue;
    const float dx = centre.x - io.MousePos.x, dy = centre.y - io.MousePos.y;
    const float d = std::sqrt(dx * dx + dy * dy);
    if (hovered && !flying && (d < best || (under && std::fabs(d - best) < px(1) && light.distance < under->distance))) {
      best = d;
      under = &light;
    }
  }
  light_under_ = under ? under->id : 0;
  // Farthest first, so that the near ones are drawn over them.
  std::vector<const LightInfo*> order;
  order.reserve(level_lights_.size());
  for (const LightInfo& light : level_lights_) order.push_back(&light);
  std::sort(order.begin(), order.end(), [](const LightInfo* a, const LightInfo* b) { return a->distance > b->distance; });
  for (const LightInfo* light : order) {
    ImVec2 centre;
    if (!at(light->position, &centre)) continue;
    const bool lit = light == under;
    const float r = lit ? px(9) : px(6.5f);
    list->AddCircleFilled(centre, r + px(2), IM_COL32(0, 0, 0, 150), 24);
    list->AddCircleFilled(centre, r, light->on ? color::Accent() : Hex(0x5A5A5A), 24);
    list->AddCircle(centre, r, light->on ? Shade(color::Accent(), 1.3f) : Hex(0x9A9A9A), 24, std::max(1.0f, px(1.2f)));
    if (light->item != 0) {
      // Already the film's: ringed in its tape colour.
      for (const Item& item : doc_->shot().items) {
        if (item.id == light->item) list->AddCircle(centre, r + px(4), Tape(item.tape), 24, px(2));
      }
    }
    if (lit) list->AddCircle(centre, r + px(7), color::kText, 24, px(1.5f));
  }
  // What a click does, in a chip at the foot of the picture.
  std::string text;
  if (under) {
    text = std::string(LightKindTitle(under->kind)) + (under->on ? ", on" : ", off");
    if (under->distance >= 0) text += ", " + LightDistance(under->distance);
    text += under->item != 0 ? ": in the film already (click to show it)" : ": click to add it to the film";
  } else {
    text = level_lights_.empty() ? "No lights within " + Format("%.0f m", kPickReachMetres) + " of the camera (Esc gives up)"
                                 : "Click a light to add it to the film: lit dots are on, grey ones off (Esc gives up)";
  }
  const float width = TextWidth(fonts_.caption, text) + px(14);
  const ImVec2 chip_min(monitor_.x + px(10), monitor_.y + monitor_.h - fonts_.caption->FontSize - px(18));
  const ImVec2 chip_max(chip_min.x + width, chip_min.y + fonts_.caption->FontSize + px(8));
  Glass(list, chip_min, chip_max, px(4), 200);
  list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(chip_min.x + px(7), chip_min.y + px(4)), color::Accent(),
                text.c_str());
  if (under && !flying) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  if (ImGui::IsItemActivated() && !flying) {
    if (under) {
      const LightInfo chosen = *under;
      EndPickingLight();
      AddLightFrom(chosen);
    }
    return true;   // no actor is picked meanwhile
  }
  return true;
}

}  // namespace bf6d::ui
