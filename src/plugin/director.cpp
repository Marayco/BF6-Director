#include "plugin/director.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>

#include "core/camera_track.h"
#include "core/film.h"
#include "plugin/fly.h"
#include "plugin/log.h"
#include "plugin/settings.h"
#include "plugin/world_time.h"
#include "xhook/core/memory.hpp"

namespace bf6d::director {
namespace {

using ui::Knob;

constexpr float kPi = 3.14159265358979f;
constexpr float kGapSeconds = 3.0f;      // where the playhead goes after the last key placed from the flight
constexpr float kLensWithoutOne = 55.0f;
constexpr float kDefaultSpeed = 6.0f;
constexpr float kDofFocus = 5.0f;        // metres
constexpr float kDofBlur = 0.5f;

// A setting of the game that a page of the editor changes. Offsets are into the group's
// instance in the supported build (build/live/settings-level-full.txt).
//
// Each was written in the running game and the frame it presented measured (2026-12-06):
// brightness moved the mean by +-0.04 at +-0.5; the fade took it to black at 1; a fixed
// exposure of +2 EV more than doubled it; bloom off -0.07, vignette off +0.07; grain off
// lowered the detail and halved the change from frame to frame; depth of field at 0.3 m
// took a third of the detail away, at 200 m four fifths, and its blur scales that. Written
// and kept, but with no effect on the picture, and so left out: PostProcess Brightness,
// Contrast, Saturation (+0x60, +0x50, +0x20), ColorGradingEnable (+0x348),
// VisualEnvironment SunRotationX/Y (+0x20, +0x28), UI DrawEnable (+0x47).
enum class Kind {
  Float,       // a float
  Bool,        // a byte, 0 or 1
  ForceInt,    // an int: 1 forces it on, the game's own value (-1: not forced) is off
  ForceFloat,  // a float the game keeps at -1 when it is not forced; the editor's 0 is the game's own
};

struct Field {
  Knob knob;
  const char* name;      // for commands
  const char* group;
  uint32_t offset;
  Kind kind;
};

const Field kFields[] = {
    {Knob::LookBrightness, "brightness", "Render", 0xE4, Kind::Float},     // WorldBrightnessAdjustment
    {Knob::LookFade, "fade", "Render", 0x158, Kind::ForceFloat},          // ForceWorldFadeAmount
    {Knob::LookExposureFixed, "exposure-fixed", "PostProcess", 0x389, Kind::Bool},
    {Knob::LookExposure, "exposure", "PostProcess", 0x260, Kind::Float},
    {Knob::LookBloom, "bloom", "PostProcess", 0x368, Kind::Bool},
    {Knob::LookVignette, "vignette", "PostProcess", 0x380, Kind::Bool},
    {Knob::LookGrain, "grain", "PostProcess", 0x364, Kind::Bool},
    {Knob::LookDof, "dof", "PostProcess", 0x224, Kind::ForceInt},
    {Knob::LookDofFocus, "dof-focus", "PostProcess", 0x1D8, Kind::Float},
    {Knob::LookDofBlur, "dof-blur", "PostProcess", 0x258, Kind::Float},
};
constexpr size_t kFieldCount = sizeof(kFields) / sizeof(kFields[0]);

// Names of the knobs the plugin reaches itself, for commands.
struct Named {
  Knob knob;
  const char* name;
};
const Named kOwnKnobs[] = {
    {Knob::CameraFov, "fov"},      {Knob::CameraRoll, "roll"},          {Knob::FlySpeed, "speed"},
    {Knob::WorldFrozen, "frozen"}, {Knob::WorldSpeed, "world-speed"},
};

size_t Size(Kind kind) { return kind == Kind::Bool ? 1 : 4; }

// What the plugin changed, so it can be put back.
struct Saved {
  bool held = false;
  uintptr_t address = 0;
  uint8_t bytes[4] = {};
};

std::mutex g_mutex;   // everything below; taken before any lock of the flight's
bool g_supported = false;
std::unique_ptr<Document> g_doc;
std::unique_ptr<ui::DirectorUi> g_ui;
bool g_held = false;               // a playing film waits for the frozen world
bool g_was_playing = false;
CameraPath g_path;                 // the camera in use's path, as last placed
int g_path_camera = 0;
double g_placed_time = -1;
float g_game_fov = kLensWithoutOne;
Saved g_saved[kFieldCount];
uintptr_t g_instance[kFieldCount];  // the group's instance, as found at the start of the frame
std::atomic<bool> g_typing{false};
std::atomic<bool> g_fly_request{false};
float g_monitor[4] = {};

const Field* FieldOf(Knob knob, size_t* index) {
  for (size_t i = 0; i < kFieldCount; ++i) {
    if (kFields[i].knob == knob) {
      *index = i;
      return &kFields[i];
    }
  }
  return nullptr;
}

// Each group is looked up once: the fields of one group share its instance.
void FindInstances() {
  for (size_t i = 0; i < kFieldCount; ++i) {
    g_instance[i] = 0;
    if (!g_supported) continue;
    size_t same = i;
    for (size_t j = 0; j < i; ++j) {
      if (std::strcmp(kFields[j].group, kFields[i].group) == 0) {
        same = j;
        break;
      }
    }
    g_instance[i] = same < i ? g_instance[same] : settings::Find(kFields[i].group);
  }
}

bool ReadField(size_t i, float* out) {
  const Field& field = kFields[i];
  const uintptr_t address = g_instance[i] ? g_instance[i] + field.offset : 0;
  if (!address) return false;
  switch (field.kind) {
    case Kind::Float: {
      float value = 0;
      if (!xhook::memory::ReadValue(address, &value) || !std::isfinite(value)) return false;
      *out = value;
      return true;
    }
    case Kind::ForceFloat: {
      float value = 0;
      if (!xhook::memory::ReadValue(address, &value) || !std::isfinite(value)) return false;
      *out = value < 0 ? 0.0f : value;
      return true;
    }
    case Kind::Bool: {
      uint8_t value = 0;
      if (!xhook::memory::ReadValue(address, &value)) return false;
      *out = value ? 1.0f : 0.0f;
      return true;
    }
    case Kind::ForceInt: {
      int32_t value = 0;
      if (!xhook::memory::ReadValue(address, &value)) return false;
      *out = value == 1 ? 1.0f : 0.0f;
      return true;
    }
  }
  return false;
}

bool WriteField(size_t i, float value) {
  const Field& field = kFields[i];
  if (!g_instance[i] || !std::isfinite(value)) return false;
  const uintptr_t address = g_instance[i] + field.offset;
  Saved& saved = g_saved[i];
  if (saved.held && saved.address != address) saved.held = false;   // another level: its own values
  if (!saved.held) {
    if (!xhook::memory::ReadSafe(address, saved.bytes, Size(field.kind))) return false;
    saved.address = address;
    saved.held = true;
  }
  switch (field.kind) {
    case Kind::Float:
      return xhook::memory::WriteSafe(address, &value, sizeof(value));
    case Kind::ForceFloat: {
      // 0 is not forced: whatever the game had.
      float forced = value;
      if (value <= 0) std::memcpy(&forced, saved.bytes, sizeof(forced));
      return xhook::memory::WriteSafe(address, &forced, sizeof(forced));
    }
    case Kind::Bool: {
      const uint8_t on = value > 0.5f ? 1 : 0;
      return xhook::memory::WriteSafe(address, &on, sizeof(on));
    }
    case Kind::ForceInt: {
      int32_t forced = 1;
      if (value <= 0.5f) std::memcpy(&forced, saved.bytes, sizeof(forced));
      if (value <= 0.5f && forced == 1) forced = -1;
      return xhook::memory::WriteSafe(address, &forced, sizeof(forced));
    }
  }
  return false;
}

// Puts one field back as the game had it, if it is still where it was.
void RestoreField(size_t i) {
  Saved& saved = g_saved[i];
  if (!saved.held) return;
  const uintptr_t instance = g_supported ? settings::Find(kFields[i].group) : 0;
  if (instance && instance + kFields[i].offset == saved.address) {
    xhook::memory::WriteSafe(saved.address, saved.bytes, Size(kFields[i].kind));
  }
  saved.held = false;
}

// Gives a field a value when the game has none in it (below 0).
void SetIfUnset(Knob knob, float value) {
  size_t i = 0;
  float now = 0;
  if (FieldOf(knob, &i) && ReadField(i, &now) && now < 0) WriteField(i, value);
}

void HoldLocked(bool frozen) {
  if (frozen && g_doc && g_doc->playing()) g_held = true;
  if (!frozen) g_held = false;
}

// The world's speed as the World page shows it.
float WorldSpeed() {
  const world_time::State state = world_time::Get();
  if (state.frozen) return state.resume;
  return state.held ? state.scale : state.value;
}

bool SameKeys(const CameraPath& a, const CameraPath& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    const PathKey& x = a.keys()[i];
    const PathKey& y = b.keys()[i];
    if (x.time != y.time || x.fov != y.fov || x.pose.yaw != y.pose.yaw || x.pose.pitch != y.pose.pitch ||
        x.pose.roll != y.pose.roll || x.pose.position[0] != y.pose.position[0] ||
        x.pose.position[1] != y.pose.position[1] || x.pose.position[2] != y.pose.position[2]) {
      return false;
    }
  }
  return true;
}

// Brings the camera to the film: when the playhead or the camera's keys changed since the
// last time, the camera is put where its path is at the playhead. `place` false only notes
// where things are, so that a new flight starts where it is.
void Apply(bool place = true) {
  if (!g_doc) return;
  Document& doc = *g_doc;
  if (!g_was_playing && doc.playing()) g_held = false;   // playing starts through a frozen world
  g_was_playing = doc.playing();
  const Item* camera = ViewCamera(doc.shot(), doc.selected_id());
  const int fps = std::max(1, doc.film().fps);
  CameraPath path = camera ? PathOf(*camera, fps) : CameraPath();
  const int id = camera ? camera->id : 0;
  const bool changed = id != g_path_camera || !SameKeys(path, g_path);
  if (changed) {
    g_path = std::move(path);
    g_path_camera = id;
  }
  const double time = doc.time();
  if (!changed && time == g_placed_time) return;
  g_placed_time = time;
  if (!place || g_path.size() == 0) return;
  FlyPose pose;
  float fov = 0;
  if (!g_path.Sample(static_cast<float>(time / fps), &pose, &fov)) return;
  const float angles[3] = {pose.yaw, pose.pitch, pose.roll};
  fly::Place(pose.position, angles, fov);
}

void Ensure() {
  if (!g_doc) g_doc = std::make_unique<Document>(GameFilm());
}

class GameHost : public ui::Host {
 public:
  bool Has(Knob knob) const override {
    switch (knob) {
      case Knob::CameraFov: {
        const fly::State state = fly::Get();
        return state.flying && state.fov > 0;
      }
      case Knob::CameraRoll:
        return fly::Get().flying;
      case Knob::FlySpeed:
        return true;
      case Knob::WorldFrozen:
      case Knob::WorldSpeed:
        return g_supported && world_time::Get().found;
      default: {
        size_t i = 0;
        return FieldOf(knob, &i) && g_instance[i] != 0;
      }
    }
  }

  float Get(Knob knob) const override {
    switch (knob) {
      case Knob::CameraFov: return fly::Get().fov;
      case Knob::CameraRoll: return fly::Get().roll * 180.0f / kPi;
      case Knob::FlySpeed: return fly::Get().speed;
      case Knob::WorldFrozen: return world_time::Get().frozen ? 1.0f : 0.0f;
      case Knob::WorldSpeed: return WorldSpeed();
      default: {
        size_t i = 0;
        float value = 0;
        if (!FieldOf(knob, &i) || !ReadField(i, &value)) return 0.0f;
        // Not set by the game (-1): shown as what switching depth of field on starts from.
        if (knob == Knob::LookDofFocus && value < 0) return kDofFocus;
        if (knob == Knob::LookDofBlur && value < 0) return kDofBlur;
        return value;
      }
    }
  }

  void Set(Knob knob, float value) override {
    std::string error;
    switch (knob) {
      case Knob::CameraFov:
        fly::SetFov(value);
        return;
      case Knob::CameraRoll: {
        const fly::State state = fly::Get();
        if (!state.flying) return;
        const float angles[3] = {state.yaw, state.pitch, value * kPi / 180.0f};
        fly::Place(state.position, angles, 0);
        return;
      }
      case Knob::FlySpeed:
        fly::SetSpeed(value);
        return;
      case Knob::WorldFrozen: {
        const bool frozen = value > 0.5f;
        if (frozen ? world_time::Freeze(&error) : world_time::Resume(&error)) HoldLocked(frozen);
        return;
      }
      case Knob::WorldSpeed:
        world_time::SetScale(value, &error);
        return;
      default: {
        size_t i = 0;
        if (!FieldOf(knob, &i)) return;
        // While the game does not force depth of field it keeps its focus and blur at -1:
        // forced on, it starts from a subject a few metres away.
        if (knob == Knob::LookDof && value > 0.5f) {
          SetIfUnset(Knob::LookDofFocus, kDofFocus);
          SetIfUnset(Knob::LookDofBlur, kDofBlur);
        }
        WriteField(i, value);
        return;
      }
    }
  }

  void Reset(Knob knob) override {
    std::string error;
    switch (knob) {
      case Knob::CameraFov:
        fly::SetFov(g_game_fov);
        return;
      case Knob::CameraRoll:
        Set(Knob::CameraRoll, 0.0f);
        return;
      case Knob::FlySpeed:
        fly::SetSpeed(kDefaultSpeed);
        return;
      case Knob::WorldFrozen:
      case Knob::WorldSpeed:
        world_time::Restore(&error);
        HoldLocked(false);
        return;
      default: {
        size_t i = 0;
        if (FieldOf(knob, &i)) RestoreField(i);
        return;
      }
    }
  }

  bool View(CameraView* view) const override {
    const fly::State state = fly::Get();
    if (!state.flying) return false;
    FlyPose pose;
    for (int i = 0; i < 3; ++i) pose.position[i] = state.position[i];
    pose.yaw = state.yaw;
    pose.pitch = state.pitch;
    pose.roll = state.roll;
    *view = ViewOf(pose, state.fov >= 1.0f ? state.fov : kLensWithoutOne);
    return true;
  }

  bool CanFly() const override { return fly::Get().flying; }
  // Not here: the editor is drawn inside the present call, and taking it down from there
  // would wait on the very call it is in. The free camera's watcher does it.
  void Fly() override { g_fly_request.store(true); }
};

GameHost g_host;

void Tick(float seconds) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_doc) return;
  if (g_doc->playing() && !g_held) g_doc->Advance(seconds);
  Apply();
}

std::string KnobName(Knob knob) {
  for (const Named& named : kOwnKnobs) {
    if (named.knob == knob) return named.name;
  }
  size_t i = 0;
  const Field* field = FieldOf(knob, &i);
  return field ? field->name : std::string();
}

bool KnobByName(const std::string& name, Knob* out) {
  for (int k = 0; k < static_cast<int>(Knob::Count); ++k) {
    if (KnobName(static_cast<Knob>(k)) == name) {
      *out = static_cast<Knob>(k);
      return true;
    }
  }
  return false;
}

const Item* CameraInUse() { return g_doc ? ViewCamera(g_doc->shot(), g_doc->selected_id()) : nullptr; }

}  // namespace

void Init(bool supported_build) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_supported = supported_build;
  Ensure();
  fly::SetTick(&Tick);
}

void Shutdown() {
  fly::SetTick(nullptr);
  RestoreLook();
  std::lock_guard<std::mutex> lock(g_mutex);
  g_ui.reset();
}

void RestoreLook() {
  std::lock_guard<std::mutex> lock(g_mutex);
  for (size_t i = 0; i < kFieldCount; ++i) RestoreField(i);
}

void FlightStarted() {
  std::lock_guard<std::mutex> lock(g_mutex);
  const fly::State state = fly::Get();
  if (state.fov >= 1.0f) g_game_fov = state.fov;
  g_held = false;
  Apply(false);   // the camera starts where it is, not where the film was left
}

void Frame(const ui::Fonts& fonts, const FrameArgs& args) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (!g_ui) g_ui = std::make_unique<ui::DirectorUi>(g_doc.get(), &g_host);
  FindInstances();
  g_ui->SetFonts(fonts);
  ui::FrameInput input;
  input.width = args.width;
  input.height = args.height;
  input.scale = args.scale;
  input.dt = args.dt;
  input.picture = args.picture;
  input.picture_aspect = args.picture_aspect;
  input.connected = true;
  input.link = fly::Get().flying ? "In the game, the camera held" : "In the game";
  input.own_clock = !fly::Get().flying;   // while flying, the flight moves the film on
  input.held = g_held;
  g_ui->Frame(input);
  g_typing.store(g_ui->typing() || ImGui::GetIO().WantTextInput);
  const Rect& monitor = g_ui->monitor();
  g_monitor[0] = monitor.x;
  g_monitor[1] = monitor.y;
  g_monitor[2] = monitor.w;
  g_monitor[3] = monitor.h;
  Apply();
}

bool Typing() { return g_typing.load(); }

bool TakeFlyRequest() { return g_fly_request.exchange(false); }

void Monitor(float* x, float* y, float* w, float* h) {
  std::lock_guard<std::mutex> lock(g_mutex);
  *x = g_monitor[0];
  *y = g_monitor[1];
  *w = g_monitor[2];
  *h = g_monitor[3];
}

bool KeyHere(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  CameraView view;
  if (!g_host.View(&view)) {
    *error = "not flying: a key is what the flown camera sees";
    return false;
  }
  const Item* camera = CameraInUse();
  if (!camera) {
    *error = "the film has no camera";
    return false;
  }
  const int id = camera->id;
  Document& doc = *g_doc;
  doc.Stop();
  doc.KeyCamera(id, view);
  const int fps = std::max(1, doc.film().fps);
  const Item* keyed = CameraInUse();
  const int next = keyed ? PlayheadAfterKey(*keyed, doc.playhead(), fps, kGapSeconds) : doc.playhead();
  if (next >= doc.shot().length) doc.EditShot("Make room for the next key")->length = next + 1;
  doc.SetPlayhead(next);
  Apply();
  return true;
}

bool UnkeyLast(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* camera = CameraInUse();
  if (!camera || camera->keys.empty()) {
    *error = "the camera has no keys";
    return false;
  }
  const int last = camera->keys.back();
  g_doc->Stop();
  g_doc->RemoveKey(camera->id, last);
  g_doc->SetPlayhead(last);   // the next key placed goes where this one was
  Apply();
  return true;
}

bool PlayFromStart(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* camera = CameraInUse();
  if (!camera || camera->keys.empty()) {
    *error = "the camera has no keys to fly through";
    return false;
  }
  g_doc->SetPlayhead(camera->keys.front());
  g_doc->Play();
  Apply();
  return true;
}

void Stop() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_doc) g_doc->Stop();
}

void HoldWithWorld(bool frozen) {
  std::lock_guard<std::mutex> lock(g_mutex);
  HoldLocked(frozen);
}

State Get() {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  State state;
  const Document& doc = *g_doc;
  state.fps = doc.film().fps;
  state.length = doc.shot().length;
  state.playhead = doc.playhead();
  state.time = doc.time();
  state.playing = doc.playing();
  state.held = g_held;
  for (const Item& item : doc.shot().items) state.cameras += item.kind == ItemKind::Camera ? 1 : 0;
  if (const Item* camera = CameraInUse()) {
    state.camera = camera->id;
    state.camera_name = camera->name;
    state.keys = camera->keys;
  }
  return state;
}

bool SetPlayhead(int frame, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (frame < 0 || frame >= g_doc->shot().length) {
    *error = "the film is " + std::to_string(g_doc->shot().length) + " frames long";
    return false;
  }
  g_doc->Stop();
  g_doc->SetPlayhead(frame);
  Apply();
  return true;
}

bool Play(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  g_doc->Play();
  Apply();
  return true;
}

bool Unkey(int frame, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* camera = CameraInUse();
  if (!camera || !g_doc->RemoveKey(camera->id, frame)) {
    *error = "no key of the camera at frame " + std::to_string(frame);
    return false;
  }
  Apply();
  return true;
}

bool MoveKey(int from, int to, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* camera = CameraInUse();
  if (!camera || !g_doc->MoveKey(camera->id, from, to)) {
    *error = "cannot move a key from frame " + std::to_string(from) + " to " + std::to_string(to);
    return false;
  }
  Apply();
  return true;
}

bool SetLength(int frames, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  int last = -1;
  for (const Item& item : g_doc->shot().items) {
    if (!item.keys.empty()) last = std::max(last, item.keys.back());
  }
  if (frames < 1 || frames <= last) {
    *error = "the length must be above the last key (frame " + std::to_string(last) + ")";
    return false;
  }
  g_doc->EditShot("Change length")->length = frames;
  g_doc->SetPlayhead(g_doc->playhead());
  Apply();
  return true;
}

void Clear() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_doc) {
    *g_doc = Document(GameFilm());
  } else {
    Ensure();
  }
  g_held = false;
  g_path = CameraPath();
  g_path_camera = 0;
  Apply(false);
}

std::vector<KnobState> Knobs() {
  std::lock_guard<std::mutex> lock(g_mutex);
  FindInstances();
  std::vector<KnobState> out;
  for (int k = 0; k < static_cast<int>(Knob::Count); ++k) {
    const Knob knob = static_cast<Knob>(k);
    KnobState state;
    state.name = KnobName(knob);
    state.reached = g_host.Has(knob);
    if (state.reached) state.value = g_host.Get(knob);
    size_t i = 0;
    state.changed = FieldOf(knob, &i) && g_saved[i].held;
    out.push_back(state);
  }
  return out;
}

bool SetKnob(const std::string& name, float value, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Knob knob = Knob::Count;
  if (!KnobByName(name, &knob)) {
    *error = "no such setting: " + name;
    return false;
  }
  FindInstances();
  if (!g_host.Has(knob)) {
    *error = name + " cannot be reached now";
    return false;
  }
  g_host.Set(knob, value);
  return true;
}

bool ResetKnob(const std::string& name, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Knob knob = Knob::Count;
  if (!KnobByName(name, &knob)) {
    *error = "no such setting: " + name;
    return false;
  }
  FindInstances();
  g_host.Reset(knob);
  return true;
}

}  // namespace bf6d::director
