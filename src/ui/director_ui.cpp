#include "ui/director_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/command_palette.h"
#include "core/timecode.h"
#include "imgui_internal.h"

namespace bf6d::ui {
namespace {

struct Aspect {
  float ratio;
  const char* label;
};
// The game renders 16:9, so that comes first: the whole frame, as large as it fits.
const Aspect kAspects[] = {{16.0f / 9.0f, "16:9"}, {1.85f, "1.85:1"}, {2.39f, "2.39:1"}};
constexpr int kAspectCount = static_cast<int>(sizeof(kAspects) / sizeof(kAspects[0]));

ImVec2 Min(const Rect& r) { return ImVec2(r.x, r.y); }
ImVec2 Max(const Rect& r) { return ImVec2(r.right(), r.bottom()); }

std::string KeyName(ImGuiKey key) {
  if (key >= ImGuiKey_A && key <= ImGuiKey_Z) return std::string(1, static_cast<char>('A' + (key - ImGuiKey_A)));
  if (key >= ImGuiKey_0 && key <= ImGuiKey_9) return std::string(1, static_cast<char>('0' + (key - ImGuiKey_0)));
  switch (key) {
    case ImGuiKey_Space: return "Space";
    case ImGuiKey_LeftArrow: return "Left";
    case ImGuiKey_RightArrow: return "Right";
    case ImGuiKey_Home: return "Home";
    case ImGuiKey_End: return "End";
    case ImGuiKey_PageUp: return "Page Up";
    case ImGuiKey_PageDown: return "Page Down";
    case ImGuiKey_Delete: return "Del";
    case ImGuiKey_Tab: return "Tab";
    case ImGuiKey_F1: return "F1";
    case ImGuiKey_LeftBracket: return "[";
    case ImGuiKey_RightBracket: return "]";
    case ImGuiKey_Escape: return "Esc";
    default: return "?";
  }
}

std::string Seconds(int frames, int fps) {
  char text[32];
  std::snprintf(text, sizeof(text), "%.1f s", static_cast<double>(frames) / std::max(1, fps));
  return text;
}

}  // namespace

DirectorUi::DirectorUi(Document* document) : doc_(document) { BuildActions(); }

float DirectorUi::px(float units) const { return std::round(units * s_); }

// --- actions ---------------------------------------------------------------------------------

void DirectorUi::BuildActions() {
  const auto add = [this](const char* id, const char* title, const char* group, ImGuiKey key, int mods,
                          bool repeat, std::function<void()> run) {
    Action action;
    action.id = id;
    action.title = title;
    action.group = group;
    action.key = key;
    action.mods = mods;
    action.repeat = repeat;
    action.run = std::move(run);
    actions_.push_back(std::move(action));
  };
  const auto step = [this](int frames) {
    StopPlayback();
    doc_->SetPlayhead(doc_->playhead() + frames);
  };

  add("play", "Play or pause", "Playback", ImGuiKey_Space, 0, false, [this] {
    if (playing_) {
      StopPlayback();
      return;
    }
    if (doc_->playhead() >= doc_->shot().length - 1) doc_->SetPlayhead(0);
    playing_ = true;
    play_accum_ = 0;
  });
  add("step-back", "Step back one frame", "Playback", ImGuiKey_LeftArrow, 0, true, [step] { step(-1); });
  add("step-forward", "Step forward one frame", "Playback", ImGuiKey_RightArrow, 0, true, [step] { step(1); });
  add("to-start", "Go to the start of the shot", "Playback", ImGuiKey_Home, 0, false,
      [step] { step(-1000000); });
  add("to-end", "Go to the end of the shot", "Playback", ImGuiKey_End, 0, false, [step] { step(1000000); });
  add("prev-key", "Go to the previous key", "Playback", ImGuiKey_LeftBracket, 0, true, [this] {
    int frame = 0;
    if (doc_->PrevKey(&frame)) {
      StopPlayback();
      doc_->SetPlayhead(frame);
    } else {
      Notify("No key before the playhead.");
    }
  });
  add("next-key", "Go to the next key", "Playback", ImGuiKey_RightBracket, 0, true, [this] {
    int frame = 0;
    if (doc_->NextKey(&frame)) {
      StopPlayback();
      doc_->SetPlayhead(frame);
    } else {
      Notify("No key after the playhead.");
    }
  });
  add("record", "Record a take", "Playback", ImGuiKey_R, 0, false, [this] { ToggleRecord(); });

  add("undo", "Undo", "Edit", ImGuiKey_Z, 1, true, [this] {
    const std::string label = doc_->UndoLabel();
    if (doc_->Undo()) {
      Notify("Undone: " + label);
    } else {
      Notify("Nothing to undo.");
    }
  });
  add("redo", "Redo", "Edit", ImGuiKey_Y, 1, true, [this] {
    const std::string label = doc_->RedoLabel();
    if (doc_->Redo()) {
      Notify("Redone: " + label);
    } else {
      Notify("Nothing to redo.");
    }
  });
  add("key", "Add or remove a key at the playhead", "Edit", ImGuiKey_K, 0, false, [this] {
    if (!doc_->ToggleKey()) Notify("Select an actor, vehicle or camera first, then key it.");
  });
  add("remove", "Remove the selection from the shot", "Edit", ImGuiKey_Delete, 0, false, [this] {
    const Item* item = doc_->selected();
    if (!item) {
      Notify("Nothing is selected.");
    } else if (item->kind == ItemKind::World) {
      Notify("The world stays in every shot.");
    } else {
      const std::string name = item->name;
      doc_->RemoveSelected();
      Notify("Removed " + name + ". Ctrl+Z brings it back.", 1);
    }
  });
  add("add-actor", "Add an actor", "Edit", ImGuiKey_None, 0, false,
      [this] { doc_->AddItem(ItemKind::Actor, "New actor"); });
  add("add-vehicle", "Add a vehicle", "Edit", ImGuiKey_None, 0, false,
      [this] { doc_->AddItem(ItemKind::Vehicle, "New vehicle"); });
  add("add-camera", "Add a camera", "Edit", ImGuiKey_None, 0, false,
      [this] { doc_->AddItem(ItemKind::Camera, "New camera"); });

  add("new-shot", "New shot", "Shots", ImGuiKey_N, 1, false, [this] {
    StopPlayback();
    doc_->AddShot("Shot " + std::to_string(doc_->film().shots.size() + 1));
  });
  add("duplicate-shot", "Duplicate this shot", "Shots", ImGuiKey_D, 1, false, [this] {
    StopPlayback();
    doc_->DuplicateShot();
  });
  add("delete-shot", "Delete this shot", "Shots", ImGuiKey_None, 0, false, [this] {
    StopPlayback();
    const std::string name = doc_->shot().name;
    if (doc_->DeleteShot()) {
      Notify("Deleted " + name + ". Ctrl+Z brings it back.", 1);
    } else {
      Notify("A film needs at least one shot.");
    }
  });
  add("prev-shot", "Previous shot", "Shots", ImGuiKey_PageUp, 0, false, [this] {
    StopPlayback();
    doc_->SelectShot(doc_->shot_index() - 1);
  });
  add("next-shot", "Next shot", "Shots", ImGuiKey_PageDown, 0, false, [this] {
    StopPlayback();
    doc_->SelectShot(doc_->shot_index() + 1);
  });

  add("toggle-left", "Show or hide the shot list", "View", ImGuiKey_1, 1, false,
      [this] { panels_.left = !panels_.left; });
  add("toggle-timeline", "Show or hide the timeline", "View", ImGuiKey_2, 1, false,
      [this] { panels_.timeline = !panels_.timeline; });
  add("toggle-right", "Show or hide the properties", "View", ImGuiKey_3, 1, false,
      [this] { panels_.right = !panels_.right; });
  add("clean", "Clean view: picture only", "View", ImGuiKey_Tab, 0, false, [this] {
    panels_.clean = !panels_.clean;
    if (panels_.clean) Notify("Clean view. Tab brings the editor back.");
  });
  add("guides", "Show or hide framing guides", "View", ImGuiKey_G, 0, false, [this] { guides_ = !guides_; });
  add("aspect", "Next picture aspect", "View", ImGuiKey_G, 2, false, [this] {
    aspect_ = (aspect_ + 1) % kAspectCount;
    Notify(std::string("Picture aspect ") + kAspects[aspect_].label);
  });
  add("palette", "Search actions", "View", ImGuiKey_K, 1, false, [this] { OpenPalette(); });
  add("shortcuts", "Show keyboard shortcuts", "View", ImGuiKey_F1, 0, false,
      [this] { shortcuts_open_ = !shortcuts_open_; });
}

const DirectorUi::Action* DirectorUi::FindAction(const std::string& id) const {
  for (const Action& action : actions_) {
    if (action.id == id) return &action;
  }
  return nullptr;
}

std::string DirectorUi::ShortcutText(const Action& action) const {
  if (action.key == ImGuiKey_None) return {};
  std::string text;
  if (action.mods & 1) text += "Ctrl+";
  if (action.mods & 2) text += "Shift+";
  return text + KeyName(action.key);
}

bool DirectorUi::RunAction(const std::string& id) {
  const Action* action = FindAction(id);
  if (!action) return false;
  action->run();
  return true;
}

void DirectorUi::OpenPalette(const std::string& query) {
  palette_open_ = true;
  palette_focus_ = true;
  palette_index_ = 0;
  shortcuts_open_ = false;
  strncpy_s(palette_query_, query.c_str(), _TRUNCATE);
}

void DirectorUi::Notify(const std::string& text, int level) {
  // The same message twice in a row replaces itself and does not stack.
  if (!toasts_.empty() && toasts_.back().text == text) {
    toasts_.back().age = 0;
    return;
  }
  toasts_.push_back({text, level, 0.0f});
  if (toasts_.size() > 4) toasts_.erase(toasts_.begin());
}

void DirectorUi::StopPlayback() {
  if (recording_) {
    ToggleRecord();
    return;
  }
  playing_ = false;
}

void DirectorUi::ToggleRecord() {
  if (!recording_) {
    recording_ = true;
    playing_ = true;
    play_accum_ = 0;
    ++take_;
    if (doc_->playhead() >= doc_->shot().length - 1) doc_->SetPlayhead(0);
    record_start_ = doc_->playhead();
    return;
  }
  recording_ = false;
  playing_ = false;
  const int frames = std::max(0, doc_->playhead() - record_start_);
  Notify("Take " + std::to_string(take_) + " kept, " + Seconds(frames, doc_->film().fps) + ".", 1);
}

const Item* DirectorUi::ViewCamera() const {
  // Through the selected camera while one is selected, else the first one in the shot.
  return bf6d::ViewCamera(doc_->shot(), doc_->selected_id());
}

void DirectorUi::Advance(float dt) {
  if (playing_) {
    play_accum_ += dt * static_cast<float>(doc_->film().fps);
    const int frames = static_cast<int>(play_accum_);
    if (frames > 0) {
      play_accum_ -= static_cast<float>(frames);
      const int last = doc_->shot().length - 1;
      doc_->SetPlayhead(std::min(last, doc_->playhead() + frames));
      if (doc_->playhead() >= last) StopPlayback();
    }
  }
  for (Toast& toast : toasts_) toast.age += dt;
  toasts_.erase(std::remove_if(toasts_.begin(), toasts_.end(), [](const Toast& t) { return t.age > 4.0f; }),
                toasts_.end());
}

void DirectorUi::HandleShortcuts() {
  ImGuiIO& io = ImGui::GetIO();
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
    if (palette_open_) {
      palette_open_ = false;
    } else if (shortcuts_open_) {
      shortcuts_open_ = false;
    } else if (panels_.clean) {
      panels_.clean = false;
    } else if (!io.WantTextInput) {
      doc_->Select(0);
    }
    return;
  }
  if (palette_open_) return;   // the palette owns the keyboard while it is open
  for (const Action& action : actions_) {
    if (action.key == ImGuiKey_None) continue;
    const bool ctrl = (action.mods & 1) != 0;
    const bool shift = (action.mods & 2) != 0;
    if (io.KeyCtrl != ctrl || io.KeyShift != shift || io.KeyAlt) continue;
    if (io.WantTextInput && !ctrl) continue;   // typing in a field: letters are letters
    if (shortcuts_open_ && action.id != "shortcuts") continue;
    if (ImGui::IsKeyPressed(action.key, action.repeat)) {
      action.run();
      return;
    }
  }
}

// --- building blocks -------------------------------------------------------------------------

float DirectorUi::KeyCap(ImDrawList* list, ImVec2 pos, const std::string& text, bool draw) {
  const float pad = px(6);
  const float height = fonts_.caption->FontSize + px(4);
  const float width = TextWidth(fonts_.caption, text) + pad * 2;
  if (draw) {
    const ImVec2 max(pos.x + width, pos.y + height);
    // A key seen from the front: its skirt shows under the cap.
    list->AddRectFilled(ImVec2(pos.x, pos.y + px(2)), ImVec2(max.x, max.y + px(2)), color::kSeam, px(4));
    Raised(list, pos, max, px(4), Hex(0x4C4C4C), Hex(0x393939));
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(pos.x + pad, pos.y + px(2)), color::kText,
                  text.c_str());
  }
  return width;
}

void DirectorUi::Tooltip(const std::string& text, const std::string& shortcut) {
  if (GImGui->HoveredIdTimer < 0.45f) return;   // not while the pointer is just passing
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(10), px(7)));
  ImGui::BeginTooltip();
  ImGui::TextUnformatted(text.c_str());
  if (!shortcut.empty()) {
    ImGui::SameLine(0, px(10));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = KeyCap(ImGui::GetWindowDrawList(), at, shortcut);
    ImGui::Dummy(ImVec2(width, fonts_.caption->FontSize + px(6)));
  }
  ImGui::EndTooltip();
  ImGui::PopStyleVar();
}

// An icon on its own: nothing behind it until the pointer is over it, then a button face.
bool DirectorUi::IconButton(const char* id, Icon icon, ImVec2 pos, float size, const std::string& tip,
                            const std::string& shortcut, bool active, ImU32 tint) {
  ImGui::SetCursorScreenPos(pos);
  ImGui::PushID(id);
  const bool clicked = ImGui::InvisibleButton("##button", ImVec2(size, size));
  const bool hovered = ImGui::IsItemHovered();
  const bool held = ImGui::IsItemActive();
  ImDrawList* list = ImGui::GetWindowDrawList();
  if (hovered || held) {
    ButtonFace(list, pos, ImVec2(pos.x + size, pos.y + size), px(5), held ? Face::Held : Face::Hover);
  }
  ImU32 colour = tint ? tint : active ? color::kText : color::kTextDim;
  if (hovered && !tint) colour = color::kText;
  DrawIcon(list, icon, ImVec2(pos.x + size * 0.5f, pos.y + size * 0.5f + (held ? Pixel() : 0.0f)),
           std::round(size * 0.64f), colour);
  if (hovered && !tip.empty()) Tooltip(tip, shortcut);
  ImGui::PopID();
  return clicked;
}

bool DirectorUi::ActionButton(const char* action_id, Icon icon, ImVec2 pos, float size, bool active,
                              ImU32 tint) {
  const Action* action = FindAction(action_id);
  if (!action) return false;
  const bool clicked = IconButton(action_id, icon, pos, size, action->title, ShortcutText(*action), active, tint);
  if (clicked) action->run();
  return clicked;
}

// Buttons that belong together share one raised face, split by seams. Returns its width.
float DirectorUi::ButtonGroup(ImVec2 pos, float cell, float height, const GroupButton* buttons, int count) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float seam = Pixel();
  const float width = cell * static_cast<float>(count) - seam * static_cast<float>(count - 1);
  SoftShadow(list, pos, ImVec2(pos.x + width, pos.y + height), px(6), px(3), 120);
  for (int i = 0; i < count; ++i) {
    const GroupButton& button = buttons[i];
    const Action* action = FindAction(button.action);
    if (!action) continue;
    const ImVec2 min(pos.x + (cell - seam) * static_cast<float>(i), pos.y);
    const ImVec2 max(min.x + cell, pos.y + height);
    ImGui::SetCursorScreenPos(min);
    ImGui::PushID(button.action);
    const bool clicked = ImGui::InvisibleButton("##cell", ImVec2(cell, height));
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    ImGui::PopID();
    const ImDrawFlags corners = count == 1   ? ImDrawFlags_RoundCornersAll
                                : i == 0     ? ImDrawFlags_RoundCornersLeft
                                : i == count - 1 ? ImDrawFlags_RoundCornersRight
                                                 : ImDrawFlags_RoundCornersNone;
    const bool latched = button.on && button.lamp == 0;
    ButtonFace(list, min, max, px(6), held ? Face::Held : latched ? Face::On : hovered ? Face::Hover : Face::Rest,
               corners);
    const ImVec2 center(min.x + cell * 0.5f, min.y + height * 0.5f + (held ? seam : 0.0f));
    ImU32 colour = !button.enabled ? color::kLineStrong : latched || hovered ? color::kText : Hex(0xC6C6C6);
    if (button.on && button.lamp) {
      // Lit from inside, in its own colour.
      colour = button.lamp;
      const float r = height * 0.2f;
      Glow(list, ImVec2(center.x - r, center.y - r), ImVec2(center.x + r, center.y + r), r, px(7), button.lamp, 80);
    }
    DrawIcon(list, button.icon, center, std::round(height * 0.6f), colour);
    if (hovered) Tooltip(action->title, ShortcutText(*action));
    if (clicked) action->run();
  }
  return width;
}

// The plate under a row of a list: raised when it is the selection, a tint under the pointer.
void DirectorUi::RowPlate(ImDrawList* list, ImVec2 min, ImVec2 max, bool selected, bool hovered) {
  if (selected) {
    SoftShadow(list, min, max, px(5), px(3), 100);
    Raised(list, min, max, px(5), Hex(0x424242), Hex(0x353535));
  } else if (hovered) {
    list->AddRectFilled(min, max, color::kRaised, px(5));
  }
}

// --- frame -----------------------------------------------------------------------------------

void DirectorUi::Frame(const FrameInput& input) {
  in_ = &input;
  s_ = input.scale;
  SetPixel(input.scale);
  Advance(input.dt);
  HandleShortcuts();
  layout_ = ComputeLayout(input.width, input.height, input.scale, panels_);

  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(ImVec2(input.width, input.height));
  const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                 ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse;
  ImGui::Begin("##director", nullptr, flags);
  DrawPicture();
  if (!panels_.clean) {
    DrawLeft();
    DrawInspector();
    DrawTimeline();
    DrawStatus();
    DrawTopBar();   // last: it is the highest surface and shades what lies under its edge
  }
  ImGui::End();

  DrawToasts();
  DrawPalette();
  DrawShortcutSheet();
}

// --- picture ---------------------------------------------------------------------------------

void DirectorUi::DrawPicture() {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const Rect& area = layout_.picture;
  list->AddRectFilled(Min(area), Max(area), panels_.clean ? IM_COL32_BLACK : color::kWell);
  const float pad = panels_.clean ? 0.0f : px(14);
  const Rect inner{area.x + pad, area.y + pad, area.w - pad * 2, area.h - pad * 2};
  const float aspect = kAspects[aspect_].ratio;
  monitor_ = FitAspect(inner, aspect);
  if (monitor_.w <= 0 || monitor_.h <= 0) return;

  if (!panels_.clean) {
    // The picture stands on the floor of a well. The panels around it are higher and shade
    // the floor along its sides, most of all under the top bar; the picture, standing on
    // the floor, throws a shadow of its own.
    const float reach = px(18);
    EdgeShadow(list, Min(area), ImVec2(area.right(), area.y + reach), Side::Top, 235);
    EdgeShadow(list, ImVec2(area.x, area.bottom() - reach), Max(area), Side::Bottom, 110);
    if (layout_.left.w > 0) EdgeShadow(list, Min(area), ImVec2(area.x + reach, area.bottom()), Side::Left, 200);
    if (layout_.right.w > 0) EdgeShadow(list, ImVec2(area.right() - reach, area.y), Max(area), Side::Right, 200);
    SoftShadow(list, Min(monitor_), Max(monitor_), 0, px(11), 210);
    list->AddRectFilled(ImVec2(monitor_.x - Pixel(), monitor_.y - Pixel()),
                        ImVec2(monitor_.right() + Pixel(), monitor_.bottom() + Pixel()), IM_COL32_BLACK);
  }

  if (in_->picture) {
    // Fill the monitor: crop the frame to the film's aspect, never stretch it.
    ImVec2 uv0(0, 0);
    ImVec2 uv1(1, 1);
    if (in_->picture_aspect > aspect) {
      const float keep = aspect / in_->picture_aspect;
      uv0.x = (1.0f - keep) * 0.5f;
      uv1.x = 1.0f - uv0.x;
    } else {
      const float keep = in_->picture_aspect / aspect;
      uv0.y = (1.0f - keep) * 0.5f;
      uv1.y = 1.0f - uv0.y;
    }
    list->AddImage(in_->picture, Min(monitor_), Max(monitor_), uv0, uv1);
  } else {
    FillV(list, Min(monitor_), Max(monitor_), Hex(0x1C1C1C), Hex(0x161616));
    const std::string text = "No picture yet. Start the campaign and the game's frame shows here.";
    list->AddText(fonts_.body, fonts_.body->FontSize,
                  ImVec2(monitor_.x + (monitor_.w - TextWidth(fonts_.body, text)) * 0.5f,
                         monitor_.y + monitor_.h * 0.5f - fonts_.body->FontSize * 0.5f),
                  color::kTextFaint, text.c_str());
  }
  if (panels_.clean) return;   // clean view is the picture and nothing else

  if (guides_) {
    const ImU32 guide = IM_COL32(255, 255, 255, 46);
    for (int i = 1; i <= 2; ++i) {
      const float x = std::round(monitor_.x + monitor_.w * static_cast<float>(i) / 3.0f);
      const float y = std::round(monitor_.y + monitor_.h * static_cast<float>(i) / 3.0f);
      list->AddLine(ImVec2(x, monitor_.y), ImVec2(x, monitor_.bottom()), guide);
      list->AddLine(ImVec2(monitor_.x, y), ImVec2(monitor_.right(), y), guide);
    }
  }

  // Marks: where each actor and vehicle stands, in its tape colour.
  for (const Mark& mark : in_->marks) {
    const Item* item = nullptr;
    for (const Item& candidate : doc_->shot().items) {
      if (candidate.id == mark.item_id) item = &candidate;
    }
    if (!item || item->hidden || item->kind == ItemKind::Camera || item->kind == ItemKind::World) continue;
    const bool selected = item->id == doc_->selected_id();
    const ImVec2 foot(std::round(monitor_.x + monitor_.w * mark.x), std::round(monitor_.y + monitor_.h * mark.y));
    const float label_width = TextWidth(fonts_.caption, item->name) + px(16);
    const float label_height = fonts_.caption->FontSize + px(7);
    const ImVec2 label_min(std::round(foot.x - label_width * 0.5f), foot.y - px(22) - label_height);
    const ImVec2 label_max(label_min.x + label_width, label_min.y + label_height);

    ImGui::SetCursorScreenPos(ImVec2(label_min.x, label_min.y));
    ImGui::PushID(item->id);
    if (ImGui::InvisibleButton("##mark", ImVec2(label_width, label_height + px(30)))) doc_->Select(item->id);
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();

    // A T of tape on the floor, the way a mark is laid on a set; a shadow lifts it off the
    // picture so it reads on any ground.
    const ImU32 tape = Tape(item->tape);
    const float lift = px(1.5f);
    const ImU32 shadow = IM_COL32(0, 0, 0, 150);
    list->AddRectFilled(ImVec2(foot.x - px(12), foot.y - px(3) + lift), ImVec2(foot.x + px(12), foot.y + px(2) + lift), shadow, px(1.5f));
    list->AddRectFilled(ImVec2(foot.x - px(3), foot.y - px(15) + lift), ImVec2(foot.x + px(3), foot.y - px(2) + lift), shadow, px(1.5f));
    FillV(list, ImVec2(foot.x - px(2.5f), foot.y - px(15)), ImVec2(foot.x + px(2.5f), foot.y - px(2)), Shade(tape, 1.12f), tape, px(1));
    FillV(list, ImVec2(foot.x - px(11), foot.y - px(3)), ImVec2(foot.x + px(11), foot.y + px(2)), Shade(tape, 1.12f), Shade(tape, 0.8f), px(1));

    Glass(list, label_min, label_max, px(4), selected || hovered ? 228u : 185u);
    list->AddRectFilled(ImVec2(label_min.x + px(3), label_min.y + px(3)), ImVec2(label_min.x + px(6), label_max.y - px(3)), tape, px(1.5f));
    if (selected) list->AddRect(label_min, label_max, color::kAccent, px(4), 0, Pixel());
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(label_min.x + px(11), label_min.y + px(3)),
                  selected ? color::kText : Hex(0xD0D0D0), item->name.c_str());
  }

  // Which camera this is, in the corner of the monitor.
  const float chip_height = fonts_.caption->FontSize + px(10);
  if (const Item* camera = ViewCamera()) {
    char lens[64];
    std::snprintf(lens, sizeof(lens), "%.0f mm   f/%.1f", static_cast<double>(camera->focal_mm),
                  static_cast<double>(camera->aperture));
    const float name_width = TextWidth(fonts_.caption, camera->name);
    const float width = name_width + TextWidth(fonts_.caption, lens) + px(38);
    const ImVec2 chip_min(monitor_.x + px(10), monitor_.y + px(10));
    const ImVec2 chip_max(chip_min.x + width, chip_min.y + chip_height);
    Glass(list, chip_min, chip_max, px(5), 190);
    list->AddRectFilled(ImVec2(chip_min.x + px(4), chip_min.y + px(4)), ImVec2(chip_min.x + px(7), chip_max.y - px(4)),
                        Tape(camera->tape), px(1.5f));
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(chip_min.x + px(13), chip_min.y + px(5)),
                  color::kText, camera->name.c_str());
    list->AddText(fonts_.caption, fonts_.caption->FontSize,
                  ImVec2(chip_min.x + px(25) + name_width, chip_min.y + px(5)), color::kTextDim, lens);
  } else {
    const char* text = "No camera in this shot: this is the game's own camera";
    const ImVec2 chip_min(monitor_.x + px(10), monitor_.y + px(10));
    const ImVec2 chip_max(chip_min.x + TextWidth(fonts_.caption, text) + px(20), chip_min.y + chip_height);
    Glass(list, chip_min, chip_max, px(5), 190);
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(chip_min.x + px(10), chip_min.y + px(5)),
                  color::kTextDim, text);
  }

  // Picture aspect, top right. Click for the next one.
  {
    const std::string label = kAspects[aspect_].label;
    const float width = TextWidth(fonts_.caption, label) + px(18);
    const ImVec2 chip_min(monitor_.right() - px(10) - width, monitor_.y + px(10));
    const ImVec2 chip_max(chip_min.x + width, chip_min.y + chip_height);
    ImGui::SetCursorScreenPos(chip_min);
    const bool clicked = ImGui::InvisibleButton("##aspect", ImVec2(width, chip_height));
    const bool hovered = ImGui::IsItemHovered();
    Glass(list, chip_min, chip_max, px(5), hovered ? 235u : 190u);
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(chip_min.x + px(9), chip_min.y + px(5)),
                  hovered ? color::kText : color::kTextDim, label.c_str());
    if (const Action* action = FindAction("aspect")) {
      if (hovered) Tooltip(action->title, ShortcutText(*action));
      if (clicked) action->run();
    }
  }

  if (recording_) {
    list->AddRect(Min(monitor_), Max(monitor_), color::kRecord, 0, 0, std::max(2.0f, px(2)));
    const std::string label = "Recording take " + std::to_string(take_);
    const float width = TextWidth(fonts_.caption, label) + px(34);
    const ImVec2 chip_min(std::round(monitor_.x + (monitor_.w - width) * 0.5f), monitor_.y + px(10));
    const ImVec2 chip_max(chip_min.x + width, chip_min.y + chip_height);
    Glass(list, chip_min, chip_max, px(5), 220);
    Lamp(list, ImVec2(chip_min.x + px(13), (chip_min.y + chip_max.y) * 0.5f), px(4), color::kRecord, true);
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(chip_min.x + px(24), chip_min.y + px(5)),
                  color::kText, label.c_str());
  }
}

// --- top bar ---------------------------------------------------------------------------------

void DirectorUi::DrawTopBar() {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const Rect& bar = layout_.top;
  // The bar is the highest surface: it shades the panels under its lower edge.
  EdgeShadow(list, ImVec2(bar.x, bar.bottom()), ImVec2(layout_.left.right(), bar.bottom() + px(9)), Side::Top, 90);
  if (layout_.right.w > 0) {
    EdgeShadow(list, ImVec2(layout_.right.x, bar.bottom()), ImVec2(bar.right(), bar.bottom() + px(9)), Side::Top, 90);
  }
  FillV(list, Min(bar), Max(bar), color::kBarTop, color::kBarBottom);
  HLine(list, bar.x, bar.right(), bar.y, IM_COL32(255, 255, 255, 20));
  HLine(list, bar.x, bar.right(), bar.bottom() - Pixel(), color::kSeam);

  const float button = px(28);
  const float y = bar.y + std::round((bar.h - button) * 0.5f);
  float x = bar.x + px(8);
  const GroupButton views[] = {{"toggle-left", Icon::PanelLeft, panels_.left},
                               {"toggle-timeline", Icon::PanelBottom, panels_.timeline},
                               {"toggle-right", Icon::PanelRight, panels_.right}};
  x += ButtonGroup(ImVec2(x, y), px(31), button, views, 3) + px(14);

  // Film, then where you are in it.
  const Film& film = doc_->film();
  const float text_y = bar.y + std::round((bar.h - fonts_.body->FontSize) * 0.5f);
  const float search_width = std::min(px(340), bar.w * 0.28f);
  const float search_x = std::round(bar.x + (bar.w - search_width) * 0.5f);
  const float title_room = search_x - px(16) - x;
  const std::string title = film.title.empty() ? "Untitled film" : film.title;
  DrawTextFit(list, fonts_.body, ImVec2(x, text_y), title_room, color::kText, title);
  float after = x + std::min(title_room, TextWidth(fonts_.body, title));
  if (doc_->dirty() && title_room > 0) {
    Lamp(list, ImVec2(after + px(10), bar.y + bar.h * 0.5f), px(3.2f), color::kAccent, true);
    after += px(18);
    ImGui::SetCursorScreenPos(ImVec2(after - px(16), bar.y + bar.h * 0.5f - px(7)));
    ImGui::Dummy(ImVec2(px(14), px(14)));
    if (ImGui::IsItemHovered()) Tooltip("Changes since the last save", {});
  }
  char where[64];
  std::snprintf(where, sizeof(where), "Shot %d of %d", doc_->shot_index() + 1, static_cast<int>(film.shots.size()));
  const std::string place = std::string(where) + "   " + doc_->shot().name;
  DrawTextFit(list, fonts_.body, ImVec2(after + px(14), text_y), search_x - px(16) - (after + px(14)),
              color::kTextDim, place);

  // Search: the way to every action.
  {
    const ImVec2 box_min(search_x, bar.y + std::round((bar.h - px(28)) * 0.5f));
    const ImVec2 box_max(search_x + search_width, box_min.y + px(28));
    ImGui::SetCursorScreenPos(box_min);
    const bool clicked = ImGui::InvisibleButton("##search", ImVec2(search_width, px(28)));
    const bool hovered = ImGui::IsItemHovered();
    Recessed(list, box_min, box_max, px(6), hovered ? color::kInsetHover : color::kInset);
    DrawIcon(list, Icon::Search, ImVec2(box_min.x + px(16), box_min.y + px(14)), px(15), color::kTextDim);
    list->AddText(fonts_.body, fonts_.body->FontSize,
                  ImVec2(box_min.x + px(32), box_min.y + std::round((px(28) - fonts_.body->FontSize) * 0.5f)),
                  hovered ? color::kText : color::kTextDim, "Search actions");
    const float cap = KeyCap(list, ImVec2(0, 0), "Ctrl+K", false);
    KeyCap(list, ImVec2(box_max.x - cap - px(6), box_min.y + std::round((px(28) - fonts_.caption->FontSize - px(5)) * 0.5f)),
           "Ctrl+K");
    if (clicked) OpenPalette();
  }

  // Right: undo, redo, clean view, record.
  float right = bar.right() - px(8);
  {
    const std::string label = recording_ ? "Stop" : "Record";
    const float width = TextWidth(fonts_.body, label) + px(42);
    const ImVec2 rec_min(right - width, y);
    const ImVec2 rec_max(right, y + button);
    ImGui::SetCursorScreenPos(rec_min);
    const bool clicked = ImGui::InvisibleButton("##record", ImVec2(width, button));
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    const float sink = held ? Pixel() : 0.0f;
    if (recording_) {
      // Lit: the whole button is the lamp.
      Glow(list, rec_min, rec_max, px(6), px(9), color::kRecord, 110);
      Raised(list, rec_min, rec_max, px(6), hovered ? Hex(0xF4666B) : Hex(0xEC555A), Hex(0xC2363C));
      DrawIcon(list, Icon::Stop, ImVec2(rec_min.x + px(16), rec_min.y + button * 0.5f + sink), px(13), IM_COL32_WHITE);
    } else {
      SoftShadow(list, rec_min, rec_max, px(6), px(3), 120);
      ButtonFace(list, rec_min, rec_max, px(6), held ? Face::Held : hovered ? Face::Hover : Face::Rest);
      const ImVec2 dot(rec_min.x + px(16), rec_min.y + button * 0.5f + sink);
      if (hovered) {
        Lamp(list, dot, px(4.5f), color::kRecord, true);
      } else {
        list->AddCircleFilled(dot, px(4.5f), color::kRecord, 20);
        list->AddCircleFilled(ImVec2(dot.x - px(1.3f), dot.y - px(1.5f)), px(1.6f), IM_COL32(255, 255, 255, 110), 12);
      }
    }
    list->AddText(fonts_.body, fonts_.body->FontSize,
                  ImVec2(rec_min.x + px(29), rec_min.y + std::round((button - fonts_.body->FontSize) * 0.5f) + sink),
                  color::kText, label.c_str());
    if (const Action* action = FindAction("record")) {
      if (hovered) Tooltip(recording_ ? "Stop and keep the take" : action->title, ShortcutText(*action));
      if (clicked) action->run();
    }
    right -= width + px(10);
  }
  right -= button;
  ActionButton("clean", Icon::Expand, ImVec2(right, y), button);
  right -= px(9);
  EtchV(list, right, bar.y + px(11), bar.bottom() - px(11));
  const GroupButton history[] = {{"undo", Icon::Undo, false, 0, doc_->CanUndo()},
                                 {"redo", Icon::Redo, false, 0, doc_->CanRedo()}};
  const float history_width = px(31) * 2 - Pixel();
  right -= px(10) + history_width;
  ButtonGroup(ImVec2(right, y), px(31), button, history, 2);
}

// --- status bar ------------------------------------------------------------------------------

void DirectorUi::DrawStatus() {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const Rect& bar = layout_.status;
  FillV(list, Min(bar), Max(bar), Hex(0x212121), color::kBase);
  HLine(list, bar.x, bar.right(), bar.y, color::kSeam);
  HLine(list, bar.x, bar.right(), bar.y + Pixel(), IM_COL32(255, 255, 255, 13));
  const float y = bar.y + Pixel() + std::round((bar.h - Pixel() - fonts_.caption->FontSize) * 0.5f);

  // Right: the link to the game, the frame rate, the scale; a groove between each.
  const auto readout = [&](float right_edge, const std::string& text, ImU32 colour) {
    const float left = right_edge - TextWidth(fonts_.caption, text);
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(left, y), colour, text.c_str());
    return left;
  };
  char text[48];
  std::snprintf(text, sizeof(text), "%d%%", static_cast<int>(std::round(s_ * 100.0f)));
  float right = readout(bar.right() - px(12), text, color::kTextFaint) - px(11);
  EtchV(list, right, bar.y + px(6), bar.bottom() - px(5));
  std::snprintf(text, sizeof(text), "%d fps", doc_->film().fps);
  right = readout(right - px(10), text, color::kTextFaint) - px(11);
  EtchV(list, right, bar.y + px(6), bar.bottom() - px(5));
  const std::string link = in_->link.empty() ? (in_->connected ? "Connected to the game" : "Not connected") : in_->link;
  right = readout(right - px(10), link, color::kTextDim);
  Lamp(list, ImVec2(right - px(10), bar.y + Pixel() + (bar.h - Pixel()) * 0.5f), px(3.5f),
       in_->connected ? color::kGo : Hex(0x9A9A9A), in_->connected);

  // Left: what the keys do right now.
  std::string hint;
  const Item* item = doc_->selected();
  if (recording_) {
    hint = "Recording. R or Space stops and keeps the take.";
  } else if (playing_) {
    hint = "Playing. Space pauses.";
  } else if (!item) {
    hint = "Click something in the shot to edit it. Space plays. Ctrl+K finds any action. F1 lists the keys.";
  } else if (item->locked) {
    hint = item->name + " is locked. Unlock it in the shot list to edit.";
  } else if (item->kind == ItemKind::World) {
    hint = "World selected. K keys time of day and haze at the playhead.";
  } else {
    hint = item->name + " selected. K keys it at the playhead. [ and ] jump between its keys. Del removes it.";
  }
  DrawTextFit(list, fonts_.caption, ImVec2(bar.x + px(12), y), right - px(32) - bar.x, color::kTextDim, hint);
}

// --- toasts ----------------------------------------------------------------------------------

void DirectorUi::DrawToasts() {
  if (toasts_.empty()) return;
  ImDrawList* list = ImGui::GetForegroundDrawList();
  const Rect& area = layout_.picture;
  float y = area.bottom() - px(18);
  for (size_t i = toasts_.size(); i-- > 0;) {
    const Toast& toast = toasts_[i];
    const float fade = std::min(1.0f, std::min(toast.age / 0.12f, (4.0f - toast.age) / 0.5f));
    if (fade <= 0) continue;
    const float width = std::min(TextWidth(fonts_.body, toast.text) + px(36), area.w - px(36));
    const float height = fonts_.body->FontSize + px(18);
    const ImVec2 box_min(area.right() - px(18) - width, y - height);
    const ImVec2 box_max(area.right() - px(18), y);
    const ImU32 bar = toast.level == 1 ? color::kGo : toast.level == 2 ? color::kRecord : color::kAccent;
    const int first = list->VtxBuffer.Size;
    SoftShadow(list, box_min, box_max, px(7), px(12), 190);
    Raised(list, box_min, box_max, px(7), Hex(0x3A3A3A), Hex(0x2C2C2C));
    const ImVec2 bar_min(box_min.x + px(9), box_min.y + px(9));
    const ImVec2 bar_max(box_min.x + px(12), box_max.y - px(9));
    Glow(list, bar_min, bar_max, px(1.5f), px(5), bar, 70);
    list->AddRectFilled(bar_min, bar_max, bar, px(1.5f));
    list->PushClipRect(box_min, ImVec2(box_max.x - px(10), box_max.y), true);
    list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(box_min.x + px(22), box_min.y + px(9)), color::kText,
                  toast.text.c_str());
    list->PopClipRect();
    Fade(list, first, fade);
    y -= height + px(9);
  }
}

// --- command palette ---------------------------------------------------------------------------

void DirectorUi::DrawPalette() {
  if (!palette_open_) return;
  std::vector<std::string> titles;
  titles.reserve(actions_.size());
  for (const Action& action : actions_) titles.push_back(action.title);
  const std::vector<size_t> found = FilterCommands(titles, palette_query_, 9);
  if (palette_index_ >= static_cast<int>(found.size())) palette_index_ = std::max(0, static_cast<int>(found.size()) - 1);

  const float width = std::min(px(600), in_->width - px(40));
  const float row = px(36);
  const float input_height = px(56);
  const float list_height = found.empty() ? row : row * static_cast<float>(found.size());
  const float height = input_height + list_height + px(40);
  const ImVec2 panel_min(std::round((in_->width - width) * 0.5f), std::round(in_->height * 0.16f));
  const ImVec2 panel_max(panel_min.x + width, panel_min.y + height);

  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(ImVec2(in_->width, in_->height));
  if (palette_focus_) ImGui::SetNextWindowFocus();
  ImGui::Begin("##palette", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                   ImGuiWindowFlags_NoSavedSettings);
  ImDrawList* list = ImGui::GetWindowDrawList();
  list->AddRectFilled(ImVec2(0, 0), ImVec2(in_->width, in_->height), IM_COL32(0, 0, 0, 125));
  SoftShadow(list, panel_min, panel_max, px(11), px(34), 215);
  Raised(list, panel_min, panel_max, px(11), Hex(0x323232), Hex(0x252525));

  // Query, in a field of its own.
  const ImVec2 field_min(panel_min.x + px(10), panel_min.y + px(10));
  const ImVec2 field_max(panel_max.x - px(10), panel_min.y + input_height - px(6));
  Recessed(list, field_min, field_max, px(7), color::kInset);
  DrawIcon(list, Icon::Search, ImVec2(field_min.x + px(19), (field_min.y + field_max.y) * 0.5f), px(17), color::kTextDim);
  ImGui::SetCursorScreenPos(ImVec2(field_min.x + px(38),
                                   field_min.y + std::round((field_max.y - field_min.y - fonts_.title->FontSize) * 0.5f) - px(2)));
  ImGui::PushFont(fonts_.title);
  ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, px(2)));
  ImGui::SetNextItemWidth(field_max.x - field_min.x - px(50));
  if (palette_focus_) {
    ImGui::SetKeyboardFocusHere();
    palette_focus_ = false;
  }
  const bool enter = ImGui::InputTextWithHint("##query", "Type what you want to do", palette_query_,
                                              sizeof(palette_query_), ImGuiInputTextFlags_EnterReturnsTrue);
  if (ImGui::IsItemEdited()) palette_index_ = 0;
  ImGui::PopStyleVar();
  ImGui::PopStyleColor();
  ImGui::PopFont();

  if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true)) palette_index_ = std::min(palette_index_ + 1, std::max(0, static_cast<int>(found.size()) - 1));
  if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true)) palette_index_ = std::max(palette_index_ - 1, 0);

  // Results.
  int run = -1;
  float y = panel_min.y + input_height;
  if (found.empty()) {
    list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(panel_min.x + px(20), y + std::round((row - fonts_.body->FontSize) * 0.5f)),
                  color::kTextFaint, "No action matches. Try another word, like key, shot or camera.");
  }
  for (size_t i = 0; i < found.size(); ++i) {
    const Action& action = actions_[found[i]];
    const ImVec2 row_min(panel_min.x + px(8), y + px(2));
    const ImVec2 row_max(panel_max.x - px(8), y + row - px(2));
    ImGui::SetCursorScreenPos(row_min);
    ImGui::PushID(static_cast<int>(i));
    if (ImGui::InvisibleButton("##result", ImVec2(row_max.x - row_min.x, row_max.y - row_min.y))) run = static_cast<int>(i);
    if (ImGui::IsItemHovered() && (ImGui::GetIO().MouseDelta.x != 0 || ImGui::GetIO().MouseDelta.y != 0)) {
      palette_index_ = static_cast<int>(i);
    }
    ImGui::PopID();
    const bool current = static_cast<int>(i) == palette_index_;
    if (current) {
      Raised(list, row_min, row_max, px(6), Hex(0x4A4A4A), Hex(0x3C3C3C));
      list->AddRectFilled(ImVec2(row_min.x + px(4), row_min.y + px(8)), ImVec2(row_min.x + px(7), row_max.y - px(8)), color::kAccent, px(1.5f));
    }
    const float text_y = y + std::round((row - fonts_.body->FontSize) * 0.5f);
    list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(row_min.x + px(16), text_y),
                  current ? color::kText : color::kTextDim, action.title.c_str());
    float right = row_max.x - px(10);
    const std::string shortcut = ShortcutText(action);
    if (!shortcut.empty()) {
      const float cap = KeyCap(list, ImVec2(0, 0), shortcut, false);
      KeyCap(list, ImVec2(right - cap, y + std::round((row - fonts_.caption->FontSize - px(5)) * 0.5f)), shortcut);
      right -= cap + px(12);
    }
    list->AddText(fonts_.caption, fonts_.caption->FontSize,
                  ImVec2(right - TextWidth(fonts_.caption, action.group), y + std::round((row - fonts_.caption->FontSize) * 0.5f)),
                  current ? color::kTextDim : color::kTextFaint, action.group.c_str());
    y += row;
  }
  if (found.empty()) y += row;

  EtchH(list, panel_min.x + px(10), panel_max.x - px(10), y + px(5));
  float hint_x = panel_min.x + px(18);
  const float hint_y = y + px(14);
  const auto hint = [&](const char* key, const char* text) {
    hint_x += KeyCap(list, ImVec2(hint_x, hint_y), key) + px(6);
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(hint_x, hint_y + px(2)), color::kTextFaint, text);
    hint_x += TextWidth(fonts_.caption, text) + px(16);
  };
  hint("Enter", "run");
  hint("Up", "and");
  hint("Down", "choose");
  hint("Esc", "close");

  if (enter && !found.empty()) run = palette_index_;
  const bool outside = ImGui::IsMouseClicked(0) && !ImGui::IsMouseHoveringRect(panel_min, panel_max, false);
  ImGui::End();

  if (run >= 0 && run < static_cast<int>(found.size())) {
    palette_open_ = false;
    actions_[found[static_cast<size_t>(run)]].run();
  } else if (outside) {
    palette_open_ = false;
  }
}

// --- shortcut sheet ----------------------------------------------------------------------------

void DirectorUi::DrawShortcutSheet() {
  if (!shortcuts_open_) return;
  // Groups in the order they first appear in the registry.
  std::vector<std::string> groups;
  for (const Action& action : actions_) {
    if (action.key == ImGuiKey_None) continue;
    if (std::find(groups.begin(), groups.end(), action.group) == groups.end()) groups.push_back(action.group);
  }
  const float column = px(330);
  const float row = px(29);
  // Two columns of groups when the window is wide enough for them.
  const size_t columns = in_->width >= column * 2 + px(120) ? 2 : 1;
  const size_t per_column = (groups.size() + columns - 1) / columns;
  float height = px(64);
  {
    float column_heights[2] = {0, 0};
    for (size_t g = 0; g < groups.size(); ++g) {
      size_t count = 0;
      for (const Action& action : actions_) count += action.key != ImGuiKey_None && action.group == groups[g] ? 1 : 0;
      column_heights[g / per_column] += px(36) + row * static_cast<float>(count) + px(10);
    }
    height += std::max(column_heights[0], column_heights[1]) + px(12);
  }
  const float width = column * static_cast<float>(columns) + px(40);
  const ImVec2 panel_min(std::round((in_->width - width) * 0.5f), std::round(std::max(px(20), (in_->height - height) * 0.5f)));
  const ImVec2 panel_max(panel_min.x + width, panel_min.y + height);

  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(ImVec2(in_->width, in_->height));
  ImGui::SetNextWindowFocus();
  ImGui::Begin("##shortcuts", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                   ImGuiWindowFlags_NoSavedSettings);
  ImDrawList* list = ImGui::GetWindowDrawList();
  list->AddRectFilled(ImVec2(0, 0), ImVec2(in_->width, in_->height), IM_COL32(0, 0, 0, 125));
  SoftShadow(list, panel_min, panel_max, px(11), px(34), 215);
  Raised(list, panel_min, panel_max, px(11), Hex(0x323232), Hex(0x252525));
  list->AddText(fonts_.title, fonts_.title->FontSize, ImVec2(panel_min.x + px(20), panel_min.y + px(18)), color::kText,
                "Keyboard shortcuts");
  const std::string close = "Esc or F1 closes";
  list->AddText(fonts_.caption, fonts_.caption->FontSize,
                ImVec2(panel_max.x - px(20) - TextWidth(fonts_.caption, close), panel_min.y + px(22)), color::kTextFaint,
                close.c_str());

  float column_y[2] = {panel_min.y + px(58), panel_min.y + px(58)};
  for (size_t g = 0; g < groups.size(); ++g) {
    const size_t c = g / per_column;
    const float x = panel_min.x + px(20) + column * static_cast<float>(c);
    float& y = column_y[c];
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(x, y + px(8)), color::kTextDim, groups[g].c_str());
    EtchH(list, x, x + column - px(20), y + px(29));
    y += px(36);
    for (const Action& action : actions_) {
      if (action.key == ImGuiKey_None || action.group != groups[g]) continue;
      const std::string shortcut = ShortcutText(action);
      const float cap = KeyCap(list, ImVec2(0, 0), shortcut, false);
      DrawTextFit(list, fonts_.body, ImVec2(x, y + std::round((row - fonts_.body->FontSize) * 0.5f)),
                  column - px(36) - cap, color::kText, action.title);
      KeyCap(list, ImVec2(x + column - px(20) - cap, y + std::round((row - fonts_.caption->FontSize - px(5)) * 0.5f)), shortcut);
      y += row;
    }
    y += px(10);
  }
  const bool outside = ImGui::IsMouseClicked(0) && !ImGui::IsMouseHoveringRect(panel_min, panel_max, false);
  ImGui::End();
  if (outside) shortcuts_open_ = false;
}

}  // namespace bf6d::ui
