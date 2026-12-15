#pragma once

// The director in the game: the film being made, the editor that shows it, and what plays it.
//
// The film is one timeline with cameras and their keys (core/film.h). The camera in use
// flies through its keys (core/camera_track.h) whenever the playhead moves: scrubbed in the
// editor, or played. The flight's own thread moves a playing film on, one step at a time,
// so the camera moves as smoothly as it is flown.
//
// The editor (ui/director_ui.h) is drawn on the thread that presents the game's frames. Its
// Look and World pages change the game's settings directly; the game's own values are kept
// and put back when the free camera is left and when the plugin goes. Its top bar is the
// game window's title bar (plugin/game_window.h): it moves, minimises and closes the window
// by request only, since the drawing thread must never wait on the window's thread.
//
// Every function here may be called from any thread.

#include <cstdint>
#include "plugin/sl_tap.h"
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/look_track.h"
#include "core/ram_preview.h"
#include "core/take.h"
#include "core/walk_plan.h"
#include "ui/director_ui.h"

namespace bf6d::director {

void Init(bool supported_build);
// Before Init, in a bare copy of the plugin: no film is taken from the plugin before and none is
// kept for the next one.
void HoldNoFilms();
// The game is about to load another map (`unload map`, sent by `bf6d map`): at Shutdown no film is
// carried to the next plugin (its actors' soldiers end with the level); the film is kept on disk as
// this map's instead, for the director that comes into this map again.
void LeaveForAMap();
// The map the film in hand belongs to (core/map_load.h Missions), -1 while that is not told.
int FilmsMap();
// Puts the game's own settings and the window's frame back and stops playing the camera.
// Call after the flight and the interface have stopped. The window's thread is stopped here
// too if the stop sequence has not already done so (game_window::Shutdown).
void Shutdown();
// The game's own settings back, as when the free camera is left.
void RestoreLook();
// A flight has started: the camera starts where it is, and its lens is the game's own.
void FlightStarted();

// Request from director::Frame for the overlay to passively capture the clean game picture into a
// downscaled per-backbuffer readback slot on this Present (zero GPU stalls).
struct ScrubCaptureRequest {
  bool want = false;
  uint64_t doc_serial = 0;
  uint64_t doc_revision = 0;
  int camera_id = 0;
  int frame = -1;
  uint32_t width = 0;
  uint32_t height = 0;
  uint64_t pass_id = 0;
  int sweep_from = -1;
};

// One frame of the editor, inside a Dear ImGui frame on the presenting thread.
struct FrameArgs {
  bool* retain_picture = nullptr;  // keep the prior monitor image through a paused effect seek
  PathPreview* path_frames = nullptr;
  ImTextureID path_sheet = nullptr;
  sl_tap::Camera drawn;
  float width = 0;
  float height = 0;
  float scale = 1.0f;
  float dt = 0;
  ImTextureID picture = nullptr;
  float picture_aspect = 16.0f / 9.0f;
  ImTextureID portraits = nullptr;          // the sheet of the soldiers' portraits (overlay::SetPortrait)
  ImTextureID vehicle_previews = nullptr;   // the sheet of the vehicles' studio previews (overlay::SetVehiclePreview)
  ImTextureID ram_preview = nullptr;        // cached BC1 scrub frame texture (overlay::SetRamPreviewFrame)
  ScrubCaptureRequest* scrub_capture = nullptr;
};
// A fault inside the editor (an access violation: a bug of its own) is caught below the
// director's lock, so the lock is let go (2026-12-08: one held after the walk tool faulted on
// Ctrl+Z hung the person's game). The editor that faulted is put aside, never touched again, and
// the next frame makes a new one on the same film. Returns the fault's code, 0 when the editor
// ran through; after a fault the Dear ImGui frame still has the editor's windows open.
uint32_t Frame(const ui::Fonts& fonts, const FrameArgs& args);
// For the loop test (`ui fault`): the editor's next frame faults inside a window of its own, as
// a bug of the editor's would.
void FaultNextFrame();
// True while a text field of the editor has the keyboard: letters are letters then.
bool Typing();
// The editor asked for the camera to be flown again (its Fly button). Read once.
bool TakeFlyRequest();
// The editor's Record button was pressed since the last call (the free camera's watcher starts
// or ends the take: plugin/free_camera.h).
bool TakeRecordRequest();
// Record mode began: the film stops, and every soldier the plugin hid is drawn while the person
// plays, but for those a take leaves out (core/cast.h DrawnInTake): a soldier the director made
// that no actor has, and an actor whose row hides him.
void RecordingStarted();
// An actor's take: before the view becomes the person's, the actor steps aside to where the
// person's soldier stood and waits there, hidden, and the person's soldier is put in his place,
// turned his way. False with the reason when that could not be done (the take is still his, played
// from where he stands). Nothing for a camera take. Called after RecordingStarted.
bool StepIntoTheActor(std::string* why);
// The take ended (after AddTake): the person's soldier goes back to where it stood, and the actor
// to his mark.
void StepOutOfTheActor();

// The film's cast is kept by itself while the free camera flies (core/cast.h PlanCast): an actor
// of a kind whose soldier is not in the level gets one, made on his mark, and a soldier the
// director made that no actor has is taken away again after a moment. For commands; switched off
// for research, where a soldier made by command should stay.
struct CastKept {
  bool on = true;
  bool stands = false;      // the level has stood long enough to be asked (core/cast.h LevelStands)
  bool asked = false;       // a soldier is being made for an actor
  int item = 0;             // that actor
  size_t wanting = 0;       // actors of a kind that have no soldier in the level
  size_t spare = 0;         // soldiers the director made that no actor has
  size_t fresh = 0;         // of them, those that stay for now
  uint64_t given = 0;       // soldiers given to actors, since the plugin came
  uint64_t asked_for = 0;   // soldiers asked for
  uint64_t taken = 0;       // times spawners were asked to take their soldiers away
  uint64_t failed = 0;      // requests for a soldier that failed
  std::string note;         // why the last of them did
};
CastKept CastKeeping();
void KeepCast(bool on);
// A take ended: its samples become the film's newest camera (core/take.h), selected, the playhead
// at its start, where the flown camera is put. A take recorded for an actor (RecordTakeFor) becomes
// his instead, from `body` (the person's soldier as he went), on his track from the frame the take
// began at (AddActorTake). Returns the camera's or the actor's id; 0 with the reason when there was
// nothing to make one from.
int AddTake(const std::vector<TakeSample>& samples, const std::vector<BodySample>& body, std::string* error);
// The recording AddTake just put on the film came with a take of the scene (plugin/scene_take.h),
// `seconds` long by the recording's clock. From here on the film shows it: while the playhead is in
// the take's place the game draws the recorded moment (every soldier and vehicle as it was, the
// person's own soldier among them), and outside it the scene is the game's own. It is the newest
// recording's only, lives in memory, and goes with the film it was recorded into.
void SceneTaken(double seconds);
struct SceneOnFilm {
  int item = 0;         // the camera's take or the actor it came with; 0: the film has no scene
  int start = 0;        // the film's frames it lies on
  double end = 0;
  double seconds = 0;   // the recording's length
  double lead = 0;      // seconds of it before `start`
  bool on = true;       // shown under the playhead (ShowScene)
  bool shown = false;   // given to the game now
  double at = 0;        // the recording's seconds that are shown
};
SceneOnFilm Scene();
void ShowScene(bool on);
// The next take is an actor's (an item of the film), recorded on his track; 0: a camera take. Said
// before the take starts; a take that ends forgets it.
void RecordTakeFor(int item);
// The actor a take being recorded is for, 0 for none (a camera take, or no take).
int TakeActor();
// A take (core/walk.h Walk::take, keys from core/walk_plan.h KeysOfBody) on an actor's track from the
// frame `start`, played from where he stands when it begins, turned as he faces then. His mark stays;
// one with no mark gets the take's first place. One undo step; the film grows to hold it. Returns the
// take's index among his walks, -1 with the reason.
int AddActorTake(int item, int start, const std::vector<BodyKey>& keys, std::string* error);
// Where the editor showed the game's picture last, in the picture's pixels.
void Monitor(float* x, float* y, float* w, float* h);
// The page of the editor's Properties panel: "camera", "look", "world" or "actor". A new one
// shows from the editor's next frame on. "" while the editor has not been drawn.
bool ShowPage(const std::string& name, std::string* error);
std::string PageName();
// Runs one of the editor's actions (as its palette names them by id: "animations", "canvas",
// "key"...) in the editor's next frame, as a click on its button would.
bool RunAction(const std::string& id, std::string* error);
// The animation browser is open over the editor.
bool BrowserOpen();
// The editor's windows of their own that are open, the one in front last: "animations" for
// the browser, else the name of the effect whose settings it holds ("dof", "bloom"...).
std::vector<std::string> PopOuts();
// How far each window of its own drew past its content's edges, in pixels, the last time it was
// drawn (ui/director_ui.h popout_spills).
std::map<std::string, ui::DirectorUi::Spill> PopOutSpills();
// How the editor saw the picture since the last call: views from the camera the game drew with
// and from the flight, and the most the drawn one trailed the flight (metres, degrees).
struct ViewsUsed {
  uint64_t drawn = 0;
  uint64_t flight = 0;
  float apart_m = 0;
  float apart_deg = 0;
};
ViewsUsed TakeViewsUsed();

// The director's keys while flying.
// Middle mouse: keys the camera on the playhead; a key already on that frame takes the new view.
bool KeyHere(std::string* error);
bool UnkeyLast(std::string* error);   // L: take the camera's last key away
// F3, and the editor's Play cinematic: the camera's path once, first key to last.
bool PlayCinematic(std::string* error);
void Stop();
// N and the timeline's Play/Pause: a playing film pauses where it is, a paused one goes on (a
// paused Play cinematic stays one), a stopped one plays from the playhead (Document::TogglePlay).
// The world is not touched: a film through a frozen world poses its actors itself. True when the
// film plays afterwards.
bool TogglePlay();
// The film's playback speed (host_timescale): the film, its camera, its actors and the world.
bool SetSpeed(float speed, std::string* error);
// Whether the view is the film's camera while the film stands (Document::looking_through).
void SetLookingThrough(bool on);

// For commands and tests.
struct State {
  int fps = 0;
  int length = 0;              // frames
  int playhead = 0;
  double time = 0;             // frames, with the part of one played
  bool playing = false;
  bool paused = false;         // a film paused by N (Document::paused)
  bool cinematic = false;      // the film plays (or pauses in) Play cinematic (Document::cinematic)
  float speed = 1.0f;          // the film's playback speed (Document::speed)
  bool looking_through = false;   // the view is the film's camera (Document::looking_through)
  int camera = 0;              // id of the camera in use
  std::string camera_name;
  int cameras = 0;
  std::vector<int> keys;       // of the camera in use
  std::vector<KeyEase> eases;  // how each of them is come to and left
};
State Get();
// s_drag: as a drag of the ruler by the mouse would (for 300 ms), which holds a blast from going back.
bool SetPlayhead(int frame, std::string* error, bool as_drag = false);
bool Play(std::string* error);
bool Unkey(int frame, std::string* error);
bool MoveKey(int from, int to, std::string* error);
// How the camera in use comes to its key at `frame` and leaves it.
bool EaseKey(int frame, KeyEase ease, std::string* error);
bool SetLength(int frames, std::string* error);
void Clear();
// Clean-slate stage reset: clears wrecks & explosion emitters and returns actors/vehicles to frame 0.
std::string ResetStage();

// A camera that watches, rides or sees through the eyes of an actor (core/camera_rig.h), for commands:
// the camera in use made to work with the actor item `subject` of the shot that way (0 keeps the one it
// has), or to be its own (Own; its actor is kept). One undo step, as the Camera page does it.
bool SetRig(CameraRig rig, int subject, std::string* error);
struct RigState {
  int camera = 0;
  std::string camera_name;
  CameraRig rig = CameraRig::Own;
  int subject = 0;
  std::string subject_name;
  double frame = 0;
  bool known = false;        // where the actor is, at that frame
  bool planned = false;      // all of it from the film (else the game filled in: core/camera_rig.h)
  Placement at;
  bool seen = false;         // what the camera sees at that frame
  CameraView view;
  size_t anchored = 0;       // of its keys, those marked with where the actor was
};
// At `frame` (the playhead when negative): as the editor's view has it, or as a video would
// (`video`: the film's plan alone). False with the reason when there is no camera.
bool Rig(double frame, bool video, RigState* out, std::string* error);
// An actor item with a mark (and a facing) and no soldier: the game never makes one for it (it has no
// kind). For tests against the stand-in, where there are no soldiers. Its id, 0 with the reason.
int AddMarkedActor(const float position[3], float degrees, std::string* error);

// The values the editor's pages show, by name ("fov", "brightness", "hud"...).
struct KnobState {
  std::string name;
  bool reached = false;   // the editor shows it
  float value = 0;
  bool changed = false;   // differs from the game's own because of the plugin
};
std::vector<KnobState> Knobs();
bool SetKnob(const std::string& name, float value, std::string* error);
bool ResetKnob(const std::string& name, std::string* error);

// The calm stage (World > Level, core/calm.h), for commands: switched as its button does it.
struct CalmState {
  bool on = false;
  bool known = false;     // a clear it asked for has finished
  size_t left = 0;        // the level's soldiers that clear left
  bool waiting = false;   // a clear it asked for is awaited
  size_t clears = 0;      // clears asked for since it was switched on
};
bool SetCalm(bool on, std::string* error);
CalmState CalmNow();

// The film's actors whose soldiers are in the level, as the editor's outliner shows them, and
// the camera brought to one of them (by its soldier's id).
std::vector<ui::ActorInfo> Actors();
bool FrameActor(uint64_t id, std::string* error);
// Draws an actor or stops drawing it, as its page does: the actor's item is shown or hidden (an
// undo step), and its soldier with it.
bool ShowActor(int item, bool visible, std::string* error);
// Gives the film's actor item a mark at position (one undo step), or takes its mark away (null).
bool MarkActor(int item, const float* position, std::string* error);
// Gives it a facing (degrees, Item::heading), kept with its mark (one undo step).
bool FaceActor(int item, float degrees, std::string* error);
// Aims/looks an actor continuously at another shot item (Actor, Vehicle, or Camera), at a fixed
// 3D world point (when `point != nullptr`), or clears aim tracking (target_item == 0 && !point).
bool AimActor(int item, int target_item, const float* point, std::string* error);
// Gives the film's actor the weapon of `path` (core/weapon_names.h; one undo step), or with an empty
// path his kit's own again. His soldier is handed it by the keeper (plugin/weapons.h), now and
// whenever he is made anew.
bool ArmActor(int item, const std::string& path, std::string* error);
// The weapon the film gives the actor (empty: his kit's), and what his soldier carries now. False
// when the film has no such actor.
bool ActorWeapon(int item, std::string* weapon, std::string* carried);
// Plays the level's cue `cue` (of stage::Cues()) on the actor's soldier, as the Actor page's Perform
// does: a cue that goes somewhere takes him along (core/root_motion.h), and his mark is where it
// leaves him.
bool PerformActor(int item, size_t cue, std::string* error);
// The animation browser's Play: a clip of the level's (its path, `anim list`) played on the actor's
// soldier from his mark, as a cue by hand.
bool PerformActorClip(int item, const std::string& path, std::string* error);
// Where an actor stands now by the film and his cues (core/root_motion.h): false when no cue of
// his goes anywhere.
struct Whereabouts {
  float position[3] = {0, 0, 0};
  float heading = 0;     // radians
  bool travels = false;  // he is being taken along now
};
bool ActorWhereabouts(int item, Whereabouts* out);

// The actors' performances on the timeline (core/performance.h), for commands. AddClip puts the
// cue of that name on the actor's track from frame `start` for `length` frames (0: as long as the
// cue is, or two seconds for one that loops) and returns the clip's index, -1 with the reason.
int AddClip(int item, const std::string& cue, int start, int length, std::string* error);
bool RemoveClip(int item, int index, std::string* error);
// Changes how a performance is performed (core/film.h Clip: speed, reverse, in, hold), as the Actor
// page's Timing does: `change` is given a copy, and false from it (with the reason) leaves it as it was.
bool EditClip(int item, int index, const std::function<bool(Clip*, std::string*)>& change, std::string* error);
struct ClipState {
  int item = 0;
  int index = 0;
  int start = 0;
  int length = 0;
  std::string cue;
  float speed = 1.0f;
  bool reverse = false;
  int in = 0;
  bool hold = false;
};
std::vector<ClipState> Clips();

// An actor copied, his performances copied and moved, his kind changed, poses (core/actor_copy.h,
// core/pose_shelf.h), as his menu in the editor does them. DuplicateActor: a copy of him a metre to
// his right, of his kind, on a mark, with his performances and walks, one undo step; the cast
// keeper makes his soldier. Returns its item, 0 with the reason (one of the level's own soldiers
// has no kind to make again, and one with no mark stands nowhere).
int DuplicateActor(int item, std::string* error);
// All his performances and walks `frames` later (earlier below 0; never before the film's start), the
// film made long enough for them: one undo step. The frames they moved by go to *moved.
bool ShiftActor(int item, int frames, int* moved, std::string* error);
// Played by a soldier of the `kind`th kind of the level (stage kinds): his mark, performances and walks
// stay his; he lets go of the soldier he had, and the cast keeper gives him one of the kind. One undo step.
bool RecastActor(int item, size_t kind, std::string* error);
// His performances `first` to `last` copied (the commands' own copy, apart from the editor's Ctrl+C),
// and the copy put on an actor from frame `at` (-1: the playhead), each where it was from the first, as
// Ctrl+V does: one undo step. CopyActorClips returns how many were copied, PasteActorClips how many
// found room; -1 with the reason.
int CopyActorClips(int item, int first, int last, std::string* error);
int PasteActorClips(int item, int at, std::string* error);
// The moment at the playhead of the actor's performance `index`, kept on the shelf as a pose of that
// name (blank: the next "Pose N"); the name kept goes to *kept.
bool KeepActorPose(int item, int index, const std::string& name, std::string* kept, std::string* error);
// The shelf's pose of that name put on the actor at the playhead, held for two seconds (cut short at
// his next performance): one undo step. Refused, with why, when its clip is not in the level's memory.
bool PutActorPose(int item, const std::string& name, std::string* error);

// The actors' walks (core/walk.h): a path from where the last left him (his mark for the first),
// walked or run, from a frame on, as long as the path and the gait make it (core/walk_plan.h). For
// commands; the editor edits them in the film itself. Each settles the actor's walks (SettleWalks)
// and makes the shot long enough for the last. AddWalk returns the walk's index, -1 with the reason.
int AddWalk(int item, int start, Gait gait, const std::vector<WalkPoint>& points, std::string* error);
// Its path, gait or start anew (`walk` whole).
bool EditWalk(int item, int index, const Walk& walk, std::string* error);
bool RemoveWalk(int item, int index, std::string* error);
struct WalkState {
  int item = 0;
  int index = 0;
  Walk walk;
  int frames = 0;          // on the timeline
  double metres = 0;
  double seconds = 0;
  bool walking = false;    // the game walks his soldier along it now
};
std::vector<WalkState> Walks();
// Where the plan has the actor at `frame` (core/walk_plan.h StandAt). False for no such actor.
bool WalkStand(int item, double frame, Stand* out);

// The film's lights (core/light_track.h; the keeper is plugin/lights.h), for commands. AddLight takes
// the level's light `entity` (lights::List) into the film and returns its item, 0 with the reason;
// KeyLight keys a light on or off at `frame` (-1: the playhead).
int AddLight(uintptr_t entity, std::string* error);
bool KeyLight(int item, int frame, bool on, std::string* error);
bool RemoveLight(int item, std::string* error);
// Whether the film switches it (false: it is left as the level has it).
bool UseLight(int item, bool used, std::string* error);
struct LightState {
  int item = 0;
  std::string name;
  LightKind kind = LightKind::Lamp;
  float position[3] = {};
  bool used = true;               // the film switches it (Item::hidden is false)
  std::vector<int> keys;
  std::vector<uint8_t> switches;  // one for each key: 1 on, 0 off
  int here = -1;                  // as the film has it at the playhead: 1, 0, or -1 as the level has it
  ui::FilmLightNow now;           // as the keeper has it
};
std::vector<LightState> FilmLights();

// The film's vehicles (plugin/vehicles.h), for commands. AddVehicle puts a vehicle of the kind `kind`
// names (core/vehicle_kinds.h FindVehicleKind) into the film with its origin over `ground`, its front
// turned to `degrees`, and returns its item, 0 with the reason; one undo step, as the editor's Place.
int AddVehicle(const std::string& kind, const float ground[3], float degrees, std::string* error);
// Where it stands and the way it faces; `degrees` below -1000 keeps the way it faces.
bool MoveVehicle(int item, const float ground[3], float degrees, std::string* error);
bool RemoveVehicle(int item, std::string* error);
bool ShowVehicle(int item, bool shown, std::string* error);
bool SetVehicleEngine(int item, bool on, std::string* error);
// Another version (or kind) of it: the game makes that one in its place.
bool RecastVehicle(int item, const std::string& kind, std::string* error);
// A new one of the same in its place (a wreck replaced); the film does not change.
bool RemakeVehicle(int item, std::string* error);
// A vehicle's Explode cues (core/vehicle_cue.h): the game's Destroy at the frame, a new vehicle when the
// playhead goes back before it. One undo step each.
bool AddVehicleCue(int item, int frame, std::string* error);
bool RemoveVehicleCue(int item, int frame, std::string* error);
std::vector<VehicleCue> VehicleCuesOf(int item);
// Adding, moving and recasting refuse a place inside another of the film's vehicles (core/vehicle_kinds
// VehiclesOverlap): the game wrecks vehicles made inside each other.
struct VehicleState {
  int item = 0;
  std::string name;
  std::string kit;              // the kind's path
  std::string label;            // "M1 Abrams (Team)"
  float position[3] = {};       // the ground under its middle, as the film has it
  float heading = 0;            // degrees
  bool hidden = false;
  bool engine = true;
  ui::FilmVehicleNow now;       // as the keeper has it
};
std::vector<VehicleState> FilmVehicles();

// A vehicle's drives (core/drive.h; how they go, core/drive_plan.h), for commands; the editor edits them
// in the film itself. Each change settles the vehicle's drives (SettleDrives: in the order of their
// starts, never overlapping), makes the shot long enough for the last, and is one undo step. Refused for
// an item that is no vehicle, and for a gun (it stays where it is put).
struct DriveListing {
  int item = 0;
  std::string name;
  std::string kit;
  VehicleMover mover = VehicleMover::Ground;
  VehicleSize size;
  int fps = 60;
  DriveTiming timing;               // how its kind goes (DriveTimingOf)
  std::vector<Drive> drives;
  std::vector<DriveBlock> blocks;   // one for each drive: frames, metres, seconds
  bool track = false;               // it has a track (it has drives and is no gun, and is not held on its mark)
  bool profiled = true;             // its track was baked with the ground under every drive read
  DriveClash clash;                 // clash.frame >= 0: it holds from there (or, `still`, stays on its mark)
};
bool DriveListingOf(int item, DriveListing* out, std::string* error);
// A new drive from `start` through `points` (absolute; a flight's at the height it flies). Returns its
// index, -1 with the reason.
int AddDrive(int item, int start, const std::vector<WalkPoint>& points, std::string* error);
// The drive `index` anew (`drive` whole: points, start, curve, speed, rolling ends). Its speed is 0 (its
// kind's own) or inside its kind's range; its curve 0 to 1.
bool EditDrive(int item, int index, const Drive& drive, std::string* error);
// The speed that makes the drive `index` last `seconds` (core/drive_plan.h SpeedForSeconds).
bool SetDriveSeconds(int item, int index, double seconds, std::string* error);
// A flight's points `metres` higher (lower for less than 0); refused for a vehicle that does not fly.
// The track keeps a flight kAirClearance over the ground it read whatever the points say.
bool LiftDrive(int item, int index, float metres, std::string* error);
bool SetSpinOut(int item, int frame, std::string* error);
bool RemoveDrive(int item, int index, std::string* error);
// A drive recorded by hand (Drive::take; core/take.h KeysOfBody), put on the vehicle's track from
// `start`. Returns its index, -1 with the reason.
int AddDriveTake(int item, int start, const std::vector<BodyKey>& keys, std::string* error);
// Where the film's tracks have the vehicle at `frame`: on its track (`track`), else on its mark.
struct DrivePose {
  bool track = false;
  bool held = false;       // held where it was last clear (DriveTrack::clash) at that frame
  bool profiled = true;
  int drive = -1;          // the drive the frame is in (DriveAt); -1 for none
  VehiclePose pose;
};
bool DrivePoseAt(int item, double frame, DrivePose* out, std::string* error);
struct DriveClashes {
  bool profiled = true;
  std::vector<DriveClash> clashes;
  std::vector<DriveWarning> warnings;
};
DriveClashes DriveClashesNow();
// What the drives move through, as the director reads it (core/drive_plan.h DriveWorld): the ground
// under their paths, read on the game's thread a few dozen casts a frame, and the person's own soldier.
struct DriveGround {
  bool reading = false;     // a path's ground is being read
  size_t profiles = 0;      // paths whose ground is read
  size_t wanted = 0;        // paths whose ground is still to be read
  uint64_t casts = 0;       // casts made for them since the plugin came
  bool profiled = true;     // the tracks were baked with every path's ground
  bool has_own = false;
  float own[3] = {};        // the person's soldier, to whole metres
  bool tilt = true;
  uint64_t world_serial = 0;
  uint64_t bakes = 0;
};
DriveGround DriveGroundState();
// Vehicles lean on their drives (pitch, bank) or are kept upright: the director's switch, not saved.
void SetDriveTilt(bool on);
// Every path's ground read again (after the level changed under it).
void ReadDriveGroundAgain();
// The editor's drive tool (DirectorUi::DriveToolItem, PickedDrive): the vehicle it draws for (0: off),
// and the drive picked (false: none).
int DriveToolItem();
bool PickedDrive(int* item, int* index);
// Keyframeable Look & Speed-Ramp curves (core/look_track.h) on the current shot.
struct LookCurvesState {
  std::vector<LookKey> dof_focus;
  std::vector<LookKey> dof_blur;
  std::vector<LookKey> exposure;
  std::vector<LookKey> fade;
  std::vector<SpeedKey> speed;
  int dof_focus_actor = 0;
  float active_ramp = 1.0f;
};
LookCurvesState LookCurves();
bool SetLookCurveKey(LookChannel channel, int frame, float value, KeyEase ease, std::string* error);
bool RemoveLookCurveKey(LookChannel channel, int frame, std::string* error);
bool ClearLookCurve(bool all, LookChannel channel, std::string* error);
bool SetLookAutoFocus(int actor_item, std::string* error);
bool SetSpeedRampKey(int frame, float speed, KeyEase ease, std::string* error);
bool RemoveSpeedRampKey(int frame, std::string* error);
bool ClearSpeedRamp(std::string* error);

// The video export's frames that went out before every vehicle on a drive was read back at its pose
// (vehicles::WaitPosed timed out), and those that had any such vehicle, of the last or running export.
uint64_t VideoVehicleLag();
uint64_t VideoVehicleFrames();
// Same readback verification counts for film actors (stage::WaitMarksPosed timed out).
uint64_t VideoActorLag();
uint64_t VideoActorFrames();

// A video of the film as `settings` say (ui::Host::ExportVideo; core/export_settings.h). With no path
// it goes to Documents\BF6 Director\Videos under the time: an MP4, or a folder of PNG frames. False
// when one is being written; why the plan cannot be made is the outcome (VideoState).
bool ExportVideo(const std::string& path, const ExportSettings& settings, std::string* error);
ui::VideoNow VideoState();
void CancelVideo();

// Silent passive BC1 scrub cache state & controls.
ui::RamPreviewNow RamPreviewState();
void ClearRamPreview();
void SetRamPreviewEnabled(bool enabled);

// A still as `settings` say (ui::Host::ExportStill; core/still_settings.h). With no path it goes to
// Documents\BF6 Director\Stills under the time. False when one is being taken; how it went is the
// outcome (StillState).
bool ExportStill(const std::string& path, const StillSettings& settings, std::string* error);
ui::StillNow StillState();

// The catalog's booth, as the editor sees it.
ui::BoothNow BoothState();
// For the commands: its spot, its camera and who stands there.
struct BoothInfo {
  bool open = false;
  float spot[3] = {};
  float camera[3] = {};
  uint64_t soldier = 0;
  size_t portraits = 0;   // kinds that have one
};
BoothInfo Booth();

// Every soldier of the level, and what the director makes of it, for commands.
struct Soldier {
  uint64_t id = 0;
  int number = 0;           // 0 for the person's own
  bool player = false;      // the person's own
  bool visible = true;      // drawn now
  bool hid = false;         // not drawn because the plugin hid it
  int actor = 0;            // the film's actor it was given to; 0: none
  float position[3] = {};   // its feet
};
std::vector<Soldier> Soldiers();

}  // namespace bf6d::director
