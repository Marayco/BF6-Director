#pragma once

// The BF6 Director editor interface. It draws with Dear ImGui into whatever host gives it
// a frame: the injected plugin, or the stand-alone UI lab (tools/ui-lab).
//
// One workspace, docked to the window edges:
//
//   top bar     search for any action, undo, back to flying the camera
//   left        the outliner: the cameras of the film and the keys of the one in use
//   picture     the game's frame as a monitor, never covered by a panel
//   right       properties, one page at a time: Camera, Look, World
//   timeline    transport, timecode, one track per camera with its keys
//   status      what the next key press does, and the link to the game
//
// The film is one timeline: there are no shots to choose between. What a page shows is
// what the host can reach in the game (Host::Has): a control is there only when it works.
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

// A value of the game that a properties page shows and changes. Switches read 0 or 1.
// Each one was seen to change the game's picture before it went in (2026-12-06, measured on
// the frames the game presents); settings the game ignored are not here.
enum class Knob {
  CameraFov,          // degrees
  CameraRoll,         // degrees, positive tips the camera to the right
  FlySpeed,           // metres a second
  LookBrightness,     // 0 is the game's own; -1 darker to 1 brighter
  LookFade,           // 0 none to 1 black
  LookExposureFixed,  // switch: the exposure below instead of the game's metering
  LookExposure,       // EV
  LookBloom,          // switch
  LookVignette,       // switch
  LookGrain,          // switch
  LookDof,            // switch: depth of field as set below
  LookDofFocus,       // metres
  LookDofBlur,
  WorldFrozen,        // switch
  WorldSpeed,         // 1 is real time
  Count,
};

// What the editor is hosted by: the game through the plugin, or a stand-in.
class Host {
 public:
  virtual ~Host() = default;
  virtual bool Has(Knob knob) const = 0;             // it can be reached: the editor shows it
  virtual float Get(Knob knob) const = 0;
  virtual void Set(Knob knob, float value) = 0;
  virtual void Reset(Knob knob) = 0;                 // back to the game's own
  virtual bool View(CameraView* view) const = 0;     // what the camera sees now; false with none to read
  virtual bool CanFly() const = 0;                   // there is a flight to hand the keys back to
  virtual void Fly() = 0;                            // the editor goes down and the camera is flown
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
  bool own_clock = true;               // the editor moves a playing film on; false: the host does
  bool held = false;                   // a playing film waits (the world is frozen with it)
};

class DirectorUi {
 public:
  enum class Page { Camera, Look, World };

  DirectorUi(Document* document, Host* host);

  void SetFonts(const Fonts& fonts) { fonts_ = fonts; }
  void Frame(const FrameInput& input);

  PanelState& panels() { return panels_; }
  void ShowPage(Page page) { page_ = page; }
  void OpenPalette(const std::string& query = {});
  void ShowShortcuts(bool show) { shortcuts_open_ = show; }
  void Notify(const std::string& text, int level = 0);   // 0 note, 1 done, 2 problem
  bool RunAction(const std::string& id);
  // Where the picture was drawn in the last frame.
  const Rect& monitor() const { return monitor_; }
  // True while a text field has the keyboard.
  bool typing() const { return typing_; }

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
  const Item* Camera() const;          // the camera in use: the selected one, else the first
  // What the key button does now: 0 nothing to key, 1 add, 2 update, 3 remove.
  int KeyState() const;
  void KeyCamera();
  void RemoveKeyAtPlayhead();
  void RemoveCamera(int item_id);

  // director_ui.cpp
  void DrawPicture();
  void DrawTopBar();
  void DrawStatus();
  void DrawToasts();
  void DrawPalette();
  void DrawShortcutSheet();

  // director_panels.cpp
  void DrawOutliner();
  void DrawProperties();
  void DrawTimeline();
  void DrawPage(Page page);
  float PageStrip(ImVec2 pos, float width);

  // Building blocks.
  float px(float units) const;
  bool IconButton(const char* id, Icon icon, ImVec2 pos, float size, const std::string& tip,
                  const std::string& shortcut, bool active = false, ImU32 tint = 0);
  bool ActionButton(const char* action_id, Icon icon, ImVec2 pos, float size, bool active = false,
                    ImU32 tint = 0);
  float ButtonGroup(ImVec2 pos, float cell, float height, const GroupButton* buttons, int count);
  void RowPlate(ImDrawList* list, ImVec2 min, ImVec2 max, bool selected, bool hovered);
  void Tooltip(const std::string& text, const std::string& shortcut);
  float KeyCap(ImDrawList* list, ImVec2 pos, const std::string& text, bool draw = true);
  bool SectionHeader(const char* title, bool with_add, const char* add_tip);
  bool Section(const char* title, bool with_reset);
  void RowLabel(const char* label);
  bool SliderField(const char* label, float* value, float low, float high, const std::string& text);
  bool ToggleField(const char* label, bool* value);

  Document* doc_;
  Host* host_;
  Fonts fonts_;
  PanelState panels_;
  Layout layout_;
  Rect monitor_;
  const FrameInput* in_ = nullptr;
  float s_ = 1.0f;
  std::vector<Action> actions_;
  std::vector<Toast> toasts_;
  Page page_ = Page::Camera;
  bool typing_ = false;

  bool guides_ = true;
  int aspect_ = 0;

  bool palette_open_ = false;
  bool palette_focus_ = false;
  char palette_query_[96] = {};
  int palette_index_ = 0;
  bool shortcuts_open_ = false;

  char length_text_[32] = {};
  bool length_active_ = false;
  int drag_item_ = 0;                  // the track whose key is being dragged, if any
  int drag_key_ = 0;                   // the frame that key is at now
  float row_width_ = 0;                // properties content width for the current frame
};

}  // namespace bf6d::ui
