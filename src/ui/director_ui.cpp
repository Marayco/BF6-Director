#include "core/performance.h"
#include "ui/ui_parts.h"
#include "ui/director_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "core/actor_copy.h"
#include "core/cast.h"
#include "core/command_palette.h"
#include "core/file_names.h"
#include "core/motion.h"
#include "core/time_control.h"
#include "core/timecode.h"
#include "core/vehicle_cue.h"
#include "core/walk_plan.h"
#include "core/window_frame.h"
#include "imgui_internal.h"
#include "ui/key_codes.h"

namespace bf6d::ui {
namespace {

struct Aspect {
  float ratio;          // width over height; 0 for no gate
  const char* label;
};
// The aspect gates drawn over the picture, none first. The monitor always shows the whole
// frame at its own shape; a gate darkens what lies outside it and moves nothing.
const Aspect kAspects[] = {{0.0f, "Full frame"}, {16.0f / 9.0f, "16:9"}, {1.85f, "1.85:1"}, {2.39f, "2.39:1"}};
constexpr int kAspectCount = static_cast<int>(sizeof(kAspects) / sizeof(kAspects[0]));

ImVec2 Min(const Rect& r) { return ImVec2(r.x, r.y); }
ImVec2 Max(const Rect& r) { return ImVec2(r.right(), r.bottom()); }

// Whether a chord was pressed in this frame: its key went down with exactly its modifiers held.
bool ChordPressed(const Chord& chord, bool repeat) {
  if (chord.key == 0) return false;
  const ImGuiIO& io = ImGui::GetIO();
  if (io.KeyCtrl != chord.ctrl || io.KeyShift != chord.shift || io.KeyAlt != chord.alt) return false;
  const int button = ImGuiMouseButtonOfVk(chord.key);
  if (button >= 0) return ImGui::IsMouseClicked(button, repeat);
  const ImGuiKey key = ImGuiKeyOfVk(chord.key);
  return key != ImGuiKey_None && ImGui::IsKeyPressed(key, repeat);
}

// The undo step a new actor is added and placed in while the pointer carries it.
constexpr char kPlaceGesture[] = "place-actor";

// How near a walk's dot a click picks it, of the picture's height (DirectorUi::WalkPointUnder, which
// WalkInput in walk_tool.cpp picks with too).
constexpr float kWalkPointReach = 0.014f;

// A heading in degrees, 0 up to 360, as an actor keeps its facing.
float DegreesOf(float radians) {
  float degrees = std::fmod(radians * 180.0f / 3.14159265f, 360.0f);
  if (degrees < 0) degrees += 360.0f;
  return degrees;
}

}  // namespace

DirectorUi::DirectorUi(Document* document, Host* host) : doc_(document), host_(host) { BuildActions(); }

float DirectorUi::px(float units) const { return std::round(units * s_); }

// --- actions ---------------------------------------------------------------------------------

void DirectorUi::BuildActions() {
  // An action's keys are the person's (Settings > Keys): ApplyKeys gives each action the keys of
  // the keymap's binding of the same id. `key` and `mods` (1 Ctrl, 2 Shift) are its keys only if
  // the keymap has no such binding.
  const auto add = [this](const char* id, const char* title, const char* group, ImGuiKey key, int mods,
                          bool repeat, std::function<void()> run) {
    Action action;
    action.id = id;
    action.title = title;
    action.group = group;
    action.chords[0].key = VkOfImGuiKey(key);
    action.chords[0].ctrl = (mods & 1) != 0;
    action.chords[0].shift = (mods & 2) != 0;
    action.repeat = repeat;
    action.run = std::move(run);
    actions_.push_back(std::move(action));
  };
  const auto step = [this](int frames) {
    StopPlayback();
    doc_->SetPlayhead(doc_->playhead() + frames);
  };

  // The button is the pause key (N): a playing film pauses where it is, a paused one goes on, a
  // stopped one plays from the playhead.
  add("play", "Play or pause", "Playback", ImGuiKey_Space, 0, false, [this] { doc_->TogglePlay(); });
  add("ram-preview", "Cache RAM preview (After Effects style)", "Playback", ImGuiKey_Space, 2, false,
      [this] { ToggleRamPreviewCache(); });
  add("ram-preview-toggle", "Switch between cached RAM preview and live game view", "Playback", ImGuiKey_None, 0, false,
      [this] {
        const RamPreviewNow ram = host_->RamPreviewState();
        if (!ram.can) {
          Notify("RAM preview works in the game.", 2);
          return;
        }
        host_->SetRamPreviewEnabled(!ram.enabled);
        Notify(!ram.enabled ? "RAM preview on: scrubbing and playback use cached frames."
                            : "Live game view on: showing Frostbite directly.");
      });
  add("ram-preview-clear", "Clear RAM preview cache", "Playback", ImGuiKey_None, 0, false, [this] {
    host_->ClearRamPreview();
    Notify("RAM preview cache cleared.");
  });
  add("workspace-in", "Set workspace In at playhead", "Playback", ImGuiKey_I, 0, false,
      [this] { SetWorkspaceIn(doc_->playhead()); });
  add("workspace-out", "Set workspace Out at playhead", "Playback", ImGuiKey_O, 0, false,
      [this] { SetWorkspaceOut(doc_->playhead()); });
  add("workspace-clear", "Clear workspace loop range", "Playback", ImGuiKey_None, 0, false,
      [this] { ClearWorkspace(); });
  // In the game the director's keys (F3 here, N for freeze) are the free camera watcher's: the
  // overlay never gives them to the editor, so a key shown beside an action does one thing.
  add("cinematic", "Play cinematic", "Playback", ImGuiKey_F3, 0, false, [this] {
    if (doc_->cinematic()) {
      StopPlayback();
    } else if (!doc_->PlayCinematic()) {
      Notify("Place three keys or more on a camera, then play it as a cinematic.", 2);
    }
  });
  add("camera-view", "Look through the film's camera, or fly your own", "Camera", ImGuiKey_V, 0, false, [this] {
    doc_->SetLookingThrough(!doc_->looking_through());
    Notify(doc_->looking_through() ? "Looking through the film's camera." : "Your own camera: it stays where you put it.");
  });
  // The playback speed, as host_timescale.
  for (const SpeedChoice& choice : kSpeeds) {
    add(choice.action, choice.title, "Playback", ImGuiKey_None, 0, false, [this, choice] {
      doc_->SetSpeed(choice.speed);
      Notify(std::string("Playback at ") + choice.label + ": the camera, the actors and the world.");
    });
  }
  add("step-back", "Step back one frame", "Playback", ImGuiKey_LeftArrow, 0, true, [step] { step(-1); });
  add("step-forward", "Step forward one frame", "Playback", ImGuiKey_RightArrow, 0, true, [step] { step(1); });
  add("to-start", "Go to the start", "Playback", ImGuiKey_Home, 0, false, [step] { step(-1000000); });
  add("to-end", "Go to the end", "Playback", ImGuiKey_End, 0, false, [step] { step(1000000); });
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

  add("key", "Key the camera at the playhead", "Camera", ImGuiKey_K, 0, false, [this] {
    if (KeyState() == 3) {
      RemoveKeyAtPlayhead();
    } else {
      KeyCamera();
    }
  });
  // Delete: the performance picked on the timeline, the picked actors or the picked keys when the
  // last click picked one of them, else the camera's key at the playhead.
  add("unkey", "Remove the picked keys, performance or actors, or the key at the playhead", "Camera", ImGuiKey_Delete, 0,
      false, [this] {
    if (gait_key_focus_ && gait_key_item_ != 0) {
      RemovePickedGaitKey();   // walk_tool.cpp: the picked gait key of a walk
    } else if (cue_focus_ && cue_item_ != 0 && cue_index_ >= 0) {
      RemovePickedCue();       // vehicle_cue_ui.cpp: the picked explosion marker
    } else if (walk_focus_ && walk_item_ != 0) {
      RemovePickedWalk();   // walk_tool.cpp: the picked point, else the picked walk
    } else if (drive_focus_ && drive_item_ != 0) {
      RemovePickedDrive();   // drive_tool.cpp: the picked point, else the picked drive
    } else if (vehicle_focus_ && ShownVehicle() != 0) {
      RemoveVehicle(ShownVehicle());   // vehicles_ui.cpp
    } else if (clip_focus_ && clip_item_ != 0) {
      RemovePickedClip();
    } else if (actor_focus_ && !picks_.empty()) {
      RemovePickedActors();
    } else if (key_focus_ && !key_picks_.frames.empty()) {
      RemovePickedKeys();
    } else {
      RemoveKeyAtPlayhead();
    }
  });
  add("add-camera", "Add a camera", "Camera", ImGuiKey_None, 0, false, [this] {
    int count = 0;
    for (const Item& item : doc_->shot().items) count += item.kind == ItemKind::Camera ? 1 : 0;
    doc_->AddItem(ItemKind::Camera, "Camera " + std::to_string(count + 1));
    page_ = Page::Camera;
  });
  add("remove-camera", "Remove this camera", "Camera", ImGuiKey_None, 0, false, [this] {
    if (const Item* camera = Camera()) RemoveCamera(camera->id);
  });
  // Record mode. In the game F6 is the watcher's, and it ends the take too.
  add("record", "Record a take in first person", "Camera", ImGuiKey_F6, 0, false, [this] {
    if (!host_->CanRecord()) {
      Notify("Recording needs the game, with the free camera on.", 2);
      return;
    }
    StopPlayback();
    host_->Record();
  });
  add("add-actor", "Add an actor: select your actor, then click the ground to place it", "Actor", ImGuiKey_None, 0,
      false, [this] { AddActor(); });
  // The catalog's own, for when it is up: by command, as its keys do.
  add("catalog-next", "Catalog: the next character", "Actor", ImGuiKey_None, 0, false,
      [this] { if (catalog_open_) ChooseInCatalog(catalog_index_ + 1); });
  add("catalog-previous", "Catalog: the previous character", "Actor", ImGuiKey_None, 0, false,
      [this] { if (catalog_open_) ChooseInCatalog(catalog_index_ - 1); });
  add("catalog-select", "Catalog: select this character", "Actor", ImGuiKey_None, 0, false,
      [this] { if (catalog_open_) SelectFromCatalog(); });
  add("catalog-back", "Catalog: back", "Actor", ImGuiKey_None, 0, false, [this] { if (catalog_open_) CloseCatalog(); });
  add("add-actor-here", "Add an actor in the middle of the picture", "Actor", ImGuiKey_None, 0, false,
      [this] { AddActorHere(0); });
  add("take-actor", "Add the level's soldier in the middle of the picture as an actor", "Actor", ImGuiKey_None, 0,
      false, [this] { TakeActorFromLevel(); });
  // The actor the Actor page shows (the chosen one, else the first), as Remove this camera.
  add("remove-actor", "Remove this actor", "Actor", ImGuiKey_None, 0, false, [this] {
    const int shown = ShownActor();
    if (shown == 0) {
      Notify("There is no actor to remove.");
      return;
    }
    if (following_) EndFollowing(true);
    RemoveActor(shown);
  });
  add("record-take", "Record a take for this actor: play it yourself in first person", "Actor", ImGuiKey_None, 0, false,
      [this] {
        const int shown = ShownActor();
        if (shown == 0) {
          Notify("Add an actor first: a take is an actor's.");
          return;
        }
        StartActorTake(shown);
      });
  add("rotate-actors", "Move or turn the picked actors in the picture", "Actor", ImGuiKey_R, 0, false,
      [this] { ToggleTurning(); });
  // walk_tool.cpp: the actor the Actor page shows walks where the ground is clicked.
  add("draw-walk", "Draw a walk for the actor: click the ground for each point", "Actor", ImGuiKey_None, 0, false, [this] {
    if (walk_actor_ != 0) {
      EndWalkTool();
    } else {
      StartWalkTool(actor_);
    }
  });
  add("toggle-walk-gait", "Walk, run or crouch: the walk being drawn, and the next one", "Actor", ImGuiKey_None, 0, false,
      [this] { walk_gait_ = NextGait(walk_gait_); });
  // actor_menu.cpp: copies of actors and of what they do.
  add("duplicate-actor", "Duplicate the picked actor beside him", "Actor", ImGuiKey_D, 1, false, [this] { DuplicateActors(); });
  add("copy-performances", "Copy the picked performances", "Actor", ImGuiKey_C, 1, false,
      [this] { CopyPerformances(0, false); });
  add("paste-performances", "Paste performances on the actor at the playhead", "Actor", ImGuiKey_V, 1, false,
      [this] { PastePerformances(0); });
  add("shift-actor-time", "Move the actor's performances and walks in time", "Actor", ImGuiKey_None, 0, false, [this] {
    const int shown = picks_.size() == 1 ? *picks_.begin() : ShownActor();
    if (shown == 0) {
      Notify("Add an actor first: what he does is moved in time.");
      return;
    }
    OpenActorTime(shown);
  });
  add("keep-pose", "Keep the picked performance's moment at the playhead as a pose", "Actor", ImGuiKey_None, 0, false,
      [this] { OpenKeepPose(); });
  add("actor-menu", "Open the actor's menu", "Actor", ImGuiKey_None, 0, false, [this] {
    const int shown = picks_.size() == 1 ? *picks_.begin() : ShownActor();
    if (shown == 0) {
      Notify("Add an actor first.");
      return;
    }
    OpenActorMenu(shown, ImVec2(monitor_.x + monitor_.w * 0.5f, monitor_.y + monitor_.h * 0.5f));
  });

  // N plays and pauses the timeline, never the world. In the game the key is the watcher's
  // (plugin/director.h TogglePlay).
  add("pause", "Play or pause the timeline", "Playback", ImGuiKey_N, 0, false, [this] { doc_->TogglePlay(); });
  // The world's clock alone, as the World page's switch: no key until the person gives it one. A film
  // plays on through a frozen world, its actors posed by the director.
  add("freeze", "Freeze or unfreeze the world", "World", ImGuiKey_None, 0, false, [this] {
    if (!host_->Has(Knob::WorldFrozen)) {
      Notify("The world's clock is out of reach here.", 2);
      return;
    }
    host_->Set(Knob::WorldFrozen, host_->Get(Knob::WorldFrozen) > 0.5f ? 0.0f : 1.0f);
  });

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

  add("page-camera", "Show the camera page", "View", ImGuiKey_None, 0, false, [this] {
    page_ = Page::Camera;
    panels_.right = true;
  });
  add("page-look", "Show the look page", "View", ImGuiKey_None, 0, false, [this] {
    page_ = Page::Look;
    panels_.right = true;
  });
  add("page-world", "Show the world page", "View", ImGuiKey_None, 0, false, [this] {
    page_ = Page::World;
    panels_.right = true;
  });
  add("page-actor", "Show the actor page", "View", ImGuiKey_None, 0, false, [this] {
    page_ = Page::Actor;
    panels_.right = true;
  });
  add("page-light", "Show the light page", "View", ImGuiKey_None, 0, false, [this] {
    page_ = Page::Light;
    panels_.right = true;
  });
  add("page-vehicle", "Show the vehicle page", "View", ImGuiKey_None, 0, false, [this] {
    page_ = Page::Vehicle;
    panels_.right = true;
  });
  // vehicles_ui.cpp: the film's vehicles.
  add("add-vehicle", "Add a vehicle: a tank, a helicopter, a jet...", "Vehicle", ImGuiKey_None, 0, false, [this] {
    if (vehicle_picker_open_) {
      CloseVehiclePicker();
    } else {
      OpenVehiclePicker();
    }
  });
  add("place-vehicle", "Place the vehicle chosen in the picker", "Vehicle", ImGuiKey_None, 0, false, [this] {
    if (!vehicle_picker_open_) OpenVehiclePicker();
    if (!vehicle_picker_open_) return;
    const std::vector<VehicleModel> models = ModelsOf(vehicle_kinds_, static_cast<VehicleGroup>(vehicle_tab_));
    if (vehicle_model_ < 0 || vehicle_model_ >= static_cast<int>(models.size())) return;
    const VehicleModel& model = models[static_cast<size_t>(vehicle_model_)];
    if (vehicle_version_ < 0 || vehicle_version_ >= static_cast<int>(model.versions.size())) return;
    const VehicleKind kind = model.versions[static_cast<size_t>(vehicle_version_)];
    CloseVehiclePicker();
    PlaceVehicle(kind);
  });
  add("put-vehicle-down", "Put the vehicle carried down where it is", "Vehicle", ImGuiKey_None, 0, false,
      [this] { EndPlacingVehicle(true); });
  add("remove-vehicle", "Remove this vehicle", "Vehicle", ImGuiKey_None, 0, false, [this] {
    const int shown = ShownVehicle();
    if (shown == 0) {
      Notify("No vehicle to remove.");
      return;
    }
    RemoveVehicle(shown);
  });
  // drive_tool.cpp: the vehicle the Vehicle page shows drives (or flies) where the ground is clicked.
  add("draw-drive", "Draw a drive for the vehicle: click the ground for each point", "Vehicle", ImGuiKey_None, 0, false,
      [this] {
        if (drive_vehicle_ != 0) {
          EndDriveTool(true);
        } else {
          StartDriveTool(ShownVehicle());
        }
      });
  add("remove-drive", "Remove the picked drive of the vehicle", "Vehicle", ImGuiKey_None, 0, false, [this] {
    if (!PickedDrive(nullptr, nullptr)) {
      Notify("No drive is picked: click one in the picture or on the timeline.");
      return;
    }
    drive_point_ = -1;
    RemovePickedDrive();
  });
  // lights_ui.cpp: the film's lights.
  add("add-light", "Add a light: click one of the level's lights in the picture", "Light", ImGuiKey_None, 0, false, [this] {
    if (picking_light_) {
      EndPickingLight();
    } else {
      StartPickingLight();
    }
  });
  add("light-on", "Key the light on at the playhead", "Light", ImGuiKey_None, 0, false, [this] { KeyShownLight(true); });
  add("light-off", "Key the light off at the playhead", "Light", ImGuiKey_None, 0, false, [this] { KeyShownLight(false); });
  add("remove-light", "Remove this light", "Light", ImGuiKey_None, 0, false, [this] {
    const int shown = ShownLight();
    if (shown == 0) {
      Notify("There is no light to remove.");
      return;
    }
    RemoveLight(shown);
  });
  add("look-game", "Look: the game's own", "Look", ImGuiKey_None, 0, false, [this] { ApplyPreset(LookPreset::Game); });
  add("look-natural", "Look: natural", "Look", ImGuiKey_None, 0, false, [this] { ApplyPreset(LookPreset::Natural); });
  add("look-film", "Look: film", "Look", ImGuiKey_None, 0, false, [this] { ApplyPreset(LookPreset::Film); });
  add("canvas", "Blank canvas on or off", "World", ImGuiKey_None, 0, false, [this] {
    if (!host_->Has(Knob::WorldCanvas)) {
      Notify("The blank canvas cannot be reached here.", 2);
      return;
    }
    host_->Set(Knob::WorldCanvas, host_->Get(Knob::WorldCanvas) > 0.5f ? 0.0f : 1.0f);
  });
  add("animations", "Open or close the animation browser", "Actor", ImGuiKey_None, 0, false, [this] {
    browser_open_ = !browser_open_;
    if (!browser_open_) return;
    browser_focus_ = true;
    anims_at_ = -1;   // every clip, asked for in the browser's first frame
  });
  // The effects whose settings have a window of their own.
  struct EffectWindow {
    const char* id;
    const char* title;
    Knob knob;
  };
  static const EffectWindow kEffectWindows[] = {
      {"exposure-settings", "Fixed exposure settings", Knob::LookExposureFixed},
      {"dof-settings", "Depth of field settings", Knob::LookDof},
      {"bloom-settings", "Bloom settings", Knob::LookBloom},
      {"vignette-settings", "Vignette settings", Knob::LookVignette},
      {"grain-settings", "Film grain settings", Knob::LookGrain},
  };
  for (const EffectWindow& window : kEffectWindows) {
    const Knob knob = window.knob;
    add(window.id, window.title, "Look", ImGuiKey_None, 0, false, [this, knob] {
      if (HasSettings(knob)) ToggleSettings(knob, ImVec2(0, 0));
    });
  }
  add("interface", "Show or hide the game's interface", "World", ImGuiKey_None, 0, false, [this] {
    if (!host_->Has(Knob::WorldInterface)) {
      Notify("The game's interface cannot be reached here.", 2);
      return;
    }
    host_->Set(Knob::WorldInterface, host_->Get(Knob::WorldInterface) > 0.5f ? 0.0f : 1.0f);
  });
  add("toggle-left", "Show or hide the outliner", "View", ImGuiKey_1, 1, false,
      [this] { panels_.left = !panels_.left; });
  add("toggle-timeline", "Show or hide the timeline", "View", ImGuiKey_2, 1, false,
      [this] { panels_.timeline = !panels_.timeline; });
  add("toggle-right", "Show or hide the properties", "View", ImGuiKey_3, 1, false,
      [this] { panels_.right = !panels_.right; });
  add("guides", "Show or hide framing guides", "View", ImGuiKey_G, 0, false, [this] { guides_ = !guides_; });
  add("camera-monitor", "Pop out the camera monitor", "View", ImGuiKey_None, 0, false, [this] {
    camera_monitor_ = !camera_monitor_;
    focus_monitor_ = camera_monitor_;
  });
  add("camera-label", "Show or hide the camera label on the picture", "View", ImGuiKey_None, 0, false, [this] {
    Settings next = settings_;
    next.camera_label = !next.camera_label;
    ChangeSettings(next);
  });
  add("aspect", "Next aspect gate", "View", ImGuiKey_G, 2, false, [this] {
    aspect_ = (aspect_ + 1) % kAspectCount;
    Notify(kAspects[aspect_].ratio > 0 ? std::string("Aspect gate ") + kAspects[aspect_].label
                                       : std::string("No aspect gate: the whole frame"));
  });
  add("palette", "Search actions", "View", ImGuiKey_K, 1, false, [this] { OpenPalette(); });
  add("shortcuts", "Show keyboard shortcuts", "View", ImGuiKey_F1, 0, false,
      [this] { shortcuts_open_ = !shortcuts_open_; });

  add("new-film", "New film", "File", ImGuiKey_N, 1, false, [this] { NewFilm(); });
  add("open-film", "Open a film", "File", ImGuiKey_O, 1, false, [this] { OpenFilm(); });
  add("save-film", "Save the film", "File", ImGuiKey_S, 1, false, [this] { SaveFilm(); });
  add("save-film-as", "Save the film as", "File", ImGuiKey_S, 3, false, [this] { SaveFilmAs(AfterSave::Nothing); });
  add("show-films", "Show the films folder", "File", ImGuiKey_None, 0, false, [this] { ShowFilmsFolder(); });
  // A still of the picture as it is, without the editor, into Documents\BF6 Director\Stills.
  add("export-still", "Export still", "File", ImGuiKey_None, 0, false, [this] { OpenStillDialog(); });
  add("take-still", "Take a still now, as Export still's window says", "File", ImGuiKey_None, 0, false,
      [this] { StartStill(); });
  add("show-stills", "Show the stills folder", "File", ImGuiKey_None, 0, false, [this] {
    const std::string folder = StillsFolder();
    std::string error;
    if (folder.empty() || !ShowFolder(folder, &error)) Notify("The stills folder cannot be shown: " + error, 2);
  });
  // A video of the film, into Documents\BF6 Director\Videos, as the Export video window says
  // (export_dialog.cpp).
  add("export-video", "Export video", "File", ImGuiKey_None, 0, false, [this] { OpenExportDialog(); });
  add("show-videos", "Show the videos folder", "File", ImGuiKey_None, 0, false, [this] {
    const std::string folder = VideosFolder();
    std::string error;
    if (folder.empty() || !ShowFolder(folder, &error)) Notify("The videos folder cannot be shown: " + error, 2);
  });
  add("settings", "Settings", "Settings", ImGuiKey_Comma, 1, false, [this] { OpenSettingsWindow(SettingsPage::Editor); });
  add("settings-keys", "Keys", "Settings", ImGuiKey_None, 0, false, [this] { OpenSettingsWindow(SettingsPage::Keys); });

  add("minimise", "Minimise the game's window", "Window", ImGuiKey_None, 0, false, [this] {
    if (!host_->HasWindow()) {
      Notify("There is no window to minimise here.");
      return;
    }
    host_->Window(WindowAct::Minimise);
  });
  add("full-screen", "Full screen on or off", "Window", ImGuiKey_F11, 0, false, [this] {
    if (!host_->HasWindow()) {
      Notify("There is no window to fill the screen with here.");
      return;
    }
    host_->Window(WindowAct::FullScreen);
  });
  add("close-game", "Close Battlefield 6", "Window", ImGuiKey_None, 0, false, [this] {
    if (!host_->HasWindow()) {
      Notify("There is no game to close here.");
      return;
    }
    // The game goes, and the film with it: asked first.
    palette_open_ = false;
    shortcuts_open_ = false;
    close_question_ = true;
  });
}

const DirectorUi::Action* DirectorUi::FindAction(const std::string& id) const {
  for (const Action& action : actions_) {
    if (action.id == id) return &action;
  }
  return nullptr;
}

std::string DirectorUi::ShortcutText(const Action& action) const {
  // The first of its keys; the Keys page of Settings shows both.
  for (const Chord& chord : action.chords) {
    if (chord.key != 0) return ChordText(chord);
  }
  return {};
}

bool DirectorUi::RunAction(const std::string& id) {
  constexpr const char kHere[] = "add-actor-here:";
  if (id.rfind(kHere, 0) == 0) {
    FollowSettings();
    AddActorHere(static_cast<size_t>(std::strtoul(id.c_str() + sizeof(kHere) - 1, nullptr, 10)));
    return true;
  }
  const Action* action = FindAction(id);
  if (!action) return false;
  // An action asked for by command runs before the editor's next frame has read the settings
  // again: one that changes them starts from the host's latest, not from the editor's older copy,
  // which would put back what was changed since.
  FollowSettings();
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

void DirectorUi::NotifyOf(const std::string& topic, const std::string& text, int level) {
  if (!topic.empty() && !toasts_.empty() && toasts_.back().topic == topic) {
    toasts_.back().text = text;
    toasts_.back().level = level;
    toasts_.back().age = 0;
    return;
  }
  Notify(text, level);
  if (!toasts_.empty() && toasts_.back().text == text) toasts_.back().topic = topic;
}

void DirectorUi::StopPlayback() { doc_->Stop(); }

const Item* DirectorUi::Camera() const {
  // The selected camera while one is selected, else the first one.
  return bf6d::ViewCamera(doc_->shot(), doc_->selected_id());
}

int DirectorUi::KeyState() const {
  const Item* camera = Camera();
  if (!camera) return 0;
  const CameraView* key = doc_->KeyView(camera->id, doc_->playhead());
  if (!key) return 1;
  CameraView now;
  if (host_->View(&now) && !SameView(now, *key)) return 2;
  return 3;
}

void DirectorUi::KeyCamera() {
  const Item* camera = Camera();
  if (!camera) {
    Notify("Add a camera first: the plus in the outliner.", 2);
    return;
  }
  CameraView view;
  if (!host_->View(&view)) {
    Notify("There is no view to key. Turn the free camera on first: F8.", 2);
    return;
  }
  // A playing film plays on.
  const bool update = doc_->KeyView(camera->id, doc_->playhead()) != nullptr;
  // A camera with an actor marks the key with where he is then (core/camera_rig.h AnchoredView).
  const Item kept = *camera;
  const CameraView keyed = AnchoredView(kept, view, doc_->playhead(), RigPlanOf(kept));
  if (doc_->KeyCamera(kept.id, keyed)) Notify(update ? "Key updated from the view." : "Key added.", 1);
}

void DirectorUi::RemoveKeyAtPlayhead() {
  const Item* camera = Camera();
  if (!camera || !doc_->RemoveKey(camera->id, doc_->playhead())) {
    Notify("No key at the playhead.");
    return;
  }
  Notify("Key removed. Ctrl+Z brings it back.", 1);
}

void DirectorUi::PickedAKey() {
  key_focus_ = true;      // Delete is the keys' now
  actor_focus_ = false;
  clip_focus_ = false;
  walk_focus_ = false;
  drive_focus_ = false;
}

void DirectorUi::PickKey(int item_id, const std::vector<int>& keys, int frame, bool toggle, bool extend) {
  ClickKey(&key_picks_, item_id, keys, frame, toggle, extend);
  PickedAKey();
}

void DirectorUi::FollowKeyPicks() {
  if (key_picks_.item == 0) return;
  const std::vector<int> none;
  const std::vector<int>* keys = &none;
  for (const Item& item : doc_->shot().items) {
    if (item.id == key_picks_.item && (item.kind == ItemKind::Camera || item.kind == ItemKind::Light)) keys = &item.keys;
  }
  KeepPicks(&key_picks_, *keys);
  if (key_picks_.frames.empty()) key_focus_ = false;
}

void DirectorUi::RemovePickedKeys() {
  const int count = doc_->RemoveKeys(key_picks_.item, key_picks_.frames);
  ClearPicks(&key_picks_);
  key_focus_ = false;
  if (count == 0) {
    Notify("No key is picked.");
  } else if (count == 1) {
    Notify("Key removed. Ctrl+Z brings it back.", 1);
  } else {
    Notify(std::to_string(count) + " keys removed. Ctrl+Z brings them back.", 1);
  }
}

std::vector<int> DirectorUi::KeysToEase(const Item& camera) const {
  if (key_picks_.item == camera.id && !key_picks_.frames.empty()) return key_picks_.frames;
  if (std::binary_search(camera.keys.begin(), camera.keys.end(), doc_->playhead())) return {doc_->playhead()};
  return {};
}

void DirectorUi::RemoveCamera(int item_id) {
  int count = 0;
  for (const Item& item : doc_->shot().items) count += item.kind == ItemKind::Camera ? 1 : 0;
  if (count <= 1) {
    Notify("The film needs one camera.");
    return;
  }
  doc_->Select(item_id);
  const Item* item = doc_->selected();
  if (!item) return;
  const std::string name = item->name;
  doc_->RemoveSelected();
  Notify("Removed " + name + ". Ctrl+Z brings it back.", 1);
}

// The soldier is chosen before the actor is made, so that an actor is only ever added with one
// and the undo step it makes is a whole one. The selection stays on the camera it was on.
void DirectorUi::AddActor() {
  const NewSoldierNow now = host_->NewSoldierState();
  if (!now.can) {
    TakeActorFromLevel();
    return;
  }
  if (placing_) {   // + again: the one being placed is given up, as with Esc
    EndPlacing(false);
    return;
  }
  // Only the editor's own soldier on his way keeps the catalog shut. A host busy with soldiers of
  // its own (it takes away one no actor has) does not: the kind selected is asked for when the
  // host is free (BeginPlacing).
  if (making_soldier_ || ask_when_free_) {
    Notify("A new soldier is on its way.");
    return;
  }
  OpenCatalog();
}

// A cue put on the actor's track at the playhead (or at `start`): as long as the cue plays once
// through (two seconds when that is not known), cut short where the next clip begins or the film
// ends. A clip of the animation browser goes on as a cue does, its path for its name.
void DirectorUi::AddClip(int item_id, const StageCue& cue, int start) {
  const Item* actor = nullptr;
  for (const Item& item : doc_->shot().items) {
    if (item.id == item_id && item.kind == ItemKind::Actor) actor = &item;
  }
  if (!actor) return;
  const int fps = std::max(1, doc_->film().fps);
  Clip clip;
  clip.start = start >= 0 ? start : doc_->playhead();
  clip.length = std::max(1, static_cast<int>(std::lround((cue.seconds > 0 ? cue.seconds : 2.0f) * static_cast<float>(fps))));
  clip.label = cue.name;
  // Tried on a copy first: an undo step is made only when it finds room.
  std::vector<Clip> clips = actor->clips;
  const int index = PlaceClip(&clips, clip, doc_->shot().length);
  if (index < 0) {
    Notify(start >= 0 ? "There is no room on " + actor->name + "'s track there. Let it go in a gap, or make the film longer."
                      : "There is no room on " + actor->name + "'s track at the playhead. Move the playhead, or make the film longer.",
           2);
    return;
  }
  const std::string name = actor->name;
  const int placed = clips[static_cast<size_t>(index)].start;
  if (Item* edit = doc_->EditItem(item_id, "Add performance")) edit->clips = std::move(clips);
  NoteRecentClip(cue.name);   // the animation browser's Recent (actor_menu.cpp)
  clip_item_ = item_id;
  clip_index_ = index;
  clip_last_ = -1;
  clip_focus_ = true;
  walk_focus_ = false;
  drive_focus_ = false;
  panels_.timeline = true;
  Notify(name + " performs it from " + FormatTimecode(placed, fps) + " when the film plays.", 1);
}

void DirectorUi::RemovePickedClip() {
  const int item_id = clip_item_;
  // The picked run (Shift+click) goes whole, in one undo step.
  const int first = picked_clip_first();
  const int last = picked_clip_last();
  clip_item_ = 0;
  clip_index_ = -1;
  clip_last_ = -1;
  clip_focus_ = false;
  for (const Item& item : doc_->shot().items) {
    if (item.id != item_id || first < 0 || last >= static_cast<int>(item.clips.size())) continue;
    if (Item* edit = doc_->EditItem(item_id, last > first ? "Remove performances" : "Remove performance")) {
      edit->clips.erase(edit->clips.begin() + first, edit->clips.begin() + last + 1);
      Notify(last > first ? "Removed " + std::to_string(last - first + 1) + " performances. Ctrl+Z brings them back."
                          : std::string("Removed the performance. Ctrl+Z brings it back."),
             1);
    }
    return;
  }
}

// The kind selected is made at once, in the middle of the picture, and the pointer carries him
// from there (DrawActorsInPicture) until a click puts him down.
void DirectorUi::BeginPlacing(uint64_t kind, const std::string& kind_name, const std::string& kit) {
  if (following_) EndFollowing(true);
  if (vehicle_following_) EndVehicleFollowing(true);   // vehicles_ui.cpp: no vehicle turns under a new actor
  placing_kind_ = kind;
  placing_name_ = kind_name;
  placing_kit_ = kit;
  carrying_ = 0;
  given_up_ = false;
  CameraView view;
  if (monitor_.w <= 0 || monitor_.h <= 0 || !host_->View(&view)) {
    Notify("The free camera is off: there is no picture to put a new actor in.", 2);
    return;
  }
  place_chosen_ = false;
  ask_when_free_ = false;
  if (host_->NewSoldierState().busy) {
    // The host is still bringing the one it showed in the picture: it is asked as soon as it is
    // free (FollowNewSoldier).
    ask_when_free_ = true;
  } else {
    float place[3];
    bool grounded = false;
    DefaultPlace(view, place, &grounded);
    if (!RequestSoldier(place, grounded, view)) return;
  }
  placing_ = true;
  Notify((kind_name.empty() ? std::string("The new actor") : kind_name) +
         " goes where you point in the picture. Click to put it down, Esc gives up.");
}

void DirectorUi::DefaultPlace(const CameraView& view, float place[3], bool* grounded) const {
  // The middle of the picture, a little under it; else four metres ahead on the guessed ground.
  if (PlaceAt(view, monitor_.w / monitor_.h, 0.5f, 0.6f, GuessedGround(view), place, grounded)) return;
  place[0] = view.position[0] - std::sin(view.yaw) * 4.0f;
  place[1] = GuessedGround(view);
  place[2] = view.position[2] - std::cos(view.yaw) * 4.0f;
  float height = 0;
  *grounded = FloorUnder(place, &height);
  if (*grounded) place[1] = height;
}

bool DirectorUi::RequestSoldier(const float place[3], bool grounded, const CameraView& view) {
  const NewSoldierNow now = host_->NewSoldierState();
  // He faces the camera that placed him.
  const float heading = FacingToward(place, view.position);
  std::string error;
  if (!host_->MakeSoldier(placing_kind_, place, heading, grounded, &error)) {
    Notify(error + ".", 2);
    return false;
  }
  making_soldier_ = true;
  given_up_ = false;
  made_serial_ = now.serial;
  for (int i = 0; i < 3; ++i) new_place_[i] = place[i];
  new_degrees_ = DegreesOf(heading);
  new_grounded_ = grounded;
  return true;
}

void DirectorUi::EndPlacing(bool keep) {
  if (!placing_) return;
  placing_ = false;
  const int item_id = carrying_;
  carrying_ = 0;
  if (item_id == 0) {
    // He is not there yet: no actor is made of him when he comes (FollowNewSoldier), and he waits
    // out of the picture until one of his kind is asked for again. One not asked for yet is not.
    given_up_ = making_soldier_;
    ask_when_free_ = false;
    Notify("No new actor.");
    return;
  }
  const auto in_film = [&] {
    return std::any_of(doc_->shot().items.begin(), doc_->shot().items.end(),
                       [&](const Item& item) { return item.id == item_id && item.kind == ItemKind::Actor; });
  };
  if (keep) {
    doc_->EndGesture();
    if (!in_film()) return;
    std::string name;
    for (const Item& item : doc_->shot().items) {
      if (item.id == item_id) name = item.name;
    }
    PickActor(item_id, false);
    Notify(name + " is placed. Drag it in the picture to move it, R turns it.", 1);
    return;
  }
  // Given up: the film is as it was before him, with nothing of him to undo or redo. When a step
  // of another kind came in between (a key set while he was carried), giving the step up leaves
  // him in the film as it then was, and he is taken out of it as any actor is.
  doc_->AbandonGesture(kPlaceGesture);
  if (in_film()) {
    Shot* shot = doc_->EditShot("Remove actor");
    shot->items.erase(std::remove_if(shot->items.begin(), shot->items.end(),
                                     [&](const Item& item) { return item.id == item_id && item.kind == ItemKind::Actor; }),
                      shot->items.end());
  }
  host_->Recast();
  host_->MarksChanged();
  actors_ = host_->Actors();
  Notify("No new actor.");
}

float DirectorUi::GuessedGround(const CameraView& view) const {
  float best = view.position[1] - 1.7f;
  float nearest = 1e30f;
  for (const ActorInfo& info : actors_) {
    if (info.item == carrying_) continue;   // the one carried stands where this says: it does not say where
    const float dx = info.position[0] - view.position[0], dz = info.position[2] - view.position[2];
    const float distance = dx * dx + dz * dz;
    if (distance < nearest) {
      nearest = distance;
      best = info.position[1];
    }
  }
  return best;
}

bool DirectorUi::FloorUnder(const float point[3], float* height) const {
  const float from[3] = {point[0], point[1] + kFloorReach, point[2]};
  const float to[3] = {point[0], point[1] - kFloorDepth, point[2]};
  float hit[3];
  if (!host_->Ground(from, to, hit)) return false;
  *height = hit[1];
  return true;
}

bool DirectorUi::PlaceAt(const CameraView& view, float aspect, float u, float v, float guess, float out[3],
                         bool* grounded) const {
  constexpr float kFarthest = 400.0f;
  float origin[3], direction[3];
  RayThrough(view, aspect, u, v, origin, direction);
  const float to[3] = {origin[0] + direction[0] * kFarthest, origin[1] + direction[1] * kFarthest,
                       origin[2] + direction[2] * kFarthest};
  float hit[3];
  if (host_->Ground(origin, to, hit)) {
    // A little back along the line of sight, then straight down: on a floor this is the floor
    // itself, on a wall the floor at its foot.
    const float back[3] = {hit[0] - direction[0] * 0.15f, hit[1] - direction[1] * 0.15f, hit[2] - direction[2] * 0.15f};
    const float from[3] = {back[0], back[1] + 0.25f, back[2]};
    const float under[3] = {back[0], back[1] - 60.0f, back[2]};
    float floor[3];
    if (host_->Ground(from, under, floor)) {
      out[0] = back[0];
      out[1] = floor[1];
      out[2] = back[2];
    } else {
      for (int i = 0; i < 3; ++i) out[i] = hit[i];
    }
    *grounded = true;
    return true;
  }
  *grounded = false;
  // A host with no ground to ask, or a line of sight into the sky.
  float nothing[3];
  const float probe_from[3] = {view.position[0], view.position[1], view.position[2]};
  const float probe_to[3] = {view.position[0], view.position[1] - 500.0f, view.position[2]};
  if (host_->Ground(probe_from, probe_to, nothing)) return false;   // the host knows the ground: the sky is no place
  return GroundAt(view, aspect, u, v, guess, kFarthest, out);
}

// By command: a new actor of that kind in the middle of the picture, put down there without the
// pointer.
void DirectorUi::AddActorHere(size_t kind_index) {
  const NewSoldierNow now = host_->NewSoldierState();
  if (!now.can) {
    TakeActorFromLevel();
    return;
  }
  CameraView view;
  if (monitor_.w <= 0 || monitor_.h <= 0 || !host_->View(&view)) {
    Notify("The free camera is off: there is no picture to put a new actor in.", 2);
    return;
  }
  EndPlacing(false);   // one being carried gives way
  if (making_soldier_ || ask_when_free_ || now.busy) {
    Notify("A new soldier is on its way.");
    return;
  }
  const std::vector<SoldierKind> kinds = host_->SoldierKinds();
  placing_kind_ = kind_index < kinds.size() ? kinds[kind_index].id : 0;
  placing_name_ = kind_index < kinds.size() ? kinds[kind_index].name : std::string();
  placing_kit_ = kind_index < kinds.size() ? kinds[kind_index].kit : std::string();
  float place[3];
  bool grounded = false;
  DefaultPlace(view, place, &grounded);
  if (!RequestSoldier(place, grounded, view)) return;
  Notify(placing_name_.empty() ? std::string("Making a new soldier there...") : "Making " + placing_name_ + " there...");
}

// The soldier asked for is there (or is not to be had): the actor is added with it, and carried
// from then on while the placing lasts.
void DirectorUi::FollowNewSoldier() {
  const NewSoldierNow now = host_->NewSoldierState();
  makes_soldiers_ = now.can;
  // A kind selected while the host was busy: asked for now that it is free, at the place a click
  // chose meanwhile, if one did.
  if (ask_when_free_ && !making_soldier_ && !now.busy) {
    ask_when_free_ = false;
    CameraView view;
    float place[3] = {new_place_[0], new_place_[1], new_place_[2]};
    bool grounded = new_grounded_;
    const bool seen = monitor_.w > 0 && monitor_.h > 0 && host_->View(&view);
    if (seen && !place_chosen_) DefaultPlace(view, place, &grounded);
    if (!seen || !RequestSoldier(place, grounded, view)) placing_ = false;
    return;
  }
  if (!making_soldier_ || now.busy || now.serial == made_serial_) return;
  making_soldier_ = false;
  if (now.failed || now.soldier == 0) {
    placing_ = false;
    given_up_ = false;
    Notify(now.note.empty() ? std::string("No new soldier could be made.") : now.note, 2);
    return;
  }
  if (given_up_) {
    // The placing was given up before he came: he is the host's, out of the picture.
    given_up_ = false;
    host_->Recast();
    return;
  }
  const int item = AddActorWith(now.soldier, now.name, new_place_, &new_degrees_, placing_kit_, placing_);
  if (placing_) carrying_ = item;
}

void DirectorUi::TakeActorFromLevel() {
  std::string soldier_name;
  std::string error;
  const uint64_t soldier = host_->SoldierInView(0, &soldier_name, &error);
  if (soldier == 0) {
    Notify(error + ".", 2);
    return;
  }
  AddActorWith(soldier, soldier_name);
}

int DirectorUi::AddActorWith(uint64_t soldier, const std::string& soldier_name, const float* place,
                             const float* degrees, const std::string& kit, bool carried) {
  const std::string name = FreeActorName(doc_->shot());   // core/actor_copy.h
  // The add and the mark it gets where its soldier stands are one undo step (one gesture); a
  // carried one's goes on until it is put down. The selection stays on the camera it was on
  // (selecting would end the step).
  const char* gesture = carried ? kPlaceGesture : "add-actor";
  const int id = doc_->AddItem(ItemKind::Actor, name, gesture, false);
  host_->GiveSoldier(id, soldier);
  actors_ = host_->Actors();   // this frame's rows have it already
  const ActorInfo* info = ActorInfoOf(id);
  if (info || place || !kit.empty()) {
    if (Item* item = doc_->EditItem(id, "Add actor", gesture)) {
      item->kit = kit;   // one made for the film is made again of this kind where the film is opened
      if (info || place) {
        // Its mark is where it was asked to stand (a soldier just made may still be on his way
        // down to it), else where its soldier stands, on the floor under him.
        for (int i = 0; i < 3; ++i) item->position[i] = place ? place[i] : info->position[i];
        float height = 0;
        if (!place && FloorUnder(item->position, &height)) item->position[1] = height;
        item->marked = true;
        // And it keeps the way it was asked to face, or its soldier faces, until turned.
        item->heading = degrees ? *degrees : info ? DegreesOf(info->heading) : 0.0f;
        item->faced = true;
      }
    }
    if (info || place) host_->MarksChanged();
  }
  if (carried) return id;
  doc_->EndGesture();
  PickActor(id, false);
  Notify(name + " is " + soldier_name + ".");
  return id;
}

void DirectorUi::TakeSoldier(int item_id) {
  const Item* item = nullptr;
  for (const Item& one : doc_->shot().items) {
    if (one.id == item_id && one.kind == ItemKind::Actor) item = &one;
  }
  if (!item) return;
  std::string soldier_name;
  std::string error;
  const uint64_t soldier = host_->SoldierInView(item_id, &soldier_name, &error);
  if (soldier == 0) {
    Notify(error + ".", 2);
    return;
  }
  host_->GiveSoldier(item_id, soldier);
  host_->MarksChanged();   // the new soldier goes to the actor's mark
  actors_ = host_->Actors();
  Notify(item->name + " is " + soldier_name + " now.");
}

int DirectorUi::ShownActor() const {
  int shown = 0;
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Actor) continue;
    if (shown == 0 || item.id == actor_) shown = item.id;
    if (item.id == actor_) break;
  }
  return shown;
}

void DirectorUi::StartActorTake(int item_id) {
  if (!host_->CanRecord()) {
    Notify("Recording needs the game, with the free camera on.", 2);
    return;
  }
  StopPlayback();
  host_->RecordTake(item_id);
}

void DirectorUi::RemoveActor(int item_id) {
  const int before = doc_->selected_id();
  doc_->Select(item_id);
  const Item* item = doc_->selected();
  if (!item || item->kind != ItemKind::Actor) {
    doc_->Select(before);
    return;
  }
  const std::string name = item->name;
  doc_->RemoveSelected();
  if (before != item_id) doc_->Select(before);
  host_->Recast();
  actors_ = host_->Actors();
  Notify("Removed " + name + ". Ctrl+Z brings it back.", 1);
}

void DirectorUi::RemovePickedActors() {
  if (following_) EndFollowing(true);
  const std::vector<int> picked(picks_.begin(), picks_.end());
  if (picked.size() == 1) {
    RemoveActor(picked.front());
  } else {
    // One undo step for all of them.
    const int before = doc_->selected_id();
    Shot* shot = doc_->EditShot("Remove actors");
    shot->items.erase(std::remove_if(shot->items.begin(), shot->items.end(),
                                     [&](const Item& item) {
                                       return item.kind == ItemKind::Actor &&
                                              std::find(picked.begin(), picked.end(), item.id) != picked.end();
                                     }),
                      shot->items.end());
    if (std::find(picked.begin(), picked.end(), before) != picked.end()) doc_->Select(0);
    host_->Recast();
    actors_ = host_->Actors();
    Notify("Removed " + std::to_string(picked.size()) + " actors. Ctrl+Z brings them back.", 1);
  }
  picks_.clear();
  actor_focus_ = false;
}

void DirectorUi::ToggleTurning() {
  if (ImGui::IsMouseDown(ImGuiMouseButton_Right)) return;   // flying: R levels the camera
  if (dragging_ || vehicle_dragged_) return;                  // not halfway through a drag
  // A vehicle taken last turns instead (vehicles_ui.cpp).
  if ((vehicle_focus_ || vehicle_following_) && ShownVehicle() != 0 && !following_) {
    ToggleVehicleTurning();
    return;
  }
  if (!settings_.turn_follows_mouse) {
    turning_ = !turning_;
    Notify(turning_ ? "Turning: drag an actor sideways to turn the picked ones. R moves them again."
                    : "Moving: drag an actor to move the picked ones.");
    return;
  }
  if (following_) {
    EndFollowing(true);
    return;
  }
  if (turning_) {   // left on from the other way of turning
    turning_ = false;
    return;
  }
  drag_from_.clear();
  for (const Item& one : doc_->shot().items) {
    DragFrom from;
    from.id = one.id;
    float radians = 0;
    if (!picks_.count(one.id) || one.kind != ItemKind::Actor || !ActorFeet(one, from.position) ||
        !ActorHeading(one, &radians)) {
      continue;
    }
    from.degrees = radians * 180.0f / 3.14159265f;
    drag_from_.push_back(from);
  }
  if (drag_from_.empty()) {
    Notify("Click an actor in the picture first, then R turns it with the mouse.", 2);
    return;
  }
  following_ = true;
  turning_ = true;
  drag_moved_ = false;
  drag_x_ = ImGui::GetIO().MousePos.x;
  follow_last_x_ = drag_x_;
}

void DirectorUi::EndFollowing(bool keep) {
  if (!following_) return;
  following_ = false;
  turning_ = false;
  doc_->EndGesture();
  if (!keep && drag_moved_) {
    // The turn was one undo step: taken back whole, they face as they did.
    doc_->Undo();
    host_->MarksChanged();
  }
  drag_moved_ = false;
}

const ActorInfo* DirectorUi::ActorInfoOf(int item_id) const {
  for (const ActorInfo& info : actors_) {
    if (info.item == item_id) return &info;
  }
  return nullptr;
}

void DirectorUi::PickActor(int item_id, bool toggle) {
  walk_focus_ = false;   // Delete is the actors' now
  drive_focus_ = false;
  if (toggle && picks_.count(item_id)) {
    picks_.erase(item_id);
    if (actor_ == item_id && !picks_.empty()) actor_ = *picks_.begin();
    actor_focus_ = true;
    return;
  }
  if (!toggle) picks_.clear();
  picks_.insert(item_id);
  actor_ = item_id;
  actor_focus_ = true;
  page_ = Page::Actor;
  panels_.right = true;
}

bool DirectorUi::ActorFeet(const Item& item, float out[3]) const {
  if (item.marked) {
    for (int i = 0; i < 3; ++i) out[i] = item.position[i];
    return true;
  }
  const ActorInfo* info = ActorInfoOf(item.id);
  if (!info) return false;
  for (int i = 0; i < 3; ++i) out[i] = info->position[i];
  return true;
}

// The walks of the picked actors and of the one the walk tool draws for.
bool DirectorUi::WalkPointUnder(const CameraView& view, float aspect, float u, float v, int* item_id,
                                WalkPick* pick) const {
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Actor || item.hidden || item.walks.empty()) continue;
    if (!picks_.count(item.id) && item.id != walk_actor_) continue;
    const WalkPick found = WalkPointAt(item.walks, view, aspect, u, v, kWalkPointReach);
    if (found.walk < 0) continue;
    if (item_id) *item_id = item.id;
    if (pick) *pick = found;
    return true;
  }
  return false;
}

void DirectorUi::MarkActor(int item_id, const float position[3], const char* label, const char* gesture) {
  Item* item = doc_->EditItem(item_id, label, gesture);
  if (!item) return;
  for (int i = 0; i < 3; ++i) item->position[i] = position[i];
  item->marked = true;
  host_->MarksChanged();
}

void DirectorUi::FaceActor(int item_id, float degrees, const char* label, const char* gesture) {
  if (!std::isfinite(degrees)) return;
  Item* item = doc_->EditItem(item_id, label, gesture);
  if (!item) return;
  degrees = std::fmod(degrees, 360.0f);
  if (degrees < 0) degrees += 360.0f;
  item->heading = degrees;
  item->faced = true;
  host_->MarksChanged();
}

bool DirectorUi::ActorHeading(const Item& item, float* out) const {
  if (item.faced) {
    *out = item.heading * 3.14159265f / 180.0f;
    return true;
  }
  const ActorInfo* info = ActorInfoOf(item.id);
  if (!info) return false;
  *out = info->heading;
  return true;
}

void DirectorUi::DrawActorsInPicture() {
  // Picks of actors that are gone (removed, or undone) are dropped.
  for (auto it = picks_.begin(); it != picks_.end();) {
    const bool there = std::any_of(doc_->shot().items.begin(), doc_->shot().items.end(),
                                   [&](const Item& item) { return item.id == *it && item.kind == ItemKind::Actor; });
    it = there ? std::next(it) : picks_.erase(it);
  }
  CameraView view;
  if (monitor_.w <= 0 || monitor_.h <= 0 || !host_->View(&view)) {
    EndFollowing(true);
    EndPlacing(true);   // with no picture to point in, one carried stays where he stands
    EndPlacingVehicle(true);
    EndVehicleFollowing(true);
    if (dragging_ || walk_dragging_ || drive_dragging_ || vehicle_dragged_) doc_->EndGesture();
    dragging_ = false;
    walk_dragging_ = false;
    drive_dragging_ = false;
    vehicle_dragged_ = 0;
    return;
  }
  const float aspect = monitor_.w / monitor_.h;
  constexpr float kFarthest = 400.0f;    // metres: a click nearer the horizon is not taken
  constexpr float kReach = 0.012f;       // of the picture's height, around a soldier's figure

  // The actors in the picture: drawn, with a soldier here.
  std::vector<Candidate> candidates;
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Actor || item.hidden) continue;
    const ActorInfo* info = ActorInfoOf(item.id);
    if (!info || !info->visible) continue;
    Candidate candidate;
    candidate.id = static_cast<uint64_t>(item.id);
    for (int i = 0; i < 3; ++i) candidate.position[i] = info->position[i];
    candidates.push_back(candidate);
  }

  ImDrawList* list = ImGui::GetWindowDrawList();
  list->PushClipRect(Min(monitor_), Max(monitor_), true);
  const auto at = [&](const float world[3], ImVec2* out) {
    float u = 0, v = 0;
    if (!PictureOf(view, aspect, world, &u, &v)) return false;
    *out = ImVec2(monitor_.x + u * monitor_.w, monitor_.y + v * monitor_.h);
    return true;
  };
  // Heights are world-space. Reproject every frame, and resample stationary points only when
  // the film changes or periodically while paused so playback never stalls on terrain raycasts.
  const double sample_time = ImGui::GetTime();
  const bool doc_changed = overlay_document_ != doc_->serial() || overlay_revision_ != doc_->revision() ||
                           overlay_shot_ != doc_->shot_index();
  const bool periodic_refresh = !doc_->playing() &&
                                (sample_time < overlay_sample_time_ || sample_time - overlay_sample_time_ >= 2.0);
  if (doc_changed || periodic_refresh) {
    drive_shadow_heights_.clear();
    actor_ring_heights_.clear();
    overlay_document_ = doc_->serial();
    overlay_revision_ = doc_->revision();
    overlay_shot_ = doc_->shot_index();
    overlay_sample_time_ = sample_time;
  }
  DrawWalksInPicture(list, view, aspect);   // walk_tool.cpp: under the rings
  DrawDrivesInPicture(list, view, aspect);  // drive_tool.cpp: the vehicles' drives and flights
  // A ring on the ground under each actor (its mark when it has one), lit when picked, and its name
  // over the picked ones.
  for (const Item& item : doc_->shot().items) {
    if (item.kind != ItemKind::Actor || item.hidden) continue;
    float feet[3];
    if (!ActorFeet(item, feet)) continue;
    // Taken along by a cue: under him, where he is now, not on the mark he left.
    float stands[3];
    float stands_facing = 0;
    const bool taken = host_->StandsAt(item.id, stands, &stands_facing);
    if (taken) {
      feet[0] = stands[0];
      feet[2] = stands[2];
    }
    const bool picked = picks_.count(item.id) > 0 || item.id == carrying_;   // the one carried is lit as a picked one is
    // On the floor he stands on, whatever height his mark was given. While playing, use the
    // already-grounded pose height instead of running live terrain raycasts on every Present.
    if (doc_->playing()) {
      if (taken) feet[1] = stands[1];
    } else {
      const WalkPoint mark{feet[0], feet[1], feet[2]};
      float floor = 0;
      const auto cached = actor_ring_heights_.find(mark);
      if (cached != actor_ring_heights_.end()) {
        feet[1] = cached->second;
      } else if (FloorUnder(feet, &floor)) {
        feet[1] = floor;
        actor_ring_heights_.emplace(mark, floor);
      }
    }
    const ImU32 colour = picked ? color::Accent() : IM_COL32(255, 255, 255, 120);
    // A circle lying on the ground, 0.45 m around his feet, as the camera sees it: it keeps to
    // the ground when the camera rolls (an ellipse drawn upright in the picture did not).
    constexpr int kSegments = 40;
    float ring[kSegments * 2];
    if (RingInPicture(view, aspect, feet, 0.45f, kSegments, ring)) {
      ImVec2 points[kSegments];
      for (int i = 0; i < kSegments; ++i) {
        points[i] = ImVec2(monitor_.x + ring[i * 2] * monitor_.w, monitor_.y + ring[i * 2 + 1] * monitor_.h);
      }
      list->AddPolyline(points, kSegments, IM_COL32(0, 0, 0, 110), ImDrawFlags_Closed, px(picked ? 4.0f : 3.0f));
      list->AddPolyline(points, kSegments, colour, ImDrawFlags_Closed, px(picked ? 2.0f : 1.25f));
    }
    // The way the actor faces: a tick from the ring outwards (forward is (-sin h, 0, -cos h)).
    float heading = stands_facing;
    if (taken || ActorHeading(item, &heading)) {
      const float fx = -std::sin(heading), fz = -std::cos(heading);
      const float inner[3] = {feet[0] + fx * 0.45f, feet[1], feet[2] + fz * 0.45f};
      const float outer[3] = {feet[0] + fx * 0.85f, feet[1], feet[2] + fz * 0.85f};
      ImVec2 from, to;
      if (at(inner, &from) && at(outer, &to)) {
        list->AddLine(from, to, IM_COL32(0, 0, 0, 110), px(picked ? 4.0f : 3.0f));
        list->AddLine(from, to, colour, px(picked ? 2.0f : 1.25f));
      }
    }
    if (picked) {
      const float head[3] = {feet[0], feet[1] + 2.0f, feet[2]};
      ImVec2 top;
      if (at(head, &top)) {
        const float width = TextWidth(fonts_.caption, item.name) + px(14);
        const ImVec2 chip_min(std::round(top.x - width * 0.5f), std::round(top.y - fonts_.caption->FontSize - px(10)));
        const ImVec2 chip_max(chip_min.x + width, chip_min.y + fonts_.caption->FontSize + px(8));
        Glass(list, chip_min, chip_max, px(4), 200);
        list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(chip_min.x + px(7), chip_min.y + px(4)), color::kText,
                      item.name.c_str());
      }
    }
  }

  DrawWalkTool(list);   // walk_tool.cpp: a chip with buttons, while a walk is drawn
  DrawDriveTool(list);  // drive_tool.cpp: the same while a drive is drawn
  // The input: one button over the whole picture, submitted last so that the chips on it win.
  ImGui::SetCursorScreenPos(Min(monitor_));
  ImGui::InvisibleButton("##picture-input", ImVec2(monitor_.w, monitor_.h));
  const bool hovered = ImGui::IsItemHovered();
  const ImGuiIO& io = ImGui::GetIO();
  const float u = (io.MousePos.x - monitor_.x) / monitor_.w;
  const float v = (io.MousePos.y - monitor_.y) / monitor_.h;
  const bool flying = ImGui::IsMouseDown(ImGuiMouseButton_Right);

  // R with turn_follows_mouse: the picked actors turn as the pointer goes sideways, no button
  // held, until R again; a click in the picture keeps the turn too, Esc puts them back.
  bool click_taken = false;   // the click that ended a turn picks nobody
  // walk_tool.cpp: the walks' points, and the walk tool's clicks on the ground.
  if (placing_) EndWalkTool();
  if (placing_) EndDriveTool(true);
  if (placing_ && picking_light_) EndPickingLight();
  if (placing_ && placing_vehicle_) EndPlacingVehicle(true);
  // lights_ui.cpp: the level's lights while one is picked, and the one the Light page shows.
  const bool lights_took = !placing_ && !following_ && LightsInPicture(list, view, aspect, hovered, flying);
  if (lights_took) click_taken = true;
  // vehicles_ui.cpp: the film's vehicles, a new one carried by the pointer, and their drags. An actor
  // under the pointer keeps the click, and so does a point of a walk (WalkInput, below).
  const bool over_actor = hovered && !candidates.empty() && SoldierAt(view, aspect, u, v, candidates, kReach) != 0;
  const bool over_walk_point = hovered && WalkPointUnder(view, aspect, u, v);
  const bool vehicles_took = !placing_ && !following_ && !lights_took && !picking_light_ &&
                             VehiclesInPicture(list, view, aspect, u, v, hovered, flying, over_actor, over_walk_point);
  if (vehicles_took) click_taken = true;
  // walk_tool.cpp and drive_tool.cpp: the points of walks and drives, and the clicks of the tool that is
  // on (the drive tool's first: while it draws, a click on a walk's point is a point of the drive).
  if (!placing_ && !following_ && !lights_took && !vehicles_took && !placing_vehicle_ && !vehicle_following_) {
    const bool took = drive_vehicle_ != 0
                          ? DriveInput(list, view, aspect, u, v, hovered, flying) || WalkInput(list, view, aspect, u, v, hovered, flying)
                          : WalkInput(list, view, aspect, u, v, hovered, flying) || DriveInput(list, view, aspect, u, v, hovered, flying);
    if (took) click_taken = true;
  }
  // A new actor being placed. Once his soldier is there the actor himself goes where the pointer is
  // on the ground, facing the camera, and a click puts him down; before that his outline shows the
  // place, and a click is where he comes to. One put down before he came is shown where until he
  // is there.
  if ((making_soldier_ || ask_when_free_) && !placing_ && !given_up_) DrawGhost(list, view, aspect, new_place_, true);
  if (placing_ && carrying_ != 0 &&
      std::none_of(doc_->shot().items.begin(), doc_->shot().items.end(),
                   [&](const Item& item) { return item.id == carrying_ && item.kind == ItemKind::Actor; })) {
    // An undo took him out of the film: the placing is over, and his soldier leaves the picture. Given
    // up as such, so the undo's cut of the gesture ends (core/film.h AbandonGesture).
    placing_ = false;
    carrying_ = 0;
    doc_->AbandonGesture(kPlaceGesture);
    host_->Recast();
  }
  if (placing_) {
    click_taken = true;   // no actor is picked or dragged meanwhile
    float place[3];
    bool grounded = false;
    const bool on = hovered && !flying && PlaceAt(view, aspect, u, v, GuessedGround(view), place, &grounded);
    const bool carried = carrying_ != 0;
    if (on) {
      ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      const float degrees = DegreesOf(FacingToward(place, view.position));
      if (carried) {
        // Only when he would move or turn: a pointer at rest makes no edits.
        bool moves = true;
        bool turns = true;
        for (const Item& item : doc_->shot().items) {
          if (item.id != carrying_) continue;
          const float dx = item.position[0] - place[0], dy = item.position[1] - place[1], dz = item.position[2] - place[2];
          moves = !item.marked || dx * dx + dy * dy + dz * dz > 0.001f * 0.001f;
          const float turn = std::fabs(std::remainder(item.heading - degrees, 360.0f));
          turns = !item.faced || turn > 0.5f;
        }
        if (moves) MarkActor(carrying_, place, "Add actor", kPlaceGesture);
        if (turns) FaceActor(carrying_, degrees, "Add actor", kPlaceGesture);
        if (ImGui::IsItemActivated()) EndPlacing(true);
      } else {
        DrawGhost(list, view, aspect, place, true);
        if (ImGui::IsItemActivated()) {
          // Put down before he is there: this is where he comes to (FollowNewSoldier).
          for (int i = 0; i < 3; ++i) new_place_[i] = place[i];
          new_degrees_ = degrees;
          new_grounded_ = grounded;
          place_chosen_ = true;
          placing_ = false;
          Notify((placing_name_.empty() ? std::string("The new actor") : placing_name_) + " comes to that place.");
        }
      }
    }
    const std::string text = (placing_name_.empty() ? std::string("New actor") : placing_name_) +
                             (!carried ? " is on its way: click the ground where it is to stand (Esc gives up)"
                              : on || !hovered ? ": click to put it down (Esc gives up)"
                                               : ": point at the ground (Esc gives up)");
    const float width = TextWidth(fonts_.caption, text) + px(14);
    const ImVec2 chip_min(monitor_.x + px(10), monitor_.y + monitor_.h - fonts_.caption->FontSize - px(18));
    const ImVec2 chip_max(chip_min.x + width, chip_min.y + fonts_.caption->FontSize + px(8));
    Glass(list, chip_min, chip_max, px(4), 200);
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(chip_min.x + px(7), chip_min.y + px(4)), color::Accent(),
                  text.c_str());
  }
  if (following_) {
    if (flying) {
      drag_x_ += io.MousePos.x - follow_last_x_;   // flying turns the camera, not them
    } else if (io.MousePos.x != drag_x_ || drag_moved_) {
      const float turn = -(io.MousePos.x - drag_x_) / s_ * 0.5f;
      const char* label = drag_from_.size() > 1 ? "Turn actors" : "Turn actor";
      for (const DragFrom& from : drag_from_) FaceActor(from.id, from.degrees + turn, label, "turn-actors");
      drag_moved_ = true;
    }
    follow_last_x_ = io.MousePos.x;
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (hovered && !flying && ImGui::IsItemActivated()) {
      EndFollowing(true);
      click_taken = true;
    }
  }

  if (ImGui::IsItemActivated() && !flying && !click_taken) {
    const uint64_t hit = SoldierAt(view, aspect, u, v, candidates, kReach);
    const bool ctrl = io.KeyCtrl;
    if (!ctrl) vehicle_ = 0;
    if (hit) {
      const int id = static_cast<int>(hit);
      PickActor(id, ctrl);
      float origin[3];
      float feet[3];
      const Item* item = nullptr;
      for (const Item& one : doc_->shot().items) {
        if (one.id == id) item = &one;
      }
      // A drag moves the picked actors over the ground the pointer is on (the level plane at the
      // grabbed one's feet when the host has no ground to tell of), or, while turning (R), turns
      // each of them by as much as the pointer goes sideways.
      bool grounded = false;
      const bool grabbed = picks_.count(id) && item && ActorFeet(*item, feet) &&
                           (turning_ || PlaceAt(view, aspect, u, v, feet[1], origin, &grounded) ||
                            GroundAt(view, aspect, u, v, feet[1], kFarthest, origin));
      if (grabbed) {
        drag_from_.clear();
        for (const Item& one : doc_->shot().items) {
          DragFrom from;
          from.id = one.id;
          float radians = 0;
          if (!picks_.count(one.id) || !ActorFeet(one, from.position) || !ActorHeading(one, &radians)) continue;
          from.degrees = radians * 180.0f / 3.14159265f;
          drag_from_.push_back(from);
        }
        if (!turning_) {
          for (int i = 0; i < 3; ++i) drag_origin_[i] = origin[i];
        }
        drag_x_ = io.MousePos.x;
        dragging_ = true;
        drag_moved_ = false;
      }
    } else if (!ctrl) {
      picks_.clear();
    }
  }
  if (dragging_ && turning_ && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, px(3))) {
    // Half a degree a point of the pointer, to the right turns clockwise seen from above.
    const float turn = -(io.MousePos.x - drag_x_) / s_ * 0.5f;
    const char* label = drag_from_.size() > 1 ? "Turn actors" : "Turn actor";
    for (const DragFrom& from : drag_from_) FaceActor(from.id, from.degrees + turn, label, "turn-actors");
    drag_moved_ = true;
  }
  if (dragging_ && !turning_ && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, px(3))) {
    float now[3];
    bool grounded = false;
    if (PlaceAt(view, aspect, u, v, drag_origin_[1], now, &grounded) ||
        GroundAt(view, aspect, u, v, drag_origin_[1], kFarthest, now)) {
      const float dx = now[0] - drag_origin_[0];
      const float dz = now[2] - drag_origin_[2];
      const float dy = now[1] - drag_origin_[1];   // the ground rises or falls under the pointer
      const char* label = drag_from_.size() > 1 ? "Move actors" : "Move actor";
      for (const DragFrom& from : drag_from_) {
        float to[3] = {from.position[0] + dx, from.position[1] + dy, from.position[2] + dz};
        // Each one stands on the floor under where it goes.
        float floor = 0;
        if (FloorUnder(to, &floor)) to[1] = floor;
        MarkActor(from.id, to, label, "drag-actors");
      }
      drag_moved_ = true;
    }
  }
  if (dragging_ && !ImGui::IsItemActive()) {
    dragging_ = false;
    if (drag_moved_) doc_->EndGesture();
  }
  if (hovered && !dragging_ && !flying && !placing_) {
    const uint64_t over = SoldierAt(view, aspect, u, v, candidates, kReach);
    if (over) {
      ImGui::SetMouseCursor(turning_ ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_Hand);
      for (const Item& item : doc_->shot().items) {
        if (item.id != static_cast<int>(over)) continue;
        Tooltip(item.name + (turning_ ? ": drag sideways to turn, Ctrl+click to pick more, right-click for his menu"
                                      : ": drag to move, Ctrl+click to pick more, right-click for his menu"),
                {});
      }
    }
  }
  // A right click on an actor opens his menu (actor_menu.cpp): a right press let go at once where
  // it began. Held or moved it was the free camera's flight, as everywhere in the picture, and
  // opens nothing. The walk tool's right click ends the walk instead, and the drive tool's the
  // drive.
  if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !placing_ && !following_ && walk_actor_ == 0 &&
      drive_vehicle_ == 0 && !picking_light_) {
    right_press_actor_ = static_cast<int>(SoldierAt(view, aspect, u, v, candidates, kReach));
    right_press_at_ = ImGui::GetTime();
  }
  if (right_press_actor_ != 0 && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
    const float still = px(5);
    if (ImGui::GetTime() - right_press_at_ <= 0.35 && io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Right] <= still * still) {
      OpenActorMenu(right_press_actor_, io.MousePos);
    }
    right_press_actor_ = 0;
  }
  if (dragging_ && turning_) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
  // While R turns the actors, a chip in the picture's corner says so.
  if (turning_ && !candidates.empty()) {
    const std::string text = following_ ? "Turning with the mouse (R or a click keeps it, Esc puts it back)"
                                        : "Turning (R to move)";
    const float width = TextWidth(fonts_.caption, text) + px(14);
    const ImVec2 chip_min(monitor_.x + px(10), monitor_.y + monitor_.h - fonts_.caption->FontSize - px(18));
    const ImVec2 chip_max(chip_min.x + width, chip_min.y + fonts_.caption->FontSize + px(8));
    Glass(list, chip_min, chip_max, px(4), 200);
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(chip_min.x + px(7), chip_min.y + px(4)), color::Accent(),
                  text.c_str());
  }
  list->PopClipRect();
}

void DirectorUi::DrawGhost(ImDrawList* list, const CameraView& view, float aspect, const float feet[3], bool waiting) {
  const auto point = [&](float u, float v) { return ImVec2(monitor_.x + u * monitor_.w, monitor_.y + v * monitor_.h); };
  const ImU32 line = waiting ? WithAlpha(color::Accent(), 150) : color::Accent();
  // His shadow: a dark disc on the ground where he will stand, ringed.
  constexpr int kSegments = 40;
  float ring[kSegments * 2];
  if (RingInPicture(view, aspect, feet, 0.45f, kSegments, ring)) {
    ImVec2 points[kSegments];
    for (int i = 0; i < kSegments; ++i) points[i] = point(ring[i * 2], ring[i * 2 + 1]);
    list->AddConvexPolyFilled(points, kSegments, IM_COL32(0, 0, 0, waiting ? 70 : 110));
    list->AddPolyline(points, kSegments, line, ImDrawFlags_Closed, px(1.5f));
  }
  // His outline, standing on it.
  Figure figure;
  if (!FigureInPicture(view, aspect, feet, &figure) || figure.body.size() < 6) return;
  std::vector<ImVec2> body;
  body.reserve(figure.body.size() / 2);
  for (size_t i = 0; i + 1 < figure.body.size(); i += 2) body.push_back(point(figure.body[i], figure.body[i + 1]));
  const ImVec2 head = point(figure.head[0], figure.head[1]);
  const float radius = std::max(px(2), figure.head_radius * monitor_.h);
  list->AddPolyline(body.data(), static_cast<int>(body.size()), IM_COL32(0, 0, 0, 120), ImDrawFlags_Closed, px(4.0f));
  list->AddCircle(head, radius, IM_COL32(0, 0, 0, 120), 24, px(4.0f));
  list->AddPolyline(body.data(), static_cast<int>(body.size()), line, ImDrawFlags_Closed, px(2.0f));
  list->AddCircle(head, radius, line, 24, px(2.0f));
}

// While a video is written the editor waits behind a panel that says how far it is: the camera is
// the exporter's, frame after frame.
void DirectorUi::DrawVideoProgress() {
  const VideoNow video = host_->VideoState();
  if (video.serial != video_serial_) {
    video_serial_ = video.serial;
    if (!video.note.empty()) Notify(video.note, video.failed ? 2 : 1);
  }
  if (!video.busy) return;
  const Rect panel = BeginDialog("##video-progress", px(420), px(170));
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float x = panel.x + px(22);
  const float width = panel.w - px(44);
  list->AddText(fonts_.title, fonts_.title->FontSize, ImVec2(x, panel.y + px(18)), color::kText,
                video.png ? "Exporting the frames" : "Exporting the video");
  const int fps = std::max(1, video.fps > 0 ? video.fps : doc_->film().fps);
  std::string count = std::string("Getting ready...");
  if (video.frames > 0) {
    count = "Frame " + std::to_string(video.frame) + " of " + std::to_string(video.frames) + ", " +
            Format("%.1f s", static_cast<double>(video.frames) / fps) + " of video";
    if (video.frame > 0) count += ", about " + Format("%.0f s", std::max(1.0, video.seconds_left)) + " left";
  }
  list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(x, panel.y + px(50)), color::kTextDim, count.c_str());
  // How far it is: a well that fills in the accent.
  const ImVec2 bar_min(x, panel.y + px(76));
  const ImVec2 bar_max(x + width, panel.y + px(88));
  Recessed(list, bar_min, bar_max, px(6), color::kInset);
  const float share = video.frames > 0 ? std::min(1.0f, static_cast<float>(video.frame) / static_cast<float>(video.frames)) : 0.0f;
  if (share > 0) {
    const ImVec2 fill_max(bar_min.x + std::max(px(12), (bar_max.x - bar_min.x) * share), bar_max.y);
    FillV(list, ImVec2(bar_min.x + Pixel(), bar_min.y + Pixel()), ImVec2(fill_max.x - Pixel(), fill_max.y - Pixel()),
          color::Accent(), Shade(color::Accent(), 0.78f), px(5));
  }
  list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(x, panel.y + panel.h - px(40)), color::kTextFaint,
                "Leave the camera where it is until this is done.");
  const float button = DialogButtonWidth("Cancel");
  if (DialogButton("Cancel", ImVec2(panel.right() - px(22) - button, panel.bottom() - px(50)), button, 0)) host_->CancelVideo();
  ImGui::End();
}

void DirectorUi::Advance(float dt) {
  if (in_->own_clock) doc_->Advance(dt);
  for (Toast& toast : toasts_) toast.age += dt;
  toasts_.erase(std::remove_if(toasts_.begin(), toasts_.end(), [](const Toast& t) { return t.age > 4.0f; }),
                toasts_.end());
}

void DirectorUi::HandleShortcuts() {
  ImGuiIO& io = ImGui::GetIO();
  // A video being written has the editor to itself: Esc ends it, and nothing else is run.
  if (host_->VideoState().busy) {
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) host_->CancelVideo();
    return;
  }
  // So has the catalog, whose keys are its own (DrawCatalog), and the vehicle picker.
  if (catalog_open_ || vehicle_picker_open_) return;
  if (reaction_.actor) {
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) reaction_ = {};
    return;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
    if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
      // A menu is open (the top bar's, an actor's, Played by's list): Esc closes it, and does nothing
      // else (regression, 2026-12-09: Esc left an open menu up and acted behind it).
      ImGui::ClosePopupToLevel(0, true);
    } else if (placing_) {
      EndPlacing(false);
    } else if (placing_vehicle_) {
      EndPlacingVehicle(false);   // vehicles_ui.cpp
    } else if (vehicle_following_) {
      EndVehicleFollowing(false);
    } else if (picking_light_) {
      EndPickingLight();   // lights_ui.cpp
    } else if (following_) {
      EndFollowing(false);
    } else if (drive_vehicle_ != 0) {
      EndDriveTool(false);   // drive_tool.cpp: the drive being drawn is given up whole
    } else if (walk_actor_ != 0) {
      EndWalkTool();   // walk_tool.cpp: the walk drawn so far stays
    } else if (close_question_) {
      close_question_ = false;
    } else if (unsaved_question_) {
      unsaved_question_ = false;
      open_path_.clear();
    } else if (film_dialog_ != FilmDialog::None) {
      after_save_ = AfterSave::Nothing;
      open_path_.clear();
      CloseFilmDialog();
    } else if (!capturing_key_.empty()) {
      // Esc can never be a key of its own: it gives up waiting for one.
      StopCapture();
    } else if (settings_window_open_) {
      settings_window_open_ = false;
    } else if (palette_open_) {
      palette_open_ = false;
    } else if (shortcuts_open_) {
      shortcuts_open_ = false;
    } else if (keep_pose_open_) {
      keep_pose_open_ = false;   // actor_menu.cpp: the small windows of an actor's menu, the last opened first
    } else if (time_open_) {
      time_open_ = false;
    } else if (!popouts_.empty() && !io.WantTextInput) {
      // The window of its own opened last closes. While the browser's search has the keyboard,
      // Esc only lets go of it.
      const Knob front = popouts_.back();
      if (front == Knob::Count) {
        browser_open_ = false;
      } else {
        settings_open_[static_cast<size_t>(front)] = false;
      }
      NotePopOut(front, false);
    } else if (panels_.clean) {
      panels_.clean = false;
    } else if (turning_ && !dragging_ && !vehicle_dragged_) {
      // Not halfway through a drag that turns: it would go on as one that moves.
      turning_ = false;
      Notify("Moving: drag an actor to move the picked ones.");
    }
    return;
  }
  // The palette, the questions, the film's dialogs and a key being read for Settings own the
  // keyboard while they are up.
  if (palette_open_ || close_question_ || unsaved_question_ || film_dialog_ != FilmDialog::None ||
      !capturing_key_.empty()) {
    return;
  }
  // A key just given to a binding does nothing more until it has been let go of.
  if (captured_vk_ != 0) {
    const int button = ImGuiMouseButtonOfVk(captured_vk_);
    const ImGuiKey key = ImGuiKeyOfVk(captured_vk_);
    if (button >= 0 ? ImGui::IsMouseDown(button) : key != ImGuiKey_None && ImGui::IsKeyDown(key)) return;
    captured_vk_ = 0;
  }
  for (const Action& action : actions_) {
    if (shortcuts_open_ && action.id != "shortcuts") continue;
    for (const Chord& chord : action.chords) {
      // Typing in a field: letters are letters, and Ctrl+C, Ctrl+V, Ctrl+Z and the like edit the text
      // (core/keymap.h FieldKeepsChord).
      if (io.WantTextInput && FieldKeepsChord(chord)) continue;
      if (ChordPressed(chord, action.repeat)) {
        action.run();
        return;
      }
    }
  }
}

// --- building blocks -------------------------------------------------------------------------

float DirectorUi::KeyCap(ImDrawList* list, ImVec2 pos, const std::string& text, bool draw, bool low) {
  const float pad = px(6);
  // A low key gives its letters about as much room as a full one, on a shallower skirt.
  const float face = fonts_.caption->FontSize + (low ? px(3) : px(4));
  const float skirt = low ? px(1) : px(2);   // how far the skirt shows under the face
  // How far the letters sit below the face's top edge: a low key centres them.
  const float drop = low ? std::round((face - fonts_.caption->FontSize) * 0.5f) : px(2);
  const float width = TextWidth(fonts_.caption, text) + pad * 2;
  if (draw) {
    const ImVec2 max(pos.x + width, pos.y + face);
    // A key seen from the front: its skirt shows under the cap.
    list->AddRectFilled(ImVec2(pos.x, pos.y + skirt), ImVec2(max.x, max.y + skirt), color::kSeam, px(4));
    Raised(list, pos, max, px(4), Hex(0x4C4C4C), Hex(0x393939));
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(pos.x + pad, pos.y + drop), color::kText,
                  text.c_str());
  }
  return width;
}

float DirectorUi::KeyCapHeight(bool low) const {
  return fonts_.caption->FontSize + (low ? px(3) + px(1) : px(4) + px(2));
}

float DirectorUi::Eased(ImGuiID id, float target, float seconds) {
  auto [it, fresh] = motions_.try_emplace(id);
  Motion& motion = it->second;
  // A control that was not drawn in the frame before (a page coming back, a window opening)
  // shows its state at once: only what changes in front of the person moves.
  const bool steady = !fresh && motion.frame == motion_frame_ - 1;
  motion.frame = motion_frame_;
  if (!steady || !settings_.motion) {
    motion.value = target;
    return target;
  }
  motion.value = Approach(motion.value, target, in_ ? in_->dt : 0.0f, seconds);
  return motion.value;
}

void DirectorUi::ForgetOldMotions() {
  for (auto it = motions_.begin(); it != motions_.end();) {
    if (motion_frame_ - it->second.frame > 2) {
      it = motions_.erase(it);
    } else {
      ++it;
    }
  }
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
  // The face fades in under the pointer and out after it; a press shows at once.
  const float lit = Eased(ImGui::GetItemID(), hovered || held ? 1.0f : 0.0f, 0.1f);
  ImDrawList* list = ImGui::GetWindowDrawList();
  if (held) {
    ButtonFace(list, pos, ImVec2(pos.x + size, pos.y + size), px(5), Face::Held);
  } else if (lit > 0.004f) {
    const int first = list->VtxBuffer.Size;
    ButtonFace(list, pos, ImVec2(pos.x + size, pos.y + size), px(5), Face::Hover);
    Fade(list, first, lit);
  }
  const ImU32 colour = tint ? tint : Blend(active ? color::kText : color::kTextDim, color::kText, lit);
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
float DirectorUi::ButtonGroup(ImVec2 pos, float cell, float height, const GroupButton* buttons, int count,
                              bool shallow) {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float seam = Pixel();
  const float width = cell * static_cast<float>(count) - seam * static_cast<float>(count - 1);
  if (shallow) {
    SoftShadow(list, pos, ImVec2(pos.x + width, pos.y + height), px(3), px(1), 110);
  } else {
    SoftShadow(list, pos, ImVec2(pos.x + width, pos.y + height), px(6), px(3), 120);
  }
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
    const float lit = Eased(ImGui::GetItemID(), hovered ? 1.0f : 0.0f, 0.1f);
    ImGui::PopID();
    const ImDrawFlags corners = count == 1   ? ImDrawFlags_RoundCornersAll
                                : i == 0     ? ImDrawFlags_RoundCornersLeft
                                : i == count - 1 ? ImDrawFlags_RoundCornersRight
                                                 : ImDrawFlags_RoundCornersNone;
    const bool latched = button.on;
    if (held || latched) {
      ButtonFace(list, min, max, px(6), held ? Face::Held : Face::On, corners);
    } else {
      ButtonFaceLit(list, min, max, px(6), lit, corners);
    }
    const ImVec2 center(min.x + cell * 0.5f, min.y + height * 0.5f + (held ? seam : 0.0f));
    const ImU32 colour = !button.enabled ? color::kLineStrong
                         : latched       ? color::kText
                         : button.toggle ? Blend(color::kTextFaint, color::kText, lit)
                                         : Blend(Hex(0xC6C6C6), color::kText, lit);
    if (button.label) {
      ImFont* font = fonts_.caption;
      const ImVec2 size = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, button.label);
      list->AddText(font, font->FontSize, ImVec2(std::round(center.x - size.x * 0.5f), std::round(center.y - size.y * 0.5f)),
                    latched ? color::Accent() : colour, button.label);
    } else {
      // In the top bar's small cells the usual size left the panel icons as three alike boxes
      // (review, 2026-12-07).
      DrawIcon(list, button.icon, center, std::round(height * (shallow ? 0.8f : 0.6f)), colour);
    }
    if (hovered) Tooltip(action->title, ShortcutText(*action));
    if (clicked && button.enabled) action->run();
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
  scrubbing_ = false;
  // Only collect film footage while looking through an authored camera.
  // Skip the first frame after a lens change or seek (still the old view).
  const Item* lens = (doc_->looking_through() || (doc_->playing() && doc_->cinematic())) ? Camera() : nullptr;
  const int id = lens && !lens->keys.empty() ? lens->id : 0;
  const int fps = std::max(1, doc_->film().fps);
  const int frame = doc_->playhead();
  seek_preview_ = -1;
  // Only a fixed path view can reuse an exposure. Keep following a manual
  // adjustment after the mouse is released, until the next seek.
  if (id != previous_lens_ || frame != previous_frame_) manual_view_ = false;
  if (input.steering) manual_view_ = true;
  const bool preview = input.effects_pending && id && !manual_view_ && !panels_.clean;
  if (preview && input.path_frames && input.path_sheet) {
    // At faster playback the sheet can have gaps. Bound any temporary
    // preview by the nearest bursts, even when two vehicles go up together.
    int first = 0, last = frame + fps;
    for (const auto& item : doc_->shot().items) {
      if (item.hidden || item.kind != ItemKind::Vehicle || item.kit.empty()) continue;
      const int cue = FirstExplodeFrame(item.cues);
      if (cue <= frame) first = std::max(first, cue);
      else last = std::min(last, cue - 1);
    }
    seek_preview_ = input.path_frames->Find({doc_->serial(), doc_->revision(), doc_->shot_index(), id, frame},
                                            fps / 15, first, last);
  }
  if (input.retain_picture) *input.retain_picture = preview && !ImGui::IsMouseDown(0);
  if (!input.effects_pending && !manual_view_ && input.path_frames && id && id == previous_lens_ &&
      std::abs(frame - previous_frame_) <= (doc_->playing() ? std::max(1, fps / 5) : 0)) {
    input.path_frames->Request({doc_->serial(), doc_->revision(), doc_->shot_index(), id, frame}, fps,
                               doc_->playing(), input.near_explosion);
  }
  previous_lens_ = id;
  previous_frame_ = frame;
  ++motion_frame_;
  if ((motion_frame_ & 255) == 0) ForgetOldMotions();
  s_ = input.scale;
  SetPixel(input.scale);
  typing_ = ImGui::GetIO().WantTextInput;
  boxes_.clear();
  actors_ = host_->Actors();
  FollowNewSoldier();
  {
    const StillNow still = host_->StillState();
    if (still.serial != still_serial_) {
      still_serial_ = still.serial;
      if (!still.note.empty()) Notify(still.note, still.failed ? 2 : 1);
    }
  }
  window_ = host_->HasWindow() ? host_->WindowState() : WindowNow{};
  FollowSettings();
  SyncWorkspaceLoop();
  SetAccent(settings_.accent);
  Advance(input.dt);
  HandleShortcuts();
  // After the shortcuts, which rest while a key is awaited: the key read here is not also run.
  ReadCapturedKey();
  FollowKeyPicks();   // an undo or a removed camera may have taken picked keys away
  // A click anywhere but on an actor (or on the Actor page) gives Delete back to the camera's keys;
  // picking an actor in the drawing below takes it again. The picked keys keep it the same way
  // through a click on the Camera page, where their ease is chosen.
  if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    const ImVec2 at = ImGui::GetIO().MousePos;
    const Rect& right = layout_.right;
    const bool on_page = at.x >= right.x && at.x < right.x + right.w && at.y >= right.y && at.y < right.y + right.h;
    if (!(on_page && page_ == Page::Actor)) actor_focus_ = false;
    if (!(on_page && page_ == Page::Vehicle)) vehicle_focus_ = false;   // a click on one takes it again below
    if (!(on_page && page_ == Page::Vehicle)) drive_focus_ = false;     // so does a click on a drive's point or bar
    if (!(on_page && page_ == Page::Vehicle)) cue_focus_ = false;
    if (!(on_page && page_ == Page::Camera)) key_focus_ = false;
    clip_focus_ = false;   // a click on a clip of the timeline, in the drawing below, takes it again
  }
  // The picture's region is cut to the shape of the game's frame, so the monitor shows all of it
  // with no bars. The aspect gate is drawn over the frame and moves nothing.
  const float frame_aspect = input.picture_aspect > 0 ? input.picture_aspect : 16.0f / 9.0f;
  // The sizes the person dragged the panels' edges to, or the one being dragged.
  FollowSplitter();
  panels_.sized = split_held_ != Splitter::None ? split_live_ : settings_.panels;
  layout_ = ComputeLayout(input.width, input.height, input.scale, panels_, frame_aspect, kWellPad);

  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(ImVec2(input.width, input.height));
  const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                 ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse;
  ImGui::Begin("##director", nullptr, flags);
  if (!panels_.clean) HandleSplitters();
  DrawPicture();
  if (!panels_.clean) {
    DrawOutliner();
    DrawProperties();
    DrawTimeline();
    DrawSplitters();   // over the seams the panels drew
    DrawStatus();
    DrawTopBar();   // last: it is the highest surface and shades what lies under its edge
  }
  DrawActorMenu();   // actor_menu.cpp: an actor's right-click menu, over all of it
  ImGui::End();

  // The browser is opened and closed from several places; it takes its place among the
  // windows of their own here.
  const bool browser_listed = std::find(popouts_.begin(), popouts_.end(), Knob::Count) != popouts_.end();
  if (browser_open_ != browser_listed) NotePopOut(Knob::Count, browser_open_);
  if (!panels_.clean) {
    DrawSettings();
    DrawAnimBrowser();
    if (camera_monitor_) DrawCameraMonitor();
  }
  DrawCatalog();
  DrawVehiclePicker();   // vehicles_ui.cpp
  DrawSettingsWindow();
  DrawExportDialog();
  DrawStillDialog();
  if (!panels_.clean) {
    DrawActorTime();   // actor_menu.cpp
    DrawKeepPose();
  }
  DrawVideoProgress();
  DrawToasts();
  DrawPalette();
  DrawShortcutSheet();
  DrawFilmDialog();
  DrawReactionQuestion();
  DrawUnsavedQuestion();
  DrawCloseQuestion();
  DrawWindowEdges();   // last: the sides are in front of everything else
  DrawWindowOutline();
  // A panel's edge held keeps its pointer wherever the drag takes it, over whatever lies there.
  const Splitter shaped = split_held_ != Splitter::None ? split_held_ : split_hovered_;
  if (shaped != Splitter::None && edge_held_ == 0) {
    ImGui::SetMouseCursor(shaped == Splitter::Timeline ? ImGuiMouseCursor_ResizeNS : ImGuiMouseCursor_ResizeEW);
  }
}

// A hairline around the window, as Windows 11 draws around every app's window: one pixel at any
// scale, lighter while the window is in front. A picture that fills its screen has none, as a
// maximised window has none.
void DirectorUi::DrawWindowOutline() {
  if (!host_->HasWindow() || window_.full_screen) return;
  const float w = std::floor(in_->width);
  const float h = std::floor(in_->height);
  if (w < 2 || h < 2) return;
  ImDrawList* list = ImGui::GetForegroundDrawList();
  const ImU32 line = window_.active ? color::kWindowOutline : color::kWindowOutlineAway;
  list->AddRectFilled(ImVec2(0, 0), ImVec2(w, 1), line);
  list->AddRectFilled(ImVec2(0, h - 1), ImVec2(w, h), line);
  list->AddRectFilled(ImVec2(0, 1), ImVec2(1, h - 1), line);
  list->AddRectFilled(ImVec2(w - 1, 1), ImVec2(w, h - 1), line);
}

// --- picture ---------------------------------------------------------------------------------

void DirectorUi::DrawPicture() {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const Rect& area = layout_.picture;
  list->AddRectFilled(Min(area), Max(area), panels_.clean ? IM_COL32_BLACK : color::kWell);
  // The whole frame at its own shape, where the layout put it: the monitor never crops it.
  monitor_ = layout_.monitor;
  if (monitor_.w <= 0 || monitor_.h <= 0) return;

  if (!panels_.clean) {
    // The picture stands on the floor of a well. The panels around it are higher and shade
    // the floor along its sides, most of all under the top bar; the picture, standing on
    // the floor, throws a shadow of its own, and a black rim a hairline wide edges it.
    const float reach = px(18);
    EdgeShadow(list, Min(area), ImVec2(area.right(), area.y + reach), Side::Top, 235);
    EdgeShadow(list, ImVec2(area.x, area.bottom() - reach), Max(area), Side::Bottom, 110);
    if (layout_.left.w > 0) EdgeShadow(list, Min(area), ImVec2(area.x + reach, area.bottom()), Side::Left, 200);
    if (layout_.right.w > 0) EdgeShadow(list, ImVec2(area.right() - reach, area.y), Max(area), Side::Right, 200);
    SoftShadowOutside(list, Min(monitor_), Max(monitor_), 0, px(11), 210);
    const float rim = Pixel();
    HLine(list, monitor_.x - rim, monitor_.right() + rim, monitor_.y - rim, IM_COL32_BLACK);
    HLine(list, monitor_.x - rim, monitor_.right() + rim, monitor_.bottom(), IM_COL32_BLACK);
    VLine(list, monitor_.x - rim, monitor_.y, monitor_.bottom(), IM_COL32_BLACK);
    VLine(list, monitor_.right(), monitor_.y, monitor_.bottom(), IM_COL32_BLACK);
  }

  const RamPreviewNow ram = host_->RamPreviewState();
  if (ram.snap.caching) {
    ram_preview_was_caching_ = true;
  } else if (ram_preview_was_caching_ && ram.snap.generation != ram_preview_gen_) {
    ram_preview_was_caching_ = false;
    ram_preview_gen_ = ram.snap.generation;
    if (!ram.note.empty()) Notify(ram.note, ram.snap.has_frames() ? 1 : 2);
  }

  if (in_->ram_preview) {
    list->AddImage(in_->ram_preview, Min(monitor_), Max(monitor_), ImVec2(0, 0), ImVec2(1, 1));
  } else if (seek_preview_ >= 0) {
    const float x = static_cast<float>(seek_preview_ % PathPreview::columns);
    const float y = static_cast<float>(seek_preview_ / PathPreview::columns);
    const auto uv = [](float u, float v) { return ImVec2(u / PathPreview::columns, v / PathPreview::rows); };
    list->AddImage(in_->path_sheet, Min(monitor_), Max(monitor_), uv(x+0.003f,y+0.004f), uv(x+0.997f,y+0.996f));
  } else if (in_->picture) {
    list->AddImage(in_->picture, Min(monitor_), Max(monitor_), in_->picture_uv0, in_->picture_uv1);
  } else {
    FillV(list, Min(monitor_), Max(monitor_), Hex(0x1C1C1C), Hex(0x161616));
    const std::string text = "No picture from the game yet.";
    list->AddText(fonts_.body, fonts_.body->FontSize,
                  ImVec2(monitor_.x + (monitor_.w - TextWidth(fonts_.body, text)) * 0.5f,
                         monitor_.y + monitor_.h * 0.5f - fonts_.body->FontSize * 0.5f),
                  color::kTextFaint, text.c_str());
  }

  if (!in_->ram_preview && in_->effects_pending && !panels_.clean) {
    const std::string label = seek_preview_ >= 0
        ? "Preview   " + FormatTimecode(in_->path_frames->samples[seek_preview_].frame, doc_->film().fps)
        : in_->clearing_effects ? "Clearing previous take..." : "Preparing explosion...";
    const char* status = label.c_str();
    const ImVec2 pos(monitor_.x + px(12), monitor_.y + px(12));
    list->AddRectFilled(pos, ImVec2(pos.x + TextWidth(fonts_.caption, status) + px(20),
                        pos.y + fonts_.caption->FontSize + px(12)), Hex(0x181818,220), px(4));
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(pos.x+px(10),pos.y+px(6)), color::kText, status);
  }

  // The aspect gate: what lies outside it is darkened, never cut away, so the monitor and the
  // panels stay where they are when the gate changes. In clean view the outside is black.
  const float ratio = kAspects[aspect_].ratio;
  Rect gate = monitor_;
  if (ratio > 0) {
    const Rect fit = FitAspect(monitor_, ratio);
    if (fit.w > 0 && fit.h > 0 && (monitor_.w - fit.w > 1 || monitor_.h - fit.h > 1)) gate = fit;
  }
  const bool above = gate.y > monitor_.y;
  const bool below = gate.bottom() < monitor_.bottom();
  const bool left = gate.x > monitor_.x;
  const bool right = gate.right() < monitor_.right();
  if (above || below || left || right) {
    // Four bands that do not overlap, so the shade is even.
    const ImU32 shade = panels_.clean ? IM_COL32_BLACK : IM_COL32(0, 0, 0, 166);
    if (above) list->AddRectFilled(Min(monitor_), ImVec2(monitor_.right(), gate.y), shade);
    if (below) list->AddRectFilled(ImVec2(monitor_.x, gate.bottom()), Max(monitor_), shade);
    if (left) list->AddRectFilled(ImVec2(monitor_.x, gate.y), ImVec2(gate.x, gate.bottom()), shade);
    if (right) list->AddRectFilled(ImVec2(gate.right(), gate.y), ImVec2(monitor_.right(), gate.bottom()), shade);
    if (!panels_.clean) {
      // The gate's edge: a hairline just outside it.
      const float line = Pixel();
      const ImU32 edge = IM_COL32(255, 255, 255, 80);
      if (above) HLine(list, gate.x, gate.right(), gate.y - line, edge);
      if (below) HLine(list, gate.x, gate.right(), gate.bottom(), edge);
      if (left) VLine(list, gate.x - line, gate.y, gate.bottom(), edge);
      if (right) VLine(list, gate.right(), gate.y, gate.bottom(), edge);
    }
  }
  if (panels_.clean) return;   // clean view is the picture and nothing else

  if (guides_) {
    // The thirds of what the gate keeps: the whole frame when there is none.
    const ImU32 guide = IM_COL32(255, 255, 255, 46);
    for (int i = 1; i <= 2; ++i) {
      const float x = std::round(gate.x + gate.w * static_cast<float>(i) / 3.0f);
      const float y = std::round(gate.y + gate.h * static_cast<float>(i) / 3.0f);
      VLine(list, x, gate.y, gate.bottom(), guide);
      HLine(list, gate.x, gate.right(), y, guide);
    }
  }

  // Which camera this is and its lens, in the corner of the monitor; off in Settings > Editor or
  // the View menu.
  const float chip_height = fonts_.caption->FontSize + px(10);
  const Item* camera = settings_.camera_label ? Camera() : nullptr;
  if (camera) {
    char lens[48] = {};
    if (host_->Has(Knob::CameraFov)) {
      std::snprintf(lens, sizeof(lens), "%.0f\xC2\xB0 field of view", static_cast<double>(host_->Get(Knob::CameraFov)));
    }
    const float name_width = TextWidth(fonts_.caption, camera->name);
    const float lens_width = lens[0] ? TextWidth(fonts_.caption, lens) + px(12) : 0.0f;
    const ImVec2 chip_min(monitor_.x + px(10), monitor_.y + px(10));
    const ImVec2 chip_max(chip_min.x + name_width + lens_width + px(26), chip_min.y + chip_height);
    Glass(list, chip_min, chip_max, px(5), 190);
    list->AddRectFilled(ImVec2(chip_min.x + px(4), chip_min.y + px(4)), ImVec2(chip_min.x + px(7), chip_max.y - px(4)),
                        Tape(camera->tape), px(1.5f));
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(chip_min.x + px(13), chip_min.y + px(5)),
                  color::kText, camera->name.c_str());
    if (lens[0]) {
      list->AddText(fonts_.caption, fonts_.caption->FontSize,
                    ImVec2(chip_min.x + px(25) + name_width, chip_min.y + px(5)), color::kTextDim, lens);
    }
  }

  // The world's clock, when it is stopped: centred at the top, where it cannot be missed.
  float center_chip_y = monitor_.y + px(10);
  if (host_->Has(Knob::WorldFrozen) && host_->Get(Knob::WorldFrozen) > 0.5f) {
    const std::string label = doc_->playing() ? "World frozen, the actors posed by the film" : "World frozen";
    const float width = TextWidth(fonts_.caption, label) + px(34);
    const ImVec2 chip_min(std::round(monitor_.x + (monitor_.w - width) * 0.5f), center_chip_y);
    const ImVec2 chip_max(chip_min.x + width, chip_min.y + chip_height);
    Glass(list, chip_min, chip_max, px(5), 220);
    DrawIcon(list, Icon::Pause, ImVec2(chip_min.x + px(14), (chip_min.y + chip_max.y) * 0.5f), px(11), color::Accent());
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(chip_min.x + px(25), chip_min.y + px(5)),
                  color::kText, label.c_str());
    center_chip_y = chip_max.y + px(6);
  }

  // AE-style RAM Preview indicator pill (caching progress or active zero-latency cached frame).
  if (ram.snap.caching || (in_->ram_preview && ram.showing)) {
    char label[96];
    const float pct = ram.snap.total_frames > 0
                          ? std::clamp(static_cast<float>(ram.snap.cached_frames) / static_cast<float>(ram.snap.total_frames), 0.0f, 1.0f)
                          : 0.0f;
    if (ram.snap.caching) {
      std::snprintf(label, sizeof(label), "Caching RAM preview   %d%%  (%d/%d)",
                    static_cast<int>(std::lround(pct * 100.0f)), ram.snap.cached_frames, ram.snap.total_frames);
    } else {
      const int preview_fps = std::max(1, doc_->film().fps / std::max(1, ram.snap.step));
      std::snprintf(label, sizeof(label), "RAM Preview  \xC2\xB7  %up  \xC2\xB7  %d fps", ram.snap.height, preview_fps);
    }
    const float width = TextWidth(fonts_.caption, label) + px(30);
    const ImVec2 chip_min(std::round(monitor_.x + (monitor_.w - width) * 0.5f), center_chip_y);
    const ImVec2 chip_max(chip_min.x + width, chip_min.y + chip_height);
    Glass(list, chip_min, chip_max, px(5), 225);
    const ImU32 green = IM_COL32(52, 199, 89, 255);
    list->AddCircleFilled(ImVec2(chip_min.x + px(12), (chip_min.y + chip_max.y) * 0.5f), px(3.5f), green, 14);
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(chip_min.x + px(21), chip_min.y + px(5)),
                  color::kText, label);
    if (ram.snap.caching && pct > 0.0f) {
      const float bar_y = chip_max.y - px(2.5f);
      list->AddRectFilled(ImVec2(chip_min.x + px(4), bar_y),
                          ImVec2(chip_min.x + px(4) + (width - px(8)) * pct, chip_max.y - Pixel()), green, px(1));
    }
  }

  // While a side of the window is dragged: the size the picture is being given, in the middle.
  if (window_.resizing && window_.resize_width > 0) {
    char size[48];
    std::snprintf(size, sizeof(size), "%d \xC3\x97 %d", window_.resize_width, window_.resize_height);
    const float width = TextWidth(fonts_.title, size) + px(36);
    const float height = fonts_.title->FontSize + px(18);
    const ImVec2 box_min(std::round(monitor_.x + (monitor_.w - width) * 0.5f), std::round(monitor_.y + (monitor_.h - height) * 0.5f));
    const ImVec2 box_max(box_min.x + width, box_min.y + height);
    Glass(list, box_min, box_max, px(7), 225);
    list->AddText(fonts_.title, fonts_.title->FontSize, ImVec2(box_min.x + px(18), box_min.y + px(9)), color::kText, size);
  }

  // The aspect gate's name, top right, while one is drawn. Click for the next one.
  if (ratio > 0) {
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

  // While the catalog is open the picture is the booth's: the one chosen, and no actor to pick.
  if (catalog_open_) {
    DrawBoothInPicture();
  } else if (!in_->ram_preview) {
    DrawActorsInPicture();
  }
}

void DirectorUi::DefaultRamPreviewRange(int* start, int* end) const {
  const Shot& shot = doc_->shot();
  const int fps = std::max(1, doc_->film().fps);
  const int max_frame = std::max(0, shot.length - 1);
  if (settings_.video.range == ExportRange::Custom && settings_.video.out > settings_.video.in) {
    *start = std::clamp(settings_.video.in, 0, max_frame);
    *end = std::clamp(settings_.video.out, *start, max_frame);
    return;
  }
  int active_end = 0;
  for (const Item& item : shot.items) {
    if (item.hidden) continue;
    if (!item.keys.empty()) active_end = std::max(active_end, item.keys.back());
    for (const Clip& clip : item.clips) {
      active_end = std::max(active_end, clip.start + std::max(1, clip.length));
    }
    if (!item.walks.empty()) {
      for (const WalkBlock& block : WalkBlocksOf(item, fps, MeasuredGaits())) {
        active_end = std::max(active_end, block.start + std::max(1, block.frames));
      }
    }
    if (!item.drives.empty()) {
      for (const DriveBlock& block : DriveBlocks(item, fps)) {
        active_end = std::max(active_end, block.start + std::max(1, block.frames));
      }
    }
    for (const VehicleCue& cue : item.cues) {
      active_end = std::max(active_end, cue.frame + fps * 2);
    }
  }
  *start = 0;
  *end = active_end > 0 ? std::min(max_frame, active_end + fps) : max_frame;
}

void DirectorUi::ToggleRamPreviewCache() {
  const RamPreviewNow ram = host_->RamPreviewState();
  if (!ram.can) {
    Notify("RAM preview works in the game.", 2);
    return;
  }
  if (ram.snap.caching) {
    host_->CancelRamPreview();
    Notify("Stopping RAM preview cache...");
    return;
  }
  int start = 0, end = 0;
  DefaultRamPreviewRange(&start, &end);
  StopPlayback();
  host_->StartRamPreview(start, end, 2, kDefaultRamPreviewHeight);
  char msg[128];
  const int fps = std::max(1, doc_->film().fps);
  std::snprintf(msg, sizeof(msg), "Caching RAM preview %.1f s - %.1f s (%up, 30 fps)...",
                static_cast<double>(start) / fps, static_cast<double>(end) / fps, kDefaultRamPreviewHeight);
  Notify(msg);
}

void DirectorUi::SyncWorkspaceLoop() {
  if (!doc_) return;
  if (settings_.video.range == ExportRange::Custom && settings_.video.out > settings_.video.in) {
    doc_->SetLoopRange(settings_.video.in, settings_.video.out);
  } else {
    doc_->ClearLoopRange();
  }
}

void DirectorUi::SetWorkspaceIn(int frame) {
  const int max_frame = std::max(1, doc_->shot().length - 1);
  Settings next = settings_;
  const bool was_custom = next.video.range == ExportRange::Custom && next.video.out > next.video.in;
  const int cur_out = was_custom ? std::clamp(next.video.out, 1, max_frame) : max_frame;
  int in = std::clamp(frame, 0, max_frame - 1);
  int out = cur_out;
  if (in >= out) out = std::min(max_frame, std::max(in + 1, max_frame));
  next.video.range = ExportRange::Custom;
  next.video.in = in;
  next.video.out = out;
  ChangeSettings(next);
  SyncWorkspaceLoop();
  Notify("Workspace In: " + FormatTimecode(in, std::max(1, doc_->film().fps)) + " (auto-loops at Out)");
}

void DirectorUi::SetWorkspaceOut(int frame) {
  const int max_frame = std::max(1, doc_->shot().length - 1);
  Settings next = settings_;
  const bool was_custom = next.video.range == ExportRange::Custom && next.video.out > next.video.in;
  const int cur_in = was_custom ? std::clamp(next.video.in, 0, max_frame - 1) : 0;
  int out = std::clamp(frame, 1, max_frame);
  int in = cur_in;
  if (out <= in) in = std::max(0, std::min(out - 1, 0));
  next.video.range = ExportRange::Custom;
  next.video.in = in;
  next.video.out = out;
  ChangeSettings(next);
  SyncWorkspaceLoop();
  Notify("Workspace Out: " + FormatTimecode(out, std::max(1, doc_->film().fps)) + " (auto-loops to In)");
}

void DirectorUi::ClearWorkspace() {
  if (settings_.video.range != ExportRange::Custom) {
    Notify("No custom workspace range set.");
    return;
  }
  Settings next = settings_;
  next.video.range = ExportRange::CameraKeys;
  ChangeSettings(next);
  SyncWorkspaceLoop();
  Notify("Workspace loop range cleared.");
}

// --- top bar ---------------------------------------------------------------------------------

// Pin a keyed camera independently of selection. When flying freely, use
// the matching frame from its last pass, never the editor's own picture.
void DirectorUi::DrawCameraMonitor() {
  std::vector<const Item*> paths;
  for (const auto& item : doc_->shot().items)
    if (!item.hidden && item.kind == ItemKind::Camera && !item.keys.empty()) paths.push_back(&item);
  const Item* path = paths.empty() ? nullptr : paths.front();
  for (auto* candidate : paths) if (candidate->id == monitor_path_) path = candidate;
  monitor_path_ = path ? path->id : 0;
  const int fps = std::max(1, doc_->film().fps);
  const bool through = path && Camera() == path && (doc_->looking_through() || (doc_->playing() && doc_->cinematic()));
  const std::string title = path ? path->name + "   /   Camera path" : "Camera path";
  Rect box;
  const bool focus = focus_monitor_;
  focus_monitor_ = false;
  const ImVec2 anchor(monitor_.x + monitor_.w - px(10), monitor_.y + px(10));
  if (BeginPopOut("##camera-monitor", title.c_str(), ImVec2(px(366), px(262)), ImVec2(px(242), px(185)),
                  &camera_monitor_, focus, &box, &anchor)) {
    const float aspect = in_->picture_aspect > 0 ? in_->picture_aspect : 16.0f / 9.0f;
    const Rect frame = FitAspect(Rect{box.x, box.y, box.w, std::max(1.0f, box.h - px(22))}, aspect);
    ImDrawList* list = ImGui::GetWindowDrawList();
    FillV(list, Min(frame), Max(frame), Hex(0x272B32), Hex(0x121418));
    const auto* sheet = in_->path_frames;
    const int tile = sheet && path ? sheet->Find({doc_->serial(), doc_->revision(), doc_->shot_index(),
        path->id, doc_->playhead()}, std::max(1, fps / 8)) : -1;
    std::string hint;
    if (through && in_->picture && previous_lens_ == path->id && !in_->effects_pending) {
      list->AddImage(in_->picture, Min(frame), Max(frame), in_->picture_uv0, in_->picture_uv1);
      hint = "Live   " + FormatTimecode(doc_->playhead(), fps);
    } else if (tile >= 0 && in_->path_sheet) {
      const float x = static_cast<float>(tile % PathPreview::columns);
      const float y = static_cast<float>(tile / PathPreview::columns);
      const auto uv = [](float u, float v) { return ImVec2(u / PathPreview::columns, v / PathPreview::rows); };
      list->AddImage(in_->path_sheet, Min(frame), Max(frame), uv(x+0.003f,y+0.004f), uv(x+0.997f,y+0.996f));
      hint = "Preview   " + FormatTimecode(sheet->samples[tile].frame, fps);
    } else {
      const char* note = path ? "Click to preview this path" : "Add a camera key to preview";
      DrawTextFit(list, fonts_.caption, ImVec2(frame.x+px(12), frame.y+frame.h*0.45f),
                  frame.w-px(24), color::kTextDim, note);
      hint = path ? "Play through the camera once" : "No keyed camera";
    }
    const Rect gate = kAspects[aspect_].ratio > 0 ? FitAspect(frame, kAspects[aspect_].ratio) : frame;
    list->AddRect(Min(gate), Max(gate), Hex(0xFFFFFF,110));
    if (paths.size() > 1) hint += "    Right click for next path";
    DrawTextFit(list, fonts_.caption, ImVec2(box.x,box.bottom()-px(17)), box.w, color::kTextDim, hint);
    ImGui::SetCursorScreenPos(Min(frame));
    if (ImGui::InvisibleButton("##camera-swap", ImVec2(frame.w,frame.h)) && path && !doc_->cinematic()) {
      if (!through) doc_->Select(path->id);
      doc_->SetLookingThrough(!through);
    }
    if (paths.size() > 1 && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
      auto it = std::find(paths.begin(), paths.end(), path);
      monitor_path_ = (++it == paths.end() ? paths.front() : *it)->id;
    }
    NoteBox("camera-monitor");
  }
  EndPopOut();
}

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

  // The controls are 24 units high in the 32-unit bar and centred in it, as a native caption's
  // are; the grooves between them are a little shorter.
  const float button = px(24);
  const float y = bar.y + std::round((bar.h - button) * 0.5f);
  const float groove_top = bar.y + px(7);
  const float groove_bottom = bar.bottom() - px(7);
  // The menus first, at the left, as in any program's title bar.
  float x = DrawMenuBar(ImVec2(bar.x + px(6), y), button) + px(12);

  // The film's name, with an asterisk while it has changes that are not saved.
  const Film& film = doc_->film();
  // Centred in the row of controls, as the menus' names and the search field's text are, so the
  // three share one line at every size.
  const float text_y = y + std::round((button - fonts_.body->FontSize) * 0.5f);
  const float search_most = std::min(px(340), bar.w * 0.28f);

  // Record at the left of the search field and Play Cine at its right. Both are always there, so
  // the bar keeps its shape; each is dimmed while it cannot be used. The three stay centred unless
  // the menus need the room, then they move right.
  const float gap = px(8);
  const Action* record_action = FindAction("record");
  const Action* cine_action = FindAction("cinematic");
  const std::string record_key = record_action ? ShortcutText(*record_action) : std::string();
  const std::string cine_key = cine_action ? ShortcutText(*cine_action) : std::string();
  const auto pill_width = [&](float text, const std::string& key) {
    return text + (key.empty() ? 0.0f : KeyCap(list, ImVec2(0, 0), key, false, true) + px(6)) + px(36);
  };
  const Action* view_action = FindAction("camera-view");
  const std::string view_key = view_action ? ShortcutText(*view_action) : std::string();
  const float record_width = pill_width(TextWidth(fonts_.body, "Record"), record_key);
  const float cine_width =
      pill_width(std::max(TextWidth(fonts_.body, "Play Cine"), TextWidth(fonts_.body, "Stop Cine")), cine_key);
  const float view_width = pill_width(TextWidth(fonts_.body, "Camera"), view_key);

  // What the right end holds, from the window's edge in: the window's buttons in the game, undo
  // and redo, and the panels' buttons when there is room for them. Drawn further down.
  const float group_cell = px(26);
  const float history_width = group_cell * 2 - Pixel();
  const float views_width = group_cell * 3 - Pixel() * 2;
  const float caption_cell = px(46);
  const float right_end = bar.right() - (host_->HasWindow() ? caption_cell * 3 + px(4) : px(8)) - px(1);
  const float history_left = right_end - px(10) - history_width;
  const float views_left = history_left - px(10) - views_width;
  // A narrow bar (a small window, or a large editor size) narrows the search field before anything
  // meets: down to its words and its key (core/ui_layout.h PlaceTopBar).
  TopBarParts parts;
  parts.width = bar.w;
  parts.start = x + px(4);
  parts.record = record_width;
  parts.cine = cine_width;
  parts.camera = view_width;
  parts.gap = gap;
  parts.search_most = search_most;
  parts.search_least = px(32) + TextWidth(fonts_.body, "Search actions") + px(10) +
                       KeyCap(list, ImVec2(0, 0), "Ctrl+K", false, true) + px(6);
  parts.history_left = history_left;
  parts.views_left = views_left;
  parts.margin = px(10);
  const TopBarPlaces places = PlaceTopBar(parts);
  const float search_x = places.search_x;   // the bar starts at the window's left edge
  const float search_width = places.search_w;
  const bool show_views = places.views;
  const float record_x = search_x - gap - record_width;
  const float cine_x = search_x + search_width + gap;
  const float view_x = cine_x + cine_width + gap;
  const float cluster_right = view_x + view_width;

  // One of them: a raised button with its sign, its name and its key, as Play Cine was on the
  // timeline. Dimmed and inert while it cannot be used; `lit` keeps a switch's face down while on.
  const auto pill = [&](const char* id, float left, float width, bool enabled, bool lit, auto&& sign,
                        const char* label, const std::string& key) {
    const ImVec2 min(left, y);
    const ImVec2 max(left + width, y + button);
    ImGui::SetCursorScreenPos(min);
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(width, button));
    const bool hovered = ImGui::IsItemHovered();
    const bool held = enabled && ImGui::IsItemActive();
    SoftShadow(list, min, max, px(5), px(2), enabled ? 110u : 50u);
    ButtonFace(list, min, max, px(5),
               held ? Face::Held : lit ? Face::On : (hovered && enabled) ? Face::Hover : Face::Rest);
    const float nudge = held ? Pixel() : 0.0f;
    sign(ImVec2(min.x + px(13), min.y + button * 0.5f + nudge), enabled);
    list->AddText(fonts_.body, fonts_.body->FontSize,
                  ImVec2(min.x + px(24), min.y + std::round((button - fonts_.body->FontSize) * 0.5f) + nudge),
                  enabled ? color::kText : color::kTextFaint, label);
    if (!key.empty()) {
      const float cap = KeyCap(list, ImVec2(0, 0), key, false, true);
      KeyCap(list, ImVec2(max.x - cap - px(5), min.y + std::round((button - KeyCapHeight(true)) * 0.5f) + nudge), key,
             true, true);
    }
    return std::make_pair(clicked && enabled, hovered);
  };

  {
    const bool can = host_->CanRecord();
    const auto [clicked, hovered] = pill(
        "##record", record_x, record_width, can, false,
        [&](ImVec2 c, bool on) { list->AddCircleFilled(c, px(4.5f), on ? color::kRecord : WithAlpha(color::kRecord, 90), 20); },
        "Record", record_key);
    if (hovered) {
      Tooltip(can ? (record_key.empty() ? std::string("Record a take in first person")
                                        : "Record a take in first person (" + record_key + " to stop)")
                  : std::string("Recording needs the game, with the free camera on"),
              {});
    }
    if (clicked && record_action) record_action->run();
  }
  {
    const Item* camera = CinematicCamera(doc_->shot(), doc_->selected_id());
    const bool stop = doc_->cinematic();
    const auto [clicked, hovered] = pill(
        "##cinematic", cine_x, cine_width, stop || camera != nullptr, false,
        [&](ImVec2 c, bool on) {
          DrawIcon(list, stop ? Icon::Stop : Icon::Play, c, px(12),
                   !on ? color::kTextFaint : stop ? color::kText : color::kGo);
        },
        stop ? "Stop Cine" : "Play Cine", cine_key);
    if (hovered) {
      Tooltip(stop ? std::string("Stop cinematic playback")
              : camera == nullptr ? std::string("Play Cine plays a camera's path once the camera has three keys")
                                : "Look through " + camera->name + " and play its path once, from its first key to its last",
              {});
    }
    if (clicked && cine_action) cine_action->run();
  }
  // Camera: look through the film's camera, or keep the director's own.
  {
    const bool on = doc_->looking_through();
    const auto [clicked, hovered] = pill(
        "##camera-view", view_x, view_width, true, on,
        [&](ImVec2 c, bool) { DrawIcon(list, Icon::Camera, c, px(13), on ? color::Accent() : color::kTextDim); },
        "Camera", view_key);
    if (hovered) {
      Tooltip(on ? std::string("Looking through the film's camera: the view follows its path at the playhead. "
                               "Click to fly your own camera again")
                 : std::string("Your own camera: moving the playhead leaves it where it is, and a playing film "
                               "brings it back when it stops. Click to look through the film's camera"),
              view_key);
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      camera_monitor_ = !camera_monitor_;
      focus_monitor_ = camera_monitor_;
    }
    if (clicked && view_action) view_action->run();
  }

  const float title_room = record_x - px(16) - x;
  const std::string title = (film.title.empty() ? std::string("Untitled film") : film.title) + (doc_->dirty() ? " *" : "");
  if (title_room > px(24)) {
    EtchV(list, x - px(6), groove_top, groove_bottom);
    DrawTextFit(list, fonts_.body, ImVec2(x + px(6), text_y), title_room - px(6), color::kTextDim, title);
    ImGui::SetCursorScreenPos(ImVec2(x + px(6), y));
    ImGui::Dummy(ImVec2(std::min(TextWidth(fonts_.body, title), title_room - px(6)), button));
    if (ImGui::IsItemHovered()) {
      Tooltip(doc_->dirty() ? "This film has changes that are not saved" : doc_->file_path().empty() ? "Not saved yet" : "Saved",
              {});
    }
  }

  // Search: the way to every action.
  {
    const ImVec2 box_min(search_x, y);
    const ImVec2 box_max(search_x + search_width, y + button);
    ImGui::SetCursorScreenPos(box_min);
    const bool clicked = ImGui::InvisibleButton("##search", ImVec2(search_width, button));
    const bool hovered = ImGui::IsItemHovered();
    Recessed(list, box_min, box_max, px(6), hovered ? color::kInsetHover : color::kInset);
    DrawIcon(list, Icon::Search, ImVec2(box_min.x + px(16), box_min.y + button * 0.5f), px(15), color::kTextDim);
    list->AddText(fonts_.body, fonts_.body->FontSize,
                  ImVec2(box_min.x + px(32), box_min.y + std::round((button - fonts_.body->FontSize) * 0.5f)),
                  hovered ? color::kText : color::kTextDim, "Search actions");
    // A low key, centred with its skirt: a full one would fill the field from rim to rim.
    const float cap = KeyCap(list, ImVec2(0, 0), "Ctrl+K", false, true);
    KeyCap(list, ImVec2(box_max.x - cap - px(6), box_min.y + std::round((button - KeyCapHeight(true)) * 0.5f)),
           "Ctrl+K", true, true);
    if (clicked) OpenPalette();
  }

  // Right: undo and redo. In the game the bar is the window's title bar, and the window's own
  // buttons come last, as Windows 11 draws a caption's: cells as high as the bar and 46 units
  // wide, flush with its top and right edges. Full screen takes the place of maximise, and does
  // what it does: the picture is as large as the window, which fills the screen up to the
  // taskbar.
  float right = bar.right() - px(8);
  if (host_->HasWindow()) {
    const ImVec2 cell(caption_cell, bar.h);
    right = bar.right() - cell.x;
    WindowButton("close-game", Icon::Close, ImVec2(right, bar.y), cell, true);
    right -= cell.x;
    WindowButton("full-screen", window_.full_screen ? Icon::LeaveFullScreen : Icon::FullScreen, ImVec2(right, bar.y),
                 cell, false);
    right -= cell.x;
    WindowButton("minimise", Icon::Minimise, ImVec2(right, bar.y), cell, false);
    right -= px(4);
  }
  right -= px(1);
  EtchV(list, right, groove_top, groove_bottom);
  // The two groups are lower than the bar's other controls and cast a short shadow, so that their
  // raised faces sit in the middle of the bar with room above and below.
  const float group_height = px(20);
  const float group_y = bar.y + std::round((bar.h - group_height) * 0.5f);
  const GroupButton history[] = {{"undo", Icon::Undo, false, doc_->CanUndo()},
                                 {"redo", Icon::Redo, false, doc_->CanRedo()}};
  right -= px(10) + history_width;
  ButtonGroup(ImVec2(right, group_y), group_cell, group_height, history, 2, true);
  // The panels, shown or hidden, beside them: the room the bar has left over is at the right.
  // A hidden panel's button shows an empty frame: the filled side is the panel that is there.
  const GroupButton views[] = {
      {"toggle-left", panels_.left ? Icon::PanelLeft : Icon::PanelNone, panels_.left, true, true},
      {"toggle-timeline", panels_.timeline ? Icon::PanelBottom : Icon::PanelNone, panels_.timeline, true, true},
      {"toggle-right", panels_.right ? Icon::PanelRight : Icon::PanelNone, panels_.right, true, true}};
  if (show_views && right - px(10) - views_width >= cluster_right + px(10)) {
    right -= px(10) + views_width;
    ButtonGroup(ImVec2(right, group_y), group_cell, group_height, views, 3, true);
  }

  // The rest of the bar holds the window: pressed and dragged, it moves it. It comes after
  // every control, so that a control under the pointer always has it first.
  if (host_->HasWindow() && bar.w > 0 && bar.h > 0) {
    ImGui::SetCursorScreenPos(Min(bar));
    ImGui::InvisibleButton("##window-drag", ImVec2(bar.w, bar.h));
    if (ImGui::IsItemActivated()) {
      host_->Window(WindowAct::Grab);
    } else if (ImGui::IsItemActive()) {
      host_->Window(WindowAct::Drag);
    }
    if (ImGui::IsItemDeactivated()) host_->Window(WindowAct::Release);
    // A double click on a title bar fills the screen, as it maximises any window.
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      host_->Window(WindowAct::FullScreen);
    }
  }
}

// --- the window's sides ----------------------------------------------------------------------

// Each side of the window is a thin window of its own, kept in front of every other, so that
// no panel or scroll bar that reaches the edge has the pointer first. A press takes hold of
// the side, or of both sides at a corner; the host's window follows the pointer until the
// button comes up, and the game's picture takes the new size. A picture that fills its screen
// has no sides to take hold of, as a maximised window has none: nothing is drawn over the top
// bar's corners then, and the pointer pushed into the screen's top right corner is on Close.
void DirectorUi::DrawWindowEdges() {
  if (!host_->HasWindow() || window_.full_screen) {
    edge_held_ = 0;
    return;
  }
  const float w = in_->width;
  const float h = in_->height;
  const float band = std::max(4.0f, px(5));
  const float corner = std::max(band * 3.0f, px(18));
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  struct Side {
    const char* id;
    ImVec2 pos;
    ImVec2 size;
  };
  const Side sides[] = {{"##edge-top", ImVec2(0, 0), ImVec2(w, band)},
                        {"##edge-bottom", ImVec2(0, h - band), ImVec2(w, band)},
                        {"##edge-left", ImVec2(0, band), ImVec2(band, h - band * 2.0f)},
                        {"##edge-right", ImVec2(w - band, band), ImVec2(band, h - band * 2.0f)}};
  int hovered = 0;
  for (const Side& side : sides) {
    if (side.size.x <= 0 || side.size.y <= 0) continue;
    ImGui::SetNextWindowPos(side.pos);
    ImGui::SetNextWindowSize(side.size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin(side.id, nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(3);
    ImGui::SetCursorScreenPos(side.pos);
    ImGui::InvisibleButton("##side", side.size);
    const int edges = EdgesAt(mouse.x, mouse.y, w, h, band, corner, window_.full_screen);
    if (ImGui::IsItemActivated() && edges != 0) {
      edge_held_ = edges;
      host_->ResizeWindow(edges);
    }
    if (ImGui::IsItemHovered()) hovered = edges;
    ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    ImGui::End();
  }
  if (edge_held_ != 0) {
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      host_->Window(WindowAct::Drag);
    } else {
      host_->Window(WindowAct::Release);
      edge_held_ = 0;
    }
  }
  const int shown = edge_held_ != 0 ? edge_held_ : hovered;
  if (shown != 0) {
    using namespace window_edge;
    const bool across = (shown & (kLeft | kRight)) != 0;
    const bool along = (shown & (kTop | kBottom)) != 0;
    const bool falling = shown == (kLeft | kTop) || shown == (kRight | kBottom);
    ImGui::SetMouseCursor(across && along ? (falling ? ImGuiMouseCursor_ResizeNWSE : ImGuiMouseCursor_ResizeNESW)
                          : across        ? ImGuiMouseCursor_ResizeEW
                                          : ImGuiMouseCursor_ResizeNS);
  }
}

// --- the panels' edges -----------------------------------------------------------------------

namespace {

// Where a panel's edge is now: an x for the sides, a y for the timeline.
float EdgeOf(const Layout& layout, Splitter which) {
  switch (which) {
    case Splitter::Left: return layout.left.right();
    case Splitter::Right: return layout.right.x;
    case Splitter::Timeline: return layout.timeline.y;
    case Splitter::None: break;
  }
  return 0;
}

float& SizeOf(PanelSizes& sizes, Splitter which) {
  static float none = 0;
  switch (which) {
    case Splitter::Left: return sizes.left;
    case Splitter::Right: return sizes.right;
    case Splitter::Timeline: return sizes.timeline;
    case Splitter::None: break;
  }
  none = 0;
  return none;
}

const char* PanelWord(Splitter which) {
  return which == Splitter::Left ? "outliner" : which == Splitter::Right ? "properties panel" : "timeline";
}

constexpr Splitter kSplitters[] = {Splitter::Left, Splitter::Right, Splitter::Timeline};

}  // namespace

void DirectorUi::FollowSplitter() {
  split_hovered_ = Splitter::None;   // HandleSplitters finds it again
  if (split_held_ == Splitter::None) return;
  if (panels_.clean) {
    split_held_ = Splitter::None;   // clean view took the panels away: nothing is kept
    return;
  }
  const ImGuiIO& io = ImGui::GetIO();
  const bool across = split_held_ != Splitter::Timeline;
  if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    if (!ImGui::IsMousePosValid(&io.MousePos)) return;
    const float at = across ? io.MousePos.x : io.MousePos.y;
    // A press that does not move is no drag: the panel keeps the size it had.
    if (std::fabs(at - split_press_) >= std::max(2.0f, px(3))) split_moved_ = true;
    if (split_moved_) {
      SizeOf(split_live_, split_held_) = SplitterSize(split_held_, at - split_grab_, layout_, in_->width, in_->height);
    }
    return;
  }
  // Let go: the size is kept, in settings.json with the rest, once, where the drag ended.
  split_held_ = Splitter::None;
  if (!split_moved_) return;
  const PanelSizes& was = settings_.panels;
  if (split_live_.left == was.left && split_live_.right == was.right && split_live_.timeline == was.timeline) return;
  Settings changed = settings_;
  changed.panels = split_live_;
  ChangeSettings(changed);
}

void DirectorUi::HandleSplitters() {
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  for (const Splitter which : kSplitters) {
    const Rect band = SplitterBand(layout_, panels_, which);
    if (band.w <= 0 || band.h <= 0) continue;
    ImGui::SetCursorScreenPos(Min(band));
    ImGui::PushID(static_cast<int>(which));
    ImGui::InvisibleButton("##splitter", ImVec2(band.w, band.h));
    const bool hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemActivated()) {
      if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        // The panel's size goes back to the layout's, as it was before it was ever dragged.
        split_held_ = Splitter::None;
        if (SizeOf(settings_.panels, which) != 0) {
          Settings changed = settings_;
          SizeOf(changed.panels, which) = 0;
          ChangeSettings(changed);
        }
      } else {
        const float at = which == Splitter::Timeline ? mouse.y : mouse.x;
        split_held_ = which;
        split_press_ = at;
        split_grab_ = at - EdgeOf(layout_, which);
        split_moved_ = false;
        split_live_ = panels_.sized;
      }
    }
    if (hovered) {
      split_hovered_ = which;
      if (split_held_ == Splitter::None) {
        Tooltip(std::string("Drag to size the ") + PanelWord(which) + "\nDouble-click for the size it takes by itself", {});
      }
    }
    ImGui::PopID();
  }
}

// Quiet until the pointer comes: a faint light along the seam under it, the accent while held.
void DirectorUi::DrawSplitters() {
  ImDrawList* list = ImGui::GetWindowDrawList();
  const float line = Pixel() * 2;
  for (const Splitter which : kSplitters) {
    const Rect band = SplitterBand(layout_, panels_, which);
    if (band.w <= 0 || band.h <= 0) continue;
    const bool held = split_held_ == which;
    ImGui::PushID(static_cast<int>(which));
    const float lit = Eased(ImGui::GetID("##splitter-lit"), held || split_hovered_ == which ? 1.0f : 0.0f);
    ImGui::PopID();
    if (lit <= 0.004f) continue;
    const ImU32 colour = held ? color::Accent() : Hex(0xFFFFFF, static_cast<uint32_t>(std::lround(64.0f * lit)));
    // Over the seam and a pixel beside it, on the panel's side of the band.
    if (which == Splitter::Timeline) {
      const float y = EdgeOf(layout_, which);
      list->AddRectFilled(ImVec2(band.x, y), ImVec2(band.right(), y + line), colour);
    } else {
      const float x = EdgeOf(layout_, which) - Pixel();
      list->AddRectFilled(ImVec2(x, band.y), ImVec2(x + line, band.bottom()), colour);
    }
  }
}

// One of the window's own buttons, a cell of the top bar flush with its top: nothing behind the
// icon until the pointer is over it, then a face as wide and high as the cell, as Windows 11
// lights a caption's buttons. The face stops at the bar's lower seam, which runs on under it.
// Close turns red under the pointer, the colour of removal, because it ends the game.
bool DirectorUi::WindowButton(const char* action_id, Icon icon, ImVec2 pos, ImVec2 size, bool danger) {
  const Action* action = FindAction(action_id);
  if (!action) return false;
  ImGui::SetCursorScreenPos(pos);
  ImGui::PushID(action_id);
  const bool clicked = ImGui::InvisibleButton("##window", size);
  const bool hovered = ImGui::IsItemHovered();
  const bool held = ImGui::IsItemActive();
  ImGui::PopID();
  ImDrawList* list = ImGui::GetWindowDrawList();
  const ImVec2 max(pos.x + size.x, pos.y + size.y - Pixel());
  if (danger && held) {
    // Pushed in: the red shaded darker from above.
    FillV(list, pos, max, Shade(color::kRecord, 0.55f), Shade(color::kRecord, 0.7f));
  } else if (danger && hovered) {
    FillV(list, pos, max, Blend(color::kRecord, IM_COL32_WHITE, 0.08f), Shade(color::kRecord, 0.78f));
  } else if (held) {
    FillV(list, pos, max, Hex(0x222222), Hex(0x2D2D2D));
  } else if (hovered) {
    FillV(list, pos, max, Hex(0x454545), Hex(0x383838));
  }
  const ImU32 colour = hovered || held ? color::kText : color::kTextDim;
  DrawIcon(list, icon, ImVec2(pos.x + size.x * 0.5f, pos.y + size.y * 0.5f + (held ? Pixel() : 0.0f)), px(16), colour);
  if (hovered) Tooltip(action->title, ShortcutText(*action));
  if (clicked) action->run();
  return clicked;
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
  // The picture's size, which is the window's: its sides and corners change it.
  std::snprintf(text, sizeof(text), "%d \xC3\x97 %d", static_cast<int>(in_->width), static_cast<int>(in_->height));
  right = readout(right - px(10), text, color::kTextFaint) - px(11);
  ImGui::SetCursorScreenPos(ImVec2(right + px(11), bar.y));
  ImGui::Dummy(ImVec2(TextWidth(fonts_.caption, text), bar.h));
  if (ImGui::IsItemHovered() && host_->HasWindow()) {
    Tooltip("The game's picture, as large as its window. Drag a side or a corner of the window to change it.", {});
  }
  EtchV(list, right, bar.y + px(6), bar.bottom() - px(5));
  const std::string link = in_->link.empty() ? (in_->connected ? "Connected to the game" : "Not connected") : in_->link;
  right = readout(right - px(10), link, in_->connected ? color::kTextDim : color::kTextFaint);

  // Left: what the keys do right now.
  std::string hint;
  const Item* camera = Camera();
  const int key = KeyState();
  if (doc_->playing()) {
    hint = "Playing. N or Space pauses.";
  } else if (doc_->paused()) {
    hint = "Paused. N or Space plays on from here.";
  } else if (!camera) {
    hint = "Add a camera with the plus in the outliner.";
  } else if (key == 2) {
    hint = "The view has changed since this key. K keys it anew, Del removes the key.";
  } else if (key == 3) {
    hint = "On a key of " + camera->name + ". Drag it on its track to retime it, Del removes it.";
  } else if (camera->keys.empty()) {
    hint = "Hold the right mouse button to fly. Click the middle button, or press K, to key the view here.";
  } else {
    hint = "K keys " + camera->name + " here from the view. [ and ] jump between keys. Space plays.";
  }
  DrawTextFit(list, fonts_.caption, ImVec2(bar.x + px(12), y), right - px(24) - bar.x, color::kTextDim, hint);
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
    const ImU32 bar = toast.level == 1 ? color::kGo : toast.level == 2 ? color::kRecord : color::Accent();
    const int first = list->VtxBuffer.Size;
    SoftShadow(list, box_min, box_max, px(7), px(12), 190);
    Raised(list, box_min, box_max, px(7), Hex(0x3A3A3A), Hex(0x2C2C2C));
    const ImVec2 bar_min(box_min.x + px(9), box_min.y + px(9));
    const ImVec2 bar_max(box_min.x + px(12), box_max.y - px(9));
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
  SoftShadowOutside(list, panel_min, panel_max, px(11), px(34), 215);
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
                  color::kTextFaint, "No action matches. Try another word, like key, camera or look.");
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
      list->AddRectFilled(ImVec2(row_min.x + px(4), row_min.y + px(8)), ImVec2(row_min.x + px(7), row_max.y - px(8)), color::Accent(), px(1.5f));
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
  // Only actions with a key are listed.
  const auto keyed = [](const Action& action) { return action.chords[0].key != 0 || action.chords[1].key != 0; };
  std::vector<std::string> groups;
  for (const Action& action : actions_) {
    if (!keyed(action)) continue;
    if (std::find(groups.begin(), groups.end(), action.group) == groups.end()) groups.push_back(action.group);
  }
  const float column = px(330);
  const float row = px(29);
  // Two columns of groups when the window is wide enough for them; three when two would run past
  // the window's foot (2026-12-09: at the editor's own size a 1280x720 window cut the sheet off).
  std::vector<float> group_heights;
  for (const std::string& group : groups) {
    size_t count = 0;
    for (const Action& action : actions_) count += keyed(action) && action.group == group ? 1 : 0;
    group_heights.push_back(px(36) + row * static_cast<float>(count) + px(10));
  }
  const int most = in_->width >= column * 3 + px(120) ? 3 : in_->width >= column * 2 + px(120) ? 2 : 1;
  const float chrome = px(64) + px(12);
  const size_t columns = static_cast<size_t>(SheetColumns(group_heights, most, chrome, in_->height - px(40)));
  const size_t per_column = std::max<size_t>(1, (groups.size() + columns - 1) / columns);
  const float height = SheetHeight(group_heights, static_cast<int>(columns), chrome);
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
  SoftShadowOutside(list, panel_min, panel_max, px(11), px(34), 215);
  Raised(list, panel_min, panel_max, px(11), Hex(0x323232), Hex(0x252525));
  list->AddText(fonts_.title, fonts_.title->FontSize, ImVec2(panel_min.x + px(20), panel_min.y + px(18)), color::kText,
                "Keyboard shortcuts");
  const std::string close = "Esc or F1 closes";
  list->AddText(fonts_.caption, fonts_.caption->FontSize,
                ImVec2(panel_max.x - px(20) - TextWidth(fonts_.caption, close), panel_min.y + px(22)), color::kTextFaint,
                close.c_str());

  float column_y[3] = {panel_min.y + px(58), panel_min.y + px(58), panel_min.y + px(58)};
  for (size_t g = 0; g < groups.size(); ++g) {
    const size_t c = g / per_column;
    const float x = panel_min.x + px(20) + column * static_cast<float>(c);
    float& y = column_y[c];
    list->AddText(fonts_.caption, fonts_.caption->FontSize, ImVec2(x, y + px(8)), color::kTextDim, groups[g].c_str());
    EtchH(list, x, x + column - px(20), y + px(29));
    y += px(36);
    for (const Action& action : actions_) {
      if (!keyed(action) || action.group != groups[g]) continue;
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

// --- closing the game ------------------------------------------------------------------------

// The close button ends the game, and nothing of the film is saved anywhere yet, so it asks
// first. Esc, Cancel or a click outside keeps the game.
void DirectorUi::DrawCloseQuestion() {
  if (!close_question_) return;
  const char* title = "Close Battlefield 6?";
  const std::string text = doc_->dirty() ? "The game shuts down, and the changes to " + FilmName() +
                                               " that are not saved go with it. File, Save the film keeps them."
                                         : std::string("The game shuts down.");
  const char* body = text.c_str();
  const float width = std::min(px(440), in_->width - px(40));
  const float pad = px(20);
  const float text_width = width - pad * 2;
  const float body_height = fonts_.body->CalcTextSizeA(fonts_.body->FontSize, FLT_MAX, text_width, body).y;
  const float button_height = px(32);
  const float height = pad + fonts_.title->FontSize + px(10) + body_height + px(22) + button_height + pad;
  const ImVec2 panel_min(std::round((in_->width - width) * 0.5f),
                         std::round(std::max(px(20), (in_->height - height) * 0.42f)));
  const ImVec2 panel_max(panel_min.x + width, panel_min.y + height);

  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(ImVec2(in_->width, in_->height));
  ImGui::SetNextWindowFocus();
  ImGui::Begin("##close-question", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                   ImGuiWindowFlags_NoSavedSettings);
  ImDrawList* list = ImGui::GetWindowDrawList();
  list->AddRectFilled(ImVec2(0, 0), ImVec2(in_->width, in_->height), IM_COL32(0, 0, 0, 125));
  SoftShadowOutside(list, panel_min, panel_max, px(11), px(34), 215);
  Raised(list, panel_min, panel_max, px(11), Hex(0x323232), Hex(0x252525));
  float y = panel_min.y + pad;
  list->AddText(fonts_.title, fonts_.title->FontSize, ImVec2(panel_min.x + pad, y), color::kText, title);
  y += fonts_.title->FontSize + px(10);
  list->AddText(fonts_.body, fonts_.body->FontSize, ImVec2(panel_min.x + pad, y), color::kTextDim, body, nullptr,
                text_width);

  // Cancel, then Close at the far right, in red as everything that removes something.
  const auto button_width = [&](const char* label) { return std::max(px(92), TextWidth(fonts_.body, label) + px(32)); };
  const auto text_button = [&](const char* label, ImVec2 min, float button_w, bool danger) {
    ImGui::SetCursorScreenPos(min);
    const bool clicked = ImGui::InvisibleButton(label, ImVec2(button_w, button_height));
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    const ImVec2 max(min.x + button_w, min.y + button_height);
    SoftShadow(list, min, max, px(6), px(3), 110);
    if (danger) {
      const ImU32 top = held ? Shade(color::kRecord, 0.62f)
                        : hovered ? Blend(color::kRecord, IM_COL32_WHITE, 0.1f)
                                  : color::kRecord;
      Raised(list, min, max, px(6), top, Shade(top, 0.8f));
    } else {
      ButtonFace(list, min, max, px(6), held ? Face::Held : hovered ? Face::Hover : Face::Rest);
    }
    const float label_width = TextWidth(fonts_.body, label);
    list->AddText(fonts_.body, fonts_.body->FontSize,
                  ImVec2(std::round(min.x + (button_w - label_width) * 0.5f),
                         std::round(min.y + (button_height - fonts_.body->FontSize) * 0.5f) + (held ? Pixel() : 0.0f)),
                  danger ? IM_COL32_WHITE : color::kText, label);
    return clicked;
  };
  const float close_width = button_width("Close");
  const float cancel_width = button_width("Cancel");
  const ImVec2 close_min(panel_max.x - pad - close_width, panel_max.y - pad - button_height);
  const ImVec2 cancel_min(close_min.x - px(10) - cancel_width, close_min.y);
  const bool cancel = text_button("Cancel", cancel_min, cancel_width, false);
  const bool close = text_button("Close", close_min, close_width, true);
  const bool outside = ImGui::IsMouseClicked(0) && !ImGui::IsMouseHoveringRect(panel_min, panel_max, false);
  ImGui::End();

  if (close) {
    close_question_ = false;
    host_->Window(WindowAct::Close);
    Notify("Closing the game.");
  } else if (cancel || outside) {
    close_question_ = false;
  }
}

}  // namespace bf6d::ui
