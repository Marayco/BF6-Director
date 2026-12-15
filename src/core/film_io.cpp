#include "core/film_io.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <set>
#include <utility>
#include <vector>

#include "core/camera_rig.h"
#include "core/json.h"
#include "core/light_track.h"
#include "core/walk_plan.h"

namespace bf6d {
namespace {

using json::Value;

constexpr const char* kFormat = "bf6-director-film";
constexpr int kVersion = 1;
constexpr int kDefaultFps = 60;   // the game's rate, as GameFilm has it
constexpr int kMostFps = 240;

const std::vector<Value> kNoValues;

const char* KindName(ItemKind kind) {
  if (kind == ItemKind::Vehicle) return "vehicle";
  if (kind == ItemKind::Camera) return "camera";
  if (kind == ItemKind::World) return "world";
  if (kind == ItemKind::Light) return "light";
  return "actor";
}

bool KindFromName(const std::string& name, ItemKind* kind) {
  for (const ItemKind known : {ItemKind::Actor, ItemKind::Vehicle, ItemKind::Camera, ItemKind::World, ItemKind::Light}) {
    if (name == KindName(known)) {
      *kind = known;
      return true;
    }
  }
  return false;
}

// Writing.

Value Numbers(const float* values, size_t count) {
  Value list = Value::Array();
  for (size_t i = 0; i < count; ++i) list.Push(Value::Number(values[i]));
  return list;
}

Value ViewValue(const CameraView& view) {
  Value out = Value::Object();
  out.Set("position", Numbers(view.position, 3));
  out.Set("yaw", Value::Number(view.yaw));
  out.Set("pitch", Value::Number(view.pitch));
  out.Set("roll", Value::Number(view.roll));
  out.Set("fov", Value::Number(view.fov));
  out.Set("ease", Value::String(KeyEaseName(view.ease)));
  // Where its camera's actor stood when it was set (core/camera_rig.h): [x, y, z, heading]. A view
  // without one is written as views were before.
  if (view.anchored) {
    const float anchor[4] = {view.anchor[0], view.anchor[1], view.anchor[2], view.anchor_heading};
    out.Set("anchor", Numbers(anchor, 4));
  }
  return out;
}

// A take's keys, [seconds, x, y, z, heading] each.
Value BodyKeysValue(const std::vector<BodyKey>& take) {
  Value keys = Value::Array();
  for (const BodyKey& key : take) {
    const float numbers[5] = {key.seconds, key.place[0], key.place[1], key.place[2], key.heading};
    keys.Push(Numbers(numbers, 5));
  }
  return keys;
}

// An actor's walks: [{"start": frame, "gait": "walk" | "run" | "crouch", "points": [[x, y, z], ...]}, ...], with
// "curve" (0 to 1) and "pace" (a share of the gait's speed) where they are not a straight walk at the
// gait's own pace.
Value WalksValue(const std::vector<Walk>& walks) {
  Value list = Value::Array();
  for (const Walk& walk : walks) {
    Value entry = Value::Object();
    entry.Set("start", Value::Number(walk.start));
    // A take: its name and its keys, [seconds, x, y, z, heading] each.
    if (!walk.take.empty()) {
      entry.Set("name", Value::String(walk.name));
      entry.Set("take", BodyKeysValue(walk.take));
      list.Push(std::move(entry));
      continue;
    }
    entry.Set("gait", Value::String(GaitName(walk.gait)));
    if (!walk.gait_keys.empty()) {
      Value keys = Value::Array();
      for (const GaitKey& key : walk.gait_keys) {
        Value one = Value::Object();
        one.Set("at", Value::Number(key.at));
        one.Set("gait", Value::String(GaitName(key.gait)));
        keys.Push(std::move(one));
      }
      entry.Set("gait_keys", std::move(keys));
    }
    if (walk.curve != 0.0f) entry.Set("curve", Value::Number(walk.curve));
    if (walk.pace != 1.0f) entry.Set("pace", Value::Number(walk.pace));
    Value points = Value::Array();
    for (const WalkPoint& point : walk.points) points.Push(Numbers(point.data(), point.size()));
    entry.Set("points", std::move(points));
    list.Push(std::move(entry));
  }
  return list;
}

// A vehicle's drives: [{"start": frame, "points": [[x, y, z], ...], "curve": 0 to 1, "speed": m/s (0: its
// kind's own), "rolling_start": bool, "rolling_end": bool}, ...]; one recorded by hand as its name and
// keys only, as a walk's take is.
Value DrivesValue(const std::vector<Drive>& drives) {
  Value list = Value::Array();
  for (const Drive& drive : drives) {
    Value entry = Value::Object();
    entry.Set("start", Value::Number(drive.start));
    if (!drive.take.empty()) {
      entry.Set("name", Value::String(drive.name));
      entry.Set("take", BodyKeysValue(drive.take));
      list.Push(std::move(entry));
      continue;
    }
    Value points = Value::Array();
    for (const WalkPoint& point : drive.points) points.Push(Numbers(point.data(), point.size()));
    entry.Set("points", std::move(points));
    entry.Set("curve", Value::Number(drive.curve));
    entry.Set("speed", Value::Number(drive.speed));
    entry.Set("rolling_start", Value::Bool(drive.rolling_start));
    entry.Set("rolling_end", Value::Bool(drive.rolling_end));
    list.Push(std::move(entry));
  }
  return list;
}

// A vehicle's cues: [{"frame": n, "kind": "explode"}, ...].
Value CuesValue(const std::vector<VehicleCue>& cues) {
  Value list = Value::Array();
  for (const VehicleCue& cue : cues) {
    Value entry = Value::Object();
    entry.Set("frame", Value::Number(cue.frame));
    entry.Set("kind", Value::String(VehicleCueName(cue.kind)));
    list.Push(std::move(entry));
  }
  return list;
}

Value ItemValue(const Item& item) {
  Value out = Value::Object();
  out.Set("id", Value::Number(item.id));
  out.Set("kind", Value::String(KindName(item.kind)));
  out.Set("name", Value::String(item.name));
  out.Set("detail", Value::String(item.detail));
  out.Set("tape", Value::Number(item.tape));
  out.Set("hidden", Value::Bool(item.hidden));
  out.Set("locked", Value::Bool(item.locked));
  Value keys = Value::Array();
  for (const int key : item.keys) keys.Push(Value::Number(key));
  out.Set("keys", std::move(keys));
  Value views = Value::Array();
  for (const CameraView& view : item.views) views.Push(ViewValue(view));
  out.Set("views", std::move(views));
  // A camera that works with an actor (core/camera_rig.h): how, and whom. One of its own with none is
  // written as cameras were before.
  if (item.kind == ItemKind::Camera) {
    if (item.rig != CameraRig::Own) out.Set("rig", Value::String(CameraRigName(item.rig)));
    if (item.subject != 0) out.Set("subject", Value::Number(item.subject));
  }
  // A light: which kind of the level's lights it is, and its switch at each key (1 on, 0 off).
  if (item.kind == ItemKind::Light) {
    out.Set("light", Value::String(LightKindName(item.light)));
    Value switches = Value::Array();
    for (size_t i = 0; i < item.keys.size(); ++i) {
      switches.Push(Value::Number(i < item.switches.size() && item.switches[i] == 0 ? 0 : 1));
    }
    out.Set("switches", std::move(switches));
  }
  Value clips = Value::Array();
  for (const Clip& clip : item.clips) {
    Value entry = Value::Object();
    entry.Set("start", Value::Number(clip.start));
    entry.Set("length", Value::Number(clip.length));
    entry.Set("label", Value::String(clip.label));
    // How it is performed, only what is not as the game plays it: a plain clip is written as clips
    // were before they had any of it.
    if (ClipSpeed(clip.speed) != 1.0f) entry.Set("speed", Value::Number(ClipSpeed(clip.speed)));
    if (clip.reverse) entry.Set("reverse", Value::Bool(true));
    if (clip.in > 0) entry.Set("in", Value::Number(clip.in));
    if (clip.hold) entry.Set("hold", Value::Bool(true));
    clips.Push(std::move(entry));
  }
  out.Set("clips", std::move(clips));
  out.Set("position", Numbers(item.position, 3));
  out.Set("marked", Value::Bool(item.marked));
  out.Set("heading", Value::Number(item.heading));
  out.Set("faced", Value::Bool(item.faced));
  if (item.kind == ItemKind::Actor) {
    if (item.aim_target > 0) out.Set("aim_target", Value::Number(item.aim_target));
    if (item.aim_has_point) out.Set("aim_point", Numbers(item.aim_point, 3));
    // Only an actor with a weapon of the director's choosing writes it.
    if (!item.weapon.empty()) out.Set("weapon", Value::String(item.weapon));
  }
  out.Set("kit", Value::String(item.kit));
  // Only an item that has walks writes them: a film without any is written as before walks were.
  if (!item.walks.empty()) out.Set("walks", WalksValue(item.walks));
  // The same for drives: a film without any is written as before drives were.
  if (!item.drives.empty()) out.Set("drives", DrivesValue(item.drives));
  if (!item.cues.empty()) out.Set("cues", CuesValue(item.cues));
  // Written only switched off: a film of on engines is written as before engines were.
  if (item.spin_out >= 0) out.Set("spin_out", Value::Number(item.spin_out));
  if (!item.engine) out.Set("engine", Value::Bool(false));
  out.Set("animation", Value::String(item.animation));
  out.Set("speed", Value::Number(item.speed));
  out.Set("focal_mm", Value::Number(item.focal_mm));
  out.Set("aperture", Value::Number(item.aperture));
  out.Set("focus_m", Value::Number(item.focus_m));
  out.Set("shake", Value::Number(item.shake));
  out.Set("time_of_day", Value::Number(item.time_of_day));
  out.Set("fog", Value::Number(item.fog));
  out.Set("time_scale", Value::Number(item.time_scale));
  out.Set("hud", Value::Bool(item.hud));
  return out;
}

Value LookKeysValue(const std::vector<LookKey>& keys) {
  Value list = Value::Array();
  for (const LookKey& k : keys) {
    Value one = Value::Object();
    one.Set("frame", Value::Number(k.frame));
    one.Set("value", Value::Number(k.value));
    if (k.ease != KeyEase::Smooth) one.Set("ease", Value::String(KeyEaseName(k.ease)));
    list.Push(std::move(one));
  }
  return list;
}

Value SpeedKeysValue(const std::vector<SpeedKey>& keys) {
  Value list = Value::Array();
  for (const SpeedKey& k : keys) {
    Value one = Value::Object();
    one.Set("frame", Value::Number(k.frame));
    one.Set("speed", Value::Number(k.speed));
    if (k.ease != KeyEase::Smooth) one.Set("ease", Value::String(KeyEaseName(k.ease)));
    list.Push(std::move(one));
  }
  return list;
}

Value ShotValue(const Shot& shot) {
  Value out = Value::Object();
  out.Set("id", Value::Number(shot.id));
  out.Set("name", Value::String(shot.name));
  out.Set("length", Value::Number(shot.length));
  out.Set("note", Value::String(shot.note));
  Value entries = Value::Array();
  for (const Item& item : shot.items) entries.Push(ItemValue(item));
  out.Set("items", std::move(entries));
  const bool has_look = !shot.dof_focus_keys.empty() || !shot.dof_blur_keys.empty() ||
                        !shot.exposure_keys.empty() || !shot.fade_keys.empty();
  if (has_look) {
    Value look = Value::Object();
    if (!shot.dof_focus_keys.empty()) look.Set("dof-focus", LookKeysValue(shot.dof_focus_keys));
    if (!shot.dof_blur_keys.empty()) look.Set("dof-blur", LookKeysValue(shot.dof_blur_keys));
    if (!shot.exposure_keys.empty()) look.Set("exposure", LookKeysValue(shot.exposure_keys));
    if (!shot.fade_keys.empty()) look.Set("fade", LookKeysValue(shot.fade_keys));
    out.Set("look_keys", std::move(look));
  }
  if (!shot.speed_keys.empty()) out.Set("speed_keys", SpeedKeysValue(shot.speed_keys));
  if (shot.dof_focus_actor > 0) out.Set("dof_focus_actor", Value::Number(shot.dof_focus_actor));
  return out;
}

// Reading.

// A number for a float field: `fallback` when it is not a number, or not one a float can hold.
// Null is how the writer gives a number that was not finite.
float ToFloat(const Value* value, float fallback) {
  if (!value || !value->is_number()) return fallback;
  const double number = value->as_number();
  constexpr float kMost = std::numeric_limits<float>::max();
  if (std::fabs(number) <= static_cast<double>(kMost)) return static_cast<float>(number);
  // The largest float, written with nine digits, reads back a hair past it. Up to where a float
  // would round to infinity, the number is that float; beyond, it is no float at all.
  const double rounds_to_infinity = std::ldexp(1.0, 128) - std::ldexp(1.0, 103);
  if (std::fabs(number) < rounds_to_infinity) return number < 0 ? -kMost : kMost;
  return fallback;
}

float FloatField(const Value& object, std::string_view key, float fallback) {
  return ToFloat(object.Find(key), fallback);
}

int IntField(const Value& object, std::string_view key, int fallback) {
  const Value* value = object.Find(key);
  return value ? value->as_int(fallback) : fallback;
}

bool BoolField(const Value& object, std::string_view key, bool fallback) {
  const Value* value = object.Find(key);
  return value ? value->as_bool(fallback) : fallback;
}

std::string TextField(const Value& object, std::string_view key) {
  const Value* value = object.Find(key);
  return value ? value->as_string() : std::string();
}

// The items of a field that is an array; none when it is missing or something else.
const std::vector<Value>& ListField(const Value& object, std::string_view key) {
  const Value* value = object.Find(key);
  return value ? value->items() : kNoValues;
}

// [x, y, z]: a part that is missing, or not a number a float can hold, is 0.
void ReadXyz(const Value& object, std::string_view key, float* xyz) {
  const std::vector<Value>& parts = ListField(object, key);
  for (size_t i = 0; i < 3; ++i) xyz[i] = i < parts.size() ? ToFloat(&parts[i], 0.0f) : 0.0f;
}

CameraView ReadView(const Value& object) {
  const CameraView defaults{};
  CameraView view;
  ReadXyz(object, "position", view.position);
  view.yaw = FloatField(object, "yaw", defaults.yaw);
  view.pitch = FloatField(object, "pitch", defaults.pitch);
  view.roll = FloatField(object, "roll", defaults.roll);
  view.fov = FloatField(object, "fov", defaults.fov);
  // An ease this version does not know, or none at all (a film from before keys had one), is
  // flown as keys always were.
  const Value* ease = object.Find("ease");
  if (ease && ease->is_string()) KeyEaseFromName(ease->as_string(), &view.ease);
  // Where its actor stood: four numbers, or none.
  const std::vector<Value>& anchor = ListField(object, "anchor");
  if (anchor.size() == 4 && std::all_of(anchor.begin(), anchor.end(), [](const Value& v) { return v.is_number(); })) {
    view.anchored = true;
    for (int i = 0; i < 3; ++i) view.anchor[i] = ToFloat(&anchor[static_cast<size_t>(i)], 0.0f);
    view.anchor_heading = ToFloat(&anchor[3], 0.0f);
  }
  return view;
}

Clip ReadClip(const Value& object) {
  const Clip defaults{};
  Clip clip;
  clip.start = IntField(object, "start", defaults.start);
  clip.length = IntField(object, "length", defaults.length);
  clip.label = TextField(object, "label");
  clip.speed = ClipSpeed(FloatField(object, "speed", defaults.speed));
  clip.reverse = BoolField(object, "reverse", defaults.reverse);
  clip.in = std::max(0, IntField(object, "in", defaults.in));
  clip.hold = BoolField(object, "hold", defaults.hold);
  return clip;
}

// The points of a walk or a drive: what is not a list is left out; a point short of three numbers is
// made up with 0.
std::vector<WalkPoint> ReadPoints(const Value& entry) {
  std::vector<WalkPoint> points;
  for (const Value& point : ListField(entry, "points")) {
    if (!point.is_array()) continue;
    const std::vector<Value>& parts = point.items();
    WalkPoint xyz{};
    for (size_t i = 0; i < xyz.size(); ++i) xyz[i] = i < parts.size() ? ToFloat(&parts[i], 0.0f) : 0.0f;
    points.push_back(xyz);
  }
  return points;
}

// A take of a walk or a drive: keys of five numbers, each after the one before. False when it has fewer
// than two: then it is no take, and no walk or drive at all.
bool ReadTake(const Value& entry, std::vector<BodyKey>* take, std::string* name) {
  for (const Value& key : ListField(entry, "take")) {
    if (!key.is_array() || key.items().size() != 5) continue;
    const std::vector<Value>& parts = key.items();
    if (!std::all_of(parts.begin(), parts.end(), [](const Value& v) { return v.is_number(); })) continue;
    BodyKey body;
    body.seconds = ToFloat(&parts[0], 0.0f);
    for (int i = 0; i < 3; ++i) body.place[i] = ToFloat(&parts[1 + i], 0.0f);
    body.heading = ToFloat(&parts[4], 0.0f);
    if (!take->empty() && !(body.seconds > take->back().seconds)) continue;
    take->push_back(body);
  }
  if (take->size() < 2) return false;
  if (const Value* text = entry.Find("name"); text && text->is_string()) *name = text->as_string();
  return true;
}

// An actor's walks, by their starts (none before frame 0), each walking unless it says it runs. What
// is not a walk is left out, and of a walk's points what is not a list; a point short of three numbers
// is made up with 0. Walks that overlap are kept as they are: the editor settles them (walk_plan.h).
void ReadWalks(const Value& object, Item* item) {
  for (const Value& entry : ListField(object, "walks")) {
    if (!entry.is_object()) continue;
    Walk walk;
    walk.start = std::max(0, IntField(entry, "start", 0));
    if (const Value* gait = entry.Find("gait"); gait && gait->is_string()) GaitFromName(gait->as_string(), &walk.gait);
    for (const Value& key : ListField(entry, "gait_keys")) {
      if (!key.is_object()) continue;
      GaitKey one;
      one.at = std::max(1, IntField(key, "at", 1));
      const Value* name = key.Find("gait");
      if (!name || !name->is_string() || !GaitFromName(name->as_string(), &one.gait)) continue;
      walk.gait_keys.push_back(one);
    }
    SettleGaitKeys(&walk.gait_keys);
    walk.curve = std::clamp(ToFloat(entry.Find("curve"), 0.0f), 0.0f, 1.0f);
    walk.pace = std::clamp(ToFloat(entry.Find("pace"), 1.0f), 0.4f, 1.0f);   // walk_plan.h kSlowestPace, kFastestPace
    walk.points = ReadPoints(entry);
    if (entry.Find("take") && !ReadTake(entry, &walk.take, &walk.name)) continue;
    item->walks.push_back(std::move(walk));
  }
  std::stable_sort(item->walks.begin(), item->walks.end(), [](const Walk& a, const Walk& b) { return a.start < b.start; });
}

// The fastest a drive may say it goes, in metres a second: past the fastest kind's (a jet's 300), so that
// a file never asks the impossible of a kind that may come later (core/drive_plan.h DriveSpeed holds each
// kind to its own range).
constexpr float kMostDriveSpeed = 400.0f;

// A vehicle's drives, as an actor's walks are read: by their starts (none before frame 0), what is not a
// drive left out, the curve inside 0..1 (a new drive's when it is no number), the speed inside 0..
// kMostDriveSpeed (0, its kind's own, when it is no number). Drives that overlap are kept as they are:
// the editor settles them (core/drive_plan.h SettleDrives).
void ReadDrives(const Value& object, Item* item) {
  for (const Value& entry : ListField(object, "drives")) {
    if (!entry.is_object()) continue;
    Drive drive;
    drive.start = std::max(0, IntField(entry, "start", 0));
    drive.points = ReadPoints(entry);
    drive.curve = std::clamp(ToFloat(entry.Find("curve"), kDriveCurve), 0.0f, 1.0f);
    drive.speed = std::clamp(ToFloat(entry.Find("speed"), 0.0f), 0.0f, kMostDriveSpeed);
    drive.rolling_start = BoolField(entry, "rolling_start", false);
    drive.rolling_end = BoolField(entry, "rolling_end", false);
    if (entry.Find("take") && !ReadTake(entry, &drive.take, &drive.name)) continue;
    item->drives.push_back(std::move(drive));
  }
  std::stable_sort(item->drives.begin(), item->drives.end(), [](const Drive& a, const Drive& b) { return a.start < b.start; });
}

// A vehicle's cues, as drives are read: a kind this build does not know is left out, the rest settled.
void ReadCues(const Value& object, Item* item) {
  for (const Value& entry : ListField(object, "cues")) {
    if (!entry.is_object()) continue;
    VehicleCue cue;
    cue.frame = std::max(0, IntField(entry, "frame", 0));
    if (!VehicleCueFromName(TextField(entry, "kind").c_str(), &cue.kind)) continue;
    item->cues.push_back(cue);
  }
  SettleVehicleCues(&item->cues);
}

// An item's keys: in order of frame, one a frame, none before frame 0. A camera's keys keep the
// views they came with, the n-th view of the file with the n-th key; a key without a view gets a
// default one, and a view without a key goes. A light's keys keep their switches the same way; a
// key without one is on. Of two keys on one frame, the later in the file wins.
void ReadKeys(const Value& object, Item* item) {
  struct Key {
    int frame;
    CameraView view;
    uint8_t switched;
  };
  const bool camera = item->kind == ItemKind::Camera;
  const bool light = item->kind == ItemKind::Light;
  const std::vector<Value>& frames = ListField(object, "keys");
  const std::vector<Value>& views = ListField(object, "views");
  const std::vector<Value>& switches = ListField(object, "switches");
  std::vector<Key> found;
  for (size_t i = 0; i < frames.size(); ++i) {
    // A key that is not a frame a shot can have goes, and its view with it. The largest int is
    // left out too: the shot it would need is a frame longer than an int can count.
    const int frame = frames[i].as_int(-1);
    if (frame < 0 || frame == std::numeric_limits<int>::max()) continue;
    Key key{frame, CameraView{}, 1};
    if (camera && i < views.size()) key.view = ReadView(views[i]);
    if (light && i < switches.size()) {
      const Value& value = switches[i];
      key.switched = value.is_bool() ? (value.as_bool() ? 1 : 0) : (value.as_number(1) == 0 ? 0 : 1);
    }
    found.push_back(key);
  }
  std::stable_sort(found.begin(), found.end(), [](const Key& a, const Key& b) { return a.frame < b.frame; });
  item->keys.clear();
  item->views.clear();
  item->switches.clear();
  for (const Key& key : found) {
    if (!item->keys.empty() && item->keys.back() == key.frame) {
      if (camera) item->views.back() = key.view;
      if (light) item->switches.back() = key.switched;
      continue;
    }
    item->keys.push_back(key.frame);
    if (camera) item->views.push_back(key.view);
    if (light) item->switches.push_back(key.switched);
  }
}

// Everything of an item but its kind, which the caller has read already: the keys depend on it.
void ReadItem(const Value& object, Item* item) {
  const Item defaults{};
  item->id = IntField(object, "id", defaults.id);
  item->name = TextField(object, "name");
  item->detail = TextField(object, "detail");
  item->tape = IntField(object, "tape", defaults.tape);
  item->hidden = BoolField(object, "hidden", defaults.hidden);
  item->locked = BoolField(object, "locked", defaults.locked);
  // An unknown kind of light is read as a lamp: the film still opens.
  if (item->kind == ItemKind::Light) {
    item->light = defaults.light;
    if (const Value* light = object.Find("light"); light && light->is_string()) {
      LightKindFromName(light->as_string(), &item->light);
    }
  }
  ReadKeys(object, item);
  // A way of working with an actor this version does not know is a camera of its own (its actor is
  // kept for the person to choose another way); whom is seen to once every item has its id (Rigs).
  if (item->kind == ItemKind::Camera) {
    if (const Value* rig = object.Find("rig"); rig && rig->is_string()) CameraRigFromName(rig->as_string(), &item->rig);
    item->subject = std::max(0, IntField(object, "subject", defaults.subject));
  }
  for (const Value& clip : ListField(object, "clips")) {
    if (clip.is_object()) item->clips.push_back(ReadClip(clip));
  }
  ReadXyz(object, "position", item->position);
  item->marked = BoolField(object, "marked", defaults.marked);
  item->heading = FloatField(object, "heading", defaults.heading);
  item->faced = BoolField(object, "faced", defaults.faced);
  if (item->kind == ItemKind::Actor) {
    item->aim_target = std::max(0, IntField(object, "aim_target", 0));
    const std::vector<Value>& aim_pt = ListField(object, "aim_point");
    if (aim_pt.size() == 3 && std::all_of(aim_pt.begin(), aim_pt.end(), [](const Value& v) { return v.is_number(); })) {
      item->aim_has_point = true;
      for (int i = 0; i < 3; ++i) item->aim_point[i] = ToFloat(&aim_pt[static_cast<size_t>(i)], 0.0f);
    }
    item->weapon = TextField(object, "weapon");
  }
  item->kit = TextField(object, "kit");
  ReadWalks(object, item);
  // Only a vehicle drives: drives on any other item are left out.
  if (item->kind == ItemKind::Vehicle) {
    ReadDrives(object, item);
    ReadCues(object, item);
    item->spin_out = std::max(-1, IntField(object, "spin_out", -1));
    item->engine = BoolField(object, "engine", true);
  }
  item->animation = TextField(object, "animation");
  item->speed = FloatField(object, "speed", defaults.speed);
  item->focal_mm = FloatField(object, "focal_mm", defaults.focal_mm);
  item->aperture = FloatField(object, "aperture", defaults.aperture);
  item->focus_m = FloatField(object, "focus_m", defaults.focus_m);
  item->shake = FloatField(object, "shake", defaults.shake);
  item->time_of_day = FloatField(object, "time_of_day", defaults.time_of_day);
  item->fog = FloatField(object, "fog", defaults.fog);
  item->time_scale = FloatField(object, "time_scale", defaults.time_scale);
  item->hud = BoolField(object, "hud", defaults.hud);
}

// Ids are how the editor tells shots and items apart, so each must be positive and the film's
// only one. The first to have an id keeps it; the others, in the order they come, get new ones
// above the largest in the file, or, once those would run past the largest int, the lowest free.
void GiveIds(Film* film) {
  std::set<int> in_file;
  for (const Shot& shot : film->shots) {
    if (shot.id > 0) in_file.insert(shot.id);
    for (const Item& item : shot.items) {
      if (item.id > 0) in_file.insert(item.id);
    }
  }
  long long next = in_file.empty() ? 1 : static_cast<long long>(*in_file.rbegin()) + 1;
  int lowest = 1;
  std::set<int> given;
  const auto give = [&](int* id) {
    if (*id > 0 && given.insert(*id).second) return;
    if (next <= std::numeric_limits<int>::max()) {
      *id = static_cast<int>(next++);
    } else {
      while (in_file.count(lowest) != 0 || given.count(lowest) != 0) ++lowest;
      *id = lowest;
    }
    given.insert(*id);
  };
  for (Shot& shot : film->shots) {
    give(&shot.id);
    for (Item& item : shot.items) give(&item.id);
  }
}

// A camera works with an actor of its own shot: one whose actor is not one is a camera of its own.
// Likewise an actor's aim_target must reference another item of its own shot.
void Rigs(Film* film) {
  for (Shot& shot : film->shots) {
    for (Item& item : shot.items) {
      if (item.kind == ItemKind::Camera && item.subject != 0) {
        const bool actor = std::any_of(shot.items.begin(), shot.items.end(), [&](const Item& other) {
          return other.id == item.subject && other.kind == ItemKind::Actor;
        });
        if (!actor) {
          item.subject = 0;
          item.rig = CameraRig::Own;
        }
      } else if (item.kind == ItemKind::Actor && item.aim_target != 0) {
        const bool valid = item.aim_target != item.id &&
                           std::any_of(shot.items.begin(), shot.items.end(), [&](const Item& other) {
                             return other.id == item.aim_target &&
                                    (other.kind == ItemKind::Actor || other.kind == ItemKind::Vehicle ||
                                     other.kind == ItemKind::Camera);
                           });
        if (!valid) item.aim_target = 0;
      }
    }
  }
}

// A value as a message names it: text in quotes, a list or an object by what it is, anything else
// as JSON writes it.
std::string Describe(const Value& value) {
  if (value.is_string()) return "\"" + value.as_string() + "\"";
  if (value.is_array()) return "a list";
  if (value.is_object()) return "an object";
  std::string text = json::Write(value);
  if (!text.empty() && text.back() == '\n') text.pop_back();
  return text;
}

std::string NumberText(double number) {
  char text[32];
  std::snprintf(text, sizeof(text), "%.9g", number);
  return text;
}

bool Refuse(std::string* error, const std::string& reason) {
  if (error) *error = reason;
  return false;
}

}  // namespace

std::string FilmToText(const Film& film, const std::string* recovery_file) {
  Value root = Value::Object();
  root.Set("format", Value::String(kFormat));
  root.Set("version", Value::Number(kVersion));
  root.Set("title", Value::String(film.title));
  if (recovery_file) root.Set("recovery_file", Value::String(*recovery_file));
  root.Set("fps", Value::Number(film.fps));
  Value shots = Value::Array();
  for (const Shot& shot : film.shots) shots.Push(ShotValue(shot));
  root.Set("shots", std::move(shots));
  return json::Write(root);
}

bool FilmFromText(std::string_view text, Film* film, std::string* error, std::string* recovery_file) {
  Value root;
  std::string reason;
  if (!json::Parse(text, &root, &reason)) return Refuse(error, "not a BF6 Director film (" + reason + ")");
  const Value* format = root.Find("format");
  if (!format || format->as_string() != kFormat) return Refuse(error, "not a BF6 Director film");
  if (const Value* version = root.Find("version"); version && version->as_number(kVersion) > kVersion) {
    return Refuse(error, "made by a newer BF6 Director (format version " + NumberText(version->as_number()) + ")");
  }
  const std::vector<Value>& shot_values = ListField(root, "shots");
  if (shot_values.empty()) return Refuse(error, "the film has no shots");

  Film result;
  result.title = TextField(root, "title");
  if (recovery_file) {
    // Older recovery records predate file tracking. A new, explicitly
    // unsaved film must never acquire a file simply by sharing its title.
    *recovery_file = root.Find("recovery_file") ? TextField(root, "recovery_file") : result.title + ".bf6film";
  }
  result.fps = std::clamp(IntField(root, "fps", kDefaultFps), 1, kMostFps);
  for (size_t s = 0; s < shot_values.size(); ++s) {
    const Value& shot_value = shot_values[s];
    const std::string where = "shot " + std::to_string(s + 1);
    if (!shot_value.is_object()) return Refuse(error, where + " is not an object");
    Shot shot;
    shot.id = IntField(shot_value, "id", 0);
    shot.name = TextField(shot_value, "name");
    shot.length = std::max(1, IntField(shot_value, "length", Shot().length));
    shot.note = TextField(shot_value, "note");
    const std::vector<Value>& item_values = ListField(shot_value, "items");
    for (size_t i = 0; i < item_values.size(); ++i) {
      const Value& item_value = item_values[i];
      const std::string number = std::to_string(i + 1);
      if (!item_value.is_object()) return Refuse(error, "item " + number + " of " + where + " is not an object");
      Item item;
      if (const Value* kind = item_value.Find("kind"); kind && !KindFromName(kind->as_string(), &item.kind)) {
        return Refuse(error, "unknown item kind " + Describe(*kind) + " (" + where + ", item " + number + ")");
      }
      ReadItem(item_value, &item);
      // Every key is a frame of its shot: one at or past the end makes the shot longer.
      if (!item.keys.empty() && item.keys.back() >= shot.length) shot.length = item.keys.back() + 1;
      shot.items.push_back(std::move(item));
    }
    // Optional keyframeable Look & Speed-Ramp curves (backward-compatible).
    const auto read_look_list = [&](const Value& obj, std::string_view key, LookChannel ch, std::vector<LookKey>* dst) {
      for (const Value& entry : ListField(obj, key)) {
        if (!entry.is_object()) continue;
        const int f = std::max(0, IntField(entry, "frame", 0));
        const float val = ClampLookValue(ch, FloatField(entry, "value", 0.0f));
        KeyEase ease = KeyEase::Smooth;
        if (const Value* e = entry.Find("ease"); e && e->is_string()) KeyEaseFromName(e->as_string(), &ease);
        SetLookKey(dst, f, val, ease);
        if (f >= shot.length) shot.length = f + 1;
      }
    };
    if (const Value* look = shot_value.Find("look_keys"); look && look->is_object()) {
      read_look_list(*look, "dof-focus", LookChannel::DofFocus, &shot.dof_focus_keys);
      read_look_list(*look, "dof-blur", LookChannel::DofBlur, &shot.dof_blur_keys);
      read_look_list(*look, "exposure", LookChannel::Exposure, &shot.exposure_keys);
      read_look_list(*look, "fade", LookChannel::Fade, &shot.fade_keys);
    }
    for (const Value& entry : ListField(shot_value, "speed_keys")) {
      if (!entry.is_object()) continue;
      const int f = std::max(0, IntField(entry, "frame", 0));
      const float spd = ClampRampSpeed(FloatField(entry, "speed", 1.0f));
      KeyEase ease = KeyEase::Smooth;
      if (const Value* e = entry.Find("ease"); e && e->is_string()) KeyEaseFromName(e->as_string(), &ease);
      SetSpeedKey(&shot.speed_keys, f, spd, ease);
      if (f >= shot.length) shot.length = f + 1;
    }
    shot.dof_focus_actor = std::max(0, IntField(shot_value, "dof_focus_actor", 0));
    result.shots.push_back(std::move(shot));
  }
  GiveIds(&result);
  Rigs(&result);
  if (film) *film = std::move(result);
  return true;
}

}  // namespace bf6d
