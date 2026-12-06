#pragma once

// The editor's document: a film is a list of shots, a shot holds what is in front of the
// camera and the cameras themselves. Nothing here knows about the game or about drawing.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bf6d {

enum class ItemKind { Actor, Vehicle, Camera, World };

// Something an item does for a stretch of the shot: an animation, a move, a cue.
struct Clip {
  int start = 0;
  int length = 0;
  std::string label;
};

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

  // Actor and vehicle.
  float position[3] = {0, 0, 0};
  float heading = 0;         // degrees
  std::string animation;
  float speed = 1.0f;

  // Camera.
  float focal_mm = 35.0f;
  float aperture = 2.8f;
  float focus_m = 5.0f;
  float shake = 0.0f;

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

// The camera the picture is seen through: `preferred_id` when that is a camera of the shot
// and not hidden, else the first camera that is not hidden, else none (the game's own).
const Item* ViewCamera(const Shot& shot, int preferred_id);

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
  bool NextKey(int* frame) const;   // keys of the selection, or of the whole shot
  bool PrevKey(int* frame) const;

  // Edits. Each records one undo step. Consecutive edits that pass the same non-empty
  // `gesture` share a step until EndGesture(), so dragging a slider undoes in one go.
  Item* EditSelected(std::string_view label, std::string_view gesture = {});
  Item* EditItem(int item_id, std::string_view label, std::string_view gesture = {});
  Shot* EditShot(std::string_view label, std::string_view gesture = {});
  Film* EditFilm(std::string_view label, std::string_view gesture = {});
  void EndGesture();

  int AddShot(std::string name);                   // returns its index and goes there
  bool DuplicateShot();
  bool DeleteShot();                               // false for the last remaining shot
  int AddItem(ItemKind kind, std::string name);    // returns its id and selects it
  bool RemoveSelected();
  bool ToggleKey();                                // on the selection, at the playhead

  bool CanUndo() const { return !undo_.empty(); }
  bool CanRedo() const { return !redo_.empty(); }
  const std::string& UndoLabel() const;
  const std::string& RedoLabel() const;
  bool Undo();
  bool Redo();

  bool dirty() const { return state_.revision != saved_revision_; }
  void MarkSaved() { saved_revision_ = state_.revision; }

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
  Item* FindItem(int item_id);
  void ClampView();

  State state_;
  int playhead_ = 0;
  int next_id_ = 1;
  uint64_t next_revision_ = 0;
  uint64_t saved_revision_ = 0;
  std::vector<Step> undo_;
  std::vector<Step> redo_;
  std::string gesture_;
};

}  // namespace bf6d
