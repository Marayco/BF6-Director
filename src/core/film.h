#pragma once

// The editor's document: a film is a list of shots, a shot holds what is in front of the
// camera and the cameras themselves. Nothing here knows about the game or about drawing.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/drive.h"
#include "core/key_ease.h"
#include "core/vehicle_cue.h"
#include "core/walk.h"

namespace bf6d {

enum class ItemKind { Actor, Vehicle, Camera, World, Light };

// The kinds of light a level has: a lamp (the game's light fixture: a ceiling tube, a lantern; it
// may fade on and off) and the four kinds of light the engine draws by themselves (spot, sphere,
// rectangle and tube).
enum class LightKind : uint8_t { Lamp, Spot, Sphere, Panel, Tube };

// What a camera sees from: where it is, the way it faces, and its lens. The angles are the
// fly camera's (core/fly_camera.h), in radians; the field of view is in degrees. As a key of a
// camera it also says how the camera comes to this view and leaves it (`ease`), which is the
// key's own: seeing the key anew keeps it.
struct CameraView {
  float position[3] = {0, 0, 0};
  float yaw = 0;
  float pitch = 0;
  float roll = 0;
  float fov = 55.0f;
  KeyEase ease = KeyEase::Smooth;
  // As a key of a camera that watches or rides an actor (Item::rig, Item::subject): where that actor
  // stood when the key was set, his feet and the way he faced (radians, core/cast.h). The camera keeps
  // the framing it had of him then, wherever the film has him later (core/camera_rig.h). A key without
  // one takes where the film has him at the key's own time. Not part of the picture: SameView leaves it
  // out.
  bool anchored = false;
  float anchor[3] = {0, 0, 0};
  float anchor_heading = 0;
};

// What a camera does about one of the film's actors (core/camera_rig.h): nothing (Own: it flies its
// keys as they are), Watch (its keys place it, its aim keeps him framed as each key framed him),
// Follow (its keys ride with him, kept to his place and facing), Eyes (it sees from about where his
// eyes are, turned with his facing).
enum class CameraRig : uint8_t { Own, Watch, Follow, Eyes };
inline constexpr int kCameraRigCount = 4;

// True when two views are the same picture: less than a millimetre and a hundredth of a
// degree apart.
bool SameView(const CameraView& a, const CameraView& b);

// Something an item does for a stretch of the shot: an animation, a move, a cue.
struct Clip {
  int start = 0;
  int length = 0;
  std::string label;
  // How much of the clip a 60th of the film shows: 1 as the game plays it. Below 1 only for the
  // stride of a walk at a gentler pace (core/walk_plan.h WithStrides); never saved.
  float rate = 1.0f;
  // The moment of the clip (60ths at its own speed) to pose now, whatever the film's time says: the
  // stride of a walk, locked to the ground he has covered (WithStrides). Negative: by the time. Never
  // saved.
  double moment = -1.0;
  // How the actor performs it, saved with the film. core/performance.h ClipMoment says what moment
  // of its cue they show at a time of the film.
  float speed = 1.0f;     // of the cue's own time a frame of the film shows (ClipSpeed): 0.5 half as fast
  bool reverse = false;   // it plays backward: from where it would end to where it begins
  int in = 0;             // where in its cue it begins, in 60ths of the cue's own time
  bool hold = false;      // a freeze frame: it shows the moment it begins at (`in`) all through
};

// The slowest and fastest a clip is played at.
inline constexpr float kSlowestClipSpeed = 0.1f;
inline constexpr float kFastestClipSpeed = 4.0f;
// A clip's speed as it is used: one that is no number or no speed is 1, one past the ends is held
// to them.
float ClipSpeed(float speed);

struct Item {
  int id = 0;
  ItemKind kind = ItemKind::Actor;
  std::string name;
  std::string detail;        // one short line: role, vehicle type, lens
  int tape = 0;              // mark-tape colour, the same in the list, the picture and the timeline
  bool hidden = false;
  bool locked = false;
  std::vector<Clip> clips;
  std::vector<int> keys;     // keyed frames, ascending, no duplicates
  std::vector<CameraView> views;   // a camera's view at each of its keys, in the order of `keys`

  // Actor and vehicle.
  float position[3] = {0, 0, 0};
  // An actor's position is its mark: the host keeps its soldier standing there. Until it is placed,
  // an actor has none.
  bool marked = false;
  float heading = 0;         // degrees; an actor's facing, kept by the host once `faced`, as its mark is
  bool faced = false;
  // The kind of soldier an actor is: the path of the kit the game dresses and arms him by
  // ("Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Assault_M01"). The host makes a soldier
  // of that kind for an actor that has none (core/cast.h PlanCast), so a film brings its actors.
  // Empty for one of the level's own soldiers taken into the film: he is never made.
  std::string kit;
  // An actor's walks, in the order of their starts and never overlapping (core/walk_plan.h
  // SettleWalks). Where he stands at any time follows from them and his mark (StandAt).
  std::vector<Walk> walks;
  // A vehicle's drives, in the order of their starts and never overlapping (core/drive_plan.h
  // SettleDrives). Where it is at any time follows from them and its mark (core/drive_plan.h
  // DriveTrack). Only a vehicle has any.
  std::vector<Drive> drives;
  // A vehicle's cues (core/vehicle_cue.h): an Explode wrecks it at its frame. In the order of their frames.
  std::vector<VehicleCue> cues;
  std::string animation;
  float speed = 1.0f;

  // Camera.
  CameraRig rig = CameraRig::Own;
  int subject = 0;           // the actor it watches or rides (an item of the shot); 0 for none
  float focal_mm = 35.0f;
  float aperture = 2.8f;
  float focus_m = 5.0f;
  float shake = 0.0f;

  // Light: one of the level's lights, found again by its kind and its place (`position`, metres),
  // switched on and off at its keys. Before its first key it is as the level has it
  // (core/light_track.h LightAt).
  LightKind light = LightKind::Lamp;
  std::vector<uint8_t> switches;   // at each of its keys, in the order of `keys`: 1 on, 0 off

  // World.
  float time_of_day = 12.0f;  // hours
  float fog = 0.0f;           // 0..1
  float time_scale = 1.0f;
  bool hud = false;
};

struct Shot {
  int id = 0;
  std::string name;
  int length = 240;          // frames
  std::string note;
  std::vector<Item> items;
};

struct Film {
  std::string title;
  int fps = 24;
  std::vector<Shot> shots;
};

// A small film to open the editor with.
Film SampleFilm();

// The film the editor starts with in the game: one timeline of ten seconds at sixty frames
// a second, and one camera with no keys yet.
Film GameFilm();

// The camera the picture is seen through: `preferred_id` when that is a camera of the shot
// and not hidden, else the first camera that is not hidden, else none (the game's own).
const Item* ViewCamera(const Shot& shot, int preferred_id);

// A camera's path is a cinematic to play from this many keys on.
constexpr size_t kCinematicKeys = 3;

// The camera a cinematic plays: one with kCinematicKeys keys or more that is not hidden. The
// selection when it is one, else the camera the picture is seen through, else the first in
// the shot. None when no camera has that many.
const Item* CinematicCamera(const Shot& shot, int selected_id);

// A film being edited: current shot, selection, playhead, and undo.
class Document {
 public:
  explicit Document(Film film);

  const Film& film() const { return state_.film; }
  const Shot& shot() const { return state_.film.shots[static_cast<size_t>(state_.shot)]; }
  int shot_index() const { return state_.shot; }
  int selected_id() const { return state_.selected; }   // 0: nothing
  const Item* selected() const;
  int playhead() const { return playhead_; }

  // Looking around. None of these is an edit.
  void SelectShot(int index);
  void Select(int item_id);
  void SetPlayhead(int frame);
  // The playhead with a part of a frame, for a film that is stepped by a clock other than its
  // own (a video export). Kept inside the shot.
  void SetTime(double frames);
  bool NextKey(int* frame) const;   // keys of the selection, or of the whole shot
  bool PrevKey(int* frame) const;

  // Edits. Each records one undo step. Consecutive edits that pass the same non-empty
  // `gesture` share a step until EndGesture(), so dragging a slider undoes in one go.
  Item* EditSelected(std::string_view label, std::string_view gesture = {});
  Item* EditItem(int item_id, std::string_view label, std::string_view gesture = {});
  Shot* EditShot(std::string_view label, std::string_view gesture = {});
  Film* EditFilm(std::string_view label, std::string_view gesture = {});
  void EndGesture();
  // Gives up the step the gesture `gesture` is making: the film is as it was before the step, and
  // what there was to redo then is there to redo again (the step's first edit had ended it). Of a
  // gesture another edit split, only the step made since that edit is given up, and what that edit
  // ended stays ended. Of one an undo or a redo cut short and the UI went on writing, the step made
  // since is given up and nothing comes back to redo (it would be the gesture's own step). False, and
  // nothing else changes, when that gesture is not under way; either way a cut of that gesture ends,
  // so the UI calls this whenever it gives a gesture up, even one an undo took away.
  bool AbandonGesture(std::string_view gesture);

  int AddShot(std::string name);                   // returns its index and goes there
  bool DuplicateShot();
  bool DeleteShot();                               // false for the last remaining shot
  // Returns its id and selects it. With a gesture, later edits of the same gesture join its
  // undo step. Without `select` the selection stays where it was (selecting ends a gesture, so an
  // item that is to be placed in the same step as it is added is added so).
  int AddItem(ItemKind kind, std::string name, std::string_view gesture = {}, bool select = true);
  // Adds `item` as it is but for an id of its own and a tape colour no other item of the shot has,
  // before the world entry, and picks it: one undo step called `label` (an actor duplicated, core/
  // actor_copy.h). Returns its id.
  int AddCopy(Item item, std::string_view label, std::string_view gesture = {});
  bool RemoveSelected();
  bool ToggleKey();                                // on the selection, at the playhead
  // Keys a camera at the playhead with what it sees: a new key, or the key there seen anew.
  bool KeyCamera(int item_id, const CameraView& view, std::string_view gesture = {});
  // The view of a camera's key at `frame`, or null when there is no such key.
  const CameraView* KeyView(int item_id, int frame) const;
  // Keys a light at the playhead on or off: a new key, or the key there switched. False, and no undo
  // step, for an item that is no light or a key that already says so.
  bool KeyLight(int item_id, bool on, std::string_view gesture = {});
  bool RemoveKey(int item_id, int frame);
  // Moves a key to another frame of the shot; a camera's key keeps its view. False when
  // there is no key at `from`, when another key is at `to`, or when it would not move.
  bool MoveKey(int item_id, int from, int to, std::string_view gesture = {});
  // Moves the keys at `frames` by `delta` frames together, each keeping its view; frames without
  // a key are skipped. They go as far as the shot lets all of them go. Returns the frames they
  // moved by: 0 when they would not move, or when one would land on a key that stays behind.
  int MoveKeys(int item_id, const std::vector<int>& frames, int delta, std::string_view gesture = {});
  // Takes the keys at `frames` away in one step. Returns how many there were.
  int RemoveKeys(int item_id, const std::vector<int>& frames);
  // How a camera comes to its keys at `frames` and leaves them. False when nothing changes: no
  // camera, no key at any of the frames, or every one eased that way already.
  bool SetKeyEase(int item_id, const std::vector<int>& frames, KeyEase ease, std::string_view gesture = {});

  // Playing. None of these is an edit. A playing film moves on by the seconds it is given
  // and stops on its last frame; playing from there starts over.
  bool playing() const { return playing_; }
  void Play();
  // Plays from `first` and stops on `last` (or on the shot's last frame, if sooner). Moving
  // the playhead past `last` while it plays lets it run on to the end of the shot.
  void PlayRange(int first, int last);
  // The cinematic: looks through CinematicCamera and plays its path once, from its first key
  // to its last. False, and nothing changes, when there is no such camera.
  bool PlayCinematic();
  // Whether the film plays, or stands paused, as the cinematic: the view flies its camera's path
  // while it plays, whichever view the person looks through. Over when it ends, is stopped, or a
  // plain Play takes its place.
  bool cinematic() const { return cinematic_; }
  // Stopped by TogglePlay, to go on from there.
  bool paused() const { return paused_; }
  // The pause key (N) and the Play/Pause button: a playing film pauses where it is; a paused one
  // goes on from there as it was playing (a cinematic as the cinematic); one stopped plays (Play).
  // Never an edit, and never anything to the world.
  void TogglePlay();
  void Stop();
  // Moves the film on by `seconds` of the clock, times the playback speed.
  void Advance(float seconds);
  // The playback speed, as host_timescale is: the film's clock runs at it, and everything the film
  // carries with it (the camera's path, the actors, the world). Not an edit and not saved.
  static constexpr float kSlowest = 0.05f;
  static constexpr float kFastest = 4.0f;
  float speed() const { return speed_; }
  void SetSpeed(float speed);
  // Whether the view is the film's camera: while it is, the view follows the camera's path at the
  // playhead, standing or playing; while it is not, the director's own camera stays where it is put
  // and only a playing film carries it along. Not saved.
  bool looking_through() const { return looking_through_; }
  void SetLookingThrough(bool on) { looking_through_ = on; }
  // The playhead in frames, with the part of a frame played since.
  double time() const { return static_cast<double>(playhead_) + fraction_; }

  bool CanUndo() const { return !undo_.empty(); }
  bool CanRedo() const { return !redo_.empty(); }
  const std::string& UndoLabel() const;
  const std::string& RedoLabel() const;
  bool Undo();
  bool Redo();

  bool dirty() const { return state_.revision != saved_revision_; }
  // Changes with every edit, undo and redo of the film (not with the playhead).
  uint64_t revision() const { return state_.revision; }
  void MarkSaved() { saved_revision_ = state_.revision; }

  // Different for every document made, and kept through its edits: a document that takes the
  // place of another in the same object (a new film, an opened one) is told apart by it. Never 0.
  uint64_t serial() const { return serial_; }

 private:
  struct State {
    Film film;
    int shot = 0;
    int selected = 0;
    uint64_t revision = 0;
  };
  struct Step {
    State state;
    std::string label;
  };

  void BeginEdit(std::string_view label, std::string_view gesture);
  // Ends the gesture under way for an undo or a redo, which the UI may go on writing (see cut_gesture_).
  void CutGesture();
  Item* FindItem(int item_id);
  void ClampView();

  State state_;
  int playhead_ = 0;
  double fraction_ = 0;
  bool playing_ = false;
  bool paused_ = false;      // stopped by TogglePlay: it goes on as it was
  bool cinematic_ = false;
  int stop_at_ = -1;         // PlayRange's last frame; -1: the shot's
  float speed_ = 1.0f;
  bool looking_through_ = false;
  int next_id_ = 1;
  uint64_t next_revision_ = 0;
  uint64_t saved_revision_ = 0;
  std::vector<Step> undo_;
  std::vector<Step> redo_;
  std::string gesture_;
  // What there was to redo when the step of the gesture under way was opened: AbandonGesture gives it
  // back. Empty while no gesture is under way.
  std::vector<Step> gesture_redo_;
  // The gesture an undo or a redo cut short. The UI goes on writing it (a vehicle turned with R is turned
  // every frame, one dragged is moved every frame), and the step it opens then finds that gesture's own
  // step to redo: that step keeps nothing for AbandonGesture to give back. Cleared by the next step of any
  // other gesture or of none, by EndGesture (Select too) and by AbandonGesture of that gesture, refused or
  // not; kept through more undos and redos.
  std::string cut_gesture_;
  uint64_t serial_ = 0;
};

}  // namespace bf6d
