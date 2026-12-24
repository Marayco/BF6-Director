#pragma once

// The BF6 Director editor interface. It draws with Dear ImGui into whatever host gives it
// a frame: the injected plugin, or the stand-alone UI lab (tools/ui-lab).
//
// One workspace, docked to the window edges:
//
//   top bar     search for any action, undo; in the game also the window's title bar
//   left        the outliner: the cameras of the film, the keys of the one in use, the actors
//   picture     the game's frame as a monitor, never covered by a panel
//   right       properties, one page at a time: Camera, Look, World, Actor
//   timeline    transport, timecode, one track per camera with its keys
//   status      what the next key press does, and the link to the game
//
// The level's animation clips, hundreds of them, are browsed in a window of their own that
// floats over the workspace: the animation browser, opened from the Actor page.
//
// The film is one timeline: there are no shots to choose between. What a page shows is
// what the host can reach in the game (Host::Has): a control is there only when it works.
//
// Every action lives in one registry. The command palette, the keyboard shortcuts, the
// tooltips and the shortcut sheet are all generated from it, so they cannot disagree.

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/anim_names.h"
#include "core/path_preview.h"
#include "core/camera_rig.h"
#include "core/clip_fit.h"
#include "core/drive_plan.h"
#include "core/film.h"
#include "core/key_picks.h"
#include "core/keymap.h"
#include "core/motion.h"
#include "core/ram_preview.h"
#include "core/settings_io.h"
#include "core/ui_layout.h"
#include "core/vehicle_kinds.h"
#include "core/walk_plan.h"
#include "imgui.h"
#include "ui/files.h"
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
  LookSharpness,      // 1 is the game's own; 0 soft to 3 crisp
  LookTone,           // the tone curve, as the game numbers them: 4 its own, 3 filmic, 0 flat
  LookExposureShift,  // EV added to the game's own metering; 0 is none
  LookExposureFixed,  // switch: the exposure below instead of the game's metering
  LookExposure,       // EV
  LookBloom,          // switch
  LookBloomAmount,    // how much the light glows; below 0: the level's own
  LookVignette,       // switch
  LookVignetteAmount, // 1 is the game's own, 0 none, 2 twice as dark
  LookGrain,          // switch
  LookGrainAmount,    // how strong the grain is: 0 none, about 3 the level's own; below 0: the level's own
  LookGrainSize,      // how coarse, 1 about the level's own, 2 twice as coarse; below 0: the level's own
  LookGrainSaturation,// percent: 0 grey grain, as the level has it, to 100 the colour below at full strength
  LookGrainHue,       // degrees: the grain's colour, as a hue (core/grain_tint.h)
  LookGrainMoving,    // switch: a new grain every frame, as on film; off, one pattern holds still
  LookGrainSoft,      // switch: the grain smoothed, as the level has it; off, crisp to the pixel
  LookLens,           // switch: the game's lens bends the picture and fringes its edges with colour
  LookOcclusion,      // switch: ambient occlusion, the shade in corners and under things
  LookReflections,    // switch: screen-space reflections
  LookDof,            // switch: depth of field as set below
  LookDofFocus,       // metres
  LookDofBlur,
  WorldFrozen,        // switch
  WorldSpeed,         // 1 is real time
  WorldInterface,     // switch: the game's own interface: objectives, compass, markers, name tags
  WorldCanvas,        // switch: a blank canvas: the interface, the ground, the particles and the
                      // other soldiers go
  WorldGround,        // switch: the terrain
  WorldParticles,     // switch: smoke, dust, sparks and other particle effects
  WorldSky,           // switch: the sky; without it the background is black
  WorldSun,           // switch: the sun's light; without it the whole level is in shade
  WorldNight,         // switch: night: the sun off and the exposure shift 1.5 EV lower (core/night.h)
  WorldSoldiers,      // switch: the level's soldiers that are not the film's actors are drawn
  WorldOwnSoldier,    // switch: the person's own soldier is drawn; the director starts with it hidden, Reset hides it
  Count,
};

// A look made of several knobs at once. Game puts the game's own back.
enum class LookPreset { Game, Natural, Film };

// One of the values a knob that is a choice can take, as a button.
struct Choice {
  float value;
  const char* label;
  const char* tip;
};

// One option in a popup dropdown field (Aim at, Auto-focus).
struct DropdownOption {
  int value = 0;
  std::string label;
  std::string detail;
};

// What the top bar does to the host's window when it is the window's title bar.
enum class WindowAct {
  Grab,       // the bar was pressed where there is no control
  Drag,       // and is held: every frame until it is let go (a side being resized too)
  Release,
  Minimise,
  Close,      // the game closes: asked only after the editor has asked the person
  FullScreen, // the picture fills the screen up to the taskbar, or goes back to its size before
};

// The host's window as the editor shows it.
struct WindowNow {
  bool full_screen = false;   // the picture fills the screen (up to the taskbar)
  bool active = true;         // the host's window is in front: its outline is lighter, as Windows draws it
  bool resizing = false;      // a side or a corner is being dragged
  int resize_width = 0;       // while it is: the size the picture is being given
  int resize_height = 0;
};

// An actor of the film as the host has it: the soldier of the level the director gave it.
struct ActorInfo {
  int item = 0;               // the film's actor item
  uint64_t id = 0;            // its soldier: the same for as long as the soldier is in the level
  std::string name;           // the soldier's, such as "Soldier 7"
  bool visible = true;        // drawn in the picture
  bool made = false;          // made for the film (Host::MakeSoldier), not one of the level's
  float position[3] = {};     // metres, at the feet
  float heading = 0;          // radians
  float distance = -1;        // metres from the camera; below 0 when there is no camera to measure from
};

// A light of the level (Host::LevelLights): what the Lights' + can take into the film.
struct LightInfo {
  uint64_t id = 0;            // the same for as long as the level is loaded
  LightKind kind = LightKind::Lamp;
  float position[3] = {};     // metres
  bool on = false;            // as the game has it now
  float distance = -1;        // metres from the camera; below 0 with none
  int item = 0;               // the film's light that is it; 0 for none
};

// A light of the film as the host holds it (Host::FilmLight).
struct FilmLightNow {
  bool looked = false;        // the host has looked for it; until then (a few ms after an add) nothing is known
  bool found = false;         // the level has it here
  bool on = false;            // as the game has it now
  bool held = false;          // the film holds it now; else it is as the level has it
  bool own = true;            // on when the film first held it: what it goes back to
  int fights = 0;             // times the level switched it back and the film switched it again
  bool shared = false;        // another light of the film is the same light, and holds it
  float distance = -1;        // metres from the camera; below 0 with none
};

// A vehicle of the film as the host holds it (Host::FilmVehicle).
struct FilmVehicleNow {
  bool looked = false;        // the host has it in hand; until then (a few ms after an add) nothing is known
  bool made = false;          // it stands in the level now
  bool placed = false;        // where and as the film has it
  bool failed = false;        // the last try to make it failed: `note` says why
  std::string note;
  float position[3] = {};     // where it stands now, metres
  float distance = -1;        // metres from the camera; below 0 with none
  uint32_t crew = 0;          // soldiers of the level's taken out of it
  int waiting = 0;            // the film's vehicle it would stand inside: it is not put there (`note`)
  bool stuck = false;         // the game threw it off its place again and again: taken away until moved (`note`)
  bool moving = false;        // it goes along one of its drives now (core/vehicle_keeper.h HoldWay::Moving)
  bool wrecked = false;       // an Explode cue blew it up: a wreck now (core/vehicle_cue.h)
  float rpm = 0;              // its rotors' speed now (for helicopters and drones)
  float lag_ms = 0;           // how far behind its track it was when last read back, in milliseconds
};

// An animation clip of the level, as the animation browser lists it.
struct AnimInfo {
  uint64_t id = 0;            // the same for as long as the level is loaded
  std::string name;           // its path, such as "Animations/Soldier/Idle/Stand_01"
  float frames = 0;           // 0 when not known
  float fps = 0;              // 0 when not known
  int sixtieths = 0;          // how long it plays, in 60ths of a second, as the game counts it; 0 when not known
  bool loaded = true;         // its animation is in memory: it can be played
  uint64_t rig = 0;           // what it is made for (core/clip_fit.h ClipBody): 0 when not known
  uint64_t dofs = 0;
};
// A clip dragged out of the animation browser (an ImGui payload): its index in the clips the browser
// was given (AnimListing::shown).
inline constexpr const char* kClipPayload = "BF6D_CLIP";

// How the stage stands (Host::StageState).
struct StageNow {
  bool can = false;        // the host has a stage at all (the supported build)
  bool scanning = false;   // reading the level's soldiers and cues
  bool ready = false;      // they have been read
  bool busy = false;       // a request is being carried out
  uint64_t serial = 0;     // counts finished requests, so the editor sees a new note
  bool failed = false;     // the last request failed; note says why
  std::string note;        // the last request's outcome, as a sentence
};

// A soldier of the level, as the Actor page's "Played by" list shows him.
struct SoldierChoice {
  uint64_t id = 0;
  std::string name;           // "Soldier 7"
  float distance = -1;        // metres from the camera; below 0 with none
  int actor = 0;              // the film's actor that has him now; 0 for none
};

// A kind of soldier the host can make (Host::SoldierKinds): what the + of the actors lists.
struct SoldierKind {
  uint64_t id = 0;
  std::string name;           // "Enemy Assault"
  std::string kit;            // the path of his kit: what a film keeps of him (core/film.h Item::kit)
  bool ready = false;         // one can be made now
  int in_film = 0;            // actors of the film played by a soldier of this kind
  int portrait = -1;         // his portrait's cell in FrameInput::portraits (core/portrait.h); -1 before he was seen
};

// A cue of the level (Host::StageCues): a ready-made performance.
struct StageCue {
  std::string name;
  float seconds = 0;          // how long it plays once through; 0 when not known
  bool loops = true;          // it starts over until it is stopped
};

// The booth of the catalog (Host::BoothState): where a kind of soldier is shown before it is chosen.
struct BoothNow {
  bool can = false;           // the host has a booth: it can show a soldier before he is placed
  bool open = false;
  bool busy = false;          // the soldier asked for is on his way
  uint64_t kind = 0;          // the kind standing in it (or on its way)
  bool standing = false;      // he stands there now
  float feet[3] = {};         // where
  bool failed = false;        // he could not be brought; note says why
  std::string note;
};

// Status of the silent passive BC1 scrub cache (Host::RamPreviewState).
struct RamPreviewNow {
  bool can = false;        // host supports passive scrub caching
  bool enabled = true;     // scrub cache display enabled
  bool showing = false;    // current monitor frame is being served from the passive scrub cache
  int shown_frame = -1;    // film frame of the displayed cached image
  RamPreviewSnapshot snap;
};

// How the last video went (Host::VideoState).
struct VideoNow {
  bool can = false;           // the host can make one at all
  bool busy = false;
  int frame = 0;              // while busy: frames written, of `frames`
  int frames = 0;
  uint64_t serial = 0;        // counts finished videos, so the editor sees a new outcome
  bool failed = false;
  std::string note;           // the outcome, as a sentence
  int fps = 0;                // the video's rate
  bool png = false;           // a folder of frames, not an MP4
  bool hardware = false;      // the graphics card encodes it
  double seconds_left = 0;    // about, from the frames so far
  // How a frame's time went, in milliseconds on average: waiting for the game to draw it, reading
  // it, making it smaller, writing it.
  double ms_wait = 0, ms_read = 0, ms_resize = 0, ms_write = 0;
  bool level_blasted = false;       // true once a vehicle exploded in this level session
  uint64_t blast_count = 0;
};

// How the last new soldier went (Host::NewSoldierState).
struct NewSoldierNow {
  bool can = false;           // the host can make soldiers at all
  bool busy = false;          // one is being made
  uint64_t serial = 0;        // counts finished requests, so the editor sees a new outcome
  bool failed = false;
  std::string note;           // why it failed, as a sentence
  uint64_t soldier = 0;       // the soldier, for GiveSoldier
  std::string name;           // its name
};

// The mission's script (Host::MissionState).
struct MissionNow {
  bool can = false;    // there is a mission to hold here
  bool wish = false;   // the person wants it held
  bool held = false;   // it is held now (not while the level still loads)
};

// The level's own soldiers taken away (Host::ClearState): enemies, friends and bystanders, for
// good; a level loaded again brings them back. The film's actors stay.
struct ClearNow {
  bool can = false;           // the host can take them away
  bool busy = false;          // it is doing so
  uint64_t serial = 0;        // counts finished requests, so the editor sees a new outcome
  int taken = 0;              // soldiers the last request took away
  int left = 0;               // soldiers of the level that stayed
  std::string note;           // why those stayed, as a sentence
  int calm_clears = 0;        // requests the calm stage made since it was switched on (1: its first)
};

// How the last still went (Host::StillState).
struct StillNow {
  bool can = false;           // the host can take one at all
  bool supersample = false;   // and draw it larger (core/still_settings.h)
  bool busy = false;
  uint64_t serial = 0;        // counts finished stills, so the editor sees a new outcome
  bool failed = false;
  std::string note;           // the outcome, as a sentence
  std::string path;           // the file the last one went to, when it was saved
};
struct AnimListing {
  bool can_read = false;      // the host can find the level's clips at all
  bool reading = false;       // it is finding them now
  float progress = 0;         // 0..1 while reading
  bool read = false;          // it has found them (perhaps none)
  size_t total = 0;           // clips found
  size_t matching = 0;        // of those, how many match the filter
  uint64_t generation = 0;    // goes up each time a reading's clips are kept
  std::vector<AnimInfo> shown;   // the first of the matching ones, in name order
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
  // Record mode: the person plays in first person while the camera is recorded, and the take
  // comes back as a camera of the film. Only a request: the host does it away from the drawing.
  virtual bool CanRecord() const { return false; }
  virtual void Record() {}
  // Record mode for an actor (an item of the film): the person plays in first person and the way
  // their soldier goes becomes a take on that actor's track, from the playhead (core/walk.h
  // Walk::take).
  virtual void RecordTake(int item) { (void)item; }
  // The editor fills a window the host can move, minimise and close: the top bar is then
  // that window's title bar, with its buttons at the far right. A host without one has no
  // such buttons. Only requests: the host must not wait on the window from here.
  virtual bool HasWindow() const { return false; }
  virtual void Window(WindowAct act) {}
  // A side or a corner of the window was pressed (core/window_frame.h, window_edge bits): the
  // window's sides follow the pointer, Drag and Release as for Grab. The game's picture takes
  // the window's size, so this is how its resolution is chosen.
  virtual void ResizeWindow(int edges) {}
  virtual WindowNow WindowState() const { return {}; }
  // The film's actors whose soldiers are in the level, as the host has them now (ActorInfo::item
  // says which actor). An actor of the film that is not among them has no soldier here. The host
  // draws each actor's soldier unless the actor is hidden, and the level's other soldiers as the
  // World page says.
  virtual std::vector<ActorInfo> Actors() const { return {}; }
  // Where the actor `item` stands now when a cue takes him away from his mark (its root motion,
  // core/root_motion.h), and the way he faces there (radians): his ring is drawn there. False when he
  // stands on his mark.
  virtual bool StandsAt(int item, float out[3], float* heading) const { return false; }
  // What the film's plan of an actor is read with (core/camera_rig.h PlanSource), for a camera that
  // watches, rides or sees through the eyes of one: how far his clips' cues carry him, and what the
  // film does not say (where an actor without a mark is, the way one without a facing of his own
  // faces). A host without the game's cues carries him by none: his mark and his walks. The editor
  // sets the rate.
  virtual PlanSource CameraRigSource() const { return {}; }
  // The soldier of the level nearest the middle of the picture that the actor `item` may take (0:
  // an actor not added yet): not the person's own, nor another actor's. 0 when there is none,
  // with the reason as a sentence in `error`; `name` is the soldier's.
  virtual uint64_t SoldierInView(int item, std::string* name, std::string* error) const {
    *error = "There are no soldiers here";
    return 0;
  }
  // Gives the actor `item` that soldier, in place of the one it had.
  virtual void GiveSoldier(int item, uint64_t soldier) {}
  // The actor `item` was recast as another kind (Item::kit): he lets go of the soldier he has, and
  // the host gives him one of his kind, a spare or one made on his mark (core/cast.h PlanCast), as
  // it does for an actor of a film just opened. The one let go goes as a spare does.
  virtual void LetGoOfSoldier(int item) {}
  // What the line from `from` to `to` meets first of the level's ground and buildings (not its
  // soldiers): how the editor knows where the floor is. False when it meets nothing or the host
  // cannot tell; the editor then guesses from where the soldiers stand.
  virtual bool Ground(const float from[3], const float to[3], float hit[3]) const { return false; }
  // A soldier of the film's own: a new one, made by the game with its feet at place, turned to
  // heading (radians), rather than one of the level's taken over. kind is one of SoldierKinds,
  // or 0 for the level's ordinary soldier; grounded says place is on the ground the host told
  // of (else he is dropped onto it from a little above). Only a request (it takes a second or two,
  // away from the drawing): NewSoldierState says how it went, and the actor is added when the
  // soldier is there. False, with the reason as a sentence, when it could not be asked for.
  virtual NewSoldierNow NewSoldierState() const { return {}; }
  virtual std::vector<SoldierKind> SoldierKinds() const { return {}; }
  virtual bool MakeSoldier(uint64_t kind, const float place[3], float heading, bool grounded, std::string* error) {
    *error = "No soldiers can be made here";
    return false;
  }
  // The level's own soldiers are taken away, all of them, the film's actors' soldiers left where
  // they are. Only a request, as MakeSoldier is: ClearState says how it went. False, with the
  // reason as a sentence, when it could not be asked for.
  virtual ClearNow ClearState() const { return {}; }
  virtual bool ClearLevel(std::string* error) {
    *error = "The level's soldiers cannot be taken away here";
    return false;
  }
  // Clean-slate reset: removes wrecks, clears smoke/fire emitters, and returns stage to frame 0.
  virtual std::string ResetStage() { return {}; }
  // Calm stage: switched on, the level's soldiers are taken away at once (a ClearLevel request,
  // told of by ClearState) and again whenever the mission brings new ones, until it is switched
  // off; the game's interface is hidden. Off brings nobody back. False, with the reason as a
  // sentence, when it could not be switched on.
  virtual bool CalmOn() const { return false; }
  // The mission's script (core/mission_hold.h): held, no cinematic, objective, wave or trigger of
  // the mission goes on. The wish is the person's setting (Settings::hold_mission).
  virtual MissionNow MissionState() const { return {}; }
  virtual bool SetCalm(bool on, std::string* error) {
    *error = "The stage cannot be kept calm here";
    return false;
  }
  // The film changed whom it draws (an actor shown, hidden or taken away): the host draws them
  // so now rather than on its next look.
  virtual void Recast() {}
  // Moves the camera, keeping the way it faces, until the soldier stands in the middle of the
  // picture a few metres away. False when the soldier is gone or there is no camera to move.
  virtual bool FrameActor(uint64_t id) { return false; }
  // The same for a point: the camera, facing the way it does, backs away from it to `metres`.
  virtual bool FramePoint(const float point[3], float metres) { return false; }
  // The level's lights (plugin/lights.h): lamps and lights by themselves, which a light of the film
  // switches on and off at its keys. The host holds each light of the film as the film says at the
  // playhead while the camera flies, and gives it back to the level's state when the film lets go
  // of it. CanLight: it has lights at all.
  virtual bool CanLight() const { return false; }
  // Nearest the camera first, at most `most` of them within `metres`.
  virtual std::vector<LightInfo> LevelLights(float metres, size_t most) const { return {}; }
  virtual FilmLightNow FilmLight(int item) const { return {}; }
  // The film's vehicles (plugin/vehicles.h): a vehicle item (ItemKind::Vehicle) whose kit is a
  // kind's path is made by the game and held at its position, turned to its heading, for as long as
  // the film has it and it is not hidden. CanVehicle: the host makes them at all. VehicleKinds:
  // what it can make.
  virtual bool CanVehicle() const { return false; }
  virtual std::vector<VehicleKind> VehicleKinds() const { return {}; }
  virtual FilmVehicleNow FilmVehicle(int item) const { return {}; }
  // A new one of the same in the vehicle's place (a wreck replaced): the film does not change.
  virtual void RemakeVehicle(int item) {}
  // The film's drives baked into tracks (core/drive_plan.h): where each vehicle with drives is at each
  // frame, what held it up and which actors it passes through. The game's host bakes them with the
  // level's ground under each path and the person's soldier in the way; this one bakes them on flat
  // ground with nobody in the way, which is all the lab and the tests need. A bake that nothing changed
  // is not done again (DriveBakery), so asking every frame costs little.
  virtual std::shared_ptr<const DriveTracks> DriveTracksNow(const Document& doc) const {
    static DriveBakery bakery;
    static const DriveWorld world;
    return bakery.Get(doc, world);
  }
  // The stage (plugin/stage.h): an actor's soldier moved and cued through the game's own code.
  // All of it are requests: the host does them away from the drawing, and StageNow says how the
  // last one went. The cues are the level's ready-made performances (MotionMachine states).
  virtual StageNow StageState() const { return {}; }
  virtual std::vector<StageCue> StageCues() const { return {}; }
  virtual void StageRefresh() {}
  virtual void StageCue(uint64_t id, size_t cue) {}
  // Ends what the soldier performs, a cue that loops included: he stands as he did.
  virtual void StageStop(uint64_t id) {}
  // Whether he performs a cue given here that was not stopped since.
  virtual bool Performing(uint64_t id) const { return false; }
  // The soldiers of the level an actor may be played by: all but the person's own, nearest the
  // camera first, each with the actor that has him now (SoldierChoice::actor).
  virtual std::vector<SoldierChoice> Castable() const { return {}; }
  // The weapons an actor can be given: the paths of those the game has loaded (core/weapon_names.h).
  // The film keeps an actor's by its path (Item::weapon), and the host hands it to his soldier.
  virtual std::vector<std::string> Weapons() const { return {}; }
  // The film's marks changed (an actor placed or moved, Item::marked): the host keeps the soldiers
  // on them from now on, rather than from its next look. The film says where; the host holds them.
  virtual void MarksChanged() {}
  // A still: the game's next frame, without the editor, written as a PNG to `path` as `settings`
  // say (core/still_settings.h: 8 or 16 bits a channel, drawn larger, made smaller). Only a
  // request: StillNow says how it went.
  virtual StillNow StillState() const { return {}; }
  virtual void ExportStill(const std::string& path, const StillSettings& settings) {}
  // A video of the film: the stretch, rate, size and file `settings` say (core/export_settings.h),
  // frame by frame, without the editor, written to `path` (an MP4, or a folder of PNG frames). Only
  // a request: it takes far longer than the film is, VideoNow says how far it is, and CancelVideo
  // ends it (what was written so far stays a film that plays).
  virtual VideoNow VideoState() const { return {}; }
  virtual void ExportVideo(const std::string& path, const ExportSettings& settings) {}
  virtual void CancelVideo() {}
  // Silent passive BC1 scrub cache: captures clean rendered frames while playing for instant scrubbing.
  virtual RamPreviewNow RamPreviewState() const { return {}; }
  virtual void ClearRamPreview() {}
  virtual void SetRamPreviewEnabled(bool enabled) {}
  // The catalog's booth: OpenBooth brings the camera to a spot in front of where it is; ShowInBooth
  // stands a soldier of that kind there, facing the camera (a request: BoothNow says when he
  // stands); CloseBooth puts the camera back where it was. A soldier shown is given again when one
  // of his kind is made.
  virtual BoothNow BoothState() const { return {}; }
  virtual bool OpenBooth(std::string* error) {
    *error = "There is no booth here";
    return false;
  }
  virtual void ShowInBooth(uint64_t kind) {}
  virtual void CloseBooth() {}
  // The level's animation clips whose names match `filter`, at most `most` of them.
  virtual AnimListing Animations(const std::string& filter, size_t most) const { return {}; }
  // Finds the level's clips again (it takes a few seconds, away from the drawing).
  virtual void ReadAnimations() {}
  // What a clip must have to fit the soldier `id` (core/clip_fit.h): the rigs and DOF lists of the
  // clips his own cues play. Empty when the host cannot tell (every clip is then offered).
  virtual ActorRig RigOf(uint64_t id) const { return {}; }
  // Whether a clip takes the soldier who plays it somewhere (its root motion): 1 it does, 0 it plays
  // in place, -1 not known yet (asked again later), -2 it cannot be told (not loaded, not readable).
  virtual int ClipTravels(const std::string& path) const { return -1; }
  // The soldier plays the clip from its start, as the Actor page's Perform plays a cue: it goes on
  // from where the film has him, and he goes back to his mark when it is over.
  virtual void StagePlayClip(uint64_t id, const std::string& path) {}
  // The person's settings (Settings: the keys, the editor's size). The host keeps them for the
  // next time and acts on the keys that are its own (the director's and the flight's). A host
  // that keeps none gives the defaults, and the editor keeps its changes until it closes.
  virtual Settings GetSettings() const { return Settings(); }
  virtual uint64_t SettingsRevision() const { return 0; }   // changes whenever GetSettings would
  // False, with a reason, when they could not be kept for the next time; they are used anyway.
  virtual bool SetSettings(const Settings& settings, std::string* error) { return true; }
  // While Settings waits for a new key, polled every frame: the key pressed since the last
  // call, with the modifiers held then (core/chord_reader.h). False while there is none.
  virtual bool PressedChord(Chord* chord) { return false; }
};

struct FrameInput {
  bool effects_pending = false;
  bool steering = false;
  bool near_explosion = false;
  bool clearing_effects = false;
  bool* retain_picture = nullptr;
  PathPreview* path_frames = nullptr;
  ImTextureID path_sheet = nullptr;
  float width = 0;
  float height = 0;
  float scale = 1.0f;
  float dt = 0;                        // seconds since the previous frame
  ImTextureID picture = nullptr;       // the game's frame, or a stand-in
  float picture_aspect = 16.0f / 9.0f; // the frame's width over its height: the monitor's shape
  // The part of `picture` that is the frame, in texture coordinates: all of it from the game;
  // the lab crops its stand-in to the shape of its window.
  ImVec2 picture_uv0 = ImVec2(0, 0);
  ImVec2 picture_uv1 = ImVec2(1, 1);
  // The sheet of the soldiers' portraits (core/portrait.h), for the catalog's cards; null with none.
  ImTextureID portraits = nullptr;
  // The sheet of the vehicles' studio previews (core/portrait.h), for the vehicle picker; null with none.
  ImTextureID vehicle_previews = nullptr;
  // Non-null when the current monitor frame should be drawn from the cached RAM Preview GPU texture.
  ImTextureID ram_preview = nullptr;
  bool connected = false;             // true when the picture comes from the game
  std::string link;                    // one line for the status bar
  bool own_clock = true;               // the editor moves a playing film on; false: the host does
};

// How a clip is performed, in a few words for the timeline: "0.5x, reversed", "frozen at 0.50 s";
// empty for one the game plays as it is (clip_timing.cpp).
std::string ClipTimingText(const Clip& clip);

// Where the rows of the picked clip's timing stood on the Actor page (DirectorUi::clip_timing).
struct ClipTimingBoxes {
  Rect speed;
  Rect reverse;
  Rect in;
  Rect hold;
  Rect fit;
  Rect keep_pose;   // Keep pose: the moment at the playhead, kept on the browser's shelf
};

class DirectorUi {
 public:
  // In the order of the page tabs. Actor and Vehicle sit together at the right.
  enum class Page { Camera, Look, World, Light, Actor, Vehicle };

  DirectorUi(Document* document, Host* host);

  void SetFonts(const Fonts& fonts) { fonts_ = fonts; }
  void Frame(const FrameInput& input);

  PanelState& panels() { return panels_; }
  void ShowPage(Page page) { page_ = page; }
  Page page() const { return page_; }
  // The keys picked in the outliner or on the timeline: one camera's, by frame.
  const KeyPicks& key_picks() const { return key_picks_; }
  void OpenPalette(const std::string& query = {});
  void ShowShortcuts(bool show) { shortcuts_open_ = show; }
  void Notify(const std::string& text, int level = 0);   // 0 note, 1 done, 2 problem
  // A note that replaces the last one while that is on the same topic (the fly speed, pressed again).
  void NotifyOf(const std::string& topic, const std::string& text, int level = 0);
  bool RunAction(const std::string& id);
  // "add-actor-here:<n>" is one too: a new actor of the n-th kind in the middle of the picture. And
  // "remove-actor:<item>": that actor of the film goes, as Remove this actor (for a command).
  bool HasAction(const std::string& id) const {
    return FindAction(id) != nullptr || id.rfind("add-actor-here:", 0) == 0 || id.rfind("remove-actor:", 0) == 0 ||
           id.rfind("open-film-file:", 0) == 0;
  }
  // The animation browser: a window of its own over the workspace.
  bool browser_open() const { return browser_open_; }
  // Opens it at a folder ("" for every clip) with a clip chosen (0 for none), as a person
  // would have left it: for the lab's pictures.
  void OpenBrowser(const std::string& folder = {}, uint64_t clip = 0);
  // The settings of an effect (depth of field, bloom...): a window of its own, opened from the
  // button on the effect's row. The page keeps only the effect's switch.
  bool HasSettings(Knob knob) const;
  void OpenSettings(Knob knob);
  // The windows of their own that are open, the one in front last; Knob::Count is the
  // animation browser.
  const std::vector<Knob>& popouts() const { return popouts_; }
  // File > Export video's and File > Export still's windows.
  bool export_open() const { return export_open_; }
  bool still_open() const { return still_open_; }
  // How far, in pixels, what each window of its own drew the last time it was drawn reached past
  // its content's left, right or bottom edge (0: nothing did), by the window's id without "##"
  // (regression, 2026-12-08: the export window's rows under the first fell off its left edge).
  struct Spill {
    float left = 0, right = 0, bottom = 0;
  };
  const std::map<std::string, Spill>& popout_spills() const { return spills_; }
  // Where the picture was drawn in the last frame.
  const Rect& monitor() const { return monitor_; }
  // True while a text field has the keyboard.
  bool typing() const { return typing_; }
  bool scrubbing() const { return scrubbing_; }
  bool clean() const { return panels_.clean; }
  // The catalog ("Select your actor"), which + opens, and the card chosen in it.
  bool catalog_open() const { return catalog_open_; }
  int catalog_index() const { return catalog_index_; }
  // Where the catalog stood in the last frame: the whole of it, the room its cards show in, and
  // the card of the one chosen as it is laid out (in that room when it is in view). Empty while
  // the catalog is closed.
  const Rect& catalog_rect() const { return catalog_rect_; }
  const Rect& catalog_cards() const { return catalog_cards_; }
  const Rect& catalog_chosen() const { return catalog_chosen_; }
  // The World page's button that takes the level's soldiers away, where it was drawn in the last
  // frame; empty when it was not.
  const Rect& clear_button() const { return clear_rect_; }
  const Rect& mission_button() const { return mission_rect_; }
  // The rows of the picked clip's timing on the Actor page (DrawClipTiming), where they were drawn in
  // the last frame; empty when they were not.
  const ClipTimingBoxes& clip_timing() const { return clip_boxes_; }
  // Picks clip `index` of the actor `item_id`, as a click on it on the timeline does.
  void PickClip(int item_id, int index);
  // The Actor page's Record a take button, where it was drawn in the last frame; empty when it was not.
  const Rect& record_take_button() const { return record_take_at_; }
  const Rect& perform_title() const { return perform_at_; }
  // The Camera page's Actor section, last frame: the well of its Mode choices, the box of its actor and
  // the list that box opens (empty while shut).
  const Rect& rig_mode_well() const { return rig_mode_at_; }
  const Rect& rig_actor_box() const { return rig_actor_at_; }
  const Rect& rig_actor_list() const { return rig_list_at_; }
  const Rect& cue_list() const { return cues_at_; }   // empty while Perform is folded
  // What the editor said last in its notices; empty when it has said nothing that still shows.
  std::string last_notice() const { return toasts_.empty() ? std::string() : toasts_.back().text; }
  // The editor's regions as they were last laid out.
  const Layout& layout() const { return layout_; }
  // True from a kind's selection until the new actor is put down or given up.
  bool placing() const { return placing_; }
  // True from the Lights' + until a light is taken or the picking given up.
  bool picking_light() const { return picking_light_; }
  // The vehicle picker (vehicles_ui.cpp), and a vehicle carried by the pointer until a click.
  bool vehicle_picker_open() const { return vehicle_picker_open_; }
  int placing_vehicle() const { return placing_vehicle_; }
  const Rect& vehicle_picker() const { return vehicle_picker_rect_; }
  // For the lab and commands: the picker shows `tab` (a VehicleGroup), its `model` and `version`.
  void ChooseVehicle(int tab, int model, int version);
  // The model chosen in the picker (of its tab's), and its list of models as it stood in the last
  // frame and how far that list was scrolled; empty while the picker is closed.
  int vehicle_model() const { return vehicle_model_; }
  const Rect& vehicle_models() const { return vehicle_models_rect_; }
  float vehicle_models_scroll() const { return vehicle_models_scroll_; }
  // The vehicle the Vehicle page shows, and whether R turns it with the mouse.
  int shown_vehicle() const { return ShownVehicle(); }
  bool vehicle_following() const { return vehicle_following_; }
  // Where on the ground the last press on a vehicle in the picture took it, a turn's too (three floats).
  const float* vehicle_grab() const { return vehicle_drag_origin_; }
  // drive_tool.cpp: the vehicle the drive tool draws a drive for (0: the tool is off), and the drive
  // picked on the timeline or in the picture, with its vehicle (false and nothing written: none).
  int DriveToolItem() const;
  bool PickedDrive(int* item, int* index) const;
  // A vehicle's row in the outliner as it was laid out in the last frame; empty when it was not.
  Rect vehicle_row(int item_id) const;
  // The Settings window, a window of its own: the keys, each one changeable, and the editor.
  enum class SettingsPage { Keys, Editor };
  void OpenSettingsWindow(SettingsPage page);
  bool settings_window_open() const { return settings_window_open_; }
  // The binding Settings is waiting for a new key for; empty while none.
  const std::string& capturing_key() const { return capturing_key_; }
  // Starts waiting for a new key for a binding's slot, as a click on it does: for the lab.
  void CaptureKey(const std::string& id, int slot);
  // actor_menu.cpp, for the lab and for commands: an actor's own menu, as a right click on him opens
  // it; the actor it is open for (0: none) and where it stood in the last frame.
  void OpenActorMenu(int item_id, ImVec2 at);
  int actor_menu_item() const { return actor_menu_shown_; }
  const Rect& actor_menu_rect() const { return actor_menu_rect_; }
  // The performances copied (Ctrl+C) and not yet put anywhere else, and whose they were.
  size_t copied_performances() const { return copied_clips_.size(); }
  // The picked run of performances on the timeline: the actor, and its first and last block (the
  // same block for one; -1 for none).
  int picked_clip_item() const { return clip_item_; }
  int picked_clip_first() const;
  int picked_clip_last() const;
  // The small windows of an actor's menu: his performances moved in time, and a pose kept.
  void OpenActorTime(int item_id);
  bool actor_time_open() const { return time_open_; }
  void OpenKeepPose();
  bool keep_pose_open() const { return keep_pose_open_; }
  // Where the animation browser's shelf rows stood in the last frame (Favourites, Recent, Poses at
  // the top of its folders), and its first pose row; empty when not drawn.
  const Rect& shelf_rows() const { return shelf_rows_at_; }
  const Rect& first_pose_row() const { return first_pose_at_; }
  // Shows the browser's Favourites (0), Recent (1) or Poses (2), as a click on its row does.
  void ShowShelf(int which);
  // Where some controls stood in the last frame, by a name of their own: the actor's menu rows
  // ("menu:duplicate"), its Recast as and Put a pose rows ("recast:0", "pose:0"), Played by and its
  // kinds ("played-by", "played-by-kind:0"), the Weapon row, its list's rows and a kind's weapons ("weapon",
  // "weapon:kit", "weapon:none", "weapon-group:3", "weapon-item:3:0"), Move in time's field and steps ("time:field",
  // "time:+1s"), Keep a pose's button ("keep-pose"), the star of the clip row under the pointer
  // ("star"), an actor's row of the outliner and the head of his track ("outliner:4", "track:4", by
  // his item's id). For the lab's checks, which click them.
  const std::map<std::string, Rect>& boxes() const { return boxes_; }

 private:
  struct Action {
    std::string id;
    std::string title;
    std::string group;
    // Its keys, from the person's keymap (Settings > Keys) when it has a binding of the same
    // id; key 0 is none.
    Chord chords[2];
    bool repeat = false;
    std::function<void()> run;
  };
  struct Toast {
    std::string text;
    int level = 0;
    float age = 0;
    std::string topic;   // a newer note on the same topic replaces it (NotifyOf)
  };
  struct GroupButton {
    const char* action;
    Icon icon;
    bool on = false;                   // latched: the face stays lit
    bool enabled = true;
    bool toggle = false;               // shows or hides something: dimmed while off
    const char* label = nullptr;       // drawn in place of the icon when given
  };
  // The playback speeds offered on the timeline (Document::SetSpeed), as MGSV Director's render
  // speeds and Valorant Director's playback buttons are.
  struct SpeedChoice {
    const char* action;
    const char* title;
    const char* label;
    float speed;
  };
  static constexpr SpeedChoice kSpeeds[] = {
      {"speed-0.1", "Play at a tenth of the speed", "0.1\xC3\x97", 0.1f},
      {"speed-0.25", "Play at a quarter of the speed", "0.25\xC3\x97", 0.25f},
      {"speed-0.5", "Play at half the speed", "0.5\xC3\x97", 0.5f},
      {"speed-1", "Play at the film's own speed", "1\xC3\x97", 1.0f},
      {"speed-2", "Play at twice the speed", "2\xC3\x97", 2.0f},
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
  // The film's actors. + opens the catalog of the kinds of soldier the host can make. The one
  // selected is made at once and is carried by the pointer over the picture, the actor himself and
  // no stand-in for him: from the moment his soldier is there he is an actor of the film whose mark
  // is where the pointer is on the ground, in one undo step that a click ends and Esc gives up (the
  // film is then as it was before him; his soldier waits out of the picture and is given again).
  // Until he is there his outline shows where the pointer is, and a click then is where he comes
  // to. With a host that makes none, and from "take-actor", the level's soldier in the middle of
  // the picture is taken. An actor can take another soldier the same way, and goes with an undo
  // step.
  void AddActor();
  void AddActorHere(size_t kind_index);   // without the pointer: in the middle of the picture
  void BeginPlacing(uint64_t kind, const std::string& kind_name, const std::string& kit);
  // Asks the host for a soldier of the kind being placed, standing at `place` and facing the
  // camera. False, with a note, when it could not be asked for.
  bool RequestSoldier(const float place[3], bool grounded, const CameraView& view);
  // Where a new actor goes without the pointer's word: the ground a little under the middle of the
  // picture, else four metres ahead of the camera.
  void DefaultPlace(const CameraView& view, float place[3], bool* grounded) const;
  // Ends the placing. With `keep` the actor carried stays where he stands; without, the film is as
  // it was before him. One who is not there yet is not added when he comes.
  void EndPlacing(bool keep);
  void TakeActorFromLevel();
  // place and degrees: where the actor was asked to stand and face, when it was made for it; kit:
  // the kind it was made of. A carried one is left in the step that adds it, for the pointer to
  // place (EndPlacing ends the step). Returns the actor's item.
  int AddActorWith(uint64_t soldier, const std::string& soldier_name, const float* place = nullptr,
                   const float* degrees = nullptr, const std::string& kit = {}, bool carried = false);
  void FollowNewSoldier();
  bool makes_soldiers_ = false;        // the host can make soldiers (NewSoldierNow::can), as of this frame
  bool making_soldier_ = false;        // a soldier was asked for and is on its way
  uint64_t made_serial_ = 0;           // the host's serial when it was asked
  std::vector<SoldierKind> kinds_;     // as last read for the catalog
  double kinds_read_at_ = -1;
  bool placing_ = false;               // a kind was selected: its actor is carried by the pointer until a click
  uint64_t placing_kind_ = 0;
  std::string placing_name_;
  std::string placing_kit_;            // the kind's kit, which the actor keeps (Item::kit)
  int carrying_ = 0;                   // the actor carried, once its soldier is there; 0 before
  bool given_up_ = false;              // the placing was given up before the soldier came: no actor is made of him
  float new_place_[3] = {};            // where the soldier on its way was asked to stand
  float new_degrees_ = 0;              // and face
  bool new_grounded_ = false;          // that place is on ground the host told of
  bool ask_when_free_ = false;         // the kind was selected while the host was busy: asked for once it is free
  bool place_chosen_ = false;          // a click chose his place before he was there
  // The floor under point: the first thing met going down from core/cast kFloorReach over it
  // (so the floor he stands on, not the one above). False when the host cannot tell.
  bool FloorUnder(const float point[3], float* height) const;
  // Where the pointer at (u, v) of the picture is on the ground: what the line of sight meets, and
  // the floor at the foot of it when that is a wall. With a host that cannot tell (grounded
  // false), the level plane guess metres up.
  bool PlaceAt(const CameraView& view, float aspect, float u, float v, float guess, float out[3], bool* grounded) const;
  // The height the editor guesses the ground at without the host's word: the nearest actor's feet.
  float GuessedGround(const CameraView& view) const;
  // The figure of a new actor at `feet`, with its shadow on the ground.
  void DrawGhost(ImDrawList* list, const CameraView& view, float aspect, const float feet[3], bool waiting);
  void TakeSoldier(int item_id);
  void RemoveActor(int item_id);
  // What the host has of the actor `item_id` now: null when it has no soldier here.
  const ActorInfo* ActorInfoOf(int item_id) const;
  // The actors in the picture, as in a studio. A click on one picks it, Ctrl+click adds it to the
  // picked ones or takes it away, and dragging moves every picked actor along the ground; each one
  // moved gets a mark (Item::marked) that the host keeps its soldier on. A new actor being placed
  // goes where the pointer is on the ground, and a click puts it down.
  void DrawActorsInPicture();
  void PickActor(int item_id, bool toggle);
  // Where the actor stands for the editor: its mark when it has one, else where its soldier is.
  bool ActorFeet(const Item& item, float out[3]) const;
  // Gives the actor a mark there (one undo step, or part of the gesture's).
  void MarkActor(int item_id, const float position[3], const char* label, const char* gesture = "");
  // Sets an actor's facing (degrees, Item::heading), which the host then keeps.
  void FaceActor(int item_id, float degrees, const char* label, const char* gesture = "");
  void DrawFacing(const Item& item, const std::string& name);
  // The heading an actor is drawn and kept with: its facing once set, else its soldier's. Radians.
  bool ActorHeading(const Item& item, float* out) const;
  // still_dialog.cpp: File > Export still, a small window of its own (core/still_settings.h).
  void OpenStillDialog();
  void DrawStillDialog();
  void StartStill();                   // as the window's choices (settings_.still) say
  void DrawVideoProgress();            // over the workspace while a video is written
  // export_dialog.cpp: File > Export video, a small window of its own (core/export_settings.h).
  void OpenExportDialog();
  void DrawExportDialog();
  void StartExport();                  // as the window's choices (settings_.video) say
  ExportSource ExportSourceNow() const;
  uint64_t video_serial_ = 0;          // the last video whose outcome has been shown
  void SyncWorkspaceLoop();
  void SetWorkspaceIn(int frame);
  void SetWorkspaceOut(int frame);
  void ClearWorkspace();
  int workspace_drag_ = 0;             // 0 none, 1 left (In), 2 right (Out), 3 whole bar slide
  int workspace_drag_grab_ = 0;        // frame where bar slide started
  int workspace_drag_in_ = 0;          // initial In frame when drag began
  int workspace_drag_out_ = 0;         // initial Out frame when drag began

  // An actor's performances on the timeline (core/performance.h): a cue put there is a clip of the
  // actor's track, played when the film's time reaches it. A clip is picked by a click, moved by a
  // drag, made longer or shorter by its right edge, and removed with Delete.
  void AddClip(int item_id, const StageCue& cue, int start = -1);   // at the playhead with -1
  void RemovePickedClip();
  int clip_item_ = 0;                  // the actor whose clip is picked; 0 none
  int clip_index_ = -1;
  bool clip_focus_ = false;            // the last click picked a clip: Delete removes it
  int clip_drag_ = 0;                  // 0 none, 1 the clip is moved, 2 its end is
  int clip_grab_ = 0;                  // frames from the clip's start to where it was grabbed
  int snap_line_ = -1;                 // the frame a dragged clip or walk snapped to (-1: none)
  // clip_timing.cpp: how the picked clip is performed: its speed, its direction, where in its cue
  // it begins and a freeze frame, on the Actor page.
  void DrawClipTiming(int item_id, const std::string& name);
  // Stores clip `index` of the actor as `clip`, in the edit `label`, part of `gesture`'s step when it
  // has one.
  void StoreClip(int item_id, int index, const Clip& clip, const char* label, const char* gesture);
  // How long a cue plays once through, in 60ths: a level cue's as the stage says, an animation clip's
  // as the browser's list does; 0 when not known.
  int CueSixtiethsOf(const std::string& label);
  // What CueSixtiethsOf found, by label, and the ImGui time it asked (a length not known is asked
  // again a while later, never at every frame).
  std::map<std::string, std::pair<int, double>> cue_sixtieths_;
  bool clip_shaping_ = false;          // a slider of the picked clip is held: one undo step for the drag
  ClipTimingBoxes clip_boxes_;
  Rect field_box_;                     // the control of the last SliderField or ToggleField drawn
  Rect record_take_at_;                // the Actor page's Record a take button, last frame
  Rect perform_at_;                    // its Perform section's title row, and its list of cues
  Rect rig_mode_at_;                   // the Camera page's Actor section (rig_mode_well and the rest)
  Rect rig_actor_at_;
  Rect rig_list_at_;
  Rect cues_at_;
  // Record mode for the actor `item_id`: the take is his (Host::RecordTake). Says why not when the
  // host cannot record.
  void StartActorTake(int item_id);
  // The actor the Actor page shows: the one chosen, else the film's first; 0 for none.
  int ShownActor() const;

  // walk_tool.cpp: an actor's walks (core/walk.h). As in a strategy game: with the tool on, each
  // click on the ground adds a point to his walk, drawn on the floor as a line with dots; Esc,
  // Enter or a right click ends it. A point is dragged along the ground and removed with Delete;
  // Walk or Run is chosen in a small pop-up in the picture's corner. Each walk is a bar on his
  // timeline track, as long as its path and gait make it (core/walk_plan.h), moved by a drag.
  void StartWalkTool(int item_id);
  void ExtendWalk(int item_id, int walk_index);
  void EndWalkTool();
  // Draws every actor's walks on the ground, the picked ones' lit.
  void DrawWalksInPicture(ImDrawList* list, const CameraView& view, float aspect);
  // The picture's input for walks: a point added, picked or dragged. True when it took the click.
  bool WalkInput(ImDrawList* list, const CameraView& view, float aspect, float u, float v, bool hovered, bool flying);
  // The point of a walk at (u, v) of the picture that a click picks (a picked actor's walks, or the walk
  // tool's actor's), with the actor it is of (director_ui.cpp). The one place that decides it: WalkInput
  // picks with it, and the vehicles under such a point leave it the click.
  bool WalkPointUnder(const CameraView& view, float aspect, float u, float v, int* item_id = nullptr,
                      WalkPick* pick = nullptr) const;
  // The walk tool's pop-up in the picture's corner (Walk, Run, Done): before the picture's input, so
  // its buttons are under the pointer rather than the picture.
  void DrawWalkTool(ImDrawList* list);
  void DrawWalkSection(int item_id, const std::string& name);   // the Actor page
  // The timeline: the walks of `item` as bars in its lane (x of a frame: lane_x + lane_w * frame /
  // span). WalkBarInput comes before the clips' input; true while a bar has the lane's drag.
  bool WalkBarInput(const Item& item, bool clip_under, float lane_x, float lane_w, float span, bool hovered,
                    bool activated, bool active, bool deactivated);
  void DrawWalkBars(ImDrawList* rows, const Item& item, float top, float row, float lane_x, float lane_w, float span,
                    bool hovered, bool gait_row_open);
  void RemovePickedWalk();
  // Puts an actor's walks in order (SettleWalks), makes the shot long enough for them, and stores
  // them in the edit `label`, part of `gesture`'s step when it has one.
  void StoreWalks(int item_id, std::vector<Walk> walks, const char* label, const char* gesture);
  // The walk being drawn, found again among his walks when the film changed under the tool (an undo,
  // a redo, a command): -1 when it is gone, and the next click starts a new one. Called before
  // anything reads walk_drawn_ (2026-12-08: Ctrl+Z while drawing read past the end of his walks).
  void FollowDrawnWalk();
  int walk_actor_ = 0;                 // the actor the tool draws a walk for; 0: the tool is off
  int walk_drawn_ = -1;                // the walk it draws, once its first point is down
  Walk drawn_walk_;                    // that walk as the tool last saw it
  uint64_t walk_revision_ = 0;         // the film's revision when the tool last wrote it
  Gait walk_gait_ = Gait::Walk;        // what the walk drawn does
  int walk_item_ = 0;                  // the walk picked: its actor, the walk, and a point of it (-1 none)
  int walk_index_ = -1;
  int walk_point_ = -1;
  bool walk_focus_ = false;            // the last click picked a walk or a point of one: Delete removes it
  // The actors' tracks opened by the arrow on their name: a row under each for its walks' gait keys
  // (walk_tool.cpp).
  std::set<int> open_tracks_;
  int monitor_path_ = 0;
  int previous_lens_ = 0;
  int seek_preview_ = -1;
  bool manual_view_ = false;
  int previous_frame_ = -1;
  bool camera_monitor_ = false;
  bool focus_monitor_ = false;
  void DrawCameraMonitor();
  int gait_key_item_ = 0;              // the gait key picked on such a row: its actor, walk and frame in it
  int gait_key_walk_ = -1;
  int gait_key_at_ = 0;
  bool gait_key_focus_ = false;        // the last click picked it: Delete removes it
  bool gait_key_dragging_ = false;
  void GaitKeyRow(ImDrawList* rows, const Item& item, float left, float header, float width, float row, float lane_x,
                  float lane_w, float span);
  void RemovePickedGaitKey();
  bool walk_dragging_ = false;         // a point of the picked walk follows the pointer
  bool walk_shaping_ = false;          // a walk's Curve or Pace slider is held: one undo step for the drag
  int walk_bar_item_ = 0;              // the actor whose walk bar is dragged on the timeline
  int walk_bar_grab_ = 0;              // frames from its start to where it was grabbed

  // drive_tool.cpp: a vehicle's drives (core/drive.h). Draw a drive (a flight for the air's) on the
  // Vehicle page: each click on the ground is a point of a new drive from the playhead, a flight's
  // that far over the ground (the chip's - and + and the wheel change how far); Enter, a double
  // click or a right click ends it, Esc gives it up, Backspace takes the last point back. A point
  // is dragged along the ground and removed with Delete. Each drive is a bar in its vehicle's lane
  // on the timeline: dragged to move it, its end dragged for its speed. The vehicle is drawn where
  // its track has it (core/drive_plan.h).
  void StartDriveTool(int item_id);
  void ExtendDrive(int item_id, int drive_index);
  // keep: the drive drawn so far stays; else it is given up whole (Esc).
  void EndDriveTool(bool keep);
  void DrawDrivesInPicture(ImDrawList* list, const CameraView& view, float aspect);
  // The picture's input for drives: a point added, picked or dragged. True when it took the click.
  bool DriveInput(ImDrawList* list, const CameraView& view, float aspect, float u, float v, bool hovered, bool flying);
  // The point of a drive at (u, v) of the picture that a click picks (the drives of the vehicle shown,
  // of the tool's and of the one picked; a flight's at its height or at its shadow), with its vehicle,
  // drive and point. The one place that decides it: DriveInput picks with it, and the vehicles under
  // such a point leave it the click.
  bool DrivePointUnder(const CameraView& view, float aspect, float u, float v, int* item_id = nullptr, int* drive = nullptr,
                       int* point = nullptr) const;
  // The ground under a point of a vehicle's drive (the host's, else the vehicle's mark's height).
  float GroundUnderDrivePoint(const Item& item, const WalkPoint& point) const;
  // The tool's pop-up in the picture's corner (a flight's height, Done): before the picture's input.
  void DrawDriveTool(ImDrawList* list);
  void DrawDriveSection(int item_id);   // the Vehicle page
  // Each explosion is a point on its vehicle's lane.
  void DrawCueSection(int item_id);
  void DrawReactionQuestion();
  struct ReactionQuestion {
    int actor = 0, frame = 0;
    std::string detail;
    StageCue cue;
  } reaction_;
  uint64_t reaction_doc_ = 0, reaction_revision_ = 0;
  int reaction_shot_ = -1;
  bool reaction_scan_ = true;
  std::set<std::array<int, 3>> reaction_seen_;
  void DrawCueMarks(ImDrawList* rows, const Item& item, float top, float row, float lane_x, float lane_w, float span, bool hovered);
  // A cue's burst on the lane dragged to move it (snapping as drives and clips do, Alt held: where the pointer
  // says). True while one of this vehicle's has the lane's drag.
  bool CueMarkInput(const Item& item, float lane_x, float lane_w, float span, bool hovered, bool activated, bool active,
                    bool deactivated);
  void RemovePickedCue();
  int cue_item_ = 0;                   // the vehicle whose explosion marker is picked
  int cue_index_ = -1;                 // and which cue of it is picked
  bool cue_focus_ = false;             // Delete removes the picked explosion cue
  int cue_drag_item_ = 0;              // the vehicle whose explosion is dragged on the timeline
  int cue_drag_frame_ = 0;             // and the frame it is at now
  int cue_drag_grab_ = 0;              // offset from the centre of the marker in frames
  bool cue_dragged_ = false;           // a click seeks on release, a drag leaves the playhead alone
  // The timeline: the drives of `item` as bars in its lane (x of a frame: lane_x + lane_w * frame /
  // span). True while a bar has the lane's drag.
  bool DriveBarInput(const Item& item, float lane_x, float lane_w, float span, bool hovered, bool activated, bool active,
                     bool deactivated);
  void DrawDriveBars(ImDrawList* rows, const Item& item, float top, float row, float lane_x, float lane_w, float span,
                     bool hovered);
  void RemovePickedDrive();
  // Puts a vehicle's drives in order (SettleDrives), makes the shot long enough for them, and stores
  // them: in one undo step `gesture` makes, or one of its own when it is empty.
  void StoreDrives(int item_id, std::vector<Drive> drives, const char* label, const char* gesture);
  // The drive being drawn, found again among the vehicle's when the film changed under the tool (an
  // undo, a drag of its bar), as FollowDrawnWalk does for walks.
  void FollowDrawnDrive();
  // Every point of a vehicle's drives moved by `by`: those on the ground onto the floor under where they
  // go, the others as much higher or lower as `by` says. `from`: the drives before the move.
  std::vector<Drive> DrivesMovedBy(const Item& item, const std::vector<Drive>& from, const float by[3]) const;
  int drive_vehicle_ = 0;              // the vehicle the tool draws a drive for; 0: the tool is off
  int drive_drawn_ = -1;               // the drive it draws, once its first point is down
  bool drive_extending_ = false;       // extending an existing drive: Esc undoes only added points
  Drive drawn_drive_;                  // that drive as the tool last saw it
  uint64_t drive_revision_ = 0;        // the film's revision when the tool last wrote it
  float drive_height_ = 30.0f;         // a flight's new points are this far over the ground
  // Only for drawing overlays. Picking, dragging and baking still query live terrain.
  std::map<std::array<float, 4>, float> drive_shadow_heights_;
  std::map<WalkPoint, float> actor_ring_heights_;
  // Cached drive spline polylines per (item_id, drive_index), rebuilt only when the film changes.
  struct CachedDriveCurve {
    int item = 0;
    size_t drive_index = 0;
    int start = 0;
    int frames = 0;
    WalkPoint from{};
    std::vector<WalkPoint> path;
  };
  std::vector<CachedDriveCurve> drive_curve_cache_;
  uint64_t drive_curve_doc_ = 0;
  uint64_t drive_curve_rev_ = 0;
  int drive_curve_shot_ = -1;
  int drive_curve_fps_ = 0;
  uint64_t overlay_document_ = 0;
  uint64_t overlay_revision_ = 0;
  int overlay_shot_ = -1;
  double overlay_sample_time_ = -1.0;
  int drive_item_ = 0;                 // the drive picked: its vehicle, the drive, and a point of it (-1 none)
  int drive_index_ = -1;
  int drive_point_ = -1;
  bool drive_focus_ = false;           // the last click picked a drive or a point of one: Delete removes it
  bool drive_dragging_ = false;        // a point of the picked drive follows the pointer
  float drive_drag_over_ = 0;          // how far over the ground the dragged point of a flight is
  bool drive_shaping_ = false;         // a drive's slider is held: one undo step for the drag
  int drive_bar_item_ = 0;             // the vehicle whose drive bar is dragged on the timeline
  int drive_bar_grab_ = 0;             // frames from its start to where it was grabbed
  bool drive_bar_end_ = false;         // its end is dragged (its speed), not the whole bar
  std::vector<Drive> vehicle_drag_drives_;   // a vehicle's drives when a drag in the picture took it
  bool vehicle_drag_aloft_ = false;    // that drag took it up in the air on its flight: it moves at that height

  // catalog.cpp: the catalog, "Select your actor". The kinds of soldier as cards with their
  // portraits, the one chosen standing in the booth in the middle, what is known of him beside
  // it; Select goes on to placing him, Back gives up.
  void OpenCatalog();
  void CloseCatalog();
  void ChooseInCatalog(int index);
  void SelectFromCatalog();
  void DrawCatalog();
  void DrawBoothInPicture();
  bool catalog_open_ = false;
  int catalog_index_ = 0;              // of kinds_: the card chosen
  float catalog_age_ = 0;              // seconds since it opened
  double catalog_asked_at_ = -1;       // ImGui time the booth was last asked for a soldier
  uint64_t catalog_told_ = 0;          // the kind whose failure to be shown was told
  double catalog_wanted_until_ = -1;   // ImGui time until which it opens by itself once the soldiers are read
  // lights_ui.cpp: the film's lights (core/light_track.h). The Lights' + shows the level's lights in
  // the picture as markers, lit or dark as they are; a click on one takes it into the film (Esc gives
  // up). A light's page keys it on or off at the playhead, its track on the timeline shows its keys
  // and where the film has it on, and a double click in the outliner brings the camera to it.
  void StartPickingLight();
  void EndPickingLight();
  void AddLightFrom(const LightInfo& light);
  void DrawLightList(ImDrawList* list, float width);
  void DrawLightPage();
  // Markers over the level's lights while picking, and over the film's light shown on its page. True
  // when the click was taken (picking).
  bool LightsInPicture(ImDrawList* list, const CameraView& view, float aspect, bool hovered, bool flying);
  void KeyShownLight(bool on);           // at the playhead
  void RemoveLight(int item_id);
  int ShownLight() const;                // the light the Light page shows: the chosen one, else the first; 0 none
  bool lights_open_ = true;              // the outliner lists them
  bool picking_light_ = false;           // the Lights' + was clicked: a click on a marker takes that light
  uint64_t light_under_ = 0;             // the level's light under the pointer while picking
  int light_ = 0;                        // the light the Light page shows
  std::vector<LightInfo> level_lights_;  // as last read while picking
  double level_lights_at_ = -1;          // ImGui time they were read

  // vehicles_ui.cpp: the film's vehicles (plugin/vehicles.h). The Vehicles' + opens a small picker
  // beside the outliner, a tab for each kind: the tab's models, the chosen one's versions, and
  // Place. The vehicle placed is in the film at once and goes where the pointer is on the ground
  // until a click (Esc gives up, as for a new actor). In the picture each vehicle has a ring and a
  // tick the way it faces: a drag moves it along the ground, or turns it while R turns things. Its
  // page has its kind, X Y Z, its heading, Visible and Remove.
  void OpenVehiclePicker();
  void CloseVehiclePicker();
  void DrawVehiclePicker();
  void PlaceVehicle(const VehicleKind& kind);   // from the picker: added, carried by the pointer
  void EndPlacingVehicle(bool keep);
  void DrawVehicleList(ImDrawList* list, float width);
  void DrawVehiclePage();
  // Rings at the film's vehicles, the one carried, and the drags that move and turn them. True when
  // it took the click (`over_actor`: an actor is under the pointer, and the click is his;
  // `over_walk_point`: a point of a walk is, and the click is the walk's, as it is anywhere while a walk
  // is drawn).
  bool VehiclesInPicture(ImDrawList* list, const CameraView& view, float aspect, float u, float v, bool hovered,
                         bool flying, bool over_actor, bool over_walk_point);
  void MoveVehicle(int item_id, const float position[3], const char* label, const char* gesture);
  void TurnVehicle(int item_id, float degrees, const char* label, const char* gesture);
  void RemoveVehicle(int item_id);
  int ShownVehicle() const;              // the vehicle the Vehicle page shows: the chosen one, else the first; 0 none
  bool vehicles_open_ = true;            // the outliner lists them
  bool vehicle_picker_open_ = false;
  float vehicle_picker_age_ = 0;         // seconds since it opened
  Rect vehicle_picker_rect_;             // where it stood in the last frame; empty while closed
  Rect vehicle_models_rect_;             // its list of models in the last frame; empty while closed
  float vehicle_models_scroll_ = 0;      // and how far that list was scrolled
  std::map<int, Rect> vehicle_rows_;     // the outliner's vehicle rows in the last frame, by item
  int vehicle_tab_ = 0;                  // a VehicleGroup
  int vehicle_model_ = 0;                // of the tab's models
  int vehicle_version_ = 0;              // of the model's versions
  bool vehicle_scroll_to_ = false;       // the model just chosen is brought into view in the list, once
  std::vector<VehicleKind> vehicle_kinds_;   // as last read for the picker
  double vehicle_kinds_at_ = -1;
  int vehicle_ = 0;                      // the vehicle the Vehicle page shows
  int placing_vehicle_ = 0;              // the vehicle carried by the pointer; 0 while none
  int vehicle_dragged_ = 0;              // the vehicle a drag in the picture moves or turns
  float vehicle_drag_origin_[3] = {};    // where on the ground the drag took it
  float vehicle_drag_from_[3] = {};      // and where it stood then
  float vehicle_drag_degrees_ = 0;       // and the way it faced
  float vehicle_drag_x_ = 0;
  bool vehicle_drag_moved_ = false;
  bool vehicle_focus_ = false;           // the last click took a vehicle: Delete removes it, R turns it
  // R with turn_follows_mouse, a vehicle taken last: it turns as the pointer goes sideways, no button
  // held, until R or a click keeps the turn (Esc puts it back), as actors do. It is the vehicle it began
  // on that turns, and the turn ends (kept) when that one is gone or another is shown.
  bool vehicle_following_ = false;
  int vehicle_follow_id_ = 0;            // the vehicle that turns
  float vehicle_follow_last_x_ = 0;
  void ToggleVehicleTurning();
  void EndVehicleFollowing(bool keep);

  // The World page's last row: the level's soldiers taken away, asked twice.
  void DrawLookCurves();
  void DrawSpeedRamp();
  void DrawClearLevel();
  void DrawMissionHold();
  Rect mission_rect_;                  // World > Level's mission button in the last frame; empty when not drawn
  Rect clear_rect_;                    // the button in the last frame; empty when it was not drawn
  bool clear_armed_ = false;           // clicked once: the next click on it takes them away
  bool clear_asked_ = false;           // the host was asked, and its answer is awaited
  uint64_t clear_serial_ = 0;          // the host's count of finished requests when it was
  uint64_t calm_seen_ = 0;             // that count as last told of while the stage is calm

  Rect catalog_rect_;                  // where it stood in the last frame; empty while closed
  Rect catalog_cards_;                 // the room its cards show in
  Rect catalog_chosen_;                // the chosen one's card, as laid out
  int catalog_in_view_ = -1;           // the card last brought into view: of kinds_, -1 for none yet

  // menus.cpp: the menus at the left of the top bar. DrawMenuBar returns where they end.
  float DrawMenuBar(ImVec2 pos, float height);
  void DrawMenu(int menu);
  // One action as a menu item: its title (or `label`) and its keys; runs it when chosen.
  bool MenuAction(const char* id, const char* label = nullptr, bool checked = false, bool enabled = true);
  // ImGui::MenuItem and ImGui::BeginMenu, with a row that cannot be chosen now greyed: the style
  // leaves dimming to the editor (ui_style.cpp DisabledAlpha), so a disabled row looked like any other
  // (regression, 2026-12-09).
  static bool MenuRow(const char* label, const char* keys = nullptr, bool checked = false, bool enabled = true);
  static bool BeginMenuRow(const char* label, bool enabled = true);

  // film_files.cpp: the film as a file.
  enum class FilmDialog { None, Open, SaveAs };
  enum class AfterSave { Nothing, NewFilm, OpenChosen };   // what a question about saving goes on to
  std::string FilmName() const;        // the film's title, or "Untitled film"
  void NewFilm();
  void OpenFilm();
  void SaveFilm();
  void SaveFilmAs(AfterSave then);
  void CloseFilmDialog();
  // When the film has changes that are not saved, asks first: save, drop them, or cancel.
  void AskToSave(AfterSave then);
  void Then(AfterSave then);
  bool WriteFilm(const std::string& path);
  bool ReadFilm(const std::string& path);
  void ShowFilmsFolder();
  void DrawFilmDialog();
  void DrawUnsavedQuestion();
  Rect BeginDialog(const char* id, float width, float height);
  bool DialogButton(const char* label, ImVec2 min, float width, int kind, bool enabled = true);
  float DialogButtonWidth(const char* label) const;

  // settings_window.cpp: the Settings window.
  void DrawSettingsWindow();
  void DrawKeysPage(const Rect& area);
  void DrawEditorPage(const Rect& area);
  // One binding's row on the Keys page: its title and its two keys, each a button. True when
  // one of its keys was clicked.
  bool DrawKeyRow(const KeyBinding& binding, float width);
  // Takes the settings from the host when they changed there, and gives the actions their keys.
  void FollowSettings();
  void ApplyKeys();
  // Keeps a change: in the editor's copy, with the host, and in the actions' keys.
  void ChangeSettings(const Settings& settings);
  // While a binding waits for a new key: reads it, and gives it to the binding.
  void ReadCapturedKey();
  void StopCapture();

  // director_ui.cpp
  void DrawPicture();
  void DrawTopBar();
  void DrawStatus();
  void DrawToasts();
  void DrawPalette();
  void DrawShortcutSheet();
  void DrawCloseQuestion();
  bool WindowButton(const char* action_id, Icon icon, ImVec2 pos, ImVec2 size, bool danger);
  // In the game the editor is the whole window: its sides and corners resize it.
  void DrawWindowEdges();
  void DrawWindowOutline();
  // The panels' inner edges (core/ui_layout.h SplitterBand): a drag sizes the panel, a double
  // click gives its size back to the layout. FollowSplitter runs before the layout, so a drag's
  // size is in the frame it is made in; HandleSplitters takes the presses, inside ##director and
  // before the picture, whose items would take them first; DrawSplitters lights the edge.
  void FollowSplitter();
  void HandleSplitters();
  void DrawSplitters();

  // director_panels.cpp
  void DrawOutliner();
  void DrawKeyList(ImDrawList* list, float width, int fps, const Item& camera);
  void DrawActorList(ImDrawList* list, float width);
  void DrawActorPage();
  void DrawAnimations();   // the Actor page's part: how many clips, and the way to the browser
  void DrawProperties();
  void DrawTimeline();
  void DrawPage(Page page);
  float PageStrip(ImVec2 pos, float width);

  // Building blocks.
  float px(float units) const;
  // The editor's small motions (core/motion.h). The motion `id` eased toward `target` over about
  // `seconds`; the first time an id is asked for, it starts at its target, so nothing slides in
  // when it is first drawn. With the motions off (Settings > Editor), the target at once.
  float Eased(ImGuiID id, float target, float seconds = 0.12f);
  void ForgetOldMotions();             // the motions no control has asked for in a while
  bool IconButton(const char* id, Icon icon, ImVec2 pos, float size, const std::string& tip,
                  const std::string& shortcut, bool active = false, ImU32 tint = 0);
  bool ActionButton(const char* action_id, Icon icon, ImVec2 pos, float size, bool active = false,
                    ImU32 tint = 0);
  // `shallow`: a short shadow, for a group inside the thin top bar, whose lower edge the usual
  // one would reach; its icons are drawn larger, as its cells are small.
  float ButtonGroup(ImVec2 pos, float cell, float height, const GroupButton* buttons, int count,
                    bool shallow = false);
  void RowPlate(ImDrawList* list, ImVec2 min, ImVec2 max, bool selected, bool hovered);
  void Tooltip(const std::string& text, const std::string& shortcut);
  // A key with `text` on it, its top left at `pos`; returns its width. A `low` key is shorter and
  // stands on a shallower skirt, for the top bar's search field, which a full key would fill.
  float KeyCap(ImDrawList* list, ImVec2 pos, const std::string& text, bool draw = true, bool low = false);
  // How high a key stands, its skirt included, so a caller can centre it.
  float KeyCapHeight(bool low = false) const;
  bool SectionHeader(const char* title, bool with_add, const char* add_tip);
  bool Section(const char* title, bool with_reset);
  bool FoldSection(const char* title, bool open, const std::string& aside, Rect* at);
  void RowLabel(const char* label);
  bool SliderField(const char* label, float* value, float low, float high, const std::string& text);
  bool ToggleField(const char* label, bool* value);
  // A row of buttons, one lit: the choice whose value `value` is. The choice clicked, or -1.
  // `well`, when given, is where its buttons were drawn.
  int ChoiceField(const char* label, const Choice* choices, int count, float value, Rect* well = nullptr);
  // A recessed dropdown box matching Played by: shows the chosen option's full label and opens a
  // popup menu on click so long or variable-length item lists (Aim at, Auto-focus) never clip.
  bool DropdownField(const char* id, const char* label, const std::vector<DropdownOption>& options, int current,
                     const std::string& tip, int* out_value);
  void PushWellField();   // a drag field over a well drawn first (Mark, Facing)
  void PopWellField();
  // settings_window.cpp: the accent (core/accent.h). A swatch for each colour offered, set in one
  // well with the chosen one raised, as a row of choices is, and a field for a colour of one's
  // own as #RRGGBB, taken as soon as its six digits are there. True when the person chose a
  // colour other than *rgb; *rgb is it then.
  bool AccentField(const char* label, uint32_t* rgb);
  void ApplyPreset(LookPreset preset);
  void PresetRow();
  bool TextButton(const char* id, const char* label, ImVec2 min, ImVec2 max, const std::string& tip);
  void InfoRow(const char* label, const std::string& text);
  // A word in caption type that is a button, lit under the pointer; `right` is where it ends.
  bool CaptionButton(const char* id, const char* label, ImVec2 right_top, const std::string& tip);

  // popout.cpp: a window of its own over the workspace, like the controls of an effect in a
  // compositor: a raised panel with a title, a close button (which clears `open`) and a grip to
  // size it by, moved by dragging any empty part of it. `focus` brings it to the front. Draw
  // what it holds into `content` when Begin returns true; call End either way. With `anchor`,
  // it opens with its top right corner there; without, over the middle of the picture. Its
  // title strip is px(46) high; its close button takes the px(46) at the strip's right end.
  // A window whose smallest size is its first size has just that size, frame by frame: it has no
  // grip, and it goes back to its anchor when the anchor moves (the editor's size changed).
  // As it opens it pops out (core/motion.h OpeningAt): it grows out of the point of it nearest
  // `from`, the button that opened it, or out of its own middle without one, fading in. With the
  // motions off (Settings > Editor) it is there at once.
  bool BeginPopOut(const char* id, const char* title, ImVec2 first_size, ImVec2 smallest, bool* open, bool focus,
                   Rect* content, const ImVec2* anchor = nullptr, const ImVec2* from = nullptr);
  void EndPopOut();
  // Keeps `popouts_` in the order the windows were opened, without those that closed.
  void NotePopOut(Knob which, bool open);

  // director_panels.cpp: the settings windows of effects.
  // One row of a page, by its place in the table of rows; with `settings_button`, an effect's
  // row has the button that opens its settings at its right end.
  void DrawKnobRow(size_t row, bool settings_button);
  // Opens or closes an effect's settings, beside the point `anchor` (its top right corner);
  // (0, 0): beside the properties panel.
  void ToggleSettings(Knob knob, ImVec2 anchor);
  void DrawSettings();
  void DrawSettingsOf(Knob knob);

  // anim_browser.cpp
  void RefreshClips();                 // asks the host again when what it said is old
  std::string ClipStatus() const;      // "756 clips in this level", or how far the reading is
  void ReadClipsAgain();
  void DrawAnimBrowser();
  void PrepareBrowser();               // its tree and its rows, made again when what they show changed
  void DrawFolderTree(float width);
  void DrawClipRows(float width);
  void DrawChosenClip(ImVec2 min, ImVec2 max);
  float DrawFitChoice(ImVec2 min, float width);   // which clips it offers; returns its height
  float DrawChips(ImVec2 min, float width);       // the word chips; returns their height
  void ChooseClip(const AnimInfo& clip);
  // The actor the browser offers clips for, and puts them on: the one the Actor page shows, else the
  // film's first. `soldier`: his soldier, 0 when none of the level plays him.
  const Item* BrowserActor(uint64_t* soldier) const;
  void RefreshBrowserRig();            // asks the host again what fits him, when he or it changed
  ClipFit FitFor(const AnimInfo& clip) const;
  int TravelsOf(const std::string& path, bool ask);   // Host::ClipTravels, kept; asked only with `ask`
  void PutClipOnTimeline(const AnimInfo& clip, int start = -1);   // on the browser's actor's row
  // What a clip (by its path) or a cue of the level (by its name) is called wherever it is shown
  // (core/anim_names ClipTitles): from the last whole list of the host's clips and of the level's
  // cues, so that the browser, the Perform list and the timeline call it the same; ClipTitleAlone
  // for one in neither.
  std::string TitleOf(const std::string& label);
  void NameCues(const std::vector<StageCue>& cues);   // the level's cues, as the Perform list shows them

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
  bool scrubbing_ = false;

  struct Motion {
    float value = 0;
    int frame = 0;                     // the frame it was last asked for
  };
  std::unordered_map<ImGuiID, Motion> motions_;
  int motion_frame_ = 0;
  Page shown_page_ = Page::Camera;     // the page the properties panel showed last
  float page_in_ = 1;                  // how far the page shown has come in since it was chosen, 0 to 1
  float page_from_ = 1;                // the side it comes in from: 1 the right, -1 the left
  int menu_shown_ = -1;                // the menu of the top bar that is fading in or open
  float menu_in_ = 1;                  // how far it has faded in, 0 to 1

  bool guides_ = true;
  int aspect_ = 0;

  bool palette_open_ = false;
  bool palette_focus_ = false;
  char palette_query_[96] = {};
  int palette_index_ = 0;
  bool shortcuts_open_ = false;
  bool close_question_ = false;        // "Close Battlefield 6?" is up
  int menu_open_ = -1;                 // the menu of the top bar that is open, -1 none
  int menu_closing_ = -1;              // the menu a press on its own name closed

  FilmDialog film_dialog_ = FilmDialog::None;
  bool film_dialog_focus_ = false;     // the dialog takes the keyboard in its next frame
  std::vector<SavedFilm> saved_films_; // as the Open dialog lists them
  int saved_chosen_ = -1;
  char save_name_[128] = {};
  bool replace_armed_ = false;         // Save as: the name is taken, and the next press replaces it
  AfterSave after_save_ = AfterSave::Nothing;
  bool unsaved_question_ = false;      // "Save the changes to ...?" is up
  AfterSave unsaved_then_ = AfterSave::Nothing;
  std::string open_path_;              // the film to open once the question is answered

  Settings settings_;                  // the person's, as the host last gave them
  bool export_open_ = false;           // File > Export video's window
  bool export_focus_ = false;          // brought to the front on its next frame
  bool still_open_ = false;            // File > Export still's window
  bool still_focus_ = false;
  uint64_t settings_revision_ = ~0ull; // the host's revision of them; ~0 before the first frame
  bool settings_window_open_ = false;
  bool settings_window_focus_ = false; // it comes to the front in its next frame
  SettingsPage settings_page_ = SettingsPage::Keys;
  std::string capturing_key_;          // the binding waiting for a new key; empty while none
  int capturing_slot_ = 0;
  int captured_vk_ = 0;                // the key just given to a binding, until it is let go of
  char keys_filter_[64] = {};          // the Keys page's search
  char accent_hex_[7] = {};            // the Editor page's field for an accent of one's own: RRGGBB
  char size_text_[8] = {};             // and its field for an editor size of one's own: a percentage
  std::string keys_note_;              // what the last change of a key did, under the list
  int keys_note_level_ = 0;            // 0 note, 1 done, 2 problem
  bool reset_keys_armed_ = false;      // "Reset every key" was pressed once; the next press does it
  int edge_held_ = 0;                  // the window's sides being dragged (window_edge bits)
  Splitter split_held_ = Splitter::None;   // the panel's edge being dragged
  Splitter split_hovered_ = Splitter::None;   // the one under the pointer this frame
  float split_grab_ = 0;               // from the edge to the pointer where it was taken hold of
  float split_press_ = 0;              // the pointer where it was taken hold of, across the edge
  bool split_moved_ = false;           // the drag has moved: its size is kept when it ends
  PanelSizes split_live_;              // the sizes while the edge is dragged; kept when it ends
  WindowNow window_;                   // as the host gave it for this frame

  char length_text_[32] = {};
  bool length_active_ = false;
  int drag_item_ = 0;                  // the track whose picked keys are being dragged, if any
  int drag_key_ = 0;                   // the frame the key that was grabbed is at now

  // The keys of a camera the person picked (core/key_picks.h). A click on a key, in the outliner or
  // on the timeline, picks it and leaves the playhead where it is; a double click goes to it. Ctrl
  // and Shift pick more, and so does a press on a key of the list dragged over its neighbours, or a
  // drag over a camera's track that starts on no key ("make it possible to pick mulitple campaths
  // via drag lef clicking"). The picked keys move together when one is dragged on the timeline,
  // take the ease chosen on the Camera page, and go together with Delete.
  KeyPicks key_picks_;
  bool key_focus_ = false;             // the last click picked a key: Delete removes the picked ones
  bool keys_open_ = true;              // the outliner lists the keys of the camera in use
  int key_sweep_ = -1;                 // the frame of the key of the list a press began on; -1 none
  bool key_sweep_left_ = false;        // that press has been dragged onto another row since
  bool key_seek_ = false;              // a plain press can seek if released without dragging
  std::vector<int> sweep_beside_;      // what was picked when a sweep with Ctrl held began
  bool key_press_picked_ = false;      // the key pressed on the timeline was among the picked already
  bool key_press_moved_ = false;       // the press on a key has gone far enough to be a drag, not a click
  float key_press_x_ = 0;              // where that press began
  int key_press_grab_ = 0;             // how many frames past the key the pointer was then
  int lane_sweep_item_ = 0;            // the camera whose track a drag from an empty place sweeps; 0 none
  float lane_sweep_x_ = 0;             // where that drag began
  bool lane_sweep_moved_ = false;      // it has gone far enough to be a sweep, not a click
  void PickKey(int item_id, const std::vector<int>& keys, int frame, bool toggle, bool extend);
  void PickedAKey();                   // a key was picked: Delete is the keys' now
  void FollowKeyPicks();               // lets go of picks whose keys are gone from the film
  void RemovePickedKeys();
  // The keys the Camera page's ease is about: the picked ones of `camera`, else its key under
  // the playhead; none when there is neither.
  std::vector<int> KeysToEase(const Item& camera) const;
  void DrawKeyEase(const Item& camera);
  // The Camera page's Actor section: the way the camera works with an actor, and whom
  // (core/camera_rig.h). SetRig makes it so, in one undo step.
  void DrawCameraRig(const Item& camera);
  void SetRig(int camera_id, CameraRig rig, int subject);
  // The plan of the camera's actor, as the host reads it (Host::CameraRigSource).
  SubjectPlan RigPlanOf(const Item& camera) const;
  // A section's header that folds what is under it away: an arrow, the title and, folded, how
  // much there is (`folded_note`). True when its + was clicked.
  bool FoldHeader(const char* title, bool* open, const std::string& folded_note, bool with_add, const char* add_tip);
  float row_width_ = 0;                // properties content width for the current frame
  float label_share_ = 0.42f;          // of a row's width, what its label takes
  float label_indent_ = 0;             // room kept before the next row's label (the Gait row's key diamond sits in it)

  std::vector<ActorInfo> actors_;      // as the host gave them for this frame
  int actor_ = 0;                      // the film's actor (an item) the actor page shows
  uint64_t stage_serial_ = 0;          // the stage's last outcome that has been shown
  void DrawStage(uint64_t soldier, const std::string& name);
  void DrawPlayedBy(int item_id, const std::string& name, const ActorInfo* here);
  void DrawWeapon(int item_id, const std::string& name);   // weapon_ui.cpp
  void DrawMark(int item_id, const std::string& name, const ActorInfo* here);
  bool actors_open_ = true;            // the outliner lists them
  std::set<int> picks_;                // the actors picked (in the picture or the outliner); actor_ among them
  // R: the picked actors turn with the mouse until R again (Settings turn_follows_mouse), or a drag
  // in the picture turns them instead of moving them.
  bool turning_ = false;
  bool following_ = false;             // turning with the mouse now: drag_from_ and drag_x_ hold the start
  float follow_last_x_ = 0;            // the pointer last frame, so a flight in between turns nobody
  bool actor_focus_ = false;           // the last click picked an actor: Delete removes the picked ones
  void ToggleTurning();
  void EndFollowing(bool keep);        // keep the turn, or put the actors back as they faced
  void RemovePickedActors();
  std::vector<SoldierChoice> castable_; // the Played-by list, as the host gave it when it opened
  std::vector<SoldierKind> recast_kinds_; // and the kinds it offers to recast him as
  std::vector<std::string> weapons_;      // the Weapon list, as the host gave it when it opened

  // actor_menu.cpp: an actor's own menu, a right click on him in the picture or on his row, and
  // what it offers beyond the Actor page: a copy of him beside him with what he does, his
  // performances copied and put on another, all of them moved in time together, another kind of
  // soldier for him, and a pose of the shelf put on him. Each is one undo step.
  void DrawActorMenu();
  // A copy of each picked actor (else of the one the Actor page shows) beside him: his kind, his
  // performances and walks (core/actor_copy.h). The copies are picked afterwards.
  void DuplicateActors();
  // The picked run of performances (`all`: every one of the actor's) of `item_id` (0: the picked
  // run, else the shown actor's), kept to be put on an actor with Ctrl+V.
  void CopyPerformances(int item_id, bool all);
  // What was copied, on `item_id` (0: the picked actor, else the shown one) at the playhead.
  void PastePerformances(int item_id);
  // An actor's performances and walks moved `frames` later together; the shot grows to hold them.
  // Part of `gesture`'s step when it has one.
  void ShiftActor(int item_id, int frames, const char* gesture);
  // Another kind of soldier plays him; his mark, his performances and his walks stay his.
  void RecastActor(int item_id, const SoldierKind& kind);
  // A pose of the shelf on the actor (0: the browser's) at the playhead, as a freeze frame.
  void PutPose(const Pose& pose, int item_id);
  // Why a clip or a level's cue cannot be posed now ("Not in this level", ...); empty when it can.
  std::string ClipAbsence(const std::string& label);
  // The pose the picked performance shows at the playhead; false when none is picked.
  bool PoseAtPlayhead(Pose* pose) const;
  // A clip put on a track goes to the head of the browser's Recent.
  void NoteRecentClip(const std::string& label);
  void DrawActorTime();
  void DrawKeepPose();
  // anim_browser.cpp: the rows of the shelf's Favourites, Recent and Poses.
  void DrawShelfRows(float width);
  bool StarButton(const std::string& clip, ImVec2 centre, bool shown);   // true while the pointer is on it
  int actor_menu_item_ = 0;            // the actor the menu is for
  int actor_menu_shown_ = 0;           // and while it is open, as of the last frame
  ImVec2 actor_menu_at_;               // where the right click was
  bool actor_menu_request_ = false;    // it opens in its next frame
  float actor_menu_in_ = 1;            // how far it has faded in
  Rect actor_menu_rect_;
  int right_press_actor_ = 0;          // the actor a right press in the picture began on
  double right_press_at_ = 0;          // and when
  std::vector<Clip> copied_clips_;     // Ctrl+C: starts counted from the first one's (CopyClips)
  std::string copied_from_;
  int clip_last_ = -1;                 // the other end of a run of picked clips (Shift+click); -1: clip_index_ alone
  int time_item_ = 0;                  // the actor the Move in time window is for
  bool time_open_ = false;
  bool time_focus_ = false;
  bool time_dragging_ = false;         // its field is held: one undo step for the drag
  bool keep_pose_open_ = false;        // the Keep a pose window
  bool keep_pose_focus_ = false;
  std::string keep_pose_name_;
  Pose keep_pose_;
  int rename_actor_ = 0;               // the actor whose name field takes the keyboard in its next frame
  std::map<std::string, std::pair<std::string, double>> clip_absence_;   // ClipAbsence's answers, and when
  Rect shelf_rows_at_;
  Rect first_pose_at_;
  struct DragFrom {
    int id;
    float position[3];
    float degrees;                     // its facing when the drag started
  };
  std::vector<DragFrom> drag_from_;    // the picked actors where a drag in the picture found them
  bool dragging_ = false;
  bool drag_moved_ = false;
  float drag_origin_[3] = {};          // the point of the ground the drag started on
  float drag_x_ = 0;                   // where the pointer was when a turning drag started
  uint64_t still_serial_ = 0;          // the last still whose outcome has been shown

  AnimListing anims_;                  // as the host last gave it: every clip while the browser is open
  bool anims_all_ = false;             // `anims_` holds every clip, not only how many there are
  double anims_at_ = -1;               // ImGui time `anims_` was asked for
  unsigned anims_version_ = 0;         // counts the times `anims_` was asked for
  bool anims_asked_ = false;           // the editor asked the host to read the clips once

  bool browser_open_ = false;
  bool browser_focus_ = false;         // the browser and its search take the keyboard in its next frame
  std::string anim_filter_;            // what the browser searches for
  // The section it shows (core/anim_names ClipSection); -1 every clip; the shelf's (core/pose_shelf.h)
  // below that: kShelfFavourites, kShelfRecent, kShelfPoses.
  static constexpr int kShelfFavourites = -2;
  static constexpr int kShelfRecent = -3;
  static constexpr int kShelfPoses = -4;
  int browser_section_ = -1;
  std::map<std::string, size_t> browser_index_;   // of anims_.shown, by path: for the shelf's clips
  unsigned browser_index_for_ = ~0u;   // the anims_version_ it was made for
  // One clip's row of the list, the cursor at its top left; `r` its place in the list (its id).
  void DrawClipRow(const AnimInfo& clip, size_t index, int r, float width, float height, bool* asked);
  std::string browser_folder_;         // the folder of that section it shows; "" the whole section
  std::set<std::string> browser_unfolded_;   // sections and folders of the tree that show what is in them
  AnimInfo browser_chosen_;            // the clip chosen in it; id 0 while none is
  int browser_fit_ = 0;                // which clips it offers the actor: 0 those that fit him, 1 and partial ones, 2 every rig
  std::vector<std::string> browser_chips_;   // the word chips chosen (core/anim_names ClipChips)
  std::vector<std::vector<ClipFolderNode>> browser_trees_;   // by section: its folders
  unsigned browser_tree_for_ = ~0u;    // the version of `anims_` the trees were made from
  std::vector<std::vector<size_t>> browser_matches_;   // by section, by folder: clips the browser offers
  size_t browser_section_matches_[kClipSections] = {};
  size_t browser_matching_ = 0;        // of every clip, how many it offers
  ActorRig browser_rig_;               // what fits the actor it offers clips for (Host::RigOf)
  uint64_t browser_rig_soldier_ = 0;   // his soldier, when it was asked
  double browser_rig_at_ = -1;         // ImGui time it was asked
  unsigned browser_rig_version_ = 0;   // counts the times it changed
  std::map<std::string, int> browser_travels_;   // Host::ClipTravels, by path, asked once a clip
  std::map<std::string, std::string> clip_titles_;   // TitleOf: clips by path
  unsigned clip_titles_for_ = ~0u;                   // the anims_version_ they were made for
  std::map<std::string, std::string> cue_titles_;    // TitleOf: the level's cues by name
  std::string cue_titles_for_;                       // the cue names they were made for
  std::vector<size_t> browser_rows_;   // of anims_.shown: the clips the list shows
  std::string browser_rows_for_;       // the search and folder those rows were found for
  unsigned browser_rows_version_ = ~0u;
  uint64_t browser_pending_clip_ = 0;  // OpenBrowser's clip, chosen once the clips are there

  std::vector<Knob> popouts_;          // open windows of their own, the front one last; Count: the browser
  bool settings_open_[static_cast<size_t>(Knob::Count)] = {};
  ImVec2 settings_anchor_[static_cast<size_t>(Knob::Count)] = {};
  Knob settings_focus_ = Knob::Count;  // the settings window to bring to the front next frame
  // The middle of each effect's settings button on its page, and the frame (motion_frame_) it was
  // last seen in: the effect's window grows out of it as it opens.
  ImVec2 settings_button_[static_cast<size_t>(Knob::Count)] = {};
  int settings_button_frame_[static_cast<size_t>(Knob::Count)] = {};
  bool settings_from_button_[static_cast<size_t>(Knob::Count)] = {};   // its button opened it, last time

  // The windows of their own as they open, by Dear ImGui's id of each window.
  struct PopOutOpening {
    float seconds = kOpenSeconds;      // since it began to open (core/motion.h OpeningTime)
    bool from_button = false;          // it grows out of `from`, the button that opened it
    ImVec2 from;
    ImVec2 anchor;                     // where it was last told to open
    std::string name;                  // its id without "##"
    Rect content;                      // where its own rows go, this frame
    int first_vertex = 0;              // the first point it drew after its frame and title
  };
  std::unordered_map<ImGuiID, PopOutOpening> openings_;
  std::map<std::string, Spill> spills_;   // popout_spills()
  std::map<std::string, Rect> boxes_;     // boxes(): emptied at each frame's start
  // Notes where the last item drawn stood, under `name` (boxes()).
  void NoteBox(const std::string& name);
};

}  // namespace bf6d::ui
