#include "plugin/free_camera.h"

#include <windows.h>

#include <intrin.h>

#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>
#include <vector>

#include "core/director_keys.h"
#include "plugin/current_map.h"
#include "plugin/director.h"
#include "plugin/fly.h"
#include "plugin/game_input.h"
#include "plugin/keys.h"
#include "plugin/lights.h"
#include "plugin/log.h"
#include "plugin/overlay.h"
#include "plugin/record.h"
#include "plugin/safe_point.h"
#include "plugin/sandbox.h"
#include "plugin/scene_take.h"
#include "plugin/vtable_probe.h"
#include "plugin/world_time.h"
#include "kinhook/core/memory.hpp"
#include "kinhook/core/types.hpp"

namespace bf6d::free_camera {
namespace {

// Campaign build 1.0.387.51411. The executable is linked without ASLR, so these are the addresses
// at run time.
constexpr uintptr_t kRoot = 0x14986C4F8;              // -> object with the GameView at +0xB0
constexpr uintptr_t kGameViewOffset = 0xB0;
constexpr uintptr_t kGameViewTable = 0x1485B6628;
constexpr uintptr_t kModeOffset = 0x08;               // u32: 2 game camera, 1 free camera
constexpr uintptr_t kFreeCameraOffset = 0xC8;
constexpr uintptr_t kFreeCameraTable = 0x14885EB20;
constexpr uintptr_t kTransformOffset = 0x180;
constexpr uintptr_t kFovOffset = 0xAC;                // float, degrees: the free camera's field of view
constexpr uintptr_t kGameViewFovOffset = 0x18;        // float, degrees: the game view's own
constexpr uintptr_t kPlacedOffset = 0xD8;             // u8 per mode: the free camera has been placed
constexpr uintptr_t kSetMode = 0x143652D90;           // GameView::setMode(this, mode)
constexpr uint32_t kSafeSlot = 28;                    // a GameView slot the game calls every frame
constexpr uint32_t kModeGame = 2;
constexpr uint32_t kModeFree = 1;
constexpr uint32_t kCallTimeoutMs = 3000;
// Memory a take's scene may use: about three minutes of a busy level (thirty soldiers moving at once
// cost 13 MB a second, a quiet one a fortieth of that). Used up, the scene ends and the take goes on.
constexpr size_t kSceneBudget = size_t{768} << 20;
// The camera manager keeps one view for the player; the view keeps the active camera, and
// the game asks for it through one function of the view's table.
constexpr uintptr_t kCameraManager = 0x149876348;     // -> the camera manager
constexpr uintptr_t kViewsOffset = 0x08;              // first and one-past-last of its views
constexpr uintptr_t kViewTable = 0x148851538;
constexpr uintptr_t kActiveCameraOffset = 0x2B0;      // the view's active camera
constexpr uint32_t kActiveCameraSlot = 31;            // the view's getter for it
constexpr uintptr_t kPlayerCameraTable = 0x1486F7DB0; // EvaluatedCamera: what the player sees through
constexpr uintptr_t kPlayerTransformOffset = 0x50;     // its world transform, laid out as the free camera's
constexpr uintptr_t kPlayerFovOffset = 0xD8;           // float, degrees (read 55 in play, 2026-12-06)

std::mutex g_mutex;                 // Enter and Leave, one at a time
bool g_supported = false;
std::atomic<bool> g_on{false};
std::atomic<bool> g_recording{false};   // record mode: a take in first person (changed under g_mutex)
bool EnterLocked(std::string* error);    // Enter, with g_mutex held
std::thread g_watcher;
HANDLE g_stop = nullptr;

// Whose eyes the game takes the player's for while the free camera is on. With the free
// camera active the game would take it for them: characters look at it, and whatever
// else follows the player follows the camera. So the view's "active camera" answers with
// the player's own camera instead; the picture comes from the free camera all the same.
// Off: answering the game with the player's camera kept the game's picture on the player
// (measured live 2026-12-06: looking straight up and straight down gave the same picture).
std::atomic<bool> g_eyes_with_player{false};
// The free camera comes on by itself whenever the game is in a level. `freecam off` stops that
// until `freecam on` or F8.
std::atomic<bool> g_auto{true};
std::atomic<uintptr_t> g_player_camera{0};   // what the view answered before the free camera took over
std::atomic<uintptr_t> g_free_camera{0};
std::atomic<uintptr_t> g_stand_in{0};        // not 0: answer with this camera instead of the free camera
uintptr_t g_view = 0;                        // the view whose getter is replaced; under g_mutex

// Who asks. A fixed table filled without locks: a place is claimed once and then counted.
constexpr int kMostAskers = 128;
std::atomic<uintptr_t> g_asker[kMostAskers];
std::atomic<uint64_t> g_asked[kMostAskers];
// Twelve places in the game's code ask (seen live, 2026-12-06). These four want to know
// where the player is: level logic that reacts to the player coming near, a player event,
// and the camera transform published to level logic. They are answered with the player's
// camera. The other eight are about the picture and the sound (which characters get full
// animation, the field of view, camera blends, level sound) and keep the free camera.
constexpr uintptr_t kPlayerAskers[] = {
    0x140DADE00,   // AreaProximityEntity
    0x140D3EEA4,   // an entity around ClientPlayerEvent
    0x143608EF3,   // CameraTransform, CameraParentTransform for level logic
    0x143608ACB,   // CameraTransform, CameraAdjustedTransform for level logic
};
constexpr int kMostOnly = 64;
std::atomic<uintptr_t> g_only[kMostOnly] = {kPlayerAskers[0], kPlayerAskers[1], kPlayerAskers[2], kPlayerAskers[3]};
std::atomic<int> g_only_count{4};   // 0: every place is answered with the player's camera

void Count(uintptr_t place) {
  for (int i = 0; i < kMostAskers; ++i) {
    uintptr_t seen = g_asker[i].load(std::memory_order_relaxed);
    if (seen == 0 && g_asker[i].compare_exchange_strong(seen, place)) seen = place;
    if (seen == place) {
      g_asked[i].fetch_add(1, std::memory_order_relaxed);
      return;
    }
  }
}

bool AnswerWithPlayer(uintptr_t place) {
  const int count = g_only_count.load(std::memory_order_acquire);
  if (count == 0) return true;
  for (int i = 0; i < count; ++i) {
    if (g_only[i].load(std::memory_order_relaxed) == place) return true;
  }
  return false;
}

struct Objects {
  uintptr_t game_view = 0;
  uintptr_t camera = 0;
  uint32_t mode = 0;
};

// An object is what it should be when it carries its class's table, or one of our copies.
bool IsA(uintptr_t object, uintptr_t table) {
  uintptr_t current = 0;
  if (!object || !kinhook::memory::ReadValue(object, &current)) return false;
  return current == table || vtable_probe::Has(object);
}

bool Resolve(Objects* out, std::string* error) {
  uintptr_t root = 0;
  if (!kinhook::memory::ReadValue(kRoot, &root) || !root ||
      !kinhook::memory::ReadValue(root + kGameViewOffset, &out->game_view) || !IsA(out->game_view, kGameViewTable)) {
    *error = "no game view: not in a level";
    return false;
  }
  if (!kinhook::memory::ReadValue(out->game_view + kFreeCameraOffset, &out->camera) ||
      !IsA(out->camera, kFreeCameraTable)) {
    *error = "the game view has no free camera";
    return false;
  }
  if (!kinhook::memory::ReadValue(out->game_view + kModeOffset, &out->mode)) {
    *error = "cannot read the game view";
    return false;
  }
  return true;
}

// Runs GameView::setMode on a game thread and checks that it took.
bool SetMode(const Objects& objects, uint32_t mode, std::string* error) {
  if (!vtable_probe::Has(objects.game_view)) {
    uint32_t watched = 0;
    if (!vtable_probe::Add(objects.game_view, 0, error, &watched)) return false;
  }
  const uint64_t args[4] = {objects.game_view, mode, 0, 0};
  uint64_t value = 0;
  uint32_t fault = 0;
  uint32_t thread = 0;
  switch (vtable_probe::Call(objects.game_view, kSafeSlot, kSetMode, args, kCallTimeoutMs, &value, &fault, &thread)) {
    case safe_point::CallStatus::Done:
      break;
    case safe_point::CallStatus::NoProbe:
      *error = "no table probe on the game view";
      return false;
    case safe_point::CallStatus::TimedOut:
      *error = "the game did not pass the switch point within 3 s (paused or loading?); nothing was changed";
      return false;
    case safe_point::CallStatus::Faulted:
      *error = "the camera switch faulted with exception " + kinhook::HexAddress(fault);
      return false;
  }
  uint32_t now = 0;
  if (!kinhook::memory::ReadValue(objects.game_view + kModeOffset, &now) || now != mode) {
    *error = "the game view did not change mode";
    return false;
  }
  return true;
}

// The view's "active camera" while the free camera is on. Runs on the game's threads,
// about two thousand times a second.
uintptr_t ActiveCamera(uintptr_t view) {
  // Where the answer goes back to. The camera manager's own accessor jumps here, so for a
  // question asked through it this is the place that asked the manager.
  const uintptr_t place = reinterpret_cast<uintptr_t>(_ReturnAddress());
  vtable_probe::Inside inside;
  uintptr_t active = 0;
  if (!kinhook::memory::ReadValue(view + kActiveCameraOffset, &active)) return 0;
  const uintptr_t player = g_stand_in.load(std::memory_order_acquire);
  if (!player || active != g_free_camera.load(std::memory_order_acquire)) return active;
  Count(place);
  if (!AnswerWithPlayer(place)) return active;
  // Only while the player's camera is still the object it was.
  uintptr_t table = 0;
  if (!kinhook::memory::ReadValue(player, &table) || table != kPlayerCameraTable) return active;
  return player;
}

// The player's view and the camera it has active now.
bool ResolveView(uintptr_t* view, uintptr_t* active) {
  uintptr_t manager = 0;
  uintptr_t first = 0;
  uintptr_t last = 0;
  uintptr_t table = 0;
  return kinhook::memory::ReadValue(kCameraManager, &manager) && manager &&
         kinhook::memory::ReadValue(manager + kViewsOffset, &first) &&
         kinhook::memory::ReadValue(manager + kViewsOffset + 8, &last) && first && last >= first + 8 &&
         kinhook::memory::ReadValue(first, view) && *view &&
         ((kinhook::memory::ReadValue(*view, &table) && table == kViewTable) || vtable_probe::Has(*view)) &&
         kinhook::memory::ReadValue(*view + kActiveCameraOffset, active);
}

// Starts or stops answering the game with the player's camera. Call with g_mutex held.
void ApplyEyes() {
  const uintptr_t player = g_player_camera.load();
  const bool wanted = g_on.load() && g_eyes_with_player.load() && player != 0;
  std::string error;
  if (!wanted) {
    g_stand_in.store(0, std::memory_order_release);
    if (g_view) {
      vtable_probe::Restore(g_view, kActiveCameraSlot, &error);
      g_view = 0;
    }
    return;
  }
  if (g_view) return;
  uintptr_t view = 0;
  uintptr_t active = 0;
  uint32_t watched = 0;
  if (!ResolveView(&view, &active) || (!vtable_probe::Has(view) && !vtable_probe::Add(view, 0, &error, &watched))) {
    log::Line("free camera: the game will take the camera for the player's eyes (%s)",
              error.empty() ? "no view" : error.c_str());
    return;
  }
  g_stand_in.store(player, std::memory_order_release);
  if (!vtable_probe::Redirect(view, kActiveCameraSlot, reinterpret_cast<uintptr_t>(&ActiveCamera), &error)) {
    g_stand_in.store(0, std::memory_order_release);
    log::Line("free camera: the game will take the camera for the player's eyes (%s)", error.c_str());
    return;
  }
  g_view = view;
  log::Line("free camera: the game is answered with the player's camera %s", kinhook::HexAddress(player).c_str());
}

bool InFront() {
  const HWND front = GetForegroundWindow();
  if (!front) return false;
  DWORD pid = 0;
  GetWindowThreadProcessId(front, &pid);
  return pid == GetCurrentProcessId();
}

// One press of a director key. Everything but the free camera's own toggle belongs to the
// free camera and does nothing while it is off: the game has those keys then.
void Act(DirectorAction action) {
  std::string error;
  // Record mode's key starts a take from the free camera and ends one; while a take runs, the
  // free camera's key ends it too: that is the way back.
  if (action == DirectorAction::Record || (action == DirectorAction::ToggleFreeCamera && g_recording.load())) {
    const bool stop = g_recording.load();
    const bool done = stop ? StopRecording(&error) : StartRecording(&error);
    log::Line("key: %s%s%s", stop ? "take ended" : "take started", done ? "" : " failed: ", done ? "" : error.c_str());
    return;
  }
  if (action == DirectorAction::ToggleFreeCamera) {
    // There is no going back to first person for now: the key only starts the free camera.
    if (g_on.load()) return;
    g_auto.store(true);
    const bool done = Enter(&error);
    log::Line("key: free camera on%s%s", done ? "" : " failed: ", done ? "" : error.c_str());
    return;
  }
  if (!g_on.load()) return;
  // Over the editor, the keys it uses itself are its own, and a key is placed only with the
  // right mouse button held (core/director_keys.h).
  const bool editor = overlay::Get().visible;
  const bool right = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
  if (!DirectorKeyActs(action, editor, editor && director::Typing(), right)) return;
  bool done = true;
  switch (action) {
    case DirectorAction::PlayPause: {
      // N plays and pauses the timeline, never the world; the director's camera stays where it is.
      const bool playing = director::TogglePlay();
      log::Line("key: film %s", playing ? "playing" : "paused");
      break;
    }
    case DirectorAction::FreezeWorld: {
      // The world's clock alone: a key only the person gives (Settings > Keys), and the World page.
      const bool freeze = !world_time::Get().frozen;
      done = freeze ? world_time::Freeze(&error) : world_time::Resume(&error);
      if (done) log::Line("key: world %s", freeze ? "frozen" : "running");
      break;
    }
    case DirectorAction::Slower:
      done = world_time::Step(-1, &error);
      break;
    case DirectorAction::Faster:
      done = world_time::Step(1, &error);
      break;
    case DirectorAction::PlaceKey:
      // The camera's key on the playhead, or after its last key (director.h KeyHere).
      done = director::KeyHere(&error);
      if (done) log::Line("key: keyed the camera; %zu keys", director::Get().keys.size());
      break;
    case DirectorAction::RemoveKey:
      done = director::UnkeyLast(&error);
      if (done) log::Line("key: took the camera's last key away; %zu left", director::Get().keys.size());
      break;
    case DirectorAction::PlayPath:
      done = director::PlayCinematic(&error);
      if (done) log::Line("key: playing the cinematic, first key to last");
      break;
    case DirectorAction::StopPath:
      fly::PathStop();
      director::Stop();
      log::Line("key: film stopped");
      break;
    case DirectorAction::ToggleEditor: {
      // The tools and the pointer go away, and come back; either way the right mouse button
      // flies the camera.
      const bool show = !overlay::Get().visible;
      done = overlay::Show(show, &error);
      if (done) fly::Hold(show);
      if (done) log::Line("key: tools %s", show ? "shown" : "hidden");
      break;
    }
    case DirectorAction::ToggleEyes: {
      const bool with_player = !g_eyes_with_player.load();
      SetEyesWithPlayer(with_player);
      log::Line("key: the game takes %s for the player's eyes", with_player ? "the player's camera" : "the free camera");
      break;
    }
    default:
      break;
  }
  if (!done) log::Line("key: not done: %s", error.c_str());
}

bool Down(int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; }

// One press of a key some binding of the keymap may have: the binding it is where it was
// pressed (core/director_keys.h BindingForPress), with the modifiers held at that moment.
void Press(const Keymap& keymap, int key) {
  Chord chord;
  chord.key = key;
  chord.ctrl = Down(VK_CONTROL);
  chord.shift = Down(VK_SHIFT);
  chord.alt = Down(VK_MENU);
  const bool editor = overlay::Get().visible;
  // A key that types into the editor's text field is the field's while one has the keyboard.
  if (editor && TextFieldKey(key) && director::Typing()) return;
  const bool flying = Down(VK_RBUTTON) || fly::Steering();
  Act(DirectorActionForChord(keymap, chord, flying, editor));
}

void Watch() {
  // The keys the person chose (Settings > Keys), taken again whenever they change.
  Keymap keymap = keys::Get().keys;
  uint64_t revision = keys::Revision();
  std::vector<int> watched = keymap.PressedKeys();
  bool was_down[256] = {};
  ULONGLONG next_try = 0;
  ULONGLONG next_sandbox = 0;
  std::string last_wait;
  while (WaitForSingleObject(g_stop, 10) == WAIT_TIMEOUT) {
    // The mission is kept from interrupting (plugin/sandbox.h) while the director flies and during
    // a take in first person, where no editor is drawn to do it.
    if ((g_on.load() || g_recording.load()) && GetTickCount64() >= next_sandbox) {
      next_sandbox = GetTickCount64() + 250;
      sandbox::Tick();
    }
    // Into the free camera by itself, as soon as there is a level to fly in.
    // Only in a mission: at the main menu the free camera blacked the picture and held the game's
    // input, so Continue could not be pressed (2026-12-18).
    if (!g_on.load() && !g_recording.load() && g_auto.load() && GetTickCount64() >= next_try && current_map::Mission() >= 0) {
      next_try = GetTickCount64() + 2000;
      std::string error;
      if (Enter(&error)) {
        log::Line("free camera on by itself");
        last_wait.clear();
      } else if (error != last_wait) {
        log::Line("free camera: waiting (%s)", error.c_str());
        last_wait = error;
      }
    }
    // A flight that ended by itself (the camera went away with its level) ends the mode,
    // and a world left slowed or frozen gets its speed back.
    if (g_on.load() && !fly::Get().flying) {
      // Looked at again with the lock: a switch that was under way has finished by then.
      std::lock_guard<std::mutex> lock(g_mutex);
      if (g_on.load() && !fly::Get().flying) {
        g_on.store(false);
        game_input::Block(false);
        ApplyEyes();
        std::string ignored;
        overlay::Show(false, &ignored);
        world_time::Restore(&ignored);
        director::Stop();
        director::RestoreLook();
      }
    }
    // The editor's Fly button: the same as Tab, done here and not in the drawing call that
    // asked for it.
    if (director::TakeFlyRequest() && g_on.load() && overlay::Get().visible) Act(DirectorAction::ToggleEditor);
    // The editor's Record button, the same as the record key.
    if (director::TakeRecordRequest() && (g_on.load() || g_recording.load())) Act(DirectorAction::Record);
    if (keys::Revision() != revision) {
      revision = keys::Revision();
      keymap = keys::Get().keys;
      watched = keymap.PressedKeys();
    }
    const bool front = InFront();
    // While Settings > Keys waits for a new key, the press is that wait's.
    const bool resting = keys::Capturing();
    for (const int key : watched) {
      if (key <= 0 || key > 255) continue;
      const bool down = front && Down(key);
      if (down && !was_down[key] && !resting) Press(keymap, key);
      was_down[key] = down;
    }
  }
}

}  // namespace

void Init(bool supported_build) {
  g_supported = supported_build;
  if (!supported_build) return;
  g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (g_stop) g_watcher = std::thread(Watch);
}

void Shutdown() {
  if (g_watcher.joinable()) {
    SetEvent(g_stop);
    g_watcher.join();
  }
  if (g_recording.exchange(false)) {
    // A take under way when the plugin goes is let go of: the game is in first person already.
    record::End();
    overlay::SetRecording(false);
    std::string ignored;
    overlay::Show(false, &ignored);
    log::Line("take dropped: the plugin is going");
  }
  if (g_on.load()) {
    std::string error;
    if (!Leave(&error)) log::Line("leaving the free camera on unload failed: %s", error.c_str());
  }
  fly::Stop();
  // Whatever happened above, the game has its input and its cursor back.
  game_input::Block(false);
}

bool Enter(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  // A take ends only by StopRecording, which goes back into the flight itself. Looked at under the
  // lock: the automatic start may have been waiting on it while the take began (seen live: the
  // free camera came back 35 ms into the first take).
  if (g_recording.load()) {
    *error = "a take is being recorded";
    return false;
  }
  // Already on: nothing to do. The automatic start may have waited on the lock while the take
  // ended and went back into the flight (seen live: the flight was started a second time).
  if (g_on.load()) return true;
  return EnterLocked(error);
}

namespace {

bool EnterLocked(std::string* error) {
  if (!g_supported) {
    *error = "the free camera needs the supported game build";
    return false;
  }
  Objects objects;
  if (!Resolve(&objects, error)) return false;
  if (objects.mode != kModeFree) {
    // What the player sees through, while it is still the active camera.
    uintptr_t view = 0;
    uintptr_t active = 0;
    uintptr_t table = 0;
    const bool known = ResolveView(&view, &active) && kinhook::memory::ReadValue(active, &table) &&
                       table == kPlayerCameraTable;
    g_player_camera.store(known ? active : 0);
    // Start from what the player is looking at, with the game's lens: the engine places the
    // free camera at the current view only while this flag is clear, and after the first
    // time it would come back wherever it was left.
    const uint8_t not_placed = 0;
    kinhook::memory::WriteSafe(objects.game_view + kPlacedOffset + kModeFree, &not_placed, sizeof(not_placed));
    float fov = 0;
    if (kinhook::memory::ReadValue(objects.game_view + kGameViewFovOffset, &fov) && fov >= 5.0f && fov <= 150.0f) {
      kinhook::memory::WriteSafe(objects.camera + kFovOffset, &fov, sizeof(fov));
    }
    if (!SetMode(objects, kModeFree, error)) return false;
  }
  fly::Stop();
  if (!fly::Start(objects.camera + kTransformOffset, objects.camera + kFovOffset, error)) {
    // Do not leave the view parked with nothing to move it.
    std::string ignored;
    SetMode(objects, kModeGame, &ignored);
    return false;
  }
  // The flight has the raw input; the game's other ways to the mouse and the keys close now,
  // and its hold on the cursor is let go of.
  game_input::Block(true);
  g_on.store(true);
  g_free_camera.store(objects.camera);
  director::FlightStarted();
  log::Line("free camera on: game view %s, camera %s", kinhook::HexAddress(objects.game_view).c_str(),
            kinhook::HexAddress(objects.camera).c_str());
  ApplyEyes();
  // As in MGSV Director, the editor and its pointer come up with the free camera, and the
  // right mouse button flies.
  std::string editor_error;
  const bool shown = overlay::Show(true, &editor_error);
  fly::Hold(shown);
  if (!shown) log::Line("free camera on without the editor: %s", editor_error.c_str());
  return true;
}

}  // namespace

bool Leave(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_supported) {
    *error = "the free camera needs the supported game build";
    return false;
  }
  fly::Stop();
  game_input::Block(false);
  g_on.store(false);
  ApplyEyes();
  // The editor goes down with the free camera: outside it the keys are the game's.
  std::string editor_error;
  overlay::Show(false, &editor_error);
  // The game goes back to the player as it was: at its own speed and with its own look.
  std::string time_error;
  if (!world_time::Restore(&time_error)) log::Line("free camera off: %s", time_error.c_str());
  director::Stop();
  director::RestoreLook();
  // The lights go back to the level's state before the view does: right after the view changes back the
  // game passes no frame for about a second (seen at a swap's unload, 2026-12-09), and a give-back asked
  // then waited for it, the next plugin's film already open.
  if (!lights::GiveBackAll(1500)) log::Line("free camera off: not every light is the level's again yet");
  Objects objects;
  if (!Resolve(&objects, error)) return false;
  if (objects.mode != kModeGame && !SetMode(objects, kModeGame, error)) return false;
  log::Line("free camera off");
  return true;
}

bool StartRecording(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_recording.load()) return true;
  if (!g_on.load()) {
    *error = "a take starts from the free camera";
    return false;
  }
  Objects objects;
  if (!Resolve(&objects, error)) return false;
  // The film stops, the flight gives the input back, and the game has the player again: at its
  // own speed, the person's soldier drawn. The director's look stays as it is.
  director::Stop();
  fly::Stop();
  game_input::Block(false);
  g_on.store(false);
  ApplyEyes();
  std::string time_error;
  if (!world_time::Restore(&time_error)) log::Line("take: %s", time_error.c_str());
  director::RecordingStarted();
  // An actor's take: the person's soldier is put in his place before the view becomes the person's.
  std::string stand_in_error;
  if (!director::StepIntoTheActor(&stand_in_error)) log::Line("take: not in the actor's place: %s", stand_in_error.c_str());
  if (objects.mode != kModeGame && !SetMode(objects, kModeGame, error)) {
    director::StepOutOfTheActor();
    // Back into the flight, as if nothing had been asked.
    std::string ignored;
    EnterLocked(&ignored);
    return false;
  }
  // The editor gives way to the take's timer; the window keeps no frame of its own meanwhile.
  overlay::SetRecording(true);
  record::Begin();
  // The scene is taken with the view: every soldier and vehicle as the game sets it, tick by tick
  // (plugin/scene_take.h). The one before is let go. A take without its scene is still a take.
  std::string scene_error;
  scene_take::Stop(&scene_error);
  if (!scene_take::Record(kSceneBudget, 0, &scene_error)) log::Line("take: the scene is not recorded: %s", scene_error.c_str());
  g_recording.store(true);
  log::Line("take started");
  return true;
}

bool StopRecording(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_recording.load()) {
    *error = "no take is being recorded";
    return false;
  }
  const record::State taken = record::Get();
  std::string scene_error;
  const bool scene_ended = scene_take::End(&scene_error);
  const scene_take::State scene = scene_take::Get();
  std::vector<TakeSample> samples = record::End();
  const std::vector<BodySample> body = record::TakeBody();
  g_recording.store(false);
  overlay::SetRecording(false);
  // Back into the free camera, from where the player is; then the take goes on the timeline,
  // selected, the playhead at its start, and the camera with it.
  const bool entered = EnterLocked(error);
  if (!entered) {
    std::string ignored;
    overlay::Show(false, &ignored);
  }
  std::string take_error;
  const int take = director::AddTake(samples, body, &take_error);
  if (take != 0 && scene_ended && scene.have) {
    director::SceneTaken(scene.seconds);
    if (scene.counts.full) log::Line("take: the scene's memory was used up %.1f s in: the rest of it is not in the scene", scene.seconds);
  } else if (!scene_ended) {
    log::Line("take: no scene with it: %s", scene_error.c_str());
  }
  director::StepOutOfTheActor();
  log::Line("take ended: %.1f s, %zu views of %llu frames (%llu unread), %zu of his soldier; %s", taken.seconds,
            samples.size(), static_cast<unsigned long long>(taken.frames), static_cast<unsigned long long>(taken.missed),
            body.size(), take ? "on the timeline" : take_error.c_str());
  return entered;
}

bool Recording() { return g_recording.load(); }

bool PlayerView(FlyPose* pose, float* fov) {
  uintptr_t view = 0;
  uintptr_t active = 0;
  uintptr_t table = 0;
  if (!ResolveView(&view, &active) || !kinhook::memory::ReadValue(active, &table) || table != kPlayerCameraTable) return false;
  float matrix[16] = {};
  if (!kinhook::memory::ReadSafe(active + kPlayerTransformOffset, matrix, sizeof(matrix))) return false;
  for (const float value : matrix) {
    if (!std::isfinite(value)) return false;
  }
  *pose = ReadFlyMatrix(matrix);
  float degrees = 0;
  *fov = kinhook::memory::ReadValue(active + kPlayerFovOffset, &degrees) && degrees >= 5.0f && degrees <= 150.0f ? degrees : 55.0f;
  return true;
}

void SetAuto(bool on) { g_auto.store(on); }

void SetEyesWithPlayer(bool with_player) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_eyes_with_player.store(with_player);
  ApplyEyes();
}

void SetEyesForPlayerAskers() {
  SetEyesOnlyFor(std::vector<uintptr_t>(std::begin(kPlayerAskers), std::end(kPlayerAskers)));
}

void SetEyesOnlyFor(const std::vector<uintptr_t>& places) {
  g_only_count.store(0, std::memory_order_release);
  const int count = static_cast<int>(places.size() < kMostOnly ? places.size() : kMostOnly);
  for (int i = 0; i < count; ++i) g_only[i].store(places[static_cast<size_t>(i)], std::memory_order_relaxed);
  g_only_count.store(count, std::memory_order_release);
}

std::vector<Asker> Askers() {
  std::vector<Asker> out;
  for (int i = 0; i < kMostAskers; ++i) {
    Asker asker;
    asker.place = g_asker[i].load();
    if (!asker.place) break;
    asker.asked = g_asked[i].load();
    asker.player = AnswerWithPlayer(asker.place);
    out.push_back(asker);
  }
  return out;
}

State Get() {
  State state;
  state.supported = g_supported;
  state.on = g_on.load();
  state.recording = g_recording.load();
  state.eyes_with_player = g_stand_in.load() != 0;
  if (g_supported) {
    Objects objects;
    std::string ignored;
    if (Resolve(&objects, &ignored)) {
      state.game_view = objects.game_view;
      state.camera = objects.camera;
      state.mode = objects.mode;
    }
  }
  return state;
}

}  // namespace bf6d::free_camera
