#pragma once

// The BF6 Director editor interface. It draws with Dear ImGui into whatever host gives it
// a frame: the injected plugin, or the stand-alone UI lab (tools/ui-lab).
//
// One workspace, docked to the window edges, built around the shot:
//
//   top bar     film and shot, search for any action, undo, record
//   left        the shots of the film, and what is in the current shot
//   picture     the game's frame as a monitor, never covered by a panel
//   right       properties of whatever is selected (or of the shot)
//   timeline    transport, timecode, one track per thing in the shot
//   status      what the next key press does, and the link to the game
//
// Every action lives in one registry. The command palette, the keyboard shortcuts, the
// tooltips and the shortcut sheet are all generated from it, so they cannot disagree.

#include <functional>
#include <string>
#include <vector>

#include "core/film.h"
#include "core/ui_layout.h"
#include "imgui.h"
#include "ui/ui_style.h"

namespace bf6d::ui {

// Where an item's mark is in the picture: 0..1 across and down the monitor. The host
// supplies these (the plugin by projecting world positions).
struct Mark {
  int item_id = 0;
  float x = 0.5f;
  float y = 0.5f;
};

struct FrameInput {
  float width = 0;
  float height = 0;
  float scale = 1.0f;
  float dt = 0;                        // seconds since the previous frame
  ImTextureID picture = nullptr;       // the game's frame, or a stand-in
  float picture_aspect = 16.0f / 9.0f;
  bool connected = false;              // true when the picture comes from the game
  std::string link;                    // one line for the status bar
  std::vector<Mark> marks;
};

class DirectorUi {
 public:
  explicit DirectorUi(Document* document);

  void SetFonts(const Fonts& fonts) { fonts_ = fonts; }
  void Frame(const FrameInput& input);

  PanelState& panels() { return panels_; }
  void OpenPalette(const std::string& query = {});
  void ShowShortcuts(bool show) { shortcuts_open_ = show; }
  void Notify(const std::string& text, int level = 0);   // 0 note, 1 done, 2 problem
  bool RunAction(const std::string& id);

 private:
  struct Action {
    std::string id;
    std::string title;
    std::string group;
    ImGuiKey key = ImGuiKey_None;
    int mods = 0;                      // 1 Ctrl, 2 Shift
    bool repeat = false;
    std::function<void()> run;
  };
  struct Toast {
    std::string text;
    int level = 0;
    float age = 0;
  };
  struct GroupButton {
    const char* action;
    Icon icon;
    bool on = false;                   // latched: the face stays lit
    ImU32 lamp = 0;                    // with `on`: the icon shines in this colour instead
    bool enabled = true;
  };

  void BuildActions();
  const Action* FindAction(const std::string& id) const;
  std::string ShortcutText(const Action& action) const;
  void HandleShortcuts();
  void Advance(float dt);
  void StopPlayback();
  void ToggleRecord();
  const Item* ViewCamera() const;

  // director_ui.cpp
  void DrawPicture();
  void DrawTopBar();
  void DrawStatus();
  void DrawToasts();
  void DrawPalette();
  void DrawShortcutSheet();

  // director_panels.cpp
  void DrawLeft();
  void DrawInspector();
  void DrawTimeline();
  void InspectItem(const Item& item);
  void InspectShot();

  // Building blocks.
  float px(float units) const;
  bool IconButton(const char* id, Icon icon, ImVec2 pos, float size, const std::string& tip,
                  const std::string& shortcut, bool active = false, ImU32 tint = 0);
  bool ActionButton(const char* action_id, Icon icon, ImVec2 pos, float size, bool active = false,
                    ImU32 tint = 0);
  float ButtonGroup(ImVec2 pos, float cell, float height, const GroupButton* buttons, int count);
  void RowPlate(ImDrawList* list, ImVec2 min, ImVec2 max, bool selected, bool hovered);
  bool WellText(const char* id, std::string* text, float width, float height);
  void Tooltip(const std::string& text, const std::string& shortcut);
  float KeyCap(ImDrawList* list, ImVec2 pos, const std::string& text, bool draw = true);
  bool SectionHeader(const char* title, bool with_add, const char* add_tip);
  void Section(const char* title);
  void RowLabel(const char* label);
  bool FloatField(const char* label, float* value, float speed, float low, float high, const char* format);
  bool NumberWell(const char* id, ImVec2 pos, float width, float* value, float speed, float low, float high,
                  const char* format, const char* tag, ImU32 tag_colour);
  bool SliderField(const char* label, float* value, float low, float high, const std::string& text);
  bool ToggleField(const char* label, bool* value);
  bool TextField(const char* label, std::string* value);
  int Segmented(const char* label, const std::vector<std::string>& options, int current);

  Document* doc_;
  Fonts fonts_;
  PanelState panels_;
  Layout layout_;
  Rect monitor_;
  const FrameInput* in_ = nullptr;
  float s_ = 1.0f;
  std::vector<Action> actions_;
  std::vector<Toast> toasts_;

  bool playing_ = false;
  float play_accum_ = 0;
  bool recording_ = false;
  int take_ = 0;
  int record_start_ = 0;
  bool guides_ = true;
  int aspect_ = 0;

  bool palette_open_ = false;
  bool palette_focus_ = false;
  char palette_query_[96] = {};
  int palette_index_ = 0;
  bool shortcuts_open_ = false;

  char length_text_[32] = {};
  bool length_active_ = false;
  bool note_editing_ = false;
  bool note_focus_ = false;
  ImGuiID editing_id_ = 0;             // the number field being typed into, if any
  bool edit_focus_ = false;
  char edit_text_[32] = {};
  float row_width_ = 0;                // inspector content width for the current frame
};

}  // namespace bf6d::ui
