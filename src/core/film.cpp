#include "core/film.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <utility>

#include "core/light_track.h"

namespace bf6d {
namespace {

constexpr int kTapeColours = 8;
constexpr size_t kUndoLimit = 200;
const std::string kNoLabel;

Item MakeItem(int id, ItemKind kind, std::string name, std::string detail, int tape) {
  Item item;
  item.id = id;
  item.kind = kind;
  item.name = std::move(name);
  item.detail = std::move(detail);
  item.tape = tape;
  return item;
}

// The first tape colour no item of the shot has; the last one when every colour is taken.
int FreeTape(const Shot& shot) {
  int tape = 0;
  for (; tape < kTapeColours - 1; ++tape) {
    const bool used = std::any_of(shot.items.begin(), shot.items.end(), [tape](const Item& item) { return item.tape == tape; });
    if (!used) break;
  }
  return tape;
}

}  // namespace

Film SampleFilm() {
  Film film;
  film.title = "First light";
  film.fps = 24;
  int id = 0;

  {
    Shot shot;
    shot.id = ++id;
    shot.name = "Going to war";
    shot.length = 288;
    shot.note = "Column moves up the street at dawn. Helicopter crosses left to right.";
    Item lead = MakeItem(++id, ItemKind::Actor, "Squad lead", "Rifleman, front of column", 0);
    lead.position[0] = 12.4f;
    lead.position[2] = -3.0f;
    lead.heading = 85.0f;
    lead.animation = "Patrol walk, rifle low";
    lead.clips = {{0, 150, "Patrol walk"}, {150, 60, "Halt, raise fist"}, {210, 78, "Move out"}};
    lead.keys = {0, 150, 210, 287};
    Item gunner = MakeItem(++id, ItemKind::Actor, "Machine gunner", "Second in column", 1);
    gunner.position[0] = 9.8f;
    gunner.position[2] = -3.4f;
    gunner.heading = 85.0f;
    gunner.animation = "Patrol walk, heavy weapon";
    gunner.clips = {{12, 160, "Patrol walk"}, {172, 116, "Take a knee"}};
    gunner.keys = {12, 172};
    Item medic = MakeItem(++id, ItemKind::Actor, "Medic", "Rear of column", 2);
    medic.position[0] = 6.9f;
    medic.position[2] = -2.7f;
    medic.heading = 80.0f;
    medic.animation = "Patrol walk, looking back";
    medic.clips = {{24, 190, "Patrol walk"}, {214, 74, "Look back"}};
    medic.keys = {24, 214};
    Item heli = MakeItem(++id, ItemKind::Vehicle, "Transport helicopter", "Flyover, 40 m", 3);
    heli.position[1] = 40.0f;
    heli.heading = 110.0f;
    heli.speed = 1.2f;
    heli.animation = "Low pass";
    heli.clips = {{96, 132, "Low pass"}};
    heli.keys = {96, 228};
    Item a_cam = MakeItem(++id, ItemKind::Camera, "A camera", "35 mm, dolly back", 4);
    a_cam.focal_mm = 35.0f;
    a_cam.aperture = 2.8f;
    a_cam.focus_m = 6.5f;
    a_cam.clips = {{0, 288, "Dolly back"}};
    a_cam.keys = {0, 120, 287};
    Item b_cam = MakeItem(++id, ItemKind::Camera, "B camera", "85 mm, handheld", 5);
    b_cam.focal_mm = 85.0f;
    b_cam.aperture = 2.0f;
    b_cam.focus_m = 14.0f;
    b_cam.shake = 0.35f;
    b_cam.clips = {{150, 90, "Push in on lead"}};
    b_cam.keys = {150, 239};
    Item world = MakeItem(++id, ItemKind::World, "World", "Dawn, light haze", 6);
    world.time_of_day = 6.25f;
    world.fog = 0.3f;
    world.keys = {0};
    shot.items = {lead, gunner, medic, heli, a_cam, b_cam, world};
    film.shots.push_back(shot);
  }
  {
    Shot shot;
    shot.id = ++id;
    shot.name = "Reloading in a panic";
    shot.length = 120;
    shot.note = "Close on hands, then the face. Rounds land close.";
    Item soldier = MakeItem(++id, ItemKind::Actor, "Rifleman", "Behind the wall", 0);
    soldier.animation = "Fumbled reload, crouched";
    soldier.clips = {{0, 40, "Fire from cover"}, {40, 64, "Fumbled reload"}, {104, 16, "Back up"}};
    soldier.keys = {0, 40, 104};
    Item cam = MakeItem(++id, ItemKind::Camera, "A camera", "50 mm, handheld", 4);
    cam.focal_mm = 50.0f;
    cam.aperture = 1.8f;
    cam.focus_m = 0.9f;
    cam.shake = 0.6f;
    cam.clips = {{0, 120, "Handheld close"}};
    cam.keys = {0, 60, 119};
    Item world = MakeItem(++id, ItemKind::World, "World", "Noon, dust", 6);
    world.fog = 0.15f;
    world.keys = {0};
    shot.items = {soldier, cam, world};
    film.shots.push_back(shot);
  }
  {
    Shot shot;
    shot.id = ++id;
    shot.name = "Giving up";
    shot.length = 192;
    shot.note = "Two men lay their rifles down. Hold on the wide.";
    Item first = MakeItem(++id, ItemKind::Actor, "First man", "Steps out of the doorway", 0);
    first.animation = "Hands up, slow walk";
    first.clips = {{0, 96, "Hands up, slow walk"}, {96, 96, "Kneel"}};
    first.keys = {0, 96};
    Item second = MakeItem(++id, ItemKind::Actor, "Second man", "Follows", 1);
    second.animation = "Drop rifle";
    second.clips = {{30, 50, "Drop rifle"}, {80, 112, "Hands on head"}};
    second.keys = {30, 80};
    Item cam = MakeItem(++id, ItemKind::Camera, "A camera", "24 mm, locked off", 4);
    cam.focal_mm = 24.0f;
    cam.aperture = 5.6f;
    cam.focus_m = 11.0f;
    cam.clips = {{0, 192, "Locked off"}};
    cam.keys = {0};
    Item world = MakeItem(++id, ItemKind::World, "World", "Late afternoon", 6);
    world.time_of_day = 17.5f;
    world.keys = {0};
    shot.items = {first, second, cam, world};
    film.shots.push_back(shot);
  }
  {
    Shot shot;
    shot.id = ++id;
    shot.name = "Jets overhead";
    shot.length = 144;
    shot.note = "Pair of jets, then the strike on the ridge.";
    Item jets = MakeItem(++id, ItemKind::Vehicle, "Jet pair", "Low and fast, north to south", 3);
    jets.speed = 2.0f;
    jets.animation = "Formation pass";
    jets.clips = {{20, 48, "Formation pass"}};
    jets.keys = {20, 68};
    Item strike = MakeItem(++id, ItemKind::Vehicle, "Air strike", "Ridge line", 7);
    strike.animation = "Impact sequence";
    strike.clips = {{76, 60, "Impact sequence"}};
    strike.keys = {76};
    Item cam = MakeItem(++id, ItemKind::Camera, "A camera", "135 mm, pan with jets", 4);
    cam.focal_mm = 135.0f;
    cam.aperture = 4.0f;
    cam.focus_m = 300.0f;
    cam.clips = {{0, 76, "Pan with jets"}, {76, 68, "Hold on ridge"}};
    cam.keys = {0, 76, 143};
    Item world = MakeItem(++id, ItemKind::World, "World", "Overcast", 6);
    world.time_of_day = 14.0f;
    world.fog = 0.2f;
    world.keys = {0};
    shot.items = {jets, strike, cam, world};
    film.shots.push_back(shot);
  }
  return film;
}

Film GameFilm() {
  Film film;
  film.fps = 60;
  Shot shot;
  shot.id = 1;
  shot.name = "Scene";
  shot.length = 600;
  shot.items.push_back(MakeItem(2, ItemKind::Camera, "Camera 1", {}, 4));
  film.shots.push_back(shot);
  return film;
}

bool SameView(const CameraView& a, const CameraView& b) {
  constexpr float kMetres = 0.001f;
  constexpr float kRadians = 0.000175f;
  constexpr float kDegrees = 0.01f;
  for (int i = 0; i < 3; ++i) {
    if (std::fabs(a.position[i] - b.position[i]) > kMetres) return false;
  }
  return std::fabs(a.yaw - b.yaw) <= kRadians && std::fabs(a.pitch - b.pitch) <= kRadians &&
         std::fabs(a.roll - b.roll) <= kRadians && std::fabs(a.fov - b.fov) <= kDegrees;
}

float ClipSpeed(float speed) {
  if (!std::isfinite(speed) || !(speed > 0.0f)) return 1.0f;
  return std::clamp(speed, kSlowestClipSpeed, kFastestClipSpeed);
}

Document::Document(Film film) {
  static std::atomic<uint64_t> made{0};
  serial_ = ++made;
  state_.film = std::move(film);
  if (state_.film.shots.empty()) {
    Shot shot;
    shot.name = "Shot 1";
    state_.film.shots.push_back(shot);
  }
  for (Shot& shot : state_.film.shots) {
    next_id_ = std::max(next_id_, shot.id + 1);
    for (const Item& item : shot.items) next_id_ = std::max(next_id_, item.id + 1);
  }
  for (Shot& shot : state_.film.shots) {
    if (shot.id == 0) shot.id = next_id_++;
    if (shot.length < 1) shot.length = 1;
    // Every key of a camera has a view, and every key of a light a switch (on, where one was lost),
    // so the lists can be walked together.
    for (Item& item : shot.items) {
      if (item.kind == ItemKind::Camera) item.views.resize(item.keys.size());
      if (item.kind == ItemKind::Light) item.switches.resize(item.keys.size(), 1);
    }
  }
}

Item* Document::FindItem(int item_id) {
  if (item_id == 0) return nullptr;
  for (Item& item : state_.film.shots[static_cast<size_t>(state_.shot)].items) {
    if (item.id == item_id) return &item;
  }
  return nullptr;
}

const Item* Document::selected() const {
  return const_cast<Document*>(this)->FindItem(state_.selected);
}

// After anything that may have changed the film under the view: the shot index, the
// selection and the playhead must still point at something that exists.
void Document::ClampView() {
  const int last = static_cast<int>(state_.film.shots.size()) - 1;
  state_.shot = std::max(0, std::min(state_.shot, last));
  if (!FindItem(state_.selected)) state_.selected = 0;
  playhead_ = std::max(0, std::min(playhead_, shot().length - 1));
}

void Document::SelectShot(int index) {
  if (index < 0 || index >= static_cast<int>(state_.film.shots.size()) || index == state_.shot) return;
  state_.shot = index;
  state_.selected = 0;
  EndGesture();
  ClampView();
}

void Document::Select(int item_id) {
  state_.selected = FindItem(item_id) ? item_id : 0;
  EndGesture();
}

void Document::SetPlayhead(int frame) {
  playhead_ = frame;
  fraction_ = 0;
  ClampView();
}

void Document::SetTime(double frames) {
  const double last = static_cast<double>(std::max(0, shot().length - 1));
  const double time = !(frames > 0.0) ? 0.0 : std::min(frames, last);
  playhead_ = static_cast<int>(time);
  fraction_ = time - static_cast<double>(playhead_);
  ClampView();
}

void Document::Play() {
  const int end = std::max(0, shot().length - 1);
  if (loop_in_ >= 0 && loop_out_ > loop_in_) {
    const int lo = std::clamp(loop_in_, 0, end);
    const int hi = std::clamp(loop_out_, lo, end);
    if (hi > lo && (playhead_ == hi || playhead_ >= end)) playhead_ = lo;
  } else if (playhead_ >= end) {
    playhead_ = 0;
  }
  fraction_ = 0;
  stop_at_ = -1;
  playing_ = true;
  paused_ = false;
  cinematic_ = false;
}

void Document::PlayRange(int first, int last) {
  SetPlayhead(first);
  stop_at_ = std::max(playhead_, last);
  playing_ = true;
  paused_ = false;
  cinematic_ = false;
}

bool Document::PlayCinematic() {
  const Item* camera = CinematicCamera(shot(), state_.selected);
  if (!camera) return false;
  const int first = camera->keys.front();
  const int last = camera->keys.back();
  Select(camera->id);
  PlayRange(first, last);
  cinematic_ = true;
  return true;
}

void Document::TogglePlay() {
  if (playing_) {
    playing_ = false;
    paused_ = true;
  } else if (paused_) {
    paused_ = false;
    playing_ = true;
  } else {
    Play();
  }
}

void Document::Stop() {
  playing_ = false;
  paused_ = false;
  cinematic_ = false;
}

void Document::SetSpeed(float speed) {
  if (!std::isfinite(speed)) return;
  speed_ = std::max(kSlowest, std::min(kFastest, speed));
}

void Document::SetLoopRange(int first, int last) {
  if (first < 0 || last <= first) {
    ClearLoopRange();
    return;
  }
  loop_in_ = first;
  loop_out_ = last;
}

void Document::ClearLoopRange() {
  loop_in_ = -1;
  loop_out_ = -1;
}

void Document::Advance(float seconds) {
  if (!playing_ || !(seconds > 0.0f)) return;
  seconds *= speed_;
  const int shot_end = std::max(0, shot().length - 1);
  if (!cinematic_ && stop_at_ < 0 && loop_in_ >= 0 && loop_out_ > loop_in_) {
    const int lo = std::clamp(loop_in_, 0, shot_end);
    const int hi = std::clamp(loop_out_, lo, shot_end);
    if (hi > lo && playhead_ <= hi) {
      const double now = time() + static_cast<double>(seconds) * std::max(1, state_.film.fps);
      if (now >= static_cast<double>(hi)) {
        const double span = static_cast<double>(hi - lo);
        const double wrapped = static_cast<double>(lo) + std::fmod(now - static_cast<double>(lo), span);
        playhead_ = static_cast<int>(wrapped);
        fraction_ = wrapped - static_cast<double>(playhead_);
        return;
      }
      playhead_ = static_cast<int>(now);
      fraction_ = now - static_cast<double>(playhead_);
      return;
    }
  }
  int last = shot_end;
  // A stretch ends on its own last frame, unless the playhead was moved on past it.
  if (stop_at_ >= 0 && playhead_ <= stop_at_) last = std::min(last, stop_at_);
  const double now = time() + static_cast<double>(seconds) * std::max(1, state_.film.fps);
  if (now >= static_cast<double>(last)) {
    playhead_ = last;
    fraction_ = 0;
    Stop();
    return;
  }
  playhead_ = static_cast<int>(now);
  fraction_ = now - static_cast<double>(playhead_);
}

bool Document::NextKey(int* frame) const {
  bool found = false;
  int best = 0;
  for (const Item& item : shot().items) {
    if (state_.selected != 0 && item.id != state_.selected) continue;
    for (const int key : item.keys) {
      if (key > playhead_ && (!found || key < best)) {
        best = key;
        found = true;
      }
    }
  }
  if (found) *frame = best;
  return found;
}

bool Document::PrevKey(int* frame) const {
  bool found = false;
  int best = 0;
  for (const Item& item : shot().items) {
    if (state_.selected != 0 && item.id != state_.selected) continue;
    for (const int key : item.keys) {
      if (key < playhead_ && (!found || key > best)) {
        best = key;
        found = true;
      }
    }
  }
  if (found) *frame = best;
  return found;
}

void Document::BeginEdit(std::string_view label, std::string_view gesture) {
  const bool same_gesture = !gesture.empty() && gesture == gesture_ && !undo_.empty();
  if (!same_gesture) {
    undo_.push_back({state_, std::string(label)});
    if (undo_.size() > kUndoLimit) undo_.erase(undo_.begin());
    // A gesture's step keeps what it ends, for AbandonGesture; any other edit ends it for good, and so
    // does the step of a gesture going on after an undo or a redo cut it (what it ends holds the
    // gesture's own step).
    const bool goes_on = !gesture.empty() && gesture == cut_gesture_;
    cut_gesture_.clear();
    gesture_redo_.clear();
    if (!gesture.empty() && !goes_on) gesture_redo_.swap(redo_);
    redo_.clear();
  }
  gesture_ = std::string(gesture);
  state_.revision = ++next_revision_;
}

Item* Document::EditSelected(std::string_view label, std::string_view gesture) {
  return EditItem(state_.selected, label, gesture);
}

Item* Document::EditItem(int item_id, std::string_view label, std::string_view gesture) {
  if (!FindItem(item_id)) return nullptr;
  BeginEdit(label, gesture);
  return FindItem(item_id);
}

Shot* Document::EditShot(std::string_view label, std::string_view gesture) {
  BeginEdit(label, gesture);
  return &state_.film.shots[static_cast<size_t>(state_.shot)];
}

Film* Document::EditFilm(std::string_view label, std::string_view gesture) {
  BeginEdit(label, gesture);
  return &state_.film;
}

void Document::EndGesture() {
  gesture_.clear();
  gesture_redo_.clear();
  cut_gesture_.clear();
}

// A gesture under way is never the one cut (a step of it cleared that), so with none under way the
// gesture an earlier undo or redo cut stays cut.
void Document::CutGesture() {
  if (!gesture_.empty()) cut_gesture_ = gesture_;
  gesture_.clear();
  gesture_redo_.clear();
}

// gesture_ names the gesture of the newest step only while nothing else has been edited since that
// step was opened (another edit, an undo, a redo or a new selection changes it), so gesture_redo_
// is what that step found.
bool Document::AbandonGesture(std::string_view gesture) {
  // The UI gives this gesture up: a cut of it ends here, whether or not anything of it is left to
  // give up, so a later gesture of the same name starts afresh.
  if (!gesture.empty() && gesture == cut_gesture_) cut_gesture_.clear();
  if (gesture.empty() || gesture != gesture_ || undo_.empty()) return false;
  state_ = std::move(undo_.back().state);
  undo_.pop_back();
  redo_ = std::move(gesture_redo_);
  gesture_redo_.clear();
  gesture_.clear();
  ClampView();
  return true;
}

int Document::AddShot(std::string name) {
  BeginEdit("Add shot", {});
  Shot shot;
  shot.id = next_id_++;
  shot.name = std::move(name);
  shot.length = 240;
  Item world = MakeItem(next_id_++, ItemKind::World, "World", "As the level is", 6);
  world.keys = {0};
  shot.items.push_back(world);
  state_.film.shots.push_back(shot);
  state_.shot = static_cast<int>(state_.film.shots.size()) - 1;
  state_.selected = 0;
  playhead_ = 0;
  return state_.shot;
}

bool Document::DuplicateShot() {
  BeginEdit("Duplicate shot", {});
  Shot copy = shot();
  copy.id = next_id_++;
  copy.name += " copy";
  std::map<int, int> copied;   // an item's id in the shot, and its copy's
  for (Item& item : copy.items) {
    const int id = next_id_++;
    copied[item.id] = id;
    item.id = id;
  }
  // A camera of the copy works with the copy of its actor (core/camera_rig.h).
  for (Item& item : copy.items) {
    if (item.subject == 0) continue;
    const auto found = copied.find(item.subject);
    item.subject = found == copied.end() ? 0 : found->second;
  }
  state_.film.shots.insert(state_.film.shots.begin() + state_.shot + 1, copy);
  ++state_.shot;
  state_.selected = 0;
  ClampView();
  return true;
}

bool Document::DeleteShot() {
  if (state_.film.shots.size() <= 1) return false;
  BeginEdit("Delete shot", {});
  state_.film.shots.erase(state_.film.shots.begin() + state_.shot);
  state_.shot = std::max(0, state_.shot - 1);
  state_.selected = 0;
  ClampView();
  return true;
}

int Document::AddItem(ItemKind kind, std::string name, std::string_view gesture, bool select) {
  BeginEdit("Add " + std::string(kind == ItemKind::Actor     ? "actor"
                                 : kind == ItemKind::Vehicle ? "vehicle"
                                 : kind == ItemKind::Camera  ? "camera"
                                 : kind == ItemKind::Light   ? "light"
                                                             : "world"),
            gesture);
  Shot& current = state_.film.shots[static_cast<size_t>(state_.shot)];
  Item item = MakeItem(next_id_++, kind, std::move(name), {}, FreeTape(current));
  // New things go in before the world entry, which stays last.
  auto where = std::find_if(current.items.begin(), current.items.end(),
                            [](const Item& other) { return other.kind == ItemKind::World; });
  if (kind == ItemKind::World) where = current.items.end();
  const int id = item.id;
  current.items.insert(where, std::move(item));
  if (select) state_.selected = id;
  return id;
}

int Document::AddCopy(Item item, std::string_view label, std::string_view gesture) {
  BeginEdit(label, gesture);
  Shot& current = state_.film.shots[static_cast<size_t>(state_.shot)];
  item.id = next_id_++;
  item.tape = FreeTape(current);
  auto where = std::find_if(current.items.begin(), current.items.end(),
                            [](const Item& other) { return other.kind == ItemKind::World; });
  if (item.kind == ItemKind::World) where = current.items.end();
  const int id = item.id;
  current.items.insert(where, std::move(item));
  state_.selected = id;
  return id;
}

bool Document::RemoveSelected() {
  if (!FindItem(state_.selected)) return false;
  BeginEdit("Remove " + FindItem(state_.selected)->name, {});
  Shot& current = state_.film.shots[static_cast<size_t>(state_.shot)];
  const int id = state_.selected;
  current.items.erase(std::remove_if(current.items.begin(), current.items.end(),
                                     [id](const Item& item) { return item.id == id; }),
                      current.items.end());
  state_.selected = 0;
  return true;
}

bool Document::ToggleKey() {
  const Item* current = FindItem(state_.selected);
  if (!current) return false;
  if (std::binary_search(current->keys.begin(), current->keys.end(), playhead_)) {
    return RemoveKey(state_.selected, playhead_);
  }
  // A light's key is the other state than the film has it in there: off where it asks nothing yet.
  const uint8_t switched = current->kind == ItemKind::Light && LightAt(*current, playhead_) == 0 ? 1 : 0;
  BeginEdit("Add key", {});
  Item* item = FindItem(state_.selected);
  const auto at = std::upper_bound(item->keys.begin(), item->keys.end(), playhead_);
  const auto index = at - item->keys.begin();
  item->keys.insert(at, playhead_);
  if (item->kind == ItemKind::Camera) item->views.insert(item->views.begin() + index, CameraView{});
  if (item->kind == ItemKind::Light) item->switches.insert(item->switches.begin() + index, switched);
  return true;
}

bool Document::KeyLight(int item_id, bool on, std::string_view gesture) {
  const Item* current = FindItem(item_id);
  if (!current || current->kind != ItemKind::Light) return false;
  const auto found = std::lower_bound(current->keys.begin(), current->keys.end(), playhead_);
  const size_t index = static_cast<size_t>(found - current->keys.begin());
  const bool present = found != current->keys.end() && *found == playhead_;
  const uint8_t value = on ? 1 : 0;
  if (present && index < current->switches.size() && current->switches[index] == value) return false;
  BeginEdit(on ? "Light on" : "Light off", gesture);
  Item* item = FindItem(item_id);
  item->switches.resize(item->keys.size(), 1);
  if (present) {
    item->switches[index] = value;
  } else {
    item->keys.insert(item->keys.begin() + static_cast<std::ptrdiff_t>(index), playhead_);
    item->switches.insert(item->switches.begin() + static_cast<std::ptrdiff_t>(index), value);
  }
  return true;
}

bool Document::KeyCamera(int item_id, const CameraView& view, std::string_view gesture) {
  const Item* current = FindItem(item_id);
  if (!current || current->kind != ItemKind::Camera) return false;
  const bool present = std::binary_search(current->keys.begin(), current->keys.end(), playhead_);
  BeginEdit(present ? "Update key" : "Add key", gesture);
  Item* item = FindItem(item_id);
  const auto at = std::lower_bound(item->keys.begin(), item->keys.end(), playhead_);
  const auto index = at - item->keys.begin();
  if (present) {
    CameraView& seen = item->views[static_cast<size_t>(index)];
    const KeyEase ease = seen.ease;      // the key's own: seen anew, it is come to and left as before
    seen = view;
    seen.ease = ease;
  } else {
    item->keys.insert(at, playhead_);
    item->views.insert(item->views.begin() + index, view);
  }
  return true;
}

const CameraView* Document::KeyView(int item_id, int frame) const {
  const Item* item = const_cast<Document*>(this)->FindItem(item_id);
  if (!item || item->kind != ItemKind::Camera) return nullptr;
  const auto at = std::lower_bound(item->keys.begin(), item->keys.end(), frame);
  if (at == item->keys.end() || *at != frame) return nullptr;
  const size_t index = static_cast<size_t>(at - item->keys.begin());
  return index < item->views.size() ? &item->views[index] : nullptr;
}

bool Document::RemoveKey(int item_id, int frame) {
  const Item* current = FindItem(item_id);
  if (!current || !std::binary_search(current->keys.begin(), current->keys.end(), frame)) return false;
  BeginEdit("Remove key", {});
  Item* item = FindItem(item_id);
  const auto at = std::lower_bound(item->keys.begin(), item->keys.end(), frame);
  const auto index = at - item->keys.begin();
  item->keys.erase(at);
  if (item->kind == ItemKind::Camera) item->views.erase(item->views.begin() + index);
  if (item->kind == ItemKind::Light && static_cast<size_t>(index) < item->switches.size()) {
    item->switches.erase(item->switches.begin() + index);
  }
  return true;
}

bool Document::MoveKey(int item_id, int from, int to, std::string_view gesture) {
  const Item* current = FindItem(item_id);
  if (!current || !std::binary_search(current->keys.begin(), current->keys.end(), from)) return false;
  to = std::max(0, std::min(to, shot().length - 1));
  if (to == from || std::binary_search(current->keys.begin(), current->keys.end(), to)) return false;
  BeginEdit("Move key", gesture);
  Item* item = FindItem(item_id);
  const bool camera = item->kind == ItemKind::Camera;
  const bool light = item->kind == ItemKind::Light;
  if (light) item->switches.resize(item->keys.size(), 1);
  const auto old_index = std::lower_bound(item->keys.begin(), item->keys.end(), from) - item->keys.begin();
  CameraView view;
  uint8_t switched = 1;
  if (camera) {
    view = item->views[static_cast<size_t>(old_index)];
    item->views.erase(item->views.begin() + old_index);
  }
  if (light) {
    switched = item->switches[static_cast<size_t>(old_index)];
    item->switches.erase(item->switches.begin() + old_index);
  }
  item->keys.erase(item->keys.begin() + old_index);
  const auto at = std::lower_bound(item->keys.begin(), item->keys.end(), to);
  const auto index = at - item->keys.begin();
  item->keys.insert(at, to);
  if (camera) item->views.insert(item->views.begin() + index, view);
  if (light) item->switches.insert(item->switches.begin() + index, switched);
  return true;
}

int Document::MoveKeys(int item_id, const std::vector<int>& frames, int delta, std::string_view gesture) {
  const Item* current = FindItem(item_id);
  if (!current || delta == 0) return 0;
  const auto asked = [&frames](int frame) { return std::find(frames.begin(), frames.end(), frame) != frames.end(); };
  int first = -1, last = -1, count = 0;                 // the first and the last key that moves
  for (const int key : current->keys) {
    if (!asked(key)) continue;
    if (first < 0) first = key;
    last = key;
    ++count;
  }
  if (count == 0) return 0;
  // Together, as far as the shot lets all of them go.
  delta = std::max(-first, std::min(delta, std::max(0, shot().length - 1 - last)));
  if (delta == 0) return 0;
  // A key that stays behind keeps its frame to itself.
  for (const int key : current->keys) {
    if (!asked(key) && asked(key - delta) && std::binary_search(current->keys.begin(), current->keys.end(), key - delta)) {
      return 0;
    }
  }
  BeginEdit(count == 1 ? "Move key" : "Move keys", gesture);
  Item* item = FindItem(item_id);
  const bool camera = item->kind == ItemKind::Camera;
  const bool light = item->kind == ItemKind::Light;
  if (light) item->switches.resize(item->keys.size(), 1);
  struct Key {
    int frame;
    CameraView view;
    uint8_t switched;
  };
  std::vector<Key> keys;
  keys.reserve(item->keys.size());
  for (size_t i = 0; i < item->keys.size(); ++i) {
    const int frame = item->keys[i];
    keys.push_back({asked(frame) ? frame + delta : frame, camera && i < item->views.size() ? item->views[i] : CameraView{},
                    light ? item->switches[i] : uint8_t{1}});
  }
  std::stable_sort(keys.begin(), keys.end(), [](const Key& a, const Key& b) { return a.frame < b.frame; });
  for (size_t i = 0; i < keys.size(); ++i) {
    item->keys[i] = keys[i].frame;
    if (camera && i < item->views.size()) item->views[i] = keys[i].view;
    if (light) item->switches[i] = keys[i].switched;
  }
  return delta;
}

int Document::RemoveKeys(int item_id, const std::vector<int>& frames) {
  const Item* current = FindItem(item_id);
  if (!current) return 0;
  const auto asked = [&frames](int frame) { return std::find(frames.begin(), frames.end(), frame) != frames.end(); };
  const int count = static_cast<int>(std::count_if(current->keys.begin(), current->keys.end(), asked));
  if (count == 0) return 0;
  BeginEdit(count == 1 ? "Remove key" : "Remove keys", {});
  Item* item = FindItem(item_id);
  const bool camera = item->kind == ItemKind::Camera;
  const bool light = item->kind == ItemKind::Light;
  if (light) item->switches.resize(item->keys.size(), 1);
  size_t kept = 0;
  for (size_t i = 0; i < item->keys.size(); ++i) {
    if (asked(item->keys[i])) continue;
    item->keys[kept] = item->keys[i];
    if (camera && i < item->views.size() && kept < item->views.size()) item->views[kept] = item->views[i];
    if (light) item->switches[kept] = item->switches[i];
    ++kept;
  }
  item->keys.resize(kept);
  if (camera) item->views.resize(kept);
  if (light) item->switches.resize(kept);
  return count;
}

bool Document::SetKeyEase(int item_id, const std::vector<int>& frames, KeyEase ease, std::string_view gesture) {
  const Item* current = FindItem(item_id);
  if (!current || current->kind != ItemKind::Camera) return false;
  std::vector<size_t> changed;
  for (size_t i = 0; i < current->keys.size() && i < current->views.size(); ++i) {
    if (current->views[i].ease == ease) continue;
    if (std::find(frames.begin(), frames.end(), current->keys[i]) != frames.end()) changed.push_back(i);
  }
  if (changed.empty()) return false;
  BeginEdit(changed.size() == 1 ? "Ease key" : "Ease keys", gesture);
  Item* item = FindItem(item_id);
  for (const size_t index : changed) item->views[index].ease = ease;
  return true;
}

const std::string& Document::UndoLabel() const { return undo_.empty() ? kNoLabel : undo_.back().label; }
const std::string& Document::RedoLabel() const { return redo_.empty() ? kNoLabel : redo_.back().label; }

bool Document::Undo() {
  if (undo_.empty()) return false;
  Step step = std::move(undo_.back());
  undo_.pop_back();
  redo_.push_back({std::move(state_), step.label});
  state_ = std::move(step.state);
  CutGesture();
  ClampView();
  return true;
}

bool Document::Redo() {
  if (redo_.empty()) return false;
  Step step = std::move(redo_.back());
  redo_.pop_back();
  undo_.push_back({std::move(state_), step.label});
  state_ = std::move(step.state);
  CutGesture();
  ClampView();
  return true;
}

const Item* ViewCamera(const Shot& shot, int preferred_id) {
  const Item* first = nullptr;
  for (const Item& item : shot.items) {
    if (item.kind != ItemKind::Camera || item.hidden) continue;
    if (item.id == preferred_id) return &item;
    if (!first) first = &item;
  }
  return first;
}

const Item* CinematicCamera(const Shot& shot, int selected_id) {
  const auto has_path = [](const Item& item) {
    return item.kind == ItemKind::Camera && !item.hidden && item.keys.size() >= kCinematicKeys;
  };
  // The selection, when it is a camera, is the camera seen through.
  if (const Item* seen = ViewCamera(shot, selected_id); seen && has_path(*seen)) return seen;
  for (const Item& item : shot.items) {
    if (has_path(item)) return &item;
  }
  return nullptr;
}

}  // namespace bf6d
