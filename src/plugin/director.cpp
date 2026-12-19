#include "plugin/director.h"

#include <excpt.h>   // __try's handler values only: windows.h would define near and far
#include <process.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "core/actor_copy.h"
#include "core/anim_names.h"
#include "core/calm.h"
#include "core/camera_rig.h"
#include "core/camera_track.h"
#include "core/cast.h"
#include "core/drive_plan.h"
#include "core/explosion_reconstruction.h"
#include "core/export_pacer.h"
#include "core/export_settings.h"
#include "core/film.h"
#include "core/film_carry.h"
#include "core/map_load.h"
#include "core/film_io.h"
#include "core/fly_camera.h"
#include "core/forced_value.h"
#include "core/grain_tint.h"
#include "core/image_file.h"
#include "core/json.h"
#include "core/light_track.h"
#include "core/look_track.h"
#include "core/night.h"
#include "core/performance.h"
#include "core/png_writer.h"
#include "core/pose_shelf.h"
#include "core/portrait.h"
#include "core/portrait_pack.h"
#include "core/root_motion.h"
#include "core/still_settings.h"
#include "core/take.h"
#include "core/take_clock.h"
#include "core/time_control.h"
#include "core/vehicle_keeper.h"
#include "core/vehicle_kinds.h"
#include "core/video_writer.h"
#include "core/weapon_names.h"
#include "plugin/actors.h"
#include "plugin/current_map.h"
#include "plugin/scene_take.h"
#include "plugin/stage.h"
#include "plugin/anim_library.h"
#include "plugin/fly.h"
#include "plugin/game_window.h"
#include "plugin/ground.h"
#include "plugin/keys.h"
#include "plugin/lights.h"
#include "plugin/log.h"
#include "plugin/mission_area.h"
#include "plugin/mission_flow.h"
#include "plugin/playback_trace.h"
#include "core/seek_settle.h"
#include "plugin/overlay.h"
#include "plugin/settings.h"
#include "plugin/sl_tap.h"
#include "plugin/vehicles.h"
#include "plugin/walker.h"
#include "plugin/weapons.h"
#include "plugin/world_time.h"
#include "ui/files.h"
#include "kinhook/core/memory.hpp"

namespace bf6d::director {
namespace {

using ui::Knob;

constexpr float kPi = 3.14159265358979f;
constexpr float kLensWithoutOne = 55.0f;
constexpr float kDefaultSpeed = 6.0f;
constexpr float kDofFocus = 5.0f;        // metres
constexpr float kDofBlur = 0.5f;
// Film grain's amount that matched the level's own (2026-12-07): what a colour is given to when
// the game does not force the grain.
constexpr float kLevelGrain = 3.0f;
constexpr float kChest = 1.2f;           // metres above a soldier's feet: what the camera frames
constexpr float kFrameDistance = 3.5f;   // metres from the camera to the framed soldier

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
//
// Added the same way later that day: TemporalAAPostSharpeningAmount (the game's 1 gave a
// detail of 0.024; 0 gave 0.018, 3 gave 0.039); ForceEVCompensation with its switch (+1.5 EV
// lit two thirds of the pixels, and the game's metering stays at work); ForceBloomScale (the
// level's own glow measured as an amount of about 0.22: 0 took 0.020 off the mean, 1 added
// 0.059); ForceVignetteScale (the game's own is exactly 1: 0 lit the corners by 0.09, 1.5
// darkened them by 0.27); DynamicAOEnable (1.2 percent of the pixels, in corners and under
// things); ScreenSpaceRaytraceEnable (reflections on wet ground, small);
// RenderPlaneOverlayEnable (the whole interface: objectives, compass, markers and the dots
// over friendly soldiers); VisualTerrain DrawEnable (the ground goes, the sky shows through
// it); EmitterSystem EnableRendering (dust and smoke). Ignored by the game at run time, and
// so left out: PostProcess Hue, the three channels of Saturation, Contrast and Brightness,
// LocalExposureEnable, AdaptationTimeEnable, EVClampEnable, ForceVignetteColor,
// ForceChromostereopsisEnable; WorldRender SkyRenderMode,
// SkyCelestialEnable and GBufferForceAlbedo; Render StaticModelEnable, StaticModelMeshes-
// Enable, EntityRenderEnable and EdgeModelsEnable; VisualEnvironment SkyRotationPhi;
// VegetationSystem Enable; MeshScattering Enabled (little); Decal DrawEnable; SyncedBFSettings
// EnableNameTag, PingMarkersEnabled and NoHud; BFServer EnableAlwaysFog; Mesh ForceLod and
// ShadowDistanceScale.
//
// And later still: Render DisplayMappingVersion, the tone curve (the game's 4; 3 lifted the
// green and blue means by 0.01 and 0.02 and the detail from 0.024 to 0.027, 0 brightened the
// picture by 0.014 and flattened it to 0.021); WorldRender FilmicEffectsEnable (off: the
// middle of the picture stayed, its edges moved and lost their colour fringes, the detail
// rose from 0.024 to 0.035); WorldRender SkyRenderEnable (off: the sky went black).
// RimeSettings DrawEnable also hides the whole interface, like RenderPlaneOverlayEnable.
// Ignored: PostProcess ColorGradingForceUpdateAlways (with Saturation 0 the picture kept its
// colour); Render DisplayMappingSdrPeakLuma; WorldRender SkyHeightFogEnable, SkyDepthFog-
// Enable (0.1 percent); ParticipatingMedia VolumetricRenderingEnable. Changed it, but not
// kept: WorldRender LensDirtEnable and LensFlaresEnable (small), OutdoorKeyLightEnable (the
// sun's light: the game's exposure chases it for seconds).
//
// Film grain's own settings (2026-12-07, the world frozen, so that only the grain moved; they
// had been put down as ignored the day before, by a measure that could not see grain): Force-
// FilmGrainColorScale, its amount (1 next to none, about 3 the level's own, 8 to 12 heavy, 0
// none); ForceFilmGrainTextureScale, the scale of its pattern (the smaller, the coarser; the
// level's own is 1.5: the grain alone, two frames of a frozen world apart, kept as much of
// itself one and two pixels along at 1.5 as with the level's own, to within 0.01, so the editor
// shows 1.5 over it as the grain's size); ForceFilmGrainRandomEnable (0: one pattern holds
// still, and the change from frame to frame falls to a tenth); ForceFilmGrainLinearFiltering-
// Enable (0: crisper grain). Later that day, the colour scale's three floats one by one: the
// grain is one grey pattern, and each float scales it in its own channel (at 10, 0, 0 only red
// moved), so the grain can be given a colour and a saturation (core/grain_tint.h).
enum class Kind {
  Float,       // a float
  Int,         // an int, written as the value rounded
  Bool,        // a byte, 0 or 1
  ForceInt,    // an int: 1 forces it on, the game's own value (-1: not forced) is off
  ForceFloat,  // a float the game keeps at -1 when it is not forced; the editor's 0 is the game's own
  ForceVec,    // `count` floats given one value; -1 each while the game does not force them
  ForceSwitch, // an int: -1 while the game does not force it (shown on), 0 or 1 forced off or on
  Shift,       // a float that counts while the byte at `enable` is 1; the editor's 0 is none
};

struct Field {
  Knob knob;
  const char* name;      // for commands
  const char* group;
  uint32_t offset;
  Kind kind;
  uint8_t count = 1;     // ForceVec: how many floats
  uint32_t enable = 0;   // Shift: where its switch is
  float unset = -1.0f;   // ForceVec: what the editor shows while the game does not force it
  float inverse = 0;     // ForceVec: above 0, the editor shows this over the game's value (core/forced_value.h)
};

const Field kFields[] = {
    {Knob::LookBrightness, "brightness", "Render", 0xE4, Kind::Float},     // WorldBrightnessAdjustment
    {Knob::LookFade, "fade", "Render", 0x158, Kind::ForceFloat},          // ForceWorldFadeAmount
    {Knob::LookSharpness, "sharpness", "WorldRender", 0x3D0, Kind::Float},   // TemporalAAPostSharpeningAmount
    {Knob::LookTone, "tone", "Render", 0x138, Kind::Int},                      // DisplayMappingVersion
    {Knob::LookExposureShift, "exposure-shift", "PostProcess", 0x1E0, Kind::Shift, 1, 0x35E},   // ForceEVCompensation
    {Knob::LookExposureFixed, "exposure-fixed", "PostProcess", 0x389, Kind::Bool},
    {Knob::LookExposure, "exposure", "PostProcess", 0x260, Kind::Float},
    {Knob::LookBloom, "bloom", "PostProcess", 0x368, Kind::Bool},
    {Knob::LookBloomAmount, "bloom-amount", "PostProcess", 0x30, Kind::ForceVec, 3, 0, -1.0f},   // ForceBloomScale
    {Knob::LookVignette, "vignette", "PostProcess", 0x380, Kind::Bool},
    {Knob::LookVignetteAmount, "vignette-amount", "PostProcess", 0x1C4, Kind::ForceVec, 2, 0, 1.0f},   // ForceVignetteScale
    {Knob::LookGrain, "grain", "PostProcess", 0x364, Kind::Bool},
    {Knob::LookGrainAmount, "grain-amount", "PostProcess", 0x40, Kind::ForceVec, 3, 0, -1.0f},           // ForceFilmGrainColorScale
    {Knob::LookGrainSize, "grain-size", "PostProcess", 0x1BC, Kind::ForceVec, 2, 0, -1.0f, 1.5f},       // ForceFilmGrainTextureScale
    {Knob::LookGrainMoving, "grain-moving", "PostProcess", 0x2F0, Kind::ForceSwitch},                   // ForceFilmGrainRandomEnable
    {Knob::LookGrainSoft, "grain-soft", "PostProcess", 0x1D4, Kind::ForceSwitch},   // ForceFilmGrainLinearFilteringEnable
    {Knob::LookLens, "lens", "WorldRender", 0x827, Kind::Bool},                // FilmicEffectsEnable
    {Knob::LookOcclusion, "occlusion", "PostProcess", 0x375, Kind::Bool},     // DynamicAOEnable
    {Knob::LookReflections, "reflections", "PostProcess", 0x37F, Kind::Bool},  // ScreenSpaceRaytraceEnable
    {Knob::LookDof, "dof", "PostProcess", 0x224, Kind::ForceInt},
    {Knob::LookDofFocus, "dof-focus", "PostProcess", 0x1D8, Kind::Float},
    {Knob::LookDofBlur, "dof-blur", "PostProcess", 0x258, Kind::Float},
    {Knob::WorldInterface, "interface", "Render", 0x1D7, Kind::Bool},          // RenderPlaneOverlayEnable
    {Knob::WorldGround, "ground", "VisualTerrain", 0x1A8, Kind::Bool},         // DrawEnable
    {Knob::WorldParticles, "particles", "EmitterSystem", 0x15A, Kind::Bool},   // EnableRendering
    {Knob::WorldSky, "sky", "WorldRender", 0x237, Kind::Bool},                 // SkyRenderEnable
    {Knob::WorldSun, "sun", "WorldRender", 0x793, Kind::Bool},                 // OutdoorLightEnable
};
constexpr size_t kFieldCount = sizeof(kFields) / sizeof(kFields[0]);

// What the blank canvas takes away: all switched off together, and the level's soldiers (not
// the film's actors) hidden with them.
constexpr Knob kCanvas[] = {Knob::WorldInterface, Knob::WorldGround, Knob::WorldParticles};

// Names of the knobs the plugin reaches itself, for commands.
struct Named {
  Knob knob;
  const char* name;
};
const Named kOwnKnobs[] = {
    {Knob::CameraFov, "fov"},      {Knob::CameraRoll, "roll"},          {Knob::FlySpeed, "speed"},
    {Knob::WorldFrozen, "frozen"}, {Knob::WorldSpeed, "world-speed"},   {Knob::WorldCanvas, "canvas"},
    {Knob::WorldSoldiers, "soldiers"}, {Knob::WorldOwnSoldier, "own-soldier"},
    {Knob::LookGrainSaturation, "grain-saturation"}, {Knob::LookGrainHue, "grain-hue"},
    {Knob::WorldNight, "night"},
};

constexpr size_t kLargestField = 12;   // three floats

size_t Size(const Field& field) {
  switch (field.kind) {
    case Kind::Bool: return 1;
    case Kind::ForceVec: return 4u * field.count;
    default: return 4;
  }
}

// What the plugin changed, so it can be put back.
struct Saved {
  bool held = false;
  uintptr_t address = 0;
  uint8_t bytes[kLargestField] = {};
  uint8_t enable = 0;   // Shift: the switch as the game had it
};

std::mutex g_mutex;   // everything below; taken before any lock of the flight's
bool g_supported = false;
std::unique_ptr<Document> g_doc;
std::unique_ptr<ui::DirectorUi> g_ui;
// Whether the film was the cinematic at the last Apply (Document::cinematic). The world's clock is
// not the film's: a film plays on through a frozen world, its actors posed by the director
// (FilmPace::ThroughFrozen). Until then a frozen world was let run while a film played.
bool g_was_cinematic = false;
// The director's own camera, where it was when Play cinematic began while the view is not the
// film's camera (Document::looking_through): it goes back there when the cinematic is over.
struct FreePose {
  bool kept = false;
  float position[3] = {};
  float angles[3] = {};
  float fov = 0;
};
FreePose g_free_pose;
bool g_was_looking = false;
CameraPath g_path;                 // the camera in use's path, as last placed
int g_path_camera = 0;
double g_placed_time = -1;
float g_game_fov = kLensWithoutOne;
Saved g_saved[kFieldCount];
uintptr_t g_instance[kFieldCount];  // the group's instance, looked up at most a second ago (ReadGame)
// When the groups were looked up last, and whether a read of a field has failed since: the
// editor's frames look them up again a second later, or at once after a failed read.
constexpr auto kFindEvery = std::chrono::seconds(1);
std::chrono::steady_clock::time_point g_found_at{};
bool g_find_again = true;
// The game's values for one frame of the editor, read once at its start (ReadGame). The editor
// asks for them many times a frame, and each guarded read of the game's memory is a call into
// the system.
struct Snapshot {
  bool read[kFieldCount] = {};     // the field could be read
  float value[kFieldCount] = {};   // as ReadField gives it
  uint8_t raw[kFieldCount][kLargestField] = {};   // its bytes as read: film grain's colour is in them
  fly::State flight;
  sl_tap::Camera drawn;
  world_time::State time;
  std::vector<vehicles::Held> vehicles;
};
Snapshot g_snap;
// Film grain's colour as last given (core/grain_tint.h), for when the game's floats have none to
// read it from: no grain at all, or grey grain for the hue.
float g_grain_saturation = 0;      // 0 to 1
float g_grain_hue = kGrainHueDefault;
// The World page's night (core/night.h): the sun and the exposure shift it changed, to put back.
Night g_night;
// Calm stage (core/calm.h): whether a clear it asked for is awaited, the stage's count of finished
// clears when it was asked, and how many it has asked for since it was switched on.
Calm g_calm;
bool g_calm_waiting = false;
uint64_t g_calm_serial = 0;
size_t g_calm_clears = 0;

double CalmSeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
bool g_in_frame = false;          // the editor's frame is being drawn: the host answers from g_snap
std::atomic<bool> g_typing{false};
std::atomic<bool> g_fly_request{false};
std::atomic<bool> g_record_request{false};   // the editor's Record button, for the free camera's watcher
// An actor's take (core/walk.h Walk::take), under g_mutex: the actor asked for (by the Actor page or
// `record start for`), taken by the take that starts within kTakeAskedFor of the asking (so that one
// asked for in vain does not make a later camera take an actor's); then the actor of the take under
// way, the frame it began at, and whether one is being recorded at all.
int g_take_asked = 0;
std::chrono::steady_clock::time_point g_take_asked_at{};
constexpr std::chrono::seconds kTakeAskedFor{3};
int g_take_actor = 0;
int g_take_frame = 0;
bool g_taking = false;
// The scene the newest recording took with it (plugin/scene_take.h: every soldier's and vehicle's
// transform and parts, tick by tick), and where on the film it lies: under g_mutex. While the playhead
// is in its place the game draws the recorded moment; outside it, the scene is the game's own.
struct FilmScene {
  SceneSpan span;              // span.item 0: the film has none
  uint64_t serial = 0;         // the document it was recorded into
  uint64_t generation = 0;     // the scene take it is (scene_take::Generation)
  bool on = true;              // `scene film on|off`
  bool shown = false;          // the take is given to the game's calls now
  double at = -1;              // the recording's seconds last asked for
};
FilmScene g_scene;
// What AddTake put on the film last, for the scene that came with it (SceneTaken).
struct TakePlace {
  int item = 0;
  int start = 0;
  double lead = 0;
};
TakePlace g_take_place;
// The person in an actor's body for his take (StepIntoTheActor): he waits, hidden, where the
// person's soldier stood, and both go back when it ends (StepOutOfTheActor).
struct StandIn {
  int actor = 0;              // 0: nobody stands in
  uintptr_t soldier = 0;      // his soldier
  float person_was[3] = {};   // where the person's soldier stood: he waits there
  float person_heading = 0;
  WalkPoint body{};           // where his body stood: the take begins once the person is there
};
StandIn g_stand_in;
float g_monitor[4] = {};
// Who is drawn (core/cast.h): the person's own soldier is hidden from the start, as a director
// wants it, and stays hidden from one free camera to the next until the World page says
// otherwise; the level's soldiers are drawn until the World page hides them; the film's actors
// are drawn unless hidden on their page.
Cast g_cast;
// True during Pass 2 (Clean Plate) of a multi-pass video export: hides all actors and level
// soldiers cleanly via 1-byte visibility without disturbing marks, leases, or track eye toggles.
bool g_clean_plate_pass = false;
// The soldier each actor of the film was given, by the actor's item id. A lease outlives its
// item, so that an undo that brings the actor back brings its soldier too, and goes with the
// document it was made for: a new film, or one opened from a file, starts with none.
struct Lease {
  uintptr_t soldier = 0;
  int number = 0;   // the soldier's number (actors::Actor), for its name
};
std::map<int, Lease> g_leases;
uint64_t g_leases_of = 0;          // the document (Document::serial) they were made for
// The game's interface (World page): the director hides it while the free camera is on, unless the
// person showed it.
bool g_interface_shown = false;
// File > Export still: one at a time, on a thread of its own (the frame is read on the presenting
// thread, which the editor draws on). Not under g_mutex: the thread waits on a present, and a
// present takes g_mutex.
std::mutex g_still_mutex;
ui::StillNow g_still;
std::thread g_still_thread;
float g_picture_aspect = 16.0f / 9.0f;   // the game's picture, width over height, as last drawn
std::vector<std::string> g_actions;   // the editor's actions asked for by command, run in its next frame

// A camera that is not the hands' nor the film's for a while: the catalog's booth looks at the
// soldier shown in it, a video being written goes through the path frame by frame. The flight's
// tick puts the camera there every step, so nothing else steers it. Under a lock of its own,
// taken last and never held over a wait: the tick reads it before it tries g_mutex.
struct Forced {
  bool on = false;
  float position[3] = {};
  float angles[3] = {};
  float fov = 0;
};
std::mutex g_forced_mutex;
Forced g_forced;

// File > Export a video: the camera's path from its first key to its last, frame by frame, on a
// thread of its own. Not under g_mutex, as the still.
std::mutex g_video_mutex;
ui::VideoNow g_video;
std::thread g_video_thread;
std::atomic<bool> g_video_cancel{false};
std::atomic<bool> g_exporting{false};

// Silent passive BC1 (DXT1) scrub cache: captures clean live frames asynchronously on the GPU
// and compresses them on a dedicated background worker so scrubbing across watched ranges runs
// at 120+ FPS with zero UI clutter and zero SetTimelineFreeze conflicts.
struct ScrubRawJob {
  overlay::ScrubCaptureMeta meta;
  std::vector<uint8_t> raw;
  size_t row_pitch = 0;
};
RamPreviewStore g_ram_preview;
std::atomic<bool> g_ram_preview_enabled{true};
std::atomic<bool> g_ram_preview_showing{false};
std::atomic<int> g_ram_preview_shown_frame{-1};
std::atomic<bool> g_ram_preview_scrub_hold{false};
uint64_t g_visual_epoch = 0;
std::atomic<uint64_t> g_active_cache_serial{0};
std::atomic<uint64_t> g_active_cache_rev{0};
std::atomic<int> g_active_cache_cam{0};

// Allocated lazily on first capture and torn down cleanly in director::Shutdown(). Held via raw
// pointer so a direct ExitProcess() (without unload) never invokes ~std::thread() -> std::terminate().
struct ScrubEncoder {
  std::mutex mutex;
  std::condition_variable cv;
  std::deque<ScrubRawJob> queue;
  std::thread thread;
  bool stop = false;
};
std::mutex g_scrub_enc_life_mutex;
ScrubEncoder* g_scrub_enc = nullptr;
bool g_scrub_enc_shutting_down = false;

bool g_scrub_cache_armed = false;
int g_last_live_frame = -1;
uint64_t g_last_live_serial = 0;
uint64_t g_last_live_rev = 0;
int g_last_live_cam = 0;
int g_capture_last_frame = -1;
uint64_t g_capture_last_serial = 0;
uint64_t g_capture_last_rev = 0;
int g_capture_last_cam = 0;
int g_capture_stable_presents = 0;
uint64_t g_capture_pass_id = 0;
bool g_capture_was_playing = false;
float g_capture_pass_speed = 1.0f;
int g_capture_pass_start_frame = -1;
int g_capture_pass_last_sent_frame = -1;
struct RecentScrubCapture {
  uint64_t serial = 0;
  uint64_t rev = 0;
  int cam_id = 0;
  uint64_t pass_id = 0;
  int frame = -1;
};
std::array<RecentScrubCapture, 8> g_capture_inflight{};
size_t g_capture_inflight_next = 0;

// The actors' clips (core/performance.h): what each actor's soldier was last asked for, tick by tick.
ClipFollower g_follower;
// Orders the stage refused before it had read the level, asked again once it has (core AskAgain).
AskAgain g_ask_again;
// The actors' walks (core/walk_plan.h): whom the game walks now (plugin/walker.h).
WalkFollower g_walk_follower;

// The catalog's booth (core/portrait.h): a spot in front of where the director's camera was, the
// camera looking at it, and the soldier shown standing on it.
struct BoothRoom {
  bool open = false;
  float spot[3] = {};              // where he stands: his feet
  bool grounded = false;           // the game's ground told of the spot's height
  bf6d::Booth view;                // the type, not director::Booth()
  float back_position[3] = {};     // the director's camera, for when the booth closes
  float back_angles[3] = {};
  float back_fov = 0;
  uint64_t kind = 0;               // the kind asked for last
  bool waiting = false;            // he is on his way (the stage's spawn)
  uint64_t asked_serial = 0;       // stage::LastSpawn().serial when he was asked for
  uintptr_t soldier = 0;           // who stands there
  bool failed = false;
  std::string note;
  // Whether he stands there, looked at a few times a second.
  std::chrono::steady_clock::time_point looked_at{};
  bool standing = false;
  float feet[3] = {};
  std::chrono::steady_clock::time_point stood_since{};
};
BoothRoom g_booth;
// Each kind's portrait in the sheet (overlay::SetPortrait), by the kind's id; and the thread that
// cuts one from the game's frame. Under a lock of their own.
std::mutex g_portrait_mutex;
std::map<uint64_t, int> g_portrait_cells;
std::thread g_portrait_thread;
std::atomic<bool> g_portrait_busy{false};
// The pictures that came with the plugin (core/portrait_pack.h), found by a kind's kit. They take
// the sheet's first cells; a kind without one gets his picture the first time he is shown, in a
// cell after them. Under g_portrait_mutex. The pack is a resource of this module: its pixels stay
// as long as the plugin.
std::vector<PackedPortrait> g_packed;
std::vector<PackedPortrait> g_vehicle_packed;

// Not under g_mutex but a lock of its own, taken last: the seconds the flight's ticks could not
// move the film on because g_mutex was taken, for the next tick that gets it (Tick).
std::mutex g_owed_mutex;
float g_owed = 0;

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
  g_found_at = std::chrono::steady_clock::now();
  g_find_again = false;
}

// Looks the group of field `i` up again now, for every field of that group.
void FindGroup(size_t i) {
  const uintptr_t instance = g_supported ? settings::Find(kFields[i].group) : 0;
  for (size_t j = 0; j < kFieldCount; ++j) {
    if (std::strcmp(kFields[j].group, kFields[i].group) == 0) g_instance[j] = instance;
  }
}

// A field's value as the editor shows it, from its bytes as read (Size of them, the rest 0) and,
// for a Shift, its switch.
bool Decode(const Field& field, const uint8_t* bytes, uint8_t enable, float* out) {
  float real = 0;
  int32_t whole = 0;
  std::memcpy(&real, bytes, sizeof(real));
  std::memcpy(&whole, bytes, sizeof(whole));
  if (field.kind == Kind::ForceVec) {
    // The strongest of its floats. The editor gives them one value, but film grain's colour
    // gives each of the grain's three its own (core/grain_tint.h), and its amount is the most.
    for (size_t k = 1; k < field.count; ++k) {
      float next = 0;
      std::memcpy(&next, bytes + 4 * k, sizeof(next));
      if (!std::isfinite(next)) return false;
      real = std::max(real, next);
    }
  }
  switch (field.kind) {
    case Kind::Float:
      if (!std::isfinite(real)) return false;
      *out = real;
      return true;
    case Kind::Int:
      *out = static_cast<float>(whole);
      return true;
    case Kind::ForceFloat:
      if (!std::isfinite(real)) return false;
      *out = real < 0 ? 0.0f : real;
      return true;
    case Kind::Bool:
      *out = bytes[0] ? 1.0f : 0.0f;
      return true;
    case Kind::ForceInt:
      *out = whole == 1 ? 1.0f : 0.0f;
      return true;
    case Kind::ForceVec:
      return ShownForcedVec(real, field.unset, field.inverse, out);
    case Kind::ForceSwitch:
      *out = ShownForcedSwitch(whole);
      return true;
    case Kind::Shift:
      if (!enable) {
        *out = 0.0f;
        return true;
      }
      if (!std::isfinite(real)) return false;
      *out = real;
      return true;
  }
  return false;
}

// One field's value, read from the game now; its bytes into `raw` (kLargestField of them) when
// asked for.
bool ReadField(size_t i, float* out, uint8_t* raw = nullptr) {
  const Field& field = kFields[i];
  if (!g_instance[i]) return false;
  uint8_t bytes[kLargestField] = {};
  uint8_t enable = 1;
  // A Shift that is switched off is none, whatever its value: the value is not read then.
  if (field.kind == Kind::Shift) {
    if (!kinhook::memory::ReadValue(g_instance[i] + field.enable, &enable)) return false;
    if (!enable) return Decode(field, bytes, enable, out);
  }
  if (!kinhook::memory::ReadSafe(g_instance[i] + field.offset, bytes, Size(field))) return false;
  if (raw) std::memcpy(raw, bytes, sizeof(bytes));
  return Decode(field, bytes, enable, out);
}

// Every field's value into the snapshot, in one guarded read of them all. That read succeeds
// or fails as a whole; when it fails, each field is read on its own. A field that cannot be
// read has the groups looked up again in the next frame.
void ReadFields() {
  uint8_t enable[kFieldCount] = {};
  kinhook::memory::ReadSpan spans[kFieldCount * 2];
  size_t count = 0;
  for (size_t i = 0; i < kFieldCount; ++i) {
    g_snap.read[i] = false;
    std::memset(g_snap.raw[i], 0, sizeof(g_snap.raw[i]));
    if (!g_instance[i]) continue;
    const Field& field = kFields[i];
    spans[count++] = {g_instance[i] + field.offset, g_snap.raw[i], Size(field)};
    if (field.kind == Kind::Shift) spans[count++] = {g_instance[i] + field.enable, &enable[i], sizeof(enable[i])};
  }
  if (count == 0) return;
  const bool batch = kinhook::memory::ReadBatchSafe(spans, count);
  for (size_t i = 0; i < kFieldCount; ++i) {
    if (!g_instance[i]) continue;
    g_snap.read[i] = batch ? Decode(kFields[i], g_snap.raw[i], enable[i], &g_snap.value[i])
                           : ReadField(i, &g_snap.value[i], g_snap.raw[i]);
    if (!g_snap.read[i]) g_find_again = true;
  }
}

// What the editor shows of the game, read once for its frame: the settings in one batch, the
// flight and the world's time once each. The groups are looked up again at most once a
// second, and in the next frame after a read failed.
void ReadGame() {
  if (g_find_again || std::chrono::steady_clock::now() - g_found_at >= kFindEvery) FindInstances();
  ReadFields();
  g_snap.flight = fly::Get();
  g_snap.time = world_time::Get();
  g_snap.vehicles = vehicles::SnapshotHeld();
}

// While the editor's frame is drawn, the host answers from the frame's snapshot.
struct InFrame {
  InFrame() { g_in_frame = true; }
  ~InFrame() { g_in_frame = false; }
  InFrame(const InFrame&) = delete;
  InFrame& operator=(const InFrame&) = delete;
};

// A field's value for the editor: as read for the frame while the editor draws, else read now.
bool FieldValue(size_t i, float* out) {
  if (!g_in_frame) return ReadField(i, out);
  if (!g_snap.read[i]) return false;
  *out = g_snap.value[i];
  return true;
}

// The snapshot takes a field the plugin has just written, so the rest of the frame shows it.
void Reread(size_t i) {
  std::memset(g_snap.raw[i], 0, sizeof(g_snap.raw[i]));
  g_snap.read[i] = ReadField(i, &g_snap.value[i], g_snap.raw[i]);
}

// The flight and the world's time as the host tells the editor: as read for the frame while
// the editor draws, else as they are now.
fly::State Flight() { return g_in_frame ? g_snap.flight : fly::Get(); }
world_time::State Time() { return g_in_frame ? g_snap.time : world_time::Get(); }

// Puts the bytes the game had back, if the field is still where they were read.
void WriteSaved(size_t i, const Saved& saved) {
  const Field& field = kFields[i];
  kinhook::memory::WriteSafe(saved.address, saved.bytes, Size(field));
  if (field.kind == Kind::Shift) {
    kinhook::memory::WriteSafe(saved.address - field.offset + field.enable, &saved.enable, sizeof(saved.enable));
  }
}

// Where field `i` is to be written, with the bytes the game had there kept for RestoreField
// unless they are kept already. False when the field cannot be reached.
bool HoldField(size_t i, uintptr_t* address) {
  const Field& field = kFields[i];
  // A write looks its group up again first: the frame's instance may be a second old
  // (ReadGame), and a group that went with its level must not be written to.
  FindGroup(i);
  if (!g_instance[i]) return false;
  *address = g_instance[i] + field.offset;
  Saved& saved = g_saved[i];
  if (saved.held && saved.address != *address) saved.held = false;   // another level: its own values
  if (!saved.held) {
    if (!kinhook::memory::ReadSafe(*address, saved.bytes, Size(field))) return false;
    if (field.kind == Kind::Shift && !kinhook::memory::ReadValue(g_instance[i] + field.enable, &saved.enable)) return false;
    saved.address = *address;
    saved.held = true;
  }
  return true;
}

// A ForceVec's floats, each its own (WriteField gives them all one value): film grain's colour.
bool WriteFieldFloats(size_t i, const float* values) {
  const Field& field = kFields[i];
  for (size_t k = 0; k < field.count; ++k) {
    if (!std::isfinite(values[k])) return false;
  }
  uintptr_t address = 0;
  return HoldField(i, &address) && kinhook::memory::WriteSafe(address, values, Size(field));
}

bool WriteField(size_t i, float value) {
  const Field& field = kFields[i];
  uintptr_t address = 0;
  if (!std::isfinite(value) || !HoldField(i, &address)) return false;
  Saved& saved = g_saved[i];
  switch (field.kind) {
    case Kind::ForceVec: {
      float game = 0;
      if (!WrittenForcedVec(value, field.inverse, &game)) {
        WriteSaved(i, saved);
        return true;
      }
      float values[kLargestField / 4];
      for (float& v : values) v = game;
      return kinhook::memory::WriteSafe(address, values, Size(field));
    }
    case Kind::Shift: {
      // Next to nothing is none: the game's own switch and value come back.
      if (std::fabs(value) < 0.05f) {
        WriteSaved(i, saved);
        return true;
      }
      const uint8_t on = 1;
      return kinhook::memory::WriteSafe(address, &value, sizeof(value)) &&
             kinhook::memory::WriteSafe(g_instance[i] + field.enable, &on, sizeof(on));
    }
    default:
      break;
  }
  switch (field.kind) {
    case Kind::Float:
      return kinhook::memory::WriteSafe(address, &value, sizeof(value));
    case Kind::Int: {
      const int32_t whole = static_cast<int32_t>(std::lround(value));
      return kinhook::memory::WriteSafe(address, &whole, sizeof(whole));
    }
    case Kind::ForceFloat: {
      // 0 is not forced: whatever the game had.
      float forced = value;
      if (value <= 0) std::memcpy(&forced, saved.bytes, sizeof(forced));
      return kinhook::memory::WriteSafe(address, &forced, sizeof(forced));
    }
    case Kind::Bool: {
      const uint8_t on = value > 0.5f ? 1 : 0;
      return kinhook::memory::WriteSafe(address, &on, sizeof(on));
    }
    case Kind::ForceInt: {
      int32_t forced = 1;
      if (value <= 0.5f) std::memcpy(&forced, saved.bytes, sizeof(forced));
      if (value <= 0.5f && forced == 1) forced = -1;
      return kinhook::memory::WriteSafe(address, &forced, sizeof(forced));
    }
    case Kind::ForceSwitch: {
      const int32_t forced = WrittenForcedSwitch(value);
      return kinhook::memory::WriteSafe(address, &forced, sizeof(forced));
    }
    default:
      return false;   // written above
  }
}

// Puts one field back as the game had it, if it is still where it was.
void RestoreField(size_t i) {
  Saved& saved = g_saved[i];
  if (!saved.held) return;
  const uintptr_t instance = g_supported ? settings::Find(kFields[i].group) : 0;
  if (instance && instance + kFields[i].offset == saved.address) WriteSaved(i, saved);
  saved.held = false;
}

// Film grain's colour (core/grain_tint.h). The game holds it in the three floats of the grain's
// colour scale (LookGrainAmount), one a channel: the strongest is the amount, and how much less
// the others are is the colour.
struct Grain {
  bool forced = false;   // the game's own grain is replaced, by grain of `amount`
  float amount = 0;
  float saturation = 0;  // 0 grey to 1 the hue at full strength
  float hue = kGrainHueDefault;
};

// A saturation given while the game's own grain was in, forced it at the level's own amount: a
// colour lent the grain its amount, and taking the colour away gives the game's own grain back.
bool g_grain_lent = false;

// A hue in degrees from 0 to 360. 360 stays 360, the slider's right end; the rest comes round.
float WrapHue(float hue) {
  if (!std::isfinite(hue)) return kGrainHueDefault;
  if (hue >= 0 && hue <= 360.0f) return hue;
  const float wrapped = std::fmod(hue, 360.0f);
  return wrapped < 0 ? wrapped + 360.0f : wrapped;
}

// The grain's three floats as the game holds them: as read for the frame while the editor draws,
// else read now. False when they cannot be read.
bool GrainScalesNow(size_t i, float scales[3]) {
  static_assert(kLargestField >= 3 * sizeof(float), "the grain's three floats");
  if (g_in_frame) {
    if (!g_snap.read[i]) return false;
    std::memcpy(scales, g_snap.raw[i], 3 * sizeof(float));
    return true;
  }
  return g_instance[i] && kinhook::memory::ReadSafe(g_instance[i] + kFields[i].offset, scales, 3 * sizeof(float));
}

// The grain as the editor shows it. The game's own grain is grey. Grain forced to none, and grey
// grain, have no colour to read: they show the one given last.
Grain GrainNow() {
  Grain grain;
  grain.hue = g_grain_hue;
  size_t i = 0;
  float scales[3] = {};
  if (!FieldOf(Knob::LookGrainAmount, &i) || !GrainScalesNow(i, scales)) return grain;
  float hue = g_grain_hue;
  if (!ReadGrainScales(scales, &grain.amount, &grain.saturation, &hue)) return grain;   // the game's own
  grain.forced = true;
  if (grain.amount <= 0) {
    grain.saturation = g_grain_saturation;
    return grain;
  }
  // Within half a degree of the hue given last it is that hue: 0 and 360 are one red, and the
  // slider stays where it was let go.
  const float apart = std::fabs(hue - g_grain_hue);
  if (std::min(apart, 360.0f - apart) >= 0.5f) grain.hue = hue;
  return grain;
}

// Grain of `amount` (0 or more) in a colour, each of its three floats its own. The colour is
// kept for when the grain has none to read it from.
bool WriteGrain(float amount, float saturation, float hue) {
  size_t i = 0;
  if (!FieldOf(Knob::LookGrainAmount, &i) || !std::isfinite(amount) || amount < 0) return false;
  g_grain_saturation = std::isfinite(saturation) ? std::min(1.0f, std::max(0.0f, saturation)) : 0.0f;
  if (g_grain_saturation < kGrainLeastSaturation) g_grain_saturation = 0;   // as GrainScales writes it
  g_grain_hue = WrapHue(hue);
  float scales[3] = {};
  GrainScales(amount, g_grain_saturation, g_grain_hue, scales);
  const bool wrote = WriteFieldFloats(i, scales);
  Reread(i);
  return wrote;
}

// The game's own grain back, grey.
void RestoreGrain() {
  size_t i = 0;
  if (!FieldOf(Knob::LookGrainAmount, &i)) return;
  RestoreField(i);
  Reread(i);
  g_grain_lent = false;
}

// The leases of the document in use: none for a document that took the place of the one they
// were made for.
void CheckLeases() {
  const uint64_t serial = g_doc ? g_doc->serial() : 0;
  if (serial == g_leases_of) return;
  g_leases.clear();
  g_leases_of = serial;
}

// The film's actor with this id, or null when the shot has none.
const Item* ActorItem(int id) {
  if (!g_doc) return nullptr;
  for (const Item& item : g_doc->shot().items) {
    if (item.id == id && item.kind == ItemKind::Actor) return &item;
  }
  return nullptr;
}

// The film's actor that has this soldier, other than `except`; null when none has.
const Item* ActorOf(uintptr_t soldier, int except = 0) {
  for (const auto& [id, lease] : g_leases) {
    if (lease.soldier != soldier || id == except) continue;
    if (const Item* item = ActorItem(id)) return item;
  }
  return nullptr;
}

// The soldiers the film's actors have, by what they were given, whether a look finds them now or
// not (a look can be cut short: core/cast.h GoneWatch). The stage is told of them when it makes a
// soldier, so that it gives none of them again.
std::vector<uintptr_t> ActorsSoldiers() {
  std::vector<uintptr_t> out;
  for (const auto& [id, lease] : g_leases) {
    if (lease.soldier != 0 && ActorItem(id)) out.push_back(lease.soldier);
  }
  return out;
}

std::string SoldierName(int number) { return "Soldier " + std::to_string(number); }

// What a soldier is to the director and, for an actor, whether its page hides it.
Role RoleOf(const actors::Actor& soldier, bool* hidden) {
  *hidden = false;
  if (soldier.player) return Role::Own;
  const Item* item = ActorOf(soldier.entity);
  if (!item) return Role::Level;
  *hidden = item->hidden;
  return Role::Actor;
}

// Each soldier drawn or not as the film and the World page say (core/cast.h). Only while the
// free camera flies: outside it the person plays, and the level is theirs. A soldier the game
// keeps out of the picture itself is left so. True when a soldier was written.
//
// A soldier the stage made that no actor has is the director's, not the level's: he waits out of
// the picture until he is given to an actor, whatever the World page says of the level's
// soldiers. While the catalog's booth is open the one shown in it is drawn and nobody else is: he
// stands alone in front of the camera, wherever the film's actors are.
bool ApplyCast(const std::vector<actors::Actor>& all) {
  if (!g_supported || !fly::Get().flying) return false;
  CheckLeases();
  const std::vector<stage::Made> made = stage::MadeSoldiers();
  bool wrote = false;
  for (const actors::Actor& soldier : all) {
    bool hidden = false;
    const Role role = RoleOf(soldier, &hidden);
    bool want = g_clean_plate_pass ? false : WantDrawn(g_cast, role, hidden);
    const bool spare = role == Role::Level && std::any_of(made.begin(), made.end(), [&](const stage::Made& one) {
                         return one.client_soldier == soldier.entity;
                       });
    if (g_booth.open) {
      want = soldier.entity == g_booth.soldier;
    } else if (g_scene.shown && !g_clean_plate_pass) {
      // A recorded scene is shown: whoever was drawn while it was recorded is drawn again, the
      // person's own soldier and the level's among them, whatever the World page hides in a flight.
      want = DrawnInTake(role, hidden, spare);
    } else if (spare) {
      want = false;
    }
    switch (CastFor(want, soldier.visible, soldier.hid)) {
      case CastWrite::Draw:
        wrote = actors::SetVisible(soldier.entity, true) || wrote;
        break;
      case CastWrite::Hide:
        wrote = actors::SetVisible(soldier.entity, false) || wrote;
        break;
      case CastWrite::None:
        break;
    }
  }
  return wrote;
}

// The recorded scene is no longer given to the game: its calls pass as they come. Under g_mutex.
void LeaveScene() {
  if (!g_scene.shown) return;
  scene_take::Rest();
  g_scene.shown = false;
  g_scene.at = -1;
  ApplyCast(actors::List());
}

// The recorded scene under the film's playhead (FilmScene). Under g_mutex, wherever the film's time
// is placed: the flight's tick, and a video's frames.
void FollowScene() {
  if (g_scene.span.item == 0 || !g_doc) return;
  // It was recorded into another film, or another take of the scene has taken its place.
  if (g_scene.serial != g_doc->serial() || g_scene.generation != scene_take::Generation()) {
    LeaveScene();
    g_scene = FilmScene{};
    return;
  }
  const auto& items = g_doc->shot().items;
  const auto item = std::find_if(items.begin(), items.end(), [](const Item& one) { return one.id == g_scene.span.item; });
  double seconds = 0;
  // An item that is gone may come back by an undo: the scene waits for it.
  const bool in = g_scene.on && !g_taking && item != items.end() && !item->hidden &&
                  SecondsIn(g_scene.span, g_doc->time(), &seconds);
  if (!in) {
    LeaveScene();
    return;
  }
  if (g_scene.shown && seconds == g_scene.at) return;
  std::string error;
  if (!scene_take::ShowAt(seconds, &error)) {
    log::Line("film: the recorded scene cannot be shown: %s", error.c_str());
    LeaveScene();
    g_scene = FilmScene{};
    return;
  }
  g_scene.at = seconds;
  if (!g_scene.shown) {
    g_scene.shown = true;
    ApplyCast(actors::List());
  }
}

// The floor under an actor's mark, as the game's ground last told it (plugin/ground.h).
struct Floor {
  float at[3] = {0, 0, 0};   // the mark it was asked for
  float height = 0;
  bool known = false;
};
std::map<int, Floor> g_floors;
constexpr float kGroundLift = 0.05f;   // metres over a floor the game told of that a soldier is put
constexpr float kFrozenLift = 0.01f;   // the same while the world stands still

// The height of the floor under the actor's mark (core/cast kFloorReach); false when the game has
// not told of one. The game's ground answers only on the game's own thread, in the editor's frame:
// what it said last holds for the same spot from any other.
// The same for any spot the actor stands on (`at`): his mark, or where a cue has taken him from it.
bool FloorAt(int id, const float at[3], float* height, bool moving = false) {
  // Between rendered frames keep the last terrain sample for a short step.
  // A missed cast must never apply the 30 cm spawn lift to a walking actor.
  const float reach = moving && !g_in_frame ? 0.35f : 0.01f;
  Floor& floor = g_floors[id];
  float found = 0;
  const bool moving_needs_cast = !floor.known || std::fabs(floor.at[0] - at[0]) >= 0.20f ||
                                 std::fabs(floor.at[2] - at[2]) >= 0.20f || std::fabs(floor.at[1] - at[1]) >= 0.25f;
  if ((!moving || (g_in_frame && moving_needs_cast)) && ground::Below(at, kFloorReach, kFloorDepth, &found)) {
    for (int i = 0; i < 3; ++i) floor.at[i] = at[i];
    floor.height = found;
    floor.known = true;
  } else if (floor.known && (std::fabs(floor.at[0] - at[0]) > reach || std::fabs(floor.at[1] - at[1]) > 0.01f ||
                             std::fabs(floor.at[2] - at[2]) > reach)) {
    if (!moving || !g_in_frame) floor.known = false;
  }
  if (floor.known) *height = floor.height;
  return floor.known;
}

bool FloorUnder(const Item& item, float* height) { return FloorAt(item.id, item.position, height); }

// --- where the cues take the actors (core/root_motion.h) ---
//
// The game plays a cue on a soldier in place; the director moves and turns him along the cue's own
// path, from his mark, as far as the film has gone into his clips (a scrubbed timeline puts him
// where the cue would have taken him by then), and on from there for a cue played by hand.

constexpr float kRadians = 3.14159265f / 180.0f;

// What a cue does, by its name (stage::TravelOf): what it found, and a cue that goes nowhere, kept for
// good; a reading that failed is asked again once the stage has read the level anew or the library its
// clips (core/root_motion TravelKeeper).
TravelKeeper g_cue_travels;

const CueTravel* CueTravelOf(const std::string& cue) {
  stage::Status stage_now;
  anim_library::Status library;
  const auto era = [&] {
    stage_now = stage::Get();
    library = anim_library::Get();
    return stage_now.readings + library.generation;
  };
  return g_cue_travels.Of(cue, era, [&](CueTravel* out) {
    if (!stage_now.ready) return TravelKeeper::Read::NotYet;   // the cues are not known yet
    if (IsClipPath(cue) && !library.done) return TravelKeeper::Read::NotYet;   // nor the clips
    std::string why;
    if (!stage::TravelOf(cue, out, &why)) return TravelKeeper::Read::Failed;
    const bool fall = cue.find("_Death_") != std::string::npos && cue.find("Explosion") != std::string::npos;
    return fall || Moves(*out) ? TravelKeeper::Read::Moves : TravelKeeper::Read::Nowhere;
  });
}

// The heading an actor without a facing of his own (Item::faced) travels from: the one he had when a
// travelling cue was first his, kept while he has one.
std::map<int, float> g_travel_from;

// A cue played by hand (the Actor page's Perform): it goes on from where the film has him, counted
// in the world's own time from when the stage carried it out. The game plays it while the world
// runs at a pace it keeps; in a slower one the director poses him at each moment (core/performance
// HandCueDriver). When it is over he goes back to his mark, turned as he stood.
struct HandCue {
  std::string cue;
  uintptr_t soldier = 0;
  uint64_t asked_after = 0;   // stage::LastOutcome().serial when it was asked for
  std::chrono::steady_clock::time_point asked_at{};
  bool begun = false;
  double seconds = 0;
  double length = 0;          // the cue's own, in seconds; 0 when not known (it is never over)
  bool loops = false;
  HandCueDriver driver;
};
std::map<int, HandCue> g_hand_cues;
constexpr auto kHandCueWait = std::chrono::seconds(5);   // for the stage to carry one out

// An actor without a facing of his own whom a cue by hand turned: he is turned back to the heading
// he had before it, for a while after it ends (KeepMarks).
struct TurnBack {
  float heading = 0;
  std::chrono::steady_clock::time_point until{};
};
std::map<int, TurnBack> g_turn_backs;
constexpr auto kTurnBackFor = std::chrono::seconds(3);

// Where each actor was last placed, and when that last changed: he is taken along (Keep::travels)
// while it changes.
struct Placed {
  Placement at;
  float elevation = 0;
  std::chrono::steady_clock::time_point changed{};
};
std::map<int, Placed> g_placed;
// Kept at it a while after the last change, so that the stage can see him there (stage.h Keep).
constexpr auto kStillTravelling = std::chrono::milliseconds(2000);

std::shared_ptr<const DriveTracks> DriveTracksLocked();

bool HasTravel(const Item& item) {
  if (!item.walks.empty()) return true;   // his walks take him from his mark (core/walk_plan.h)
  for (const Clip& clip : item.clips) {
    if (DeathClip(clip) || CueTravelOf(clip.label)) return true;
  }
  const auto hand = g_hand_cues.find(item.id);
  return hand != g_hand_cues.end() && CueTravelOf(hand->second.cue);
}

// The film's time the actors' clips were last followed at (FollowClips): a film that plays on
// through a frozen world leaves every actor as he is (core/performance.h), and where his cues took
// him with him.
double g_travel_time = 0;

// The travel of his clips at that time.
Travel ClipTravel(const Item& item) {
  return TravelAlong(item.clips, g_travel_time, std::max(1, g_doc->film().fps),
                     [](const std::string& cue) { return CueTravelOf(cue); });
}

float RollHeight(const Item& actor) {
  const auto* fall = DeathAt(actor, g_travel_time);
  if (!fall || fall->label.find("Explosion") == std::string::npos) return 0;
  return FallHeight(CueTravelOf(fall->label), *fall, g_travel_time, g_doc->film().fps);
}

// Where the actor stands now: his mark, taken along by his clips and a cue by hand. False when no
// cue of his goes anywhere (he stands on his mark as it is).
bool PlacementOf(const Item& item, uintptr_t soldier, Placement* out) {
  Placement mark;
  for (int i = 0; i < 3; ++i) mark.position[i] = item.position[i];
  if (!HasTravel(item)) {
    g_travel_from.erase(item.id);
    return false;
  }
  if (item.faced) {
    mark.heading = item.heading * kRadians;
  } else {
    auto from = g_travel_from.find(item.id);
    if (from == g_travel_from.end()) {
      actors::Actor actor;
      if (!actors::Find(soldier, &actor)) return false;
      from = g_travel_from.emplace(item.id, actor.heading).first;
    }
    mark.heading = from->second;
  }
  const Clip* death = DeathAt(item, g_travel_time);
  // Where his walks have him at the film's time; his clips take him on from there.
  if (!item.walks.empty()) {
    const Stand stand = StandAt(item.walks, MarkOf(item), mark.heading, death ? death->start : g_travel_time, std::max(1, g_doc->film().fps),
                                MeasuredGaits());
    for (int i = 0; i < 3; ++i) mark.position[i] = stand.position[i];
    mark.heading = stand.heading;
  }
  if (death) {
    BlastReaction(g_doc->shot().items, DriveTracksLocked().get(), *death, g_travel_time, g_doc->film().fps, mark.position);
  }
  Placement placed = Moved(mark, ClipTravel(item));
  const auto hand = g_hand_cues.find(item.id);
  if (hand != g_hand_cues.end() && hand->second.begun) {
    if (const CueTravel* travel = CueTravelOf(hand->second.cue)) placed = Moved(placed, TravelInto(*travel, hand->second.seconds));
  }
  *out = placed;
  return true;
}

// --- cameras that watch, ride or see through the eyes of an actor (core/camera_rig.h) ---
//
// Where the actor is comes from the film's plan of him at the film's time (his mark, his walks, his
// clips' cues: PlannedSubject), so scrubbing, Play cinematic and a video see the same shot. What the
// plan does not say, the editor's view takes from the game (RigFill::Preview): where an actor without
// a mark is (his soldier), the way one without a facing of his own faces (the heading his cues travel
// from, else his soldier's), and a cue played by hand from the Actor page (its carry, as PlacementOf).
// A video takes only the facing, read once as it starts and the same for every frame (WriteVideo).

enum class RigFill { Preview, Video };

// Where an actor's soldier is now, as the game has him.
bool SoldierPlace(int item, Placement* out) {
  const auto lease = g_leases.find(item);
  if (lease == g_leases.end()) return false;
  actors::Actor actor;
  if (!actors::Find(lease->second.soldier, &actor)) return false;
  for (int i = 0; i < 3; ++i) out->position[i] = actor.position[i];
  out->heading = actor.heading;
  return true;
}

PlanSource RigSource(RigFill fill) {
  PlanSource source;
  source.fps = std::max(1, g_doc->film().fps);
  source.blast = [tracks = DriveTracksLocked(), fps = source.fps, items = g_doc->shot().items](const Clip& clip, double t, float* at) {
    BlastReaction(items, tracks.get(), clip, t, fps, at);
  };
  source.travel_of = [](const std::string& cue) { return CueTravelOf(cue); };
  source.facing = [](int item, float* heading) {
    const auto from = g_travel_from.find(item);
    if (from != g_travel_from.end()) {
      *heading = from->second;
      return true;
    }
    Placement place;
    if (!SoldierPlace(item, &place)) return false;
    *heading = place.heading;
    return true;
  };
  if (fill == RigFill::Preview) {
    source.unmarked = [](int item, Placement* out) { return SoldierPlace(item, out); };
    source.carried = [](int item, Placement* place) {
      const auto hand = g_hand_cues.find(item);
      if (hand == g_hand_cues.end() || !hand->second.begun) return false;
      const CueTravel* travel = CueTravelOf(hand->second.cue);
      if (!travel) return false;
      *place = Moved(*place, TravelInto(*travel, hand->second.seconds));
      return true;
    };
  }
  return source;
}

// The plan of a camera's actor; none when it has none in the shot.
SubjectPlan RigPlan(const Item& camera, RigFill fill) {
  return PlanOf(g_doc->shot(), camera.subject, RigSource(fill));
}

bool ActorFeetAt(int item_id, double frame, float out[3]);

// Computes dynamic horizontal aim heading for an actor tracking `aim_target` (Actor, Vehicle, or
// Camera) or fixed `aim_point` at `frame`. Under g_mutex.
bool ResolveAimHeading(const Item& actor, const float actor_pos[3], double frame, float* out_heading) {
  if (!g_doc || !out_heading) return false;
  float target_pos[3] = {};
  bool has_target = false;
  if (actor.aim_target > 0) {
    const Item* target = nullptr;
    for (const Item& one : g_doc->shot().items) {
      if (one.id == actor.aim_target) {
        target = &one;
        break;
      }
    }
    if (!target) return false;
    if (target->kind == ItemKind::Actor) {
      has_target = ActorFeetAt(target->id, frame, target_pos);
    } else if (target->kind == ItemKind::Vehicle) {
      const std::shared_ptr<const DriveTracks> tracks = DriveTracksLocked();
      if (const auto track = tracks ? TrackOf(*tracks, target->id) : nullptr) {
        const VehiclePose vp = TrackAt(*track, frame);
        for (int i = 0; i < 3; ++i) target_pos[i] = vp.position[i];
        has_target = true;
      } else {
        vehicles::Held held;
        if (vehicles::HeldOf(target->id, &held) && held.vehicle) {
          for (int i = 0; i < 3; ++i) target_pos[i] = held.position[i];
          has_target = true;
        } else if (target->marked) {
          for (int i = 0; i < 3; ++i) target_pos[i] = target->position[i];
          has_target = true;
        }
      }
    } else if (target->kind == ItemKind::Camera) {
      bool got_forced = false;
      {
        std::lock_guard<std::mutex> forced(g_forced_mutex);
        if (g_forced.on) {
          for (int i = 0; i < 3; ++i) target_pos[i] = g_forced.position[i];
          got_forced = true;
        }
      }
      if (!got_forced) {
        const fly::State fl = fly::Get();
        for (int i = 0; i < 3; ++i) target_pos[i] = fl.position[i];
      }
      has_target = true;
    }
  } else if (actor.aim_has_point) {
    for (int i = 0; i < 3; ++i) target_pos[i] = actor.aim_point[i];
    has_target = true;
  }
  if (!has_target) return false;
  const double dx = static_cast<double>(target_pos[0]) - actor_pos[0];
  const double dz = static_cast<double>(target_pos[2]) - actor_pos[2];
  if (dx * dx + dz * dz < 0.01) return false;  // too close to define a direction
  *out_heading = FacingToward(actor_pos, target_pos);
  return std::isfinite(*out_heading);
}

std::map<int, float> g_aimed_heading;

// The film's actors that have a mark (Item::marked) are kept on it by the stage, while the free
// camera flies; outside it the level is the person's, and every soldier is let go.
uint64_t KeepMarks() {
  std::vector<stage::Keep> marks;
  if (g_supported && KeepsActors(fly::Get().flying, g_taking)) {
    CheckLeases();
    const bool frozen = world_time::Get().stopped();
    const bool exporting = g_exporting.load(std::memory_order_acquire);
    const auto now = std::chrono::steady_clock::now();
    for (const auto& [id, lease] : g_leases) {
      const Item* item = ActorItem(id);
      if (!item || !item->marked) continue;
      stage::Keep keep;
      keep.client_soldier = lease.soldier;
      if (g_stand_in.actor == id && g_stand_in.soldier == lease.soldier) {
        // The person is in his place for his take: he waits where the person's soldier stood.
        for (int i = 0; i < 3; ++i) keep.position[i] = g_stand_in.person_was[i];
        keep.lift = kGroundLift;
        marks.push_back(keep);
        continue;
      }
      for (int i = 0; i < 3; ++i) keep.position[i] = item->position[i];
      keep.faced = item->faced;
      keep.heading = item->heading * kRadians;
      Placement placed;
      const bool travelled = PlacementOf(*item, lease.soldier, &placed);
      if (travelled) {
        keep.position[0] = placed.position[0];
        keep.position[1] = placed.position[1];
        keep.position[2] = placed.position[2];
        keep.faced = true;
        keep.heading = placed.heading;
        const auto last = g_placed.find(id);
        keep.travels = exporting || (last != g_placed.end() && now - last->second.changed < kStillTravelling);
        // The game walks him: his mark is where this walk of his ends, and he is the game's till then.
        // Where it has no path for him (off the navmesh), the walk is the plan's: he is glided along it.
        // Frame-by-frame export always glides deterministically instead of handing control to AI navmesh.
        if (!exporting && g_walk_follower.Walking(id) && walker::GaveUp(lease.soldier)) g_walk_follower.Refuse(id);
        if (!exporting && g_walk_follower.Walking(id)) {
          const int fps = std::max(1, g_doc->film().fps);
          const std::vector<WalkBlock> blocks = WalkBlocksOf(*item, fps, MeasuredGaits());
          const int walk = WalkAt(blocks, g_travel_time);
          const double end = walk < 0 ? g_travel_time : static_cast<double>(blocks[walk].start + blocks[walk].frames);
          const auto from = g_travel_from.find(id);
          const float facing = item->faced || from == g_travel_from.end() ? item->heading * kRadians : from->second;
          const Stand stand = StandAt(item->walks, MarkOf(*item), facing, end, fps, MeasuredGaits());
          for (int i = 0; i < 3; ++i) keep.position[i] = stand.position[i];
          keep.heading = stand.heading;
          keep.travels = false;
          keep.walking = true;
        }
      } else if (const auto back = g_turn_backs.find(id); back != g_turn_backs.end()) {
        if (now < back->second.until) {
          keep.faced = true;
          keep.heading = back->second.heading;
        } else {
          g_turn_backs.erase(back);
        }
      }
      // He stands on the floor under his mark, put a few centimetres above it.
      float height = 0;
      const Clip* death = DeathAt(*item, g_travel_time);
      if (death) keep.travels = true;
      if (!keep.walking && !death && (item->aim_target > 0 || item->aim_has_point)) {
        float aim_heading = 0;
        if (ResolveAimHeading(*item, keep.position, g_travel_time, &aim_heading)) {
          keep.faced = true;
          keep.heading = aim_heading;
          keep.aiming = true;
        }
      }
      if (keep.travels) keep.lift = kFrozenLift;
      if (FloorAt(id, keep.position, &height, keep.travels)) {
        // A fall stays on its authored approach surface; a walking/scrubbed actor also rejects
        // freak downward ray hits (debris gaps / lower storeys) so fast scrubbing never drops him
        // under the world while still following normal terrain slopes upward.
        const bool floor_ok = death ? (std::fabs(height - keep.position[1]) <= 0.35f)
                                    : (height >= keep.position[1] - 0.35f && height <= keep.position[1] + 2.5f);
        if (floor_ok) keep.position[1] = height;
        // In a frozen world he does not fall the last centimetres (he would hang over the floor), nor
        // while a cue takes him along (moved many times a second, he would hop).
        // A rewind can still be rebuilding wrecks when the walk settles.
        // Keep the walk's ground offset even before the timeline freeze takes effect.
        const bool held_walk = !g_doc->playing() && !item->walks.empty();
        keep.lift = frozen || held_walk || keep.travels ? kFrozenLift : kGroundLift;
      }
      keep.grounded_reaction = death && death->label.find("Explosion") != std::string::npos;
      keep.reaction_floor = keep.position[1];
      keep.position[1] += RollHeight(*item);
      log::Trace("actor f=%.4f id=%d target=%.4f,%.4f,%.4f heading=%.4f lift=%.3f death=%d",
                 g_travel_time, id, keep.position[0], keep.position[1], keep.position[2], keep.heading, keep.lift, death != nullptr);
      marks.push_back(keep);
    }
  }
  return stage::KeepMarks(marks);
}

// The weapons the film gives its actors (Item::weapon) are handed to their soldiers by the weapons'
// keeper, as the marks are kept: while the free camera flies. A soldier made anew comes with his
// kit's weapon and is handed the film's again.
void KeepWeapons() {
  std::vector<weapons::Wish> wishes;
  const bool keeping = g_supported && g_doc && KeepsActors(fly::Get().flying, g_taking);
  if (keeping) {
    for (const auto& [id, lease] : g_leases) {
      const Item* item = ActorItem(id);
      if (!item || !lease.soldier) continue;   // one without a weapon of the film's gets his kit's own back
      wishes.push_back({lease.soldier, item->weapon});
    }
  }
  weapons::Keep(wishes, keeping);
}

// What a cue by hand asks of his soldier now (HandCueDriver).
void CarryHand(const HandCue& hand, const HandStep& step) {
  if (!hand.soldier) return;
  switch (step.what) {
    case HandStep::What::Nothing:
      break;
    case HandStep::What::Pose:
      stage::Pose(hand.soldier, hand.cue, step.units, step.substeps);
      break;
    case HandStep::What::Play:
      stage::Perform(hand.soldier, hand.cue, step.sixtieths);
      break;
    case HandStep::What::End:
      stage::EndPerformance(hand.soldier);
      break;
  }
}

// A cue by hand is over (or stopped, or another takes its place): he goes back to his mark, and one
// without a facing of his own is turned back as he stood before it. His mark is not changed (until
// 2026-12-08 it was moved to where the cue had left him). `to_film`: the film has him again, and
// asks for what his clips have him at where the playhead is (ClipFollower::Forget); false when
// another cue by hand takes this one's place.
void EndHandCue(int id, bool to_film = true) {
  const auto hand = g_hand_cues.find(id);
  if (hand == g_hand_cues.end()) return;
  HandCue done = std::move(hand->second);
  g_hand_cues.erase(hand);
  CarryHand(done, done.driver.Over());
  if (to_film) g_follower.Forget(id);
  const Item* item = ActorItem(id);
  if (!item || item->faced || !CueTravelOf(done.cue)) return;
  const auto from = g_travel_from.find(id);
  if (from != g_travel_from.end()) {
    g_turn_backs[id] = TurnBack{from->second, std::chrono::steady_clock::now() + kTurnBackFor};
  }
}

// Every cue by hand ends where it is (the flight is left): what the film's clocks had them at ends.
void DropHandCues() {
  for (auto& [id, hand] : g_hand_cues) CarryHand(hand, hand.driver.Over());
  g_hand_cues.clear();
  g_turn_backs.clear();
}

// Once a frame, on the game's thread (the floor under a moving actor is asked there): cues by hand go
// on, and the stage is told where everyone stands as soon as it changes.
void FollowTravel(double seconds) {
  if (!g_supported || !g_doc || !fly::Get().flying) {
    DropHandCues();
    g_placed.clear();
    return;
  }
  CheckLeases();
  const stage::Outcome outcome = stage::LastOutcome();
  const world_time::State world = world_time::Get();
  // The world's own pace as it is written: the World page's speed times the film's (until
  // 2026-12-08 the first alone, so at a film speed of 0.1 a cue's travel ran ten times ahead of
  // it). In a frozen world the director poses it at the film's speed, as a film through it; until
  // then it waited for the world, and a Play Cine that let the world run let it run out mid-film.
  const bool frozen = world.found && world.frozen;
  const double pace = frozen ? static_cast<double>(g_doc->speed()) : world.found ? static_cast<double>(world.motion_scale()) : 1.0;
  const bool true_pace = !frozen && (!world.found || GamePlaysCuesTrue(world.value));
  const int substeps = frozen ? FrozenPoseSubsteps(g_doc->speed()) : world.found ? PoseSubsteps(world.motion_scale()) : 1;
  std::vector<int> over;
  for (auto& [id, hand] : g_hand_cues) {
    if (!ActorItem(id)) {
      over.push_back(id);
      continue;
    }
    if (!hand.begun) {
      if (outcome.busy || outcome.serial == hand.asked_after) {   // not carried out yet
        if (std::chrono::steady_clock::now() - hand.asked_at > kHandCueWait) {
          hand.cue.clear();
          over.push_back(id);
        }
        continue;
      }
      if (outcome.failed) {
        hand.cue.clear();   // it did not play: nothing to settle
        over.push_back(id);
        continue;
      }
      hand.begun = true;
    }
    hand.seconds += std::max(0.0, seconds) * pace;
    if (!hand.loops && hand.length > 0 && hand.seconds >= hand.length) {
      hand.seconds = hand.length;
      over.push_back(id);
      continue;
    }
    CarryHand(hand, hand.driver.Tick(hand.seconds, true_pace, substeps));
  }
  for (int id : over) EndHandCue(id);
  if (!over.empty()) KeepMarks();
}

// Sample the mark on the animation tick. Present can be several ticks behind.
uint64_t FollowMarks() {
  if (!g_supported || !g_doc || !fly::Get().flying) return 0;
  const auto now = std::chrono::steady_clock::now();
  bool changed = false;
  for (auto placed = g_placed.begin(); placed != g_placed.end();) {
    if (!g_leases.count(placed->first)) {
      placed = g_placed.erase(placed);
      changed = true;
    } else {
      ++placed;
    }
  }
  for (const auto& [id, lease] : g_leases) {
    const Item* item = ActorItem(id);
    Placement at;
    if (!item || !item->marked || !PlacementOf(*item, lease.soldier, &at)) {
      if (g_placed.erase(id)) changed = true;
      // Even a stationary actor tracking a dynamic aim target needs KeepMarks() when its heading shifts.
      if (item && item->marked && (item->aim_target > 0 || item->aim_has_point)) {
        float aim_heading = 0;
        if (ResolveAimHeading(*item, item->position, g_doc->time(), &aim_heading)) {
          const auto prev = g_aimed_heading.find(id);
          if (prev == g_aimed_heading.end() || HeadingApart(aim_heading, prev->second) > kGlideTurned * 0.5f) {
            g_aimed_heading[id] = aim_heading;
            changed = true;
          }
        }
      } else {
        g_aimed_heading.erase(id);
      }
      continue;
    }
    if (item->aim_target > 0 || item->aim_has_point) {
      float aim_heading = 0;
      if (ResolveAimHeading(*item, at.position, g_doc->time(), &aim_heading)) at.heading = aim_heading;
    }
    auto last = g_placed.find(id);
    const bool fresh = last == g_placed.end();
    // A millimetre, as finely as the stage glides him (core/cast kGlideMoved): at a slow film speed
    // a coarser step showed as a step.
    const float elevation = RollHeight(*item);
    if (fresh || std::fabs(elevation - last->second.elevation) > kGlideMoved ||
        std::fabs(at.position[1] - last->second.at.position[1]) > kGlideMoved ||
        std::hypot(at.position[0] - last->second.at.position[0], at.position[2] - last->second.at.position[2]) > kGlideMoved ||
        HeadingApart(at.heading, last->second.at.heading) > kGlideTurned * 0.5f) {
      Placed& one = g_placed[id];
      one.at = at;
      one.elevation = elevation;
      one.changed = fresh ? std::chrono::steady_clock::time_point{} : now;
      changed = true;
    } else if (now - last->second.changed < kStillTravelling + std::chrono::milliseconds(100) &&
               now - last->second.changed >= kStillTravelling) {
      changed = true;   // he has stopped: the stage keeps him as any other again
    }
  }
  return changed ? KeepMarks() : 0;
}

// The Actor page's Perform, and `actor perform`: the soldier plays the level's cue `cue` (of
// stage::Cues()), and a cue that goes somewhere takes his actor along.
void PerformNow(uintptr_t soldier, size_t cue) {
  const stage::Outcome outcome = stage::LastOutcome();
  if (const Item* item = ActorOf(soldier); item && !outcome.busy) {
    EndHandCue(item->id, false);   // one still going ends; this one begins from his mark
    g_turn_backs.erase(item->id);
    const std::vector<stage::Cue> cues = stage::Cues();
    if (cue < cues.size()) {
      HandCue hand;
      hand.cue = cues[cue].name;
      hand.soldier = soldier;
      hand.length = cues[cue].seconds;
      hand.loops = cues[cue].loops;
      if (const CueTravel* travel = CueTravelOf(hand.cue); travel && hand.length <= 0) hand.length = travel->length / 60.0;
      // In a frozen world, or one too slow for the game's cues, the director poses him from its
      // first moment on (FollowTravel); the stage is asked for nothing else.
      const world_time::State world = world_time::Get();
      if (world.found && (world.frozen || !GamePlaysCuesTrue(world.value))) {
        hand.driver = HandCueDriver(false);
        hand.begun = true;
        g_hand_cues[item->id] = std::move(hand);
        return;
      }
      hand.asked_after = outcome.serial;
      hand.asked_at = std::chrono::steady_clock::now();
      g_hand_cues[item->id] = std::move(hand);
    }
  }
  stage::PlayLater(soldier, cue, "The actor");
}

// The animation browser's Play: the soldier plays a clip of the level's (its path) as a cue by hand,
// from its start, through the film's way of playing (stage.h Perform; HandCueDriver posed from the
// first moment): it goes on from where the film has him, carries him where its root motion goes, and
// he goes back to his mark when it is over.
void PerformClipNow(uintptr_t soldier, const std::string& path) {
  anim_library::Clip clip;
  const Item* item = ActorOf(soldier);
  if (!item || !anim_library::Lookup(path, &clip) || clip.sixtieths <= 0) return;
  // One still going ends; this one begins from his mark. Not given back to the film meanwhile: with
  // the playhead in a clip of his, the film would ask its cue again and take this one's place.
  EndHandCue(item->id, false);
  g_turn_backs.erase(item->id);
  HandCue hand;
  hand.cue = path;
  hand.soldier = soldier;
  hand.length = clip.sixtieths / 60.0;
  hand.loops = ClipLoops(path);
  hand.driver = HandCueDriver(false);
  hand.begun = true;
  g_hand_cues[item->id] = std::move(hand);
}

// The actor has this soldier from now on, and no other actor has him: one that is gone from the
// film lets go of him too, so an undo that brings it back brings it without one.
void Give(int item, const actors::Actor& soldier) {
  for (auto lease = g_leases.begin(); lease != g_leases.end();) {
    lease = lease->second.soldier == soldier.entity && lease->first != item ? g_leases.erase(lease) : std::next(lease);
  }
  g_leases[item] = Lease{soldier.entity, soldier.number};
}

// The film brings its actors (core/cast.h PlanCast). An actor of a kind whose soldier is not in the
// level (a film opened, an undo that brings an actor back after his soldier went, a level loaded
// again) is given a spare one of his kind, or has one made on his mark; and a soldier the director
// made that no actor has goes: his spawner takes him away once he has been spare a while, when it
// holds nobody else (it takes all its soldiers or none). One who cannot be taken away waits out of
// the picture (ApplyCast).
//
// One step a look (Actors, four times a second), and only while the free camera flies, the level
// has stood a while and has been read since it came (core/cast.h LevelStands), and the stage is
// free: the catalog's booth and the editor's + ask it too. Nothing is asked without end (CastAsks).
struct CastKeeper {
  LevelWatch level;
  SpareWatch spares;
  GoneWatch gone;                          // the actors whose soldier the last looks did not find
  uint64_t doc = 0;                        // the document the requests below are of
  bool asked = false;                      // a soldier was asked for an actor: the stage's answer is awaited
  uint64_t asked_serial = 0;               // stage::LastSpawn().serial when he was
  int asked_item = 0;
  std::map<int, CastAsks> actors;          // the requests for each actor's soldier
  std::map<uint64_t, CastAsks> spawners;   // and to each spawner to take its soldiers away
  CastKept told;                           // for commands
};
CastKeeper g_keeper;

// The clock the keeper counts by, in seconds.
double CastSeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The actor `item`, or the soldier `soldier`, of a lease the plugin before handed on that is still
// looked for (CarryFilmLater): no new soldier is made for him, and his soldier is given to nobody else
// and not taken away as a spare (regression, 2026-12-08: a swap made new soldiers for both actors).
bool LeaseStillCarried(int item, uintptr_t soldier);

void EnsureCast(const std::vector<actors::Actor>& all) {
  CastKeeper& k = g_keeper;
  CastKept& told = k.told;
  told.stands = false;
  if (!told.on || !g_supported || !g_doc || !fly::Get().flying || g_exporting.load()) {
    k.gone = GoneWatch();   // nobody looks: the looks that miss a soldier are counted anew
    return;
  }
  const double now = CastSeconds();
  if (g_doc->serial() != k.doc) {   // another film: its actors are other actors
    k.doc = g_doc->serial();
    k.actors.clear();
    k.gone = GoneWatch();
    k.asked = false;
  }
  const auto here = [&](uintptr_t soldier) {
    return std::any_of(all.begin(), all.end(), [&](const actors::Actor& one) { return one.entity == soldier; });
  };
  // The soldier the actor has, 0 when he has none that is in the level.
  const auto soldier_of = [&](int item) -> uintptr_t {
    const auto lease = g_leases.find(item);
    return lease != g_leases.end() && here(lease->second.soldier) ? lease->second.soldier : 0;
  };

  // The stage's answer to a request for an actor's soldier: that soldier is the actor's.
  const stage::Spawned last = stage::LastSpawn();
  if (k.asked && !last.busy && last.serial != k.asked_serial) {
    k.asked = false;
    actors::Actor soldier;
    if (last.failed || last.client_soldier == 0) {
      AskFailed(&k.actors[k.asked_item], now);
      ++told.failed;
      told.note = last.note;
      log::Line("cast: no soldier for actor %d: %s", k.asked_item, last.note.c_str());
      // What was read of the level may be older than the level: it is read again before the next.
      std::string ignored;
      stage::Refresh(&ignored);
    } else if (ActorItem(k.asked_item) && soldier_of(k.asked_item) == 0 && !ActorOf(last.client_soldier) &&
               actors::Find(last.client_soldier, &soldier)) {
      Give(k.asked_item, soldier);
      ++told.given;
      log::Line("cast: actor %d has soldier %d, made for him", k.asked_item, soldier.number);
    }
  }

  uint64_t own = 0;
  for (const actors::Actor& soldier : all) {
    if (soldier.player) own = soldier.entity;
  }
  bool again = false;
  told.stands = LevelStands(&k.level, own, now, &again);

  // An actor recast as another kind (Item::kit; actor_menu.cpp RecastActor), or brought back to his
  // kind by an undo, whose soldier was made of the kind he was: he lets go of him, and is given one of
  // his kind below (core/cast.h LetGoOfSoldier). The one let go is a spare from now on.
  const std::vector<stage::Made> made = stage::MadeSoldiers();
  for (const Item& item : g_doc->shot().items) {
    const auto lease = g_leases.find(item.id);
    if (item.kind != ItemKind::Actor || lease == g_leases.end()) continue;
    for (const stage::Made& one : made) {
      if (one.client_soldier != lease->second.soldier || !one.right) continue;
      if (!bf6d::LetGoOfSoldier(item.kit, true, one.kit)) continue;
      log::Line("cast: actor %d is of another kind now: he lets go of soldier %d", item.id, lease->second.number);
      g_leases.erase(lease);
      break;
    }
  }

  // The film's actors and the soldiers they have. One is made only where he can be: of a kind, on
  // a mark, and not asked for too often; and only when two looks running did not find his soldier
  // (core/cast.h GoneWatch: a look can be cut short, the game changing its list under it).
  std::vector<int> missing;
  for (const Item& item : g_doc->shot().items) {
    if (item.kind == ItemKind::Actor && item.marked && !item.kit.empty() && soldier_of(item.id) == 0 &&
        !LeaseStillCarried(item.id, 0)) {
      missing.push_back(item.id);
    }
  }
  LookForGone(&k.gone, missing);
  std::vector<CastActor> cast;
  told.wanting = 0;
  bool may_make = false;
  for (const Item& item : g_doc->shot().items) {
    if (item.kind != ItemKind::Actor) continue;
    CastActor one;
    one.item = item.id;
    one.soldier = soldier_of(item.id);
    if (one.soldier == 0 && Gone(k.gone, item.id)) {
      ++told.wanting;
      const auto asks = k.actors.find(item.id);
      if (asks == k.actors.end() || MayAsk(asks->second, now)) one.kit = item.kit;
    }
    may_make = may_make || !one.kit.empty();
    cast.push_back(std::move(one));
  }
  if (!may_make && made.empty()) {   // nobody to make and nobody to take away
    k.spares = SpareWatch();
    told.spare = told.fresh = 0;
    return;
  }
  // Nothing is asked of a level that has only just come, nor of one the stage has not read since
  // it came (its soldiers and spawners are other objects), nor while the stage is at work.
  if (!told.stands) return;
  const stage::Status status = stage::Get();
  if (status.scanning) return;
  if (!status.ready || status.age > now - k.level.since) {
    std::string ignored;
    stage::Refresh(&ignored);
    return;
  }
  if (last.busy || k.asked || g_booth.waiting) return;

  // The soldiers the director made that are in the level. One who came out of another kit than
  // was asked goes in without a kit: he is never given to an actor, and goes when he can. One this
  // look did not find is in the level all the same as far as the stage knows (MadeSoldiers forgets
  // those that are gone): he is given to nobody and his spawner takes nobody away (it would take
  // him along, an actor's soldier perhaps).
  std::vector<CastSoldier> soldiers;
  std::vector<uint64_t> spare;
  for (const stage::Made& one : made) {
    if (one.client_soldier == 0 || LeaseStillCarried(0, one.client_soldier)) continue;
    CastSoldier soldier;
    soldier.soldier = one.client_soldier;
    if (one.right) soldier.kit = one.kit;
    soldier.spawner = one.spawner;
    soldier.unseen = !here(one.client_soldier);
    const bool held = std::any_of(cast.begin(), cast.end(),
                                  [&](const CastActor& actor) { return actor.soldier == one.client_soldier; });
    if (!held && !soldier.unseen) spare.push_back(one.client_soldier);
    soldiers.push_back(std::move(soldier));
  }
  LookAtSpares(&k.spares, spare, now);
  told.spare = spare.size();
  told.fresh = 0;
  for (CastSoldier& soldier : soldiers) soldier.fresh = Fresh(k.spares, soldier.soldier, now);
  for (const uint64_t one : spare) told.fresh += Fresh(k.spares, one, now) ? 1 : 0;
  // Nobody is taken away while the catalog shows a soldier in the picture (its booth is open): the
  // one it showed before is shown again without being made again. A spawner's soldiers are counted
  // only when one may go.
  if (!g_booth.open && told.fresh < told.spare) {
    const std::vector<SpawnerSlot> slots = stage::Spawners();
    for (CastSoldier& soldier : soldiers) {
      const auto asks = k.spawners.find(soldier.spawner);
      if (asks != k.spawners.end() && !MayAsk(asks->second, now)) continue;
      for (const SpawnerSlot& slot : slots) {
        if (slot.id == soldier.spawner) soldier.removable = MayUnspawn(slot);
      }
    }
  }

  const uintptr_t shown = g_booth.open ? g_booth.soldier : 0;
  const CastPlan plan = PlanCast(cast, soldiers, shown);
  if (plan.give_item != 0) {
    actors::Actor soldier;
    if (!actors::Find(static_cast<uintptr_t>(plan.give_soldier), &soldier)) return;
    Give(plan.give_item, soldier);
    ++told.given;
    log::Line("cast: actor %d has soldier %d, a spare one of his kind", plan.give_item, soldier.number);
    return;
  }
  if (plan.make_item != 0) {
    const Item* item = ActorItem(plan.make_item);
    if (!item) return;
    // His kind as the level knows it now: a film made in another level may name one it has not.
    uint64_t kind = 0;
    bool ready = false;
    for (const stage::Kind& one : stage::Kinds()) {
      if (one.kit != item->kit) continue;
      kind = one.id;
      ready = one.ready > 0;
    }
    CastAsks& asks = k.actors[item->id];
    if (kind == 0) {
      AskFailed(&asks, now);   // he waits as after a request that failed, with none made
      return;
    }
    if (!ready) return;   // no spawner can take a request now: asked at a later look
    std::vector<uintptr_t> taken = ActorsSoldiers();
    if (shown) taken.push_back(shown);
    float place[3] = {item->position[0], item->position[1], item->position[2]};
    float lift = 0.3f;
    float height = 0;
    if (FloorUnder(*item, &height)) {
      place[1] = height;
      lift = world_time::Get().frozen ? kFrozenLift : kGroundLift;
    }
    if (!stage::SpawnLater(place, item->heading * kPi / 180.0f, taken, kind, lift)) return;
    Asked(&asks, now);
    k.asked = true;
    k.asked_serial = last.serial;
    k.asked_item = item->id;
    ++told.asked_for;
    log::Line("cast: a soldier is made for actor %d (%s)", item->id, KitLabel(item->kit).c_str());
    return;
  }
  if (!plan.unspawn.empty() && !g_booth.open && stage::UnspawnLater(plan.unspawn)) {
    // Whether they went shows at the looks to come: the same spawner is not asked again for a
    // while, in case they stay.
    for (const uint64_t spawner : plan.unspawn) {
      Asked(&k.spawners[spawner], now);
      AskFailed(&k.spawners[spawner], now);
    }
    ++told.taken;
    log::Line("cast: %zu spawners take away soldiers no actor has", plan.unspawn.size());
  }
}

// The game's interface goes from the picture, unless the person showed it.
void HideInterfaceUnlessShown() {
  size_t i = 0;
  if (!g_supported || g_interface_shown || !FieldOf(Knob::WorldInterface, &i)) return;
  WriteField(i, 0.0f);
  Reread(i);
}

void SetLevelHidden(bool hidden) {
  g_cast.level_hidden = hidden && g_supported;
  ApplyCast(actors::List());
}

void SetOwnHidden(bool hidden) {
  g_cast.own_hidden = hidden;
  ApplyCast(actors::List());
}

// Everyone the plugin hid is drawn again, the person's own soldier too: the free camera is
// left, or the plugin goes. The switch for the person's own soldier keeps its setting for the
// next free camera, and the actors keep their soldiers.
void ShowEveryone() {
  actors::ShowAll();
}

// The canvas is on while everything it takes away is off.
bool CanvasOn() {
  if (!g_cast.level_hidden) return false;
  for (const Knob knob : kCanvas) {
    size_t i = 0;
    float value = 1;
    if (!FieldOf(knob, &i) || !FieldValue(i, &value) || value > 0.5f) return false;
  }
  return true;
}

bool CanvasReached() {
  for (const Knob knob : kCanvas) {
    size_t i = 0;
    if (!FieldOf(knob, &i) || !g_instance[i]) return false;
  }
  return true;
}

void SetCanvas(bool on) {
  for (const Knob knob : kCanvas) {
    size_t i = 0;
    if (!FieldOf(knob, &i)) continue;
    // Off, the ground and the particles come back; the interface and the level's soldiers stay as
    // the director has them by default, out of the picture.
    if (on || (knob == Knob::WorldInterface && !g_interface_shown)) {
      WriteField(i, 0.0f);
    } else {
      RestoreField(i);
    }
    Reread(i);
  }
  if (on) SetLevelHidden(true);
}

// Gives a field a value when the game has none in it (below 0).
void SetIfUnset(Knob knob, float value) {
  size_t i = 0;
  float now = 0;
  if (FieldOf(knob, &i) && ReadField(i, &now) && now < 0) {
    WriteField(i, value);
    Reread(i);
  }
}

// The world's speed as the World page shows it.
float WorldSpeed() {
  const world_time::State state = Time();
  if (state.frozen) return state.resume;
  return state.held ? state.scale : state.value;
}

bool SameKeys(const CameraPath& a, const CameraPath& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    const PathKey& x = a.keys()[i];
    const PathKey& y = b.keys()[i];
    if (x.time != y.time || x.fov != y.fov || x.ease != y.ease || x.pose.yaw != y.pose.yaw || x.pose.pitch != y.pose.pitch ||
        x.pose.roll != y.pose.roll || x.pose.position[0] != y.pose.position[0] ||
        x.pose.position[1] != y.pose.position[1] || x.pose.position[2] != y.pose.position[2]) {
      return false;
    }
  }
  return true;
}

bool ForcedNow() {
  std::lock_guard<std::mutex> lock(g_forced_mutex);
  return g_forced.on;
}

const Item* CameraInUse();

// Whether the view flies the camera's path: while the person looks through the film's camera, and
// while Play cinematic plays. A film played with N or the Play button leaves the director's own
// camera where it is.
bool FliesThePath(const Document& doc) { return doc.looking_through() || (doc.playing() && doc.cinematic()); }

// Play cinematic begins: the director's own camera is remembered to go back to.
void CinematicBegan(const Document& doc) {
  g_free_pose.kept = false;
  if (!doc.looking_through()) {
    const fly::State camera = fly::Get();
    if (camera.flying) {
      g_free_pose.kept = true;
      for (int i = 0; i < 3; ++i) g_free_pose.position[i] = camera.position[i];
      g_free_pose.angles[0] = camera.yaw;
      g_free_pose.angles[1] = camera.pitch;
      g_free_pose.angles[2] = camera.roll;
      g_free_pose.fov = camera.fov;
    }
  }
}

// Play cinematic is over (it ended, was stopped, or a plain play took its place): the director's own
// camera goes back.
void CinematicOver(const Document& doc) {
  if (g_free_pose.kept && !doc.looking_through() && !ForcedNow() && fly::Get().flying) {
    fly::Place(g_free_pose.position, g_free_pose.angles, g_free_pose.fov);
  }
  g_free_pose.kept = false;
}

// What a camera that works with an actor (core/camera_rig.h) was last put to see. Its view follows
// him, so it is put there again when what it sees changes (he is carried on while the film stands),
// not only when the playhead or its keys do; otherwise the person may fly from it, as from any camera.
CameraView g_rig_placed;
bool g_rig_was_placed = false;
// The camera's rig and actor as Apply last saw them: a change places it anew, as new keys do.
CameraRig g_rig_kind = CameraRig::Own;
int g_rig_subject = 0;

void ApplyRig(const Item& camera, double time, bool changed, bool place) {
  const bool moved_on = changed || time != g_placed_time;
  g_placed_time = time;
  if (moved_on) g_rig_was_placed = false;
  if (!place || ForcedNow() || !FliesThePath(*g_doc)) return;
  CameraView view;
  if (!CameraViewAt(camera, time, std::max(1, g_doc->film().fps), RigPlan(camera, RigFill::Preview), &view)) return;
  if (g_rig_was_placed && SameView(view, g_rig_placed)) return;
  g_rig_placed = view;
  g_rig_was_placed = true;
  const float angles[3] = {view.yaw, view.pitch, view.roll};
  fly::Place(view.position, angles, view.fov);
}

// Brings the camera to the film: when the playhead or the camera's keys changed since the
// last time, the camera is put where its path is at the playhead. `place` false only notes
// where things are, so that a new flight starts where it is.
void Apply(bool place = true) {
  if (!g_doc) return;
  Document& doc = *g_doc;
  if (!g_was_cinematic && doc.cinematic()) CinematicBegan(doc);
  if (g_was_cinematic && !doc.cinematic()) CinematicOver(doc);
  g_was_cinematic = doc.cinematic();
  // Looking through the camera again: the view goes to the path at once.
  if (doc.looking_through() != g_was_looking) {
    g_was_looking = doc.looking_through();
    if (g_was_looking) g_placed_time = -1;
  }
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
  if (camera && RigsSubject(*camera)) {
    ApplyRig(*camera, time, changed || camera->rig != g_rig_kind || camera->subject != g_rig_subject, place);
    g_rig_kind = camera->rig;
    g_rig_subject = camera->subject;
    return;
  }
  const bool rig_left = g_rig_kind != CameraRig::Own;   // it was watching someone: back to its path
  g_rig_kind = CameraRig::Own;
  g_rig_subject = 0;
  if (!changed && !rig_left && time == g_placed_time) return;
  g_placed_time = time;
  if (!place || g_path.size() == 0) return;
  if (ForcedNow()) return;   // the booth or a video has the camera
  // The director's own camera stays where it is put, but through Play cinematic.
  if (!FliesThePath(doc)) return;
  FlyPose pose;
  float fov = 0;
  if (!g_path.Sample(static_cast<float>(time / fps), &pose, &fov)) return;
  const float angles[3] = {pose.yaw, pose.pitch, pose.roll};
  fly::Place(pose.position, angles, fov);
}

// --- the film across a swap of the plugin (core/film_carry.h) ---

// --- the map the film belongs to (core/map_load.h) ---
//
// A film is made of places, and a place means something in one map only (2026-12-14: after a map
// load the Prologue's film came up in Tank Assault, its vehicles made at the Prologue's coordinates,
// and was written back over the kept one from there). So the files a film is kept in carry their
// map's name, and the director takes none until it knows where it is: it may be loaded at the menu,
// before any level. The map is told once: a film in hand stays that map's.
constexpr int kMapNotTold = -2;
int g_map = kMapNotTold;
bool g_map_moved = false;   // the game has gone to another map with this film in hand: said once

// A bare copy of the plugin (plugin_main IsBareCopy) is in the game while a level goes and another
// comes: it takes no film and keeps none (2026-12-14: it took the film a director had carried out
// for the next one a minute before, and wrote it out again as new when it left).
bool g_no_films = false;

// Whether the film's files may be named: always in the stand-in the tests run (it has no maps).
bool MapTold() { return !g_no_films && (!g_supported || g_map != kMapNotTold); }

std::string MapSuffix() { return g_map > 0 ? MapFileSuffix(g_map) : std::string(); }

// Whether the game is still in the film's map. A map that cannot be read just now (a level being
// loaded) is not another one.
bool InTheFilmsMap() {
  if (!g_supported || g_map == kMapNotTold) return true;
  const int now = current_map::Mission();
  if (now < 0 || now == g_map) return true;
  if (!g_map_moved) {
    log::Line("film: the game went from map %d to map %d with this film in hand: it is no longer kept on disk", g_map, now);
    g_map_moved = true;
  }
  return false;
}

// Documents\BF6 Director\carried-film-<this game's pid><the map>.json; empty when there is no such
// folder, or the map is not told yet.
std::string CarryPath() {
  const std::string home = ui::HomeFolder();
  if (home.empty() || !MapTold()) return std::string();
  return home + "\\" + CarriedFilmName(static_cast<uint32_t>(_getpid()), MapSuffix());
}

int64_t NowSeconds() {
  return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// This copy wrote its own film for the next one: it never reads that back (it looks for a kept film
// for as long as it lives, CarryFilmLater).
bool g_carried_out = false;

// The plugin goes: a film with anything in it is written for the next one, the time it was written on
// its first line. With g_mutex held.
std::string RecoveryText(const Document& doc) {
  const std::string name = std::filesystem::u8path(doc.file_path()).filename().u8string();
  return FilmToText(doc.film(), &name);
}

void RestoreDocument(Film film, const std::string& name) {
  *g_doc = Document(std::move(film));
  g_doc->MarkRecovered();
  if (name.empty()) return;
  // Resolve only an actual film in the library. Never trust a path in recovery JSON.
  for (const auto& saved : ui::SavedFilms()) {
    if (saved.name + ui::kFilmExtension != name) continue;
    std::string original, error;
    Film previous;
    if (!ui::ReadText(saved.path, &original, &error) || !FilmFromText(original, &previous, &error)) return;
    if (previous.title != g_doc->film().title && saved.name != g_doc->film().title) return;
    g_doc->SetFilePath(saved.path);
    if (FilmToText(previous) == FilmToText(g_doc->film())) g_doc->MarkSaved();
    return;
  }
}

// The director leaves because the game is about to load another map (`unload map`): no film is
// carried, since its actors' soldiers end with the level, and the film on disk is kept as nobody's
// for the director that comes into this map again.
bool g_leaving_map = false;
void KeepFilmAsNobodys();

void CarryFilmOut() {
  if (g_leaving_map) {
    KeepFilmAsNobodys();
    return;
  }
  if (!g_doc || !FilmWorthCarrying(g_doc->film())) return;
  const std::string path = CarryPath();
  std::string error;
  CheckLeases();
  std::vector<CarriedLease> leases;
  std::vector<uintptr_t> kept;
  const std::vector<stage::Made> made = stage::MadeSoldiers();
  for (const auto& [item, lease] : g_leases) {
    CarriedLease one;
    one.item = item;
    one.soldier = static_cast<uint64_t>(lease.soldier);
    // A soldier the director made goes along as its own, and stays in the level for the next plugin
    // (regression, 2026-12-08: the stage took him away as it left, after he was written here).
    for (const stage::Made& m : made) {
      if (m.client_soldier != lease.soldier || m.server_soldier == 0 || m.spawner == 0) continue;
      one.server = m.server_soldier;
      one.spawner = m.spawner;
      one.kind = m.kind;
      one.kit = m.kit;
      kept.push_back(lease.soldier);
    }
    leases.push_back(std::move(one));
  }
  if (path.empty() || !ui::WriteText(path, CarryText(NowSeconds(), leases, RecoveryText(*g_doc)), &error)) {
    log::Line("film: not kept for the next plugin: %s", error.c_str());
    return;
  }
  stage::LeaveStanding(kept);
  g_carried_out = true;
  log::Line("film: kept for the next plugin in %s (%zu actors, %zu of them made by the director)", path.c_str(),
            leases.size(), kept.size());
}

// The kept film this plugin opened: when it was written, and its text then (0 and empty: none).
int64_t g_carry_taken = 0;
std::string g_carry_taken_text;
// Actors of the kept film whose soldiers this copy could not see yet: tried again while it looks for
// kept films (CarryFilmLater).
std::vector<CarriedLease> g_carry_leases;
// When this copy looks for a kept film, and how long its actors wait (core/film_carry CarryWatch).
CarryWatch g_carry_watch;
// The last reason a kept film could not be read, said once (the file stays for the next look).
std::string g_carry_unread;

double SteadySeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Gives each actor of the film the soldier he had, where the game has him and nobody else has
// him already; returns those still to give. With g_mutex held.
std::vector<CarriedLease> GiveCarriedLeases(const std::vector<CarriedLease>& leases) {
  return GiveLeases(leases, [](const CarriedLease& lease) {
    if (!ActorItem(lease.item)) return true;          // gone from the film: nothing to give
    if (g_leases.count(lease.item)) return true;      // given one since
    actors::Actor soldier;
    if (!actors::Find(static_cast<uintptr_t>(lease.soldier), &soldier)) return false;
    Give(lease.item, soldier);
    return true;
  });
}

// The plugin comes: the film the one before it kept, if it is fresh, is the film (core/film_carry
// TakeCarry says when it replaces the one in hand). The file goes either way once it was read; one
// that cannot be read yet stays for the next look. With g_mutex held, g_doc made.
void CarryFilmIn() {
  // Films other games kept and nobody took (the game closed with the plugin in) go once stale.
  if (const std::string home = ui::HomeFolder(); !home.empty()) {
    std::error_code error;
    const auto now = std::filesystem::file_time_type::clock::now();
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::u8path(home), error)) {
      const std::string name = entry.path().filename().u8string();
      if (name.rfind("carried-film-", 0) != 0 || entry.path().extension() != ".json") continue;
      std::error_code ignored;
      const auto written = std::filesystem::last_write_time(entry.path(), ignored);
      if (!ignored && now - written > std::chrono::seconds(kCarryFreshSeconds)) std::filesystem::remove(entry.path(), ignored);
    }
  }
  const std::string path = CarryPath();
  if (path.empty() || !ui::FileExists(path)) return;
  std::string text;
  std::string error;
  if (!ui::ReadText(path, &text, &error)) {
    // Held a moment by someone else (a scanner, a sync client): it stays for the next look, half a
    // second on. It was removed unread, with no word, and the film was lost (the audit of 2026-12-09).
    if (error != g_carry_unread) log::Line("film: the one kept by the plugin before cannot be read yet: %s", error.c_str());
    g_carry_unread = error;
    return;
  }
  g_carry_unread.clear();
  std::error_code ignored;
  std::filesystem::remove(std::filesystem::u8path(path), ignored);
  int64_t written = 0;
  std::vector<CarriedLease> leases;
  std::string_view film_text;
  if (!ReadCarryText(text, &written, &leases, &film_text) || !CarryIsFresh(written, NowSeconds())) {
    log::Line("film: the one kept by the plugin before is stale and was not opened");
    return;
  }
  const bool empty = !FilmWorthCarrying(g_doc->film());
  if (!TakeCarry(empty, g_carry_taken, !empty && FilmToText(g_doc->film()) == g_carry_taken_text, written)) {
    log::Line("film: a kept film was found but the film in hand stays (%lld s old)",
              static_cast<long long>(NowSeconds() - written));
    return;
  }
  Film film;
  std::string origin;
  if (!FilmFromText(film_text, &film, &error, &origin)) {
    log::Line("film: the one kept by the plugin before did not open: %s", error.c_str());
    return;
  }
  RestoreDocument(std::move(film), origin);
  g_carry_watch.Taken(SteadySeconds(), g_doc->serial());
  // Each actor gets the soldier he had, where the game still has him (the level's own soldiers are
  // in no film; one the stage made is found again by his kind as well).
  CheckLeases();
  // The soldiers the plugin before made are this one's now: their halves are paired by the record, and
  // they go with the director's own when it leaves for good.
  size_t adopted = 0;
  for (const CarriedLease& lease : leases) {
    if (lease.Made() && stage::Adopt(static_cast<uintptr_t>(lease.soldier), static_cast<uintptr_t>(lease.server),
                                     static_cast<uintptr_t>(lease.spawner), lease.kind, lease.kit)) {
      ++adopted;
    }
  }
  if (adopted) log::Line("film: %zu soldiers the plugin before made are the director's", adopted);
  g_carry_leases = GiveCarriedLeases(leases);
  g_carry_taken = written;
  g_carry_taken_text = FilmToText(g_doc->film());
  log::Line("film: opened the one the plugin before kept (%lld s old), %zu of %zu actors with their soldiers",
            static_cast<long long>(NowSeconds() - written), leases.size() - g_carry_leases.size(), leases.size());
}

// A swap loads the new plugin before the old one leaves, and the new one makes its film on its first
// frame: the old one's is written after that (regression, 2026-12-08: the first live swap with the
// carry, the film stayed empty and its file lay there). So the plugin looks for one kept for it twice a
// second for as long as it lives, and its actors wait for their soldiers from the take, in the film
// taken only (core/film_carry CarryWatch; regression, 2026-12-09: both were counted from the plugin's
// own start). A film in hand that is neither empty nor the kept one it opened untouched stays, and
// CarryFilmIn says so. With g_mutex held.
bool LeaseStillCarried(int item, uintptr_t soldier) {
  if (!g_doc || !g_carry_watch.LeasesWait(SteadySeconds(), g_doc->serial())) return false;
  return std::any_of(g_carry_leases.begin(), g_carry_leases.end(), [&](const CarriedLease& lease) {
    return lease.item == item || (soldier != 0 && static_cast<uintptr_t>(lease.soldier) == soldier);
  });
}

// The soldiers a clear of the level keeps (core/cast KeptFromAClear): the actors' by their leases,
// those still carried over a swap, the one the catalog shows, and the actors a look found. With
// g_mutex held.
std::vector<uintptr_t> KeptFromAClearNow(const std::vector<uintptr_t>& looked) {
  std::vector<uint64_t> leased, carried;
  for (const uintptr_t one : ActorsSoldiers()) leased.push_back(one);
  if (g_doc && g_carry_watch.LeasesWait(SteadySeconds(), g_doc->serial())) {
    for (const CarriedLease& lease : g_carry_leases) carried.push_back(lease.soldier);
  }
  const uint64_t booth = g_booth.open ? static_cast<uint64_t>(g_booth.soldier) : 0;
  const std::vector<uint64_t> keep =
      KeptFromAClear(leased, carried, booth, std::vector<uint64_t>(looked.begin(), looked.end()));
  return std::vector<uintptr_t>(keep.begin(), keep.end());
}

void CarryFilmLater() {
  if (g_carried_out) return;
  const double now = SteadySeconds();
  if (!g_carry_leases.empty() && !g_carry_watch.LeasesWait(now, g_doc->serial())) {
    log::Line("film: %zu actors' soldiers were not found again, or another film was opened; they are given new ones",
              g_carry_leases.size());
    g_carry_leases.clear();
  }
  if (!g_carry_watch.Look(now)) return;
  if (!g_carry_leases.empty()) {
    const size_t before = g_carry_leases.size();
    CheckLeases();
    g_carry_leases = GiveCarriedLeases(g_carry_leases);
    if (g_carry_leases.size() < before) {
      log::Line("film: %zu more actors with their soldiers, %zu still to find", before - g_carry_leases.size(),
                g_carry_leases.size());
    }
  }
  // A film in hand of the person's own does not stop the look: CarryFilmIn says that it stays (it
  // used to be passed over with no word, and the kept film lay there).
  const std::string path = CarryPath();
  if (!path.empty() && ui::FileExists(path)) CarryFilmIn();
}

// --- the film kept on disk for after a crash (core/film_carry.h KeptText) ---

// Documents\BF6 Director\kept-film<the map>.json; empty when there is no such folder, the map is not
// told yet, or the game has left the film's map.
std::string KeptPath() {
  const std::string home = ui::HomeFolder();
  if (home.empty() || !MapTold() || !InTheFilmsMap()) return std::string();
  return home + "\\" + KeptFilmName(MapSuffix());
}

// The document and its revision as last written (or as found when this plugin came), when that was,
// and the thread writing it.
uint64_t g_kept_serial = 0, g_kept_revision = 0;
std::string g_kept_file;
std::chrono::steady_clock::time_point g_kept_at{};
std::thread g_kept_thread;
std::atomic<bool> g_kept_busy{false};
// Said by the editor once it is up (the film may come back before the editor is made).
std::string g_kept_notice;

// The plugin comes into the game: a film kept by a game that has gone since (it crashed, or was
// closed with the plugin in) is the film, when this one has nothing and no swap carried one. Only in
// the game: the stand-in the tests run never reads or writes the person's kept film. With g_mutex
// held, g_doc made.
void KeptFilmIn() {
  std::string origin;
  const uint32_t self = static_cast<uint32_t>(_getpid());
  const std::string path = KeptPath();
  if (g_supported && !path.empty() && ui::FileExists(path)) {
    std::string text, error;
    int64_t written = 0;
    uint32_t writer = 0;
    std::string_view film_text;
    Film film;
    if (ui::ReadText(path, &text, &error) && ReadKeptText(text, &written, &writer, &film_text) &&
        FilmFromText(film_text, &film, &error, &origin)) {
      KeptFilmFound found;
      found.film_empty = !FilmWorthCarrying(g_doc->film()) && g_carry_taken == 0;
      found.writer = writer;
      found.self = self;
      found.writer_running = writer != kKeptByNobody && writer != self && ui::ProcessRunning(writer);
      found.written = written;
      found.now = NowSeconds();
      found.worth = FilmWorthCarrying(film);
      if (OpenKeptFilm(found)) {
        RestoreDocument(std::move(film), origin);
        CheckLeases();
        if (writer == kKeptByNobody) {
          log::Line("film: opened this map's, kept on disk when the director left it (%lld s old)",
                    static_cast<long long>(found.now - written));
          g_kept_notice = "This map's film is back.";
        } else {
          log::Line("film: opened the one kept on disk by game %u, which has gone (%lld s old)", writer,
                    static_cast<long long>(found.now - written));
          g_kept_notice = "The film is back as it was when the game closed.";
        }
        g_kept_serial = 0;   // written again as this game's
        return;
      }
    }
  }
  g_kept_serial = g_doc->serial();
  g_kept_revision = g_doc->revision();
}

// A moment after each change the film is written for after a crash, on a thread of its own (a write
// waits for the disk). With g_mutex held.
void KeepFilm() {
  if (!g_supported || !g_doc || g_kept_busy.load()) return;
  const auto now = std::chrono::steady_clock::now();
  const bool changed = g_doc->serial() != g_kept_serial || g_doc->revision() != g_kept_revision ||
                       g_doc->file_path() != g_kept_file;
  if (!KeepFilmNow(changed, std::chrono::duration<double>(now - g_kept_at).count())) return;
  const std::string path = KeptPath();
  if (path.empty()) return;
  g_kept_serial = g_doc->serial();
  g_kept_revision = g_doc->revision();
  g_kept_file = g_doc->file_path();
  g_kept_at = now;
  std::string text = KeptText(NowSeconds(), static_cast<uint32_t>(_getpid()), RecoveryText(*g_doc));
  if (g_kept_thread.joinable()) g_kept_thread.join();   // done: it was not busy
  g_kept_busy.store(true);
  g_kept_thread = std::thread([path, text = std::move(text)]() {
    std::string error;
    if (!ui::WriteText(path, text, &error)) log::Line("film: not kept on disk: %s", error.c_str());
    g_kept_busy.store(false);
  });
}

// At `unload map`: the film as it is, written at once and as nobody's. With g_mutex held.
void KeepFilmAsNobodys() {
  if (!g_supported || !g_doc) return;
  if (g_kept_thread.joinable()) g_kept_thread.join();
  const std::string path = KeptPath();
  if (path.empty()) return;
  std::string error;
  if (!ui::WriteText(path, KeptText(NowSeconds(), kKeptByNobody, RecoveryText(*g_doc)), &error)) {
    log::Line("film: not kept on disk for this map: %s", error.c_str());
    return;
  }
  log::Line("film: kept on disk for this map (%s): the game goes to another", path.c_str());
}

// The map is told the first time the game is seen to be in one; the film kept for it comes in then.
// With g_mutex held, g_doc made.
void TellTheMap() {
  if (!g_supported || g_map != kMapNotTold) return;
  const int now = current_map::Mission();
  if (now < 0) return;
  g_map = now;
  log::Line("film: the game is in map %d (%s)", now, Missions()[static_cast<size_t>(now)].title);
  CarryFilmIn();
  KeptFilmIn();
}

// The film's count of actors as last seen: a drop is written to the log with the step that made it
// (2026-12-08: a film lost both its actors with no word of how).
size_t g_actors_seen = 0;

void NoteActorCount() {
  size_t now = 0;
  for (const Item& item : g_doc->shot().items) now += item.kind == ItemKind::Actor ? 1 : 0;
  if (now < g_actors_seen) {
    log::Line("film: %zu actors now, %zu before (last step: %s)", now, g_actors_seen,
              g_doc->CanUndo() ? g_doc->UndoLabel().c_str() : "none to undo");
  }
  g_actors_seen = now;
}

void Ensure() {
  if (g_doc) {
    TellTheMap();
    CarryFilmLater();
    NoteActorCount();
    KeepFilm();
    return;
  }
  g_doc = std::make_unique<Document>(GameFilm());
  g_carry_watch.Came(SteadySeconds());
  if (g_supported) {
    // The game's films wait for the map (the director may have come in at the menu).
    g_kept_serial = g_doc->serial();
    g_kept_revision = g_doc->revision();
    TellTheMap();
    return;
  }
  CarryFilmIn();
  KeptFilmIn();
}

// --- the actors' clips ---

// The soldier the film's actor `item` was given, 0 when it has none.
uintptr_t SoldierOf(int item) {
  CheckLeases();
  const auto lease = g_leases.find(item);
  return lease == g_leases.end() || !ActorItem(item) ? 0 : lease->second.soldier;
}

// What the clips ask of the actors' soldiers is passed on to the stage (it never waits).
void Carry(const std::vector<ClipOrder>& orders) {
  for (const ClipOrder& order : orders) {
    const uintptr_t soldier = static_cast<uintptr_t>(order.soldier);
    if (!soldier) continue;
    switch (order.what) {
      case ClipOrder::What::End:
        // Said: an end in the middle of a film is what stopped actor 2's cue under him (2026-12-08).
        log::Line("film: item %d (%p) ends what the film had him at", order.item, reinterpret_cast<void*>(soldier));
        stage::EndPerformance(soldier);
        break;
      case ClipOrder::What::Pose:
        stage::Pose(soldier, order.cue, order.units, order.substeps, order.stride, order.fade);
        break;
      case ClipOrder::What::Play:
        stage::Perform(soldier, order.cue, order.sixtieths);
        break;
    }
  }
}

// How a film that goes on goes, by the world: through a frozen one, through one the game plays its
// cues in, or through one too slow for them (core/performance GamePlaysCuesTrue).
FilmPace RunningPace(const world_time::State& world) {
  if (world.frozen) return FilmPace::ThroughFrozen;
  if (world.effect_window) return FilmPace::Slow;   // sample the film clock instead of playing at the world's rate
  return !world.found || GamePlaysCuesTrue(world.value) ? FilmPace::Running : FilmPace::Slow;
}

// How the film's time goes now (core/performance.h): it stands while the film is stopped or paused;
// a film that plays on through a frozen world poses its actors itself.
FilmPace PaceNow() {
  if (!g_doc->playing()) return FilmPace::Standing;
  return RunningPace(world_time::Get());
}

// What the walks ask of the actors' soldiers is passed on to the walker (it never waits). One sent
// off part-way into a walk is first put where the plan has him then, if he stands elsewhere.
void CarryWalks(const std::vector<WalkOrder>& orders) {
  for (const WalkOrder& order : orders) {
    const uintptr_t soldier = static_cast<uintptr_t>(order.soldier);
    if (!soldier) continue;
    if (order.what == WalkOrder::What::Halt) {
      walker::HaltLater(soldier);
    } else {
      walker::GoLater(soldier, order.points, order.gait, order.from, order.heading, order.pace);
    }
  }
  if (!orders.empty()) KeepMarks();   // the keeper leaves a walking soldier to the game, and takes him back
}

// The film's walks, tick by tick (core/walk_plan.h WalkFollower). An actor is glided along the plan
// (PlacementOf), his legs on the gait's cycle locked to the ground he covers (WithStrides), at
// every pace: the game no longer walks him while the film plays. Regression (2026-12-08): the game
// walked him only at a running pace and only when his mailbox was empty, and it was not, since the
// film had just ended his stride in the same tick (23 refusals in one session), so a play was the
// game's walk one time and a glide the next, scrubbing, a slowed film and every video export were
// glides, and the switch between the two ended and began cues mid-walk. One way of walking: the
// same in the editor, at any speed, and in a video.
bool GameWalks(FilmPace) { return false; }

// The cycles a glided walk's legs take (core/walk_plan.h ChooseStrides), looked for again every two
// seconds: the game streams them in and out. With a gait left without one, the level's clips are read
// again, at most every fifteen seconds (a reading keeps what it found before, plugin/anim_library); for
// the crouched cycle only while a walk of the film is crouched.
Strides StridesNow(const Shot& shot) {
  using Clock = std::chrono::steady_clock;
  static Strides chosen;
  static Clock::time_point looked{};
  static Clock::time_point asked{};
  const Clock::time_point now = Clock::now();
  if (looked != Clock::time_point{} && now - looked < std::chrono::seconds(2)) return chosen;
  looked = now;
  chosen = ChooseStrides(
      GameStrideCycles(),
      [](const std::string& path) {
        anim_library::Clip clip;
        return anim_library::Lookup(path, &clip) && clip.loaded && clip.animation;
      },
      chosen);   // kept while it is in memory (a new one mid-walk is a blend mid-step)
  // Each cycle's own length (uncut, from stage::ClipSixtiethsOf so CutClipLocked's substeps scale on
  // clip+0x50 never triples the length every 2 s): a gait key carries his step from one into the next.
  const auto length_of = [](const std::string& path) {
    if (path.empty()) return 0;
    const int own = stage::ClipSixtiethsOf(path);
    if (own > 0) return own;
    anim_library::Clip clip;
    return anim_library::Lookup(path, &clip) ? std::max(0, clip.sixtieths) : 0;
  };
  chosen.walk_length = length_of(chosen.walk);
  chosen.run_length = length_of(chosen.run);
  chosen.crouch_length = length_of(chosen.crouch);
  chosen.stance_length = length_of(chosen.stance.path);
  chosen.fast_walk_length = length_of(chosen.fast_walk);
  const bool crouched = std::any_of(shot.items.begin(), shot.items.end(), [](const Item& item) {
    return std::any_of(item.walks.begin(), item.walks.end(), [](const Walk& walk) {
      return walk.gait == Gait::Crouch ||
             std::any_of(walk.gait_keys.begin(), walk.gait_keys.end(), [](const GaitKey& key) { return key.gait == Gait::Crouch; });
    });
  });
  if ((chosen.walk.empty() || chosen.run.empty() || (crouched && chosen.crouch.empty())) && !anim_library::Get().scanning &&
      (asked == Clock::time_point{} || now - asked > std::chrono::seconds(15))) {
    asked = now;
    anim_library::Scan(nullptr);
  }
  return chosen;
}

void FollowWalks(double time, FilmPace pace) {
  const Document& doc = *g_doc;
  const bool game_walks = GameWalks(pace);
  CarryWalks(g_walk_follower.Tick(doc.shot(), time, std::max(1, doc.film().fps), game_walks,
                                  [](int item) { return static_cast<uint64_t>(SoldierOf(item)); }, MeasuredGaits()));
}

// The film's clips, tick by tick: an actor inside a clip stands at the moment of its cue the
// playhead is at while the film's time stands, and plays it while the film runs. `time` in frames.
void FollowClips(double time, FilmPace pace) {
  const Document& doc = *g_doc;
  g_travel_time = time;
  // A slowed film, or one through a frozen world, poses its actors in parts of a 60th, a new one
  // at each of the game's ticks.
  const world_time::State world = world_time::Get();
  int substeps = 1;
  if (pace == FilmPace::Slow && world.found) substeps = PoseSubsteps(world.motion_scale());
  if (pace == FilmPace::ThroughFrozen) substeps = FrozenPoseSubsteps(doc.speed());
  // A walk he is glided along rather than walked by the game has his legs take the gait's cycle
  // (core/walk_plan.h WithStrides): every walk while the game walks nobody, else the one it gave up.
  const int fps = std::max(1, doc.film().fps);
  const bool walks = std::any_of(doc.shot().items.begin(), doc.shot().items.end(),
                                 [](const Item& item) { return item.kind == ItemKind::Actor && !item.walks.empty(); });
  Shot strided;
  if (walks) {
    const bool game_walks = GameWalks(pace);
    strided = WithStrides(
        doc.shot(), fps, MeasuredGaits(), StridesNow(doc.shot()),
        [game_walks](int item, int walk) { return !game_walks || g_walk_follower.GaveUp(item) == walk; }, time);
  }
  // The level and animation indexes finish independently. A first read may
  // include walk cycles but miss the authored fall. Request one early refresh
  // per document instead of discovering that only at the instant of impact.
  const auto library = anim_library::Get();
  static uint64_t checked_doc = 0;
  if (!library.scanning && checked_doc != doc.serial()) {
    bool missing = false;
    for (const auto& item : doc.shot().items) {
      if (item.kind != ItemKind::Actor || item.hidden) continue;
      for (const auto& clip : item.clips) {
        if (!IsClipPath(clip.label)) continue;
        anim_library::Clip asset;
        if (!anim_library::Lookup(clip.label, &asset) || !asset.loaded) {
          missing = true;
          break;
        }
      }
      if (missing) break;
    }
    if (library.done || !missing) checked_doc = doc.serial();
    if (missing) anim_library::Scan(nullptr);
  }
  // A stationary pose will never issue another order on its own. Retry
  // previously refused requests when either index publishes, including on pause.
  std::vector<int> actors;
  for (const Item& item : doc.shot().items) {
    if (item.kind == ItemKind::Actor) actors.push_back(item.id);
  }
  for (const int item : g_ask_again.Due(stage::Get().readings + library.generation, actors, [](int item) {
         const uintptr_t soldier = SoldierOf(item);
         return soldier != 0 && !g_hand_cues.count(item) && !stage::FilmNote(soldier).empty();
       })) {
    g_follower.Forget(item);
  }
  const std::vector<ClipOrder> orders = g_follower.Tick(
      walks ? strided : doc.shot(), time, fps, pace, [](int item) { return static_cast<uint64_t>(SoldierOf(item)); },
      substeps, 8);
  // The film comes before a cue by hand: what it asks of an actor takes that cue's place, and the
  // cue's own end is never carried out (regression, 2026-12-08: a Perform left waiting in a frozen
  // world ran out 15 s into Play Cine and ended the film's cue under actor 2; the keeper asked it
  // out, the film asked again, and the two crossed).
  for (const ClipOrder& order : orders) {
    const auto hand = g_hand_cues.find(order.item);
    if (hand == g_hand_cues.end()) continue;
    log::Line("film: item %d leaves the cue by hand %s for the film's", order.item, hand->second.cue.c_str());
    g_hand_cues.erase(hand);
  }
  Carry(orders);
  FollowWalks(time, pace);
}

// The film lets its actors go (the free camera is left, the plugin goes): what it had them at ends.
void LeaveClips() {
  Carry(g_follower.Leave());
  CarryWalks(g_walk_follower.Leave());
}

// The film's lights (core/light_track.h): the keeper (plugin/lights.h) holds each as its keys say at
// `frame` while the free camera flies; outside it, or during a take, the level has them as it will.
// `playing`: a lamp switched for a playing film fades as the level's own switches do. Returns the
// keeper's serial for the wishes (lights::WaitKept).
uint64_t FollowLights(int frame, bool playing) {
  std::vector<LightWish> wishes;
  if (g_supported && g_doc && fly::Get().flying && !g_taking) wishes = LightWishes(g_doc->shot(), frame);
  return lights::Keep(std::move(wishes), playing);
}

float DistanceBetween(const float* a, const float* b) {
  const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// The film's vehicles (plugin/vehicles.h): the keeper makes each one the film has, takes away those it
// no longer has, and holds the rest where the film puts them. Flying or not: a take is recorded among
// them, and a vehicle the film hides is taken away until it is shown again. Returns the keeper's serial.
// Under g_mutex: the places the keeper was given last (core/vehicle_kinds ClearVehicleSpots: a vehicle
// is never made inside another of the film's, live 2026-12-09: an F-16 made across a Marauder blew
// up), the vehicles that wait for that, and how often each was asked to be made again (Make it again:
// a wreck replaced; not kept in the film).
std::vector<VehicleSpot> g_vehicle_spots;
std::vector<VehicleWait> g_vehicle_waits;
std::map<int, uint32_t> g_vehicle_takes;

// Which of the film's vehicles are wrecks by their Explode cues now, and how long the playhead has stood where
// it is (core/vehicle_cue.h WreckWanted): a playing film wrecks one at the cue's frame, a standing one only
// once the playhead rested on the cue's other side.
struct CueWreck {
  bool wrecked = false;
  double live_frame = -1;
  bool settling_walk = false;
  double frame = -1;
  int cue_frame = -1;
  double settled_age = -1.0;
  std::chrono::steady_clock::time_point moved_at = std::chrono::steady_clock::now();
};
std::map<int, CueWreck> g_cue_wrecks;
std::map<int, double> g_rebuilding;
uint64_t g_wreck_doc = 0;
SeekSettle g_seek_settle;
bool g_wait_for_marks = false;
ExplosionResume g_blast_resume;

// Includes the short rest before a scrub becomes a request, then the
// entire worker pass, even while the old vehicles are being removed.
const std::vector<VehicleCue>& LiveCues(const Item& item) {
  if (item.spin_out < 0 || !g_supported) return item.cues;
  // DriveBakery owns the current tracks while the document lock is held.
  return PlaybackCues(item, TrackOf(*DriveTracksLocked(), item.id).get());
}

bool ExplosionPending(bool include_removal) {
  if (!g_supported || !g_doc) return false;
  bool past_cue = false;
  for (const auto& item : g_doc->shot().items) {
    if (item.hidden || item.kind != ItemKind::Vehicle || (item.cues.empty() && item.spin_out < 0) || item.kit.empty()) continue;
    const double age = ExplosionAgeSeconds(LiveCues(item), g_doc->time(), g_doc->film().fps);
    const auto it = g_cue_wrecks.find(item.id);
    if (it == g_cue_wrecks.end()) continue;
    if (age < 0) {
      if (it->second.wrecked) return true;
      continue;
    }
    if (std::fabs(it->second.settled_age - age) > 0.009) return true;
    past_cue = true;
  }
  return (past_cue || include_removal) && vehicles::SeekingExplosion();
}

// On a seek, the actor's rendered position can keep returning from the old
// pose after the replacement vehicles are ready. Start every track together.
bool AwaitingActorMarks() {
  const double now = SteadySeconds();
  if (!g_doc || now >= g_seek_settle.deadline) return false;
  double worst = 0;
  for (const auto& [id, target] : g_placed) {
    const Item* item = ActorItem(id);
    if (!item || item->hidden || item->walks.empty() || !item->marked) continue;
    Placement actual;
    const double miss = SoldierPlace(id, &actual)
        ? std::hypot(target.at.position[0] - actual.position[0], target.at.position[2] - actual.position[2])
        : 1e6;
    worst = std::max(worst, miss);
    log::Trace("seek_actor f=%.4f id=%d miss=%.4f", g_doc->time(), id, miss);
  }
  return g_seek_settle.Waiting(now, worst);
}

// Whether the ruler is being dragged: by the person's mouse, or by `film playhead <frame> drag`, which
// stands in for a mouse's drag in live checks (each such command counts as one for 300 ms).
std::atomic<double> g_command_drag_until{0};
bool RulerDragged() {
  return (g_ui && g_ui->scrubbing()) || SteadySeconds() < g_command_drag_until.load(std::memory_order_relaxed);
}

// Rewinding a detonation replaces its vehicle. A just-spawned aircraft
// starts on the ground. Keep the timeline at the requested frame while
// the replacement settles. Never wait on a failed spawn indefinitely.
bool AwaitingRewind() {
  if (g_rebuilding.empty() || !g_doc || g_doc->serial() != g_wreck_doc) return false;
  const auto state = vehicles::GetDrives();
  const double now = SteadySeconds();
  for (auto it = g_rebuilding.begin(); it != g_rebuilding.end();) {
    const auto ready = std::find_if(state.movers.begin(), state.movers.end(), [&](const vehicles::Mover& m) {
      return m.item == it->first && m.waited && m.made && !m.lifting && (m.posed || m.writes > 0);
    });
    if (ready != state.movers.end() || now >= it->second) it = g_rebuilding.erase(it);
    else ++it;
  }
  return !g_rebuilding.empty();
}

// --- the film's drives (core/drive_plan.h) ---
// Under g_mutex: what the drives move through (the ground read under their paths, the person's soldier
// to whole metres) and the baker the editor shares (Host::DriveTracksNow), so a track is baked once for
// the editor, the keeper and a video alike.
DriveWorld g_drive_world;
DriveBakery g_drive_bakery;
// The paths of the film's drives and those whose ground is still to be read, as of the film and the
// world they were asked for; the path being read, cast by cast, in the editor's frames (ReadDriveGround).
std::vector<ProfileWant> g_drive_paths;
std::vector<ProfileWant> g_drive_wants;
uint64_t g_drive_paths_doc = ~0ull, g_drive_paths_revision = ~0ull, g_drive_paths_world = ~0ull;
int g_drive_paths_shot = -1;
std::unique_ptr<ProfileReader> g_drive_reader;
uint64_t g_drive_casts = 0;
std::chrono::steady_clock::time_point g_own_read_at{};
LevelWatch g_drive_level;
bool g_drive_level_ready = false;
// A video's frames that went out before every vehicle on a drive was read back at its pose, and those
// that had any (VideoVehicleLag); written by the video's thread.
std::atomic<uint64_t> g_video_vehicle_lag{0}, g_video_vehicle_frames{0};
std::atomic<uint64_t> g_video_actor_lag{0}, g_video_actor_frames{0};

constexpr int kDriveCastsAFrame = 48;             // casts for the drives' ground in one of the editor's frames
constexpr double kDriveCastMs = 1.5;              // and the time they may take of it
constexpr auto kOwnSoldierEvery = std::chrono::milliseconds(250);
constexpr size_t kStaleProfiles = 32;             // profiles of paths the film no longer has, kept for an undo
constexpr auto kVehiclePreRoll = std::chrono::seconds(10);

// The tracks of the film's vehicles on a drive, baked again only when the film or the world changed.
std::shared_ptr<const DriveTracks> DriveTracksLocked() { return g_drive_bakery.Get(*g_doc, g_drive_world); }

// A fast walk can be more than a metre behind when the playhead stops.
// Freezing at that instant leaves the client alternating between its old
// position and the stage's corrections. Only allow a short catch-up on a
// genuine pause, never on a seek, export, idle actor or death performance.
bool WalkBehindAtPause(double frame, float tolerance) {
  const auto at = std::chrono::steady_clock::now();
  for (const auto& [id, target] : g_placed) {
    if (at - target.changed >= std::chrono::milliseconds(600)) continue;
    const Item* item = ActorItem(id);
    if (!item || !item->marked || item->hidden || item->walks.empty() || DeathAt(*item, frame)) continue;
    Placement actual;
    if (SoldierPlace(id, &actual) &&
        std::hypot(target.at.position[0] - actual.position[0], target.at.position[2] - actual.position[2]) > tolerance)
      return true;
  }
  return false;
}

uint64_t FollowVehicles() {
  if (g_doc && g_wreck_doc != g_doc->serial()) {
    g_wreck_doc = g_doc->serial();
    g_cue_wrecks.clear();
    g_rebuilding.clear();
  }
  std::vector<VehicleSpot> wanted;
  std::map<int, uint32_t> kinds;
  std::map<int, const Item*> marks;
  std::map<int, bool> wrecks;
  std::map<int, double> wreck_ages;
  const bool playing = g_doc && ((g_doc->playing() && !g_blast_resume.waiting) || g_exporting.load());
  std::shared_ptr<const DriveTracks> tracks;
  if (g_supported && g_doc) {
    tracks = DriveTracksLocked();
    const double now = g_doc->time();
    const int fps = std::max(1, g_doc->film().fps);
    for (const Item& item : g_doc->shot().items) {
      if (item.kind != ItemKind::Vehicle) continue;
      if (item.hidden || item.kit.empty()) {
        g_cue_wrecks.erase(item.id);
        continue;
      }
      const uint32_t kind = vehicles::KindOf(item.kit);
      if (kind == 0) continue;   // a kind this game has not (another build's film), or its catalog not read yet
      kinds[item.id] = kind;
      marks[item.id] = &item;
      const auto& cues = PlaybackCues(item, tracks ? TrackOf(*tracks, item.id).get() : nullptr);
      if (cues.empty()) {
        g_cue_wrecks.erase(item.id);
      } else {
        CueWreck& state = g_cue_wrecks[item.id];
        const double frame = now;   // the film's time is in frames (Document::time)
        const int cue_frame = FirstExplodeFrame(cues);
        // Use the editor's exact last submitted frame. The vehicle worker
        // can be several ticks behind by the time it observes the pause.
        if (playing) {
          state.live_frame = frame;
          state.settling_walk = false;
        } else if (frame != state.live_frame || cue_frame != state.cue_frame) {
          state.live_frame = -1;
          state.settling_walk = false;
        } else if (state.wrecked && !g_taking) {
          state.settling_walk = WalkBehindAtPause(frame, state.settling_walk ? kTravelOff : kGlideReach);
        }
        const auto at = std::chrono::steady_clock::now();
        if (std::fabs(frame - state.frame) > 0.5 || cue_frame != state.cue_frame) {
          state.frame = frame;
          state.cue_frame = cue_frame;
          state.moved_at = at;
        }
        const int64_t rested = std::chrono::duration_cast<std::chrono::nanoseconds>(at - state.moved_at).count();
        // A video being made steps the film itself, a frame at a time: it plays, for this.
        const bool was = state.wrecked;
        const bool dragging = RulerDragged() && !g_doc->playing();
        state.wrecked = WreckWanted(cues, frame, playing, state.wrecked, rested, dragging);
        if (state.wrecked) g_rebuilding.erase(item.id);
        if (was && !state.wrecked && tracks && TrackOf(*tracks, item.id) && !g_exporting.load())
          g_rebuilding[item.id] = SteadySeconds() + 5.0;
        if (state.wrecked != was) {
          log::Line("film: item %d is %s a wreck by its explosion cue (the playhead is at frame %.1f)", item.id,
                    state.wrecked ? "now" : "no longer", frame);
        }
        const double age = ExplosionAgeSeconds(cues, frame, fps);
        if (state.wrecked) {
          state.settled_age = SettledBlastAge(state.settled_age, age, playing, dragging, rested);
        } else {
          state.settled_age = -1.0;
        }
        wrecks[item.id] = state.wrecked;
        wreck_ages[item.id] = state.settled_age;
      }
      VehicleSpot spot;
      spot.item = item.id;
      for (int i = 0; i < 3; ++i) spot.position[i] = item.position[i];
      spot.heading = item.heading * 3.14159265f / 180.0f;
      spot.size = VehicleSizeOf(item.kit);
      // One on a drive is where its track has it at the playhead, and that place is always its (the
      // bake keeps it clear of every other vehicle of the film's: ClearVehicleSpots).
      if (const std::shared_ptr<const DriveTrack> track = tracks ? TrackOf(*tracks, item.id) : nullptr) {
        const VehiclePose pose = TrackAt(*track, now);
        for (int i = 0; i < 3; ++i) spot.position[i] = pose.position[i];
        spot.position[1] -= kVehicleRest;
        spot.heading = pose.heading;
        spot.moving = true;
      }
      wanted.push_back(spot);
    }
  }
  g_vehicle_spots = ClearVehicleSpots(wanted, g_vehicle_spots, &g_vehicle_waits);
  std::vector<vehicles::Wish> wishes;
  for (const VehicleSpot& spot : g_vehicle_spots) {
    vehicles::Wish wish;
    wish.item = spot.item;
    wish.kind = kinds[spot.item];
    for (int i = 0; i < 3; ++i) wish.position[i] = spot.position[i];
    wish.position[1] += kVehicleRest;
    wish.heading = spot.heading;
    if (spot.moving && tracks) {
      // Its mark in the wish, as always, and its track: the keeper puts it on the track at the film's
      // clock (vehicles::SetClock).
      const Item* mark = marks[spot.item];
      for (int i = 0; i < 3; ++i) wish.position[i] = mark->position[i];
      wish.position[1] += kVehicleRest;
      wish.heading = mark->heading * 3.14159265f / 180.0f;
      wish.track = TrackOf(*tracks, spot.item);
    }
    const auto take = g_vehicle_takes.find(spot.item);
    wish.take = take == g_vehicle_takes.end() ? 0 : take->second;
    const auto wreck = wrecks.find(spot.item);
    wish.wrecked = wreck != wrecks.end() && wreck->second;
    const auto age = wreck_ages.find(spot.item);
    wish.wreck_age = (wish.wrecked && age != wreck_ages.end()) ? age->second : -1.0;
    wish.playing = playing;
    if (!playing && wish.wrecked) {
      const auto cue = g_cue_wrecks.find(spot.item);
      wish.hold_live = cue != g_cue_wrecks.end() && cue->second.live_frame >= 0;
      wish.settling_walk = wish.hold_live && cue->second.settling_walk;
    }
    const auto mark = marks.find(spot.item);
    if (mark != marks.end()) wish.burst_frame = FirstExplodeFrame(PlaybackCues(*mark->second, wish.track.get()));
    wish.engine = mark == marks.end() || mark->second->engine;
    wishes.push_back(wish);
  }
  // Publish the clock together with the cue state. A seek must never run
  // a new flight against the previous time, or the previous wreck state.
  if (!g_doc || g_exporting.load()) return vehicles::Keep(std::move(wishes));
  const double ramp = static_cast<double>(SampleSpeedRamp(g_doc->shot().speed_keys, g_doc->time()));
  const double rate = playing && !g_wait_for_marks && g_rebuilding.empty()
                          ? static_cast<double>(g_doc->speed()) * ramp * std::max(1, g_doc->film().fps) : 0.0;
  return vehicles::Keep(std::move(wishes), g_doc->time(), rate, (!playing || !g_wait_for_marks) && !g_taking && fly::Get().flying);
}

// Evaluates keyframeable Look curves (DoF focus/auto-focus, DoF blur, exposure shift, fade) at
// `frame`, writing only keyed/auto-focused channels and cleanly restoring any channel whose keys
// were cleared so manual Look page sliders remain untouched when unkeyed. Under g_mutex.
bool g_look_curve_held[5] = {};  // 0=DofEnable, 1=DofFocus, 2=DofBlur, 3=Exposure, 4=Fade

bool ActorFeetAt(int item_id, double frame, float out[3]) {
  if (!g_doc || item_id <= 0) return false;
  const Item* actor = ActorItem(item_id);
  if (!actor) return false;
  // Prefer live soldier position when spawned; otherwise evaluate planned walk or mark.
  if (const uintptr_t soldier = SoldierOf(item_id)) {
    float heading = 0;
    if (actors::Place(soldier, out, &heading)) return true;
  }
  if (!actor->marked) return false;
  if (!actor->walks.empty()) {
    const int fps = std::max(1, g_doc->film().fps);
    const Stand stand = StandAt(actor->walks, MarkOf(*actor), MarkHeading(*actor), frame, fps, MeasuredGaits());
    for (int i = 0; i < 3; ++i) out[i] = stand.position[i];
    return true;
  }
  for (int i = 0; i < 3; ++i) out[i] = actor->position[i];
  return true;
}

void FollowLookCurves(double frame, const float* camera_pos_override = nullptr) {
  if (!g_supported || !g_doc) return;
  const Shot& shot = g_doc->shot();
  bool want[5] = {false, false, false, false, false};
  float target[5] = {0.0f, kDofFocus, kDofBlur, 0.0f, 0.0f};
  if (SampleLookCurve(shot.dof_focus_keys, frame, &target[1])) {
    target[1] = ClampLookValue(LookChannel::DofFocus, target[1]);
    want[1] = true;
  } else if (shot.dof_focus_actor > 0) {
    float feet[3] = {};
    if (ActorFeetAt(shot.dof_focus_actor, frame, feet)) {
      const fly::State fl = fly::Get();
      const float* cam = camera_pos_override ? camera_pos_override : fl.position;
      target[1] = AutoFocusDistance(cam, feet);
      want[1] = true;
    }
  }
  if (SampleLookCurve(shot.dof_blur_keys, frame, &target[2])) {
    target[2] = ClampLookValue(LookChannel::DofBlur, target[2]);
    want[2] = true;
  }
  if (SampleLookCurve(shot.exposure_keys, frame, &target[3])) {
    target[3] = ClampLookValue(LookChannel::Exposure, target[3]);
    want[3] = true;
  }
  if (SampleLookCurve(shot.fade_keys, frame, &target[4])) {
    target[4] = ClampLookValue(LookChannel::Fade, target[4]);
    want[4] = true;
  }
  if (want[1] || want[2]) {
    want[0] = true;
    target[0] = 1.0f;
  }
  static constexpr Knob kKnobs[5] = {
      Knob::LookDof, Knob::LookDofFocus, Knob::LookDofBlur, Knob::LookExposureShift, Knob::LookFade};
  for (int k = 0; k < 5; ++k) {
    size_t idx = 0;
    if (!FieldOf(kKnobs[k], &idx) || !g_instance[idx]) continue;
    if (want[k]) {
      float cur = 0.0f;
      if (!g_look_curve_held[k] || !FieldValue(idx, &cur) || std::fabs(cur - target[k]) > 1e-4f) {
        WriteField(idx, target[k]);
        Reread(idx);
      }
      g_look_curve_held[k] = true;
    } else if (g_look_curve_held[k]) {
      RestoreField(idx);
      Reread(idx);
      g_look_curve_held[k] = false;
    }
  }
}

// Where the person's own soldier stands, to whole metres, for the drives to keep clear of (core/drive_plan.h
// OwnSoldierSpot), read four times a second. Not while a take is recorded: a drive's track must not
// change under the person as they walk.
bool g_had_level = false;

// Clears every cached level pointer, profile, wreck and blast flag when a mission or checkpoint reloads.
void OnLevelChangedLocked() {
  world_time::InvalidateCaches();
  vehicles::OnLevelChanged();
  g_cue_wrecks.clear();
  g_rebuilding.clear();
  g_placed.clear();
  g_aimed_heading.clear();
  g_vehicle_spots.clear();
  g_turn_backs.clear();
  g_hand_cues.clear();
  g_drive_world.profiles.clear();
  ++g_drive_world.serial;
  g_clean_plate_pass = false;
  for (bool& held : g_look_curve_held) held = false;
  log::Line("director: level changed - invalidated cached addresses, drive profiles, and blast state");
}

void ReadOwnSoldier() {
  if (!g_supported || g_taking) return;
  const auto now = std::chrono::steady_clock::now();
  if (now - g_own_read_at < kOwnSoldierEvery) return;
  g_own_read_at = now;
  const uintptr_t mine = actors::Mine();
  float raw[3] = {};
  float heading = 0;
  const bool placed = mine && actors::Place(mine, raw, &heading);
  // A recovered film can request hundreds of casts while the first level
  // is loading. A physics-world pointer alone does not mean it can answer.
  // Use the same stable-player test as spawning, even in a vehicle-only shot.
  bool changed = false;
  g_drive_level_ready = LevelStands(&g_drive_level, placed ? mine : 0, CastSeconds(), &changed);
  if (changed) {
    g_drive_reader.reset();
    if (g_had_level) OnLevelChangedLocked();
    if (placed) g_had_level = true;
  }
  if (!placed) {
    if (g_drive_world.has_own) {
      g_drive_world.has_own = false;
      ++g_drive_world.serial;
    }
    return;
  }
  float spot[3];
  OwnSoldierSpot(raw, spot);
  if (g_drive_world.has_own && spot[0] == g_drive_world.own[0] && spot[1] == g_drive_world.own[1] &&
      spot[2] == g_drive_world.own[2]) {
    return;
  }
  g_drive_world.has_own = true;
  for (int i = 0; i < 3; ++i) g_drive_world.own[i] = spot[i];
  ++g_drive_world.serial;
}

// The paths of the film's drives, and those whose ground is not read yet: asked again only when the film
// or the world changed. Profiles of paths the film no longer has go once more than kStaleProfiles of them
// are kept (they do not change a bake: no new serial).
void AskDrivePaths() {
  if (g_drive_paths_doc == g_doc->serial() && g_drive_paths_revision == g_doc->revision() &&
      g_drive_paths_shot == g_doc->shot_index() && g_drive_paths_world == g_drive_world.serial) {
    return;
  }
  g_drive_paths_doc = g_doc->serial();
  g_drive_paths_revision = g_doc->revision();
  g_drive_paths_shot = g_doc->shot_index();
  g_drive_paths_world = g_drive_world.serial;
  DriveWorld bare;
  bare.tilt = g_drive_world.tilt;
  g_drive_paths = ProfilesWanted(g_doc->shot().items, std::max(1, g_doc->film().fps), bare);
  g_drive_wants.clear();
  for (const ProfileWant& want : g_drive_paths) {
    if (!g_drive_world.profiles.count(want.key)) g_drive_wants.push_back(want);
  }
  if (g_drive_world.profiles.size() > g_drive_paths.size() + kStaleProfiles) {
    std::set<ProfileKey> used;
    for (const ProfileWant& want : g_drive_paths) used.insert(want.key);
    for (auto it = g_drive_world.profiles.begin(); it != g_drive_world.profiles.end();) {
      it = used.count(it->first) ? std::next(it) : g_drive_world.profiles.erase(it);
    }
  }
}

// The ground under the film's drives, read in the editor's frame (on the game's thread: ground.h), at
// most kDriveCastsAFrame casts or kDriveCastMs of it a frame, one path at a time. A path read is put into
// the world, and the tracks are baked again with it. Under g_mutex.
void ReadDriveGround() {
  if (!g_doc) return;
  ReadOwnSoldier();
  AskDrivePaths();
  if (g_drive_reader) {
    const ProfileKey key = g_drive_reader->key();
    const bool still_wanted = std::any_of(g_drive_wants.begin(), g_drive_wants.end(),
                                          [&key](const ProfileWant& want) { return want.key == key; });
    if (!still_wanted) g_drive_reader.reset();   // its path changed or went: what it read is of no use
  }
  if (g_drive_wants.empty() || !g_supported || !g_drive_level_ready) return;
  const ground::State ground_before = ground::Get();
  if (!ground_before.usable) return;
  if (!g_drive_reader) g_drive_reader = std::make_unique<ProfileReader>(g_drive_wants.front());
  const auto began = std::chrono::steady_clock::now();
  const uint64_t faults = ground_before.faults;
  int casts = 0;
  ProfileReader::Cast cast;
  while (casts < kDriveCastsAFrame && g_drive_reader->NextCast(&cast)) {
    const float from[3] = {cast.x, cast.from_y, cast.z};
    const float to[3] = {cast.x, cast.from_y - cast.depth, cast.z};
    float hit[3] = {};
    const bool found = ground::Cast(from, to, hit);
    g_drive_reader->Took(found, found ? hit[1] : 0.0f);
    ++casts;
    if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count() >= kDriveCastMs) break;
  }
  g_drive_casts += static_cast<uint64_t>(casts);
  if (ground::Get().faults != faults) {
    // A cast faulted: the ground cannot be asked any more (ground.h), and what this path read is not trusted.
    g_drive_reader.reset();
    return;
  }
  if (!g_drive_reader->Done()) return;
  g_drive_world.profiles[g_drive_reader->key()] = g_drive_reader->Profile();
  ++g_drive_world.serial;
  g_drive_reader.reset();
}

// The film's vehicle that `item` waits for, and whether it stays at its last place meanwhile; under
// g_mutex.
const VehicleWait* VehicleWaitOf(int item) {
  for (const VehicleWait& wait : g_vehicle_waits) {
    if (wait.item == item) return &wait;
  }
  return nullptr;
}

std::string VehicleNameOf(int item) {
  if (g_doc) {
    for (const Item& it : g_doc->shot().items) {
      if (it.id == item) return it.name;
    }
  }
  return "another vehicle";
}

// How the keeper has the film's vehicle `item` (Host::FilmVehicle).
ui::FilmVehicleNow FilmVehicleOf(int item) {
  ui::FilmVehicleNow out;
  if (const VehicleWait* wait = VehicleWaitOf(item)) {
    out.waiting = wait->inside;
    out.note = "it would stand inside the " + VehicleNameOf(wait->inside) +
               (wait->held ? ": it waits at its last clear place" : ": it is made once that place is clear");
  }
  vehicles::Held held;
  bool found_held = false;
  if (g_in_frame) {
    for (const vehicles::Held& one : g_snap.vehicles) {
      if (one.item == item) {
        held = one;
        found_held = true;
        break;
      }
    }
  } else {
    found_held = vehicles::HeldOf(item, &held);
  }
  if (!found_held) return out;
  out.looked = true;
  out.made = held.vehicle != 0;
  out.placed = held.placed && out.waiting == 0;
  out.failed = held.failed;
  out.stuck = held.stuck;
  if (out.waiting == 0) out.note = held.note;
  for (int i = 0; i < 3; ++i) out.position[i] = held.position[i];
  out.crew = held.crew;
  out.moving = held.moving;
  out.wrecked = held.wrecked;
  out.rpm = held.rpm;
  out.lag_ms = held.lag_ms;
  const fly::State& camera = g_in_frame ? g_snap.flight : fly::Get();
  if (camera.flying) out.distance = DistanceBetween(camera.position, held.position);
  return out;
}

// The film's light that is `light`: one of the same kind within lights::kFindReach of it; 0 for none.
int FilmLightItemAt(LightKind kind, const float position[3]) {
  if (!g_doc) return 0;
  int best = 0;
  float nearest = lights::kFindReach;
  for (const Item& item : g_doc->shot().items) {
    if (item.kind != ItemKind::Light || item.light != kind) continue;
    const float distance = DistanceBetween(item.position, position);
    if (distance <= nearest) {
      nearest = distance;
      best = item.id;
    }
  }
  return best;
}

// The level's lights nearest the camera (Host::LevelLights). The lists are walked anew at each call
// (a few hundred lamps and lights in the Prologue): the editor asks twice a second while picking.
std::vector<ui::LightInfo> LevelLightsNear(float metres, size_t most) {
  std::vector<ui::LightInfo> out;
  if (!g_supported) return out;
  const fly::State camera = fly::Get();
  for (const lights::Light& light : lights::List()) {
    ui::LightInfo info;
    info.id = light.entity;
    info.kind = light.kind;
    for (int i = 0; i < 3; ++i) info.position[i] = light.position[i];
    info.on = light.on;
    info.distance = camera.flying ? DistanceBetween(camera.position, light.position) : -1.0f;
    if (camera.flying && info.distance > metres) continue;
    info.item = FilmLightItemAt(light.kind, light.position);
    out.push_back(info);
  }
  std::sort(out.begin(), out.end(), [](const ui::LightInfo& a, const ui::LightInfo& b) { return a.distance < b.distance; });
  if (out.size() > most) out.resize(most);
  return out;
}

// How the keeper has the film's light `item` (Host::FilmLight).
ui::FilmLightNow FilmLightOf(int item) {
  ui::FilmLightNow out;
  const lights::State state = lights::Get();
  for (const lights::Held& held : state.held) {
    if (held.item != item) continue;
    out.looked = true;
    out.found = held.entity != 0;
    out.on = held.on;
    out.held = held.held;
    out.own = held.own;
    out.fights = held.fights;
    out.shared = held.shared;
    const fly::State camera = fly::Get();
    if (camera.flying) out.distance = DistanceBetween(camera.position, held.position);
    break;
  }
  return out;
}

// --- the catalog's booth ---

void Force(const float position[3], const float angles[3], float fov) {
  std::lock_guard<std::mutex> lock(g_forced_mutex);
  g_forced.on = true;
  for (int i = 0; i < 3; ++i) {
    g_forced.position[i] = position[i];
    g_forced.angles[i] = angles[i];
  }
  g_forced.fov = fov;
}

void Unforce() {
  std::lock_guard<std::mutex> lock(g_forced_mutex);
  g_forced.on = false;
}

constexpr float kBoothAhead = 3.6f;      // metres in front of the director's camera, along the ground
constexpr float kBoothAside = 3.0f;      // metres to the side the one who stood there steps
constexpr float kBoothRoom = 1.3f;       // metres the spot keeps from every soldier of the level
constexpr float kBoothNear = 0.35f;      // metres from the spot he counts as standing on it
constexpr auto kBoothLook = std::chrono::milliseconds(100);
constexpr auto kPortraitAfter = std::chrono::milliseconds(1200);   // of standing, before his portrait is taken

// The booth closes: the soldier shown goes out of the picture and waits to be given to an actor.
// With `back`, the director's camera goes back where it was.
void CloseBoothLocked(bool back) {
  if (!g_booth.open) return;
  g_booth.open = false;
  g_booth.soldier = 0;
  g_booth.kind = 0;
  g_booth.waiting = false;
  g_booth.standing = false;
  Unforce();
  if (back && fly::Get().flying) fly::Place(g_booth.back_position, g_booth.back_angles, g_booth.back_fov);
  ApplyCast(actors::List());
  // The ones shown may have stood where an actor does and pushed him a little: every mark again.
  stage::PutBackAll();
}

bool OpenBoothLocked(std::string* error) {
  if (!g_supported) {
    *error = "Not the supported build of the game";
    return false;
  }
  if (g_exporting.load()) {
    *error = "A video is being written";
    return false;
  }
  const fly::State camera = fly::Get();
  if (!camera.flying) {
    *error = "The free camera is off: there is nowhere to show a soldier";
    return false;
  }
  if (g_booth.open) return true;
  if (g_doc) g_doc->Stop();
  BoothRoom booth;
  booth.open = true;
  for (int i = 0; i < 3; ++i) booth.back_position[i] = camera.position[i];
  booth.back_angles[0] = camera.yaw;
  booth.back_angles[1] = camera.pitch;
  booth.back_angles[2] = camera.roll;
  booth.back_fov = camera.fov;
  // The spot: in front of the camera along the ground, nearer when something stands in the way,
  // on the floor under it. The game's ground answers here, in the editor's frame. Soldiers push
  // each other (measured live: an actor half a metre from the spot was shoved 0.6 m and the one
  // shown never stood still), drawn or not, so the booth turns aside until nobody stands near:
  // the first of these ways with room, else the one with the most.
  const std::vector<actors::Actor> all = actors::List();
  float reach = kBoothAhead;
  float best_room = -1;
  for (const float aside : {0.0f, 0.45f, -0.45f, 0.9f, -0.9f, 1.4f, -1.4f, 2.0f, -2.0f, 2.6f, -2.6f, 3.1416f}) {
    const float yaw = camera.yaw + aside;
    const float ahead[3] = {-std::sin(yaw), 0, -std::cos(yaw)};
    float far = kBoothAhead;
    const float to[3] = {camera.position[0] + ahead[0] * (far + 0.6f), camera.position[1],
                         camera.position[2] + ahead[2] * (far + 0.6f)};
    float hit[3];
    if (ground::Cast(camera.position, to, hit)) {
      const float dx = hit[0] - camera.position[0], dz = hit[2] - camera.position[2];
      far = std::max(1.2f, std::min(far, std::sqrt(dx * dx + dz * dz) - 0.6f));
    }
    const float x = camera.position[0] + ahead[0] * far, z = camera.position[2] + ahead[2] * far;
    float room = kBoothRoom * 4.0f;
    for (const actors::Actor& soldier : all) {
      const float dx = soldier.position[0] - x, dz = soldier.position[2] - z;
      if (std::fabs(soldier.position[1] - camera.position[1]) < 6.0f) room = std::min(room, std::sqrt(dx * dx + dz * dz));
    }
    // A way cut short by a wall is a poorer booth than a full one with the same room.
    const float worth = std::min(room, kBoothRoom) + (far >= kBoothAhead - 0.01f ? 0.0f : -0.4f);
    if (worth > best_room) {
      best_room = worth;
      reach = far;
      booth.spot[0] = x;
      booth.spot[2] = z;
    }
    if (room >= kBoothRoom && far >= kBoothAhead - 0.01f) break;
  }
  booth.spot[1] = camera.position[1] - 1.6f;
  const float over[3] = {booth.spot[0], camera.position[1], booth.spot[2]};
  float height = 0;
  if (ground::Below(over, 0.2f, kFloorDepth, &height)) {
    booth.spot[1] = height;
    booth.grounded = true;
  }
  booth.view = BoothFor(booth.spot, camera.position, std::max(1.5f, reach));
  for (int i = 0; i < 3; ++i) booth.feet[i] = booth.spot[i];
  g_booth = booth;
  const float angles[3] = {booth.view.yaw, booth.view.pitch, 0};
  Force(booth.view.camera, angles, booth.view.fov);
  return true;
}

// A soldier of that kind is asked onto the spot; whoever stood there steps aside first.
void ShowInBoothLocked(uint64_t kind) {
  if (!g_booth.open || g_booth.waiting || stage::LastSpawn().busy) return;
  if (kind == g_booth.kind && (g_booth.soldier != 0 || g_booth.failed)) return;
  CheckLeases();
  const std::vector<actors::Actor> all = actors::List();
  const std::vector<uintptr_t> taken = ActorsSoldiers();
  // Aside: to the booth camera's right, as far as it takes to stand clear of everyone (soldiers
  // push each other, and an actor may stand there).
  const float right[3] = {std::cos(g_booth.view.yaw), 0, -std::sin(g_booth.view.yaw)};
  float aside = kBoothAside;
  for (int step = 0; step < 16; ++step, aside += 1.2f) {
    const float x = g_booth.spot[0] + right[0] * aside, z = g_booth.spot[2] + right[2] * aside;
    const bool clear = std::none_of(all.begin(), all.end(), [&](const actors::Actor& soldier) {
      const float dx = soldier.position[0] - x, dz = soldier.position[2] - z;
      return soldier.entity != g_booth.soldier && std::fabs(soldier.position[1] - g_booth.spot[1]) < 6.0f &&
             dx * dx + dz * dz < kBoothRoom * kBoothRoom;
    });
    if (clear) break;
  }
  const float park_at[3] = {g_booth.spot[0] + right[0] * aside, g_booth.spot[1] + 0.3f, g_booth.spot[2] + right[2] * aside};
  const float lift = !g_booth.grounded ? 0.3f : world_time::Get().frozen ? kFrozenLift : kGroundLift;
  g_booth.asked_serial = stage::LastSpawn().serial;
  stage::SpawnLater(g_booth.spot, g_booth.view.heading, taken, kind, lift, g_booth.soldier, park_at);
  g_booth.kind = kind;
  g_booth.waiting = true;
  g_booth.soldier = 0;
  g_booth.failed = false;
  g_booth.note.clear();
  g_booth.standing = false;
  ApplyCast(actors::List());   // the one who stood there is out of the picture at once
}

// One portrait at a time: the game's next frame, his head and shoulders cut from it.
void TakePortrait(uint64_t kind, uintptr_t soldier, const float feet[3]) {
  if (g_portrait_busy.exchange(true)) return;
  if (g_portrait_thread.joinable()) g_portrait_thread.join();
  CameraView view;
  for (int i = 0; i < 3; ++i) view.position[i] = g_booth.view.camera[i];
  view.yaw = g_booth.view.yaw;
  view.pitch = g_booth.view.pitch;
  view.roll = 0;
  view.fov = g_booth.view.fov;
  const std::array<float, 3> at = {feet[0], feet[1], feet[2]};
  g_portrait_thread = std::thread([kind, soldier, view, at]() {
    overlay::Stats stats;
    std::string error;
    std::vector<uint8_t> pixels;
    std::vector<uint8_t> portrait;
    float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    bool ok = overlay::Measure(&stats, &error, &pixels, false) && stats.height > 0;
    ok = ok && PortraitFrame(view, static_cast<float>(stats.width) / static_cast<float>(stats.height), at.data(), &u0, &v0,
                             &u1, &v1);
    ok = ok && MakePortrait(pixels.data(), stats.width, stats.height, u0, v0, u1, v1, &portrait);
    if (ok) {
      // Only when he still stood there as the frame was taken: the booth open on him.
      std::lock_guard<std::mutex> lock(g_mutex);
      ok = g_booth.open && g_booth.soldier == soldier && g_booth.kind == kind && g_booth.standing;
    }
    if (ok) {
      std::lock_guard<std::mutex> lock(g_portrait_mutex);
      int cell = -1;
      const auto known = g_portrait_cells.find(kind);
      const size_t packed = std::min(g_packed.size(), static_cast<size_t>(kPortraitCells));
      if (known != g_portrait_cells.end()) {
        cell = known->second;
      } else if (packed + g_portrait_cells.size() < static_cast<size_t>(kPortraitCells)) {
        cell = static_cast<int>(packed + g_portrait_cells.size());
      }
      if (cell >= 0 && overlay::SetPortrait(cell, portrait)) g_portrait_cells[kind] = cell;
    }
    g_portrait_busy.store(false);
  });
}

// The pictures that came with the plugin go into the sheet, once, when the plugin comes.
void LoadPackedPortraits() {
  const uint8_t* data = nullptr;
  size_t size = 0;
  std::vector<PackedPortrait> pack;
  if (!overlay::PackedPortraits(&data, &size) || !ReadPortraitPack(data, size, &pack)) {
    log::Line("catalog: the plugin came without its pictures of the kinds of soldier");
    return;
  }
  size_t given = 0;
  for (size_t i = 0; i < pack.size() && i < static_cast<size_t>(kPortraitCells); ++i) {
    given += overlay::SetPortrait(static_cast<int>(i), PortraitPixels(pack[i])) ? 1 : 0;
  }
  log::Line("catalog: %zu pictures of kinds of soldier came with the plugin, %zu in the sheet", pack.size(), given);
  std::lock_guard<std::mutex> lock(g_portrait_mutex);
  g_packed = std::move(pack);
}

void LoadPackedVehiclePreviews() {
  const uint8_t* data = nullptr;
  size_t size = 0;
  std::vector<PackedPortrait> pack;
  if (!overlay::PackedVehiclePreviews(&data, &size) ||
      !ReadPortraitPackSized(data, size, kVehiclePreviewWidth, kVehiclePreviewHeight, &pack)) {
    return;
  }
  size_t given = 0;
  for (size_t i = 0; i < pack.size() && i < static_cast<size_t>(kVehiclePreviewCells); ++i) {
    given += overlay::SetVehiclePreview(static_cast<int>(i),
                                        PortraitPixelsSized(pack[i], kVehiclePreviewWidth, kVehiclePreviewHeight))
                 ? 1
                 : 0;
  }
  log::Line("vehicles: %zu studio previews came with the plugin, %zu in the sheet", pack.size(), given);
  std::lock_guard<std::mutex> lock(g_portrait_mutex);
  g_vehicle_packed = std::move(pack);
}

int VehiclePreviewOf(const VehicleKind& kind) {
  int cell = -1;
  {
    std::lock_guard<std::mutex> lock(g_portrait_mutex);
    cell = PackedCellSized(g_vehicle_packed, kind.path, kVehiclePreviewCells);
    if (cell < 0) cell = PackedCellSized(g_vehicle_packed, kind.model, kVehiclePreviewCells);
  }
  return cell >= 0 && overlay::VehiclePreviewReady(cell) ? cell : -1;
}

// The picture of the kind with this id and kit in the sheet: the one that came with the plugin,
// else the one taken when he was first shown. -1 while it has none the editor can draw yet.
int PortraitOf(uint64_t kind, const std::string& kit) {
  int cell = -1;
  {
    std::lock_guard<std::mutex> lock(g_portrait_mutex);
    cell = PackedCell(g_packed, kit);
    const auto known = g_portrait_cells.find(kind);
    if (cell < 0 && known != g_portrait_cells.end()) cell = known->second;
  }
  return cell >= 0 && overlay::PortraitReady(cell) ? cell : -1;
}

// Whether the kind has a picture, or one on its way into the sheet: no other need be taken.
bool HasPortrait(uint64_t kind) {
  std::string kit;
  for (const stage::Kind& one : stage::Kinds()) {
    if (one.id == kind) kit = one.kit;
  }
  std::lock_guard<std::mutex> lock(g_portrait_mutex);
  return g_portrait_cells.count(kind) != 0 || PackedCell(g_packed, kit) >= 0;
}

// How the booth stands, for the catalog; follows the soldier asked for on his way.
ui::BoothNow BoothNowLocked() {
  ui::BoothNow out;
  out.can = g_supported;
  if (!g_booth.open) return out;
  if (!fly::Get().flying) {   // the free camera was left: the booth goes with it
    CloseBoothLocked(false);
    return out;
  }
  const auto now = std::chrono::steady_clock::now();
  if (g_booth.waiting) {
    const stage::Spawned last = stage::LastSpawn();
    if (!last.busy && last.serial != g_booth.asked_serial) {
      g_booth.waiting = false;
      g_booth.failed = last.failed || last.client_soldier == 0;
      g_booth.note = last.note;
      g_booth.soldier = g_booth.failed ? 0 : last.client_soldier;
      g_booth.looked_at = {};
      ApplyCast(actors::List());
    }
  }
  if (g_booth.soldier && now - g_booth.looked_at >= kBoothLook) {
    g_booth.looked_at = now;
    actors::Actor soldier;
    bool standing = false;
    if (actors::Find(g_booth.soldier, &soldier)) {
      const float dx = soldier.position[0] - g_booth.spot[0], dz = soldier.position[2] - g_booth.spot[2];
      standing = soldier.visible && dx * dx + dz * dz < kBoothNear * kBoothNear &&
                 std::fabs(soldier.position[1] - g_booth.spot[1]) < 1.0f;
      if (standing) {
        for (int i = 0; i < 3; ++i) g_booth.feet[i] = soldier.position[i];
      }
    }
    if (standing && !g_booth.standing) g_booth.stood_since = now;
    g_booth.standing = standing;
    if (standing && now - g_booth.stood_since >= kPortraitAfter && !HasPortrait(g_booth.kind)) {
      TakePortrait(g_booth.kind, g_booth.soldier, g_booth.feet);
    }
  }
  out.open = true;
  out.busy = g_booth.waiting;
  out.kind = g_booth.kind;
  out.standing = g_booth.soldier != 0 && g_booth.standing;
  for (int i = 0; i < 3; ++i) out.feet[i] = out.standing ? g_booth.feet[i] : g_booth.spot[i];
  out.failed = g_booth.failed;
  out.note = g_booth.note;
  return out;
}

// --- exports drawn larger ---

// Render.ResolutionScale (+0xF8 of the "Render" settings group, the game's own 1.0): an export
// drawn at 1.5 or 2 times the picture's size (core/export_settings.h kSupersamples, where what it
// does and costs is measured). Under g_mutex. Put back after each export, when the free camera is
// left (RestoreLook) and on unload.
constexpr uint32_t kResolutionScale = 0xF8;
struct HeldScale {
  bool held = false;
  uintptr_t address = 0;
  float game = 1.0f;   // what the game had there
};
HeldScale g_render_scale;

bool SetRenderScaleLocked(float scale) {
  if (!g_supported || !std::isfinite(scale) || scale < 0.5f || scale > 2.0f) return false;
  const uintptr_t instance = settings::Find("Render");
  if (!instance) return false;
  const uintptr_t address = instance + kResolutionScale;
  if (!g_render_scale.held || g_render_scale.address != address) {
    float game = 0;
    if (!kinhook::memory::ReadValue(address, &game) || !std::isfinite(game) || game < 0.25f || game > 4.0f) return false;
    g_render_scale = {true, address, game};
  }
  return kinhook::memory::WriteSafe(address, &scale, sizeof(scale));
}

void PutRenderScaleBackLocked() {
  if (!g_render_scale.held) return;
  const uintptr_t instance = g_supported ? settings::Find("Render") : 0;
  if (instance && instance + kResolutionScale == g_render_scale.address) {
    kinhook::memory::WriteSafe(g_render_scale.address, &g_render_scale.game, sizeof(g_render_scale.game));
  }
  g_render_scale.held = false;
}

// Waits, without a lock, until the game has presented `count` frames since it had presented `since`
// (overlay::State::presents), at most `most` seconds. False when it drew fewer.
bool WaitForPresents(uint64_t since, uint64_t count, double most) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(most);
  while (overlay::Get().presents < since + count) {
    if (std::chrono::steady_clock::now() >= end) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return true;
}

// After the supersample changed: the game makes its buffers again (its first frame came 1-2.5 s
// later at 2x) and its anti-aliasing gathers a history. Then how many frames a second it draws now.
double SettleSupersample(std::string* error) {
  const uint64_t since = overlay::Get().presents;
  if (!WaitForPresents(since, kSupersampleSettleFrames, 20.0)) {
    *error = "the game drew too few frames at the larger size";
    return 0;
  }
  const auto started = std::chrono::steady_clock::now();
  const uint64_t counted = overlay::Get().presents;
  WaitForPresents(counted, 6, 3.0);
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  const uint64_t drawn = overlay::Get().presents - counted;
  return seconds > 0 && drawn > 0 ? drawn / seconds : 1.0;
}

// --- a still ---

// File > Export still (core/still_settings.h): the game's next frame, without the editor, at 16 bits
// a channel or 8, drawn larger when asked and made smaller when asked. On its own thread.
void TakeStill(const std::string& path, StillSettings settings) {
  using Clock = std::chrono::steady_clock;
  const Clock::time_point began = Clock::now();
  const float supersample = NearestSupersample(settings.supersample);
  std::string error;
  bool interface_hidden = false;
  bool scaled = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_exporting.load()) {
      error = "a video is being made";
    } else {
      size_t field = 0;
      if (settings.hide_interface && g_supported && g_interface_shown && FieldOf(Knob::WorldInterface, &field)) {
        WriteField(field, 0.0f);
        interface_hidden = true;
      }
      if (supersample > 1.0f) {
        scaled = SetRenderScaleLocked(supersample);
        if (!scaled) error = "the game's render scale cannot be reached (choose 1x)";
      }
    }
  }
  if (error.empty() && scaled) {
    SettleSupersample(&error);
  } else if (error.empty() && interface_hidden) {
    WaitForPresents(overlay::Get().presents, 3, 2.0);   // a frame drawn without it
  }
  overlay::Stats stats;
  std::vector<uint16_t> deep;
  std::string why;
  if (error.empty() && !overlay::MeasureDeep(&stats, &why, &deep)) error = "the frame could not be read (" + why + ")";
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (scaled) PutRenderScaleBackLocked();
    size_t field = 0;
    if (interface_hidden && g_interface_shown && FieldOf(Knob::WorldInterface, &field)) RestoreField(field);
  }
  uint32_t width = 0, height = 0;
  if (error.empty()) {
    ExportSize(stats.width, stats.height, settings.height, false, &width, &height);
    const uint16_t* pixels = deep.data();
    uint32_t stride = stats.width;
    std::vector<uint16_t> smaller;
    if (width < stats.width || height < stats.height) {
      ShrinkRgb16(deep.data(), stats.width, stats.height, stats.width, width, height, &smaller);
      pixels = smaller.data();
      stride = width;
    }
    const std::wstring file = std::filesystem::u8path(path).wstring();
    bool ok = false;
    if (settings.format == StillFormat::Png16) {
      ok = WritePng16File(file, pixels, width, height, stride, &why);
    } else {
      std::vector<uint8_t> narrow;
      NarrowRgb16(pixels, width, height, stride, &narrow);
      ok = WritePngFile(file, narrow.data(), width, height, width, &why);
    }
    if (!ok) error = "it could not be written (" + why + ")";
  }
  const size_t slash = path.find_last_of("\\/");
  const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
  char detail[160];
  std::snprintf(detail, sizeof(detail), " (%u x %u, %d bits a channel%s; it took %.1f s)", width, height,
                settings.format == StillFormat::Png16 ? 16 : 8,
                scaled ? (supersample >= 2.0f ? ", drawn at 2x" : ", drawn at 1.5x") : "",
                std::chrono::duration<double>(Clock::now() - began).count());
  std::lock_guard<std::mutex> lock(g_still_mutex);
  g_still.busy = false;
  g_still.failed = !error.empty();
  const std::string where = SavedWhere(path, ui::StillsFolder(), "Documents\\BF6 Director\\Stills");
  g_still.note = error.empty() ? "Saved the still " + name + " " + where + detail + "."
                               : "The still could not be saved: " + error + ".";
  g_still.path = error.empty() ? path : std::string();
  ++g_still.serial;
  log::Line("still: %s", g_still.note.c_str());
}

// Starts a still on its thread; false when one is being taken.
bool StartStill(const std::string& path, const StillSettings& settings) {
  std::lock_guard<std::mutex> lock(g_still_mutex);
  if (g_still.busy) return false;
  if (g_still_thread.joinable()) g_still_thread.join();
  g_still.busy = true;
  // Not on the caller's: the frame is read on the presenting thread, which may be drawing the call.
  g_still_thread = std::thread([path, settings]() { TakeStill(path, settings); });
  return true;
}

// --- a video of the camera's path ---

void VideoDone(bool ok, const std::string& note) {
  std::lock_guard<std::mutex> lock(g_video_mutex);
  g_video.busy = false;
  g_video.failed = !ok;
  g_video.note = note;
  ++g_video.serial;
  log::Line("video: %s", note.c_str());
}

// What each frame of a video takes on the clock: the camera is put on the frame, the game draws
// it (the settle, ExportSettings::settle_ms), the frame is read and encoded. While it lasts the world
// runs at the speed that moves it one video frame on in that time, so what moves in the world moves
// at its own speed in the video.
constexpr double kVideoFrameSeconds = 0.12;      // at least
constexpr double kVideoAfterSettle = 0.045;      // read, resize and encode, about

double VideoFrameSeconds(const ExportSettings& settings) {
  return std::max(kVideoFrameSeconds, std::clamp(settings.settle_ms, kExportSettleLeast, kExportSettleMost) / 1000.0 +
                                          kVideoAfterSettle);
}

// The video's file: "<name>.mp4", or a folder of "<name> 000001.png" ... and timing.json. A path
// that is a folder of frames has no extension.
struct VideoOut {
  bool png = false;
  bool deep = false;                // png: 16 bits a channel
  std::string path;
  VideoWriter mp4;
  bool opened = false;
  uint32_t width = 0, height = 0;   // as written
  std::string stem;                 // png: the frames' name before their number
};

bool OpenVideoOut(VideoOut* out, uint32_t width, uint32_t height, const ExportPlan& plan, const ExportSettings& settings,
                  std::string* error) {
  out->width = width;
  out->height = height;
  if (out->png) {
    std::error_code made;
    std::filesystem::create_directories(std::filesystem::u8path(out->path), made);
    if (made) {
      *error = "the folder could not be made (" + made.message() + ")";
      return false;
    }
    const std::string name = std::filesystem::u8path(out->path).filename().u8string();
    out->stem = out->path + "\\" + name + " ";
  } else {
    VideoOptions options;
    const int quality = settings.quality == ExportQuality::Good ? 0 : settings.quality == ExportQuality::Best ? 2 : 1;
    options.bits_per_second = VideoBitrate(width, height, static_cast<uint32_t>(plan.fps), quality);
    options.hardware = true;
    options.keyframe_every = static_cast<uint32_t>(plan.fps);   // a whole picture every second
    if (!out->mp4.Open(std::filesystem::u8path(out->path).wstring(), width, height, static_cast<uint32_t>(plan.fps), options,
                       error)) {
      return false;
    }
  }
  out->opened = true;
  return true;
}

bool WriteVideoFrame(VideoOut* out, const uint8_t* rgb, uint32_t stride, int index, std::string* error) {
  if (!out->png) return out->mp4.Write(rgb, stride, error);
  char number[16];
  std::snprintf(number, sizeof(number), "%06d", index + 1);
  return WritePngFile(std::filesystem::u8path(out->stem + number + ".png").wstring(), rgb, out->width, out->height, stride,
                      error);
}

bool WriteVideoFrame16(VideoOut* out, const uint16_t* rgb, uint32_t stride, int index, std::string* error) {
  char number[16];
  std::snprintf(number, sizeof(number), "%06d", index + 1);
  return WritePng16File(std::filesystem::u8path(out->stem + number + ".png").wstring(), rgb, out->width, out->height, stride,
                        error);
}

// `vehicle_lag` / `actor_lag`: frames that went out before every vehicle or actor was read back at its pose.
bool CloseVideoOut(VideoOut* out, const ExportPlan& plan, int written, double film_fps, double speed,
                   uint64_t vehicle_lag, uint64_t actor_lag, std::string* error,
                   const std::vector<std::string>* passes = nullptr) {
  if (!out->opened) return true;
  if (!out->png) return out->mp4.Close(error);
  // timing.json beside the frames, for an editing program (as MGSV Director writes one).
  json::Value timing = json::Value::Object();
  timing.Set("fps", json::Value::Number(plan.fps));
  timing.Set("width", json::Value::Number(out->width));
  timing.Set("height", json::Value::Number(out->height));
  timing.Set("frames", json::Value::Number(written));
  timing.Set("bits", json::Value::Number(out->deep ? 16 : 8));
  timing.Set("first_film_frame", json::Value::Number(plan.first));
  timing.Set("last_film_frame", json::Value::Number(plan.last));
  timing.Set("film_fps", json::Value::Number(film_fps));
  timing.Set("film_speed", json::Value::Number(speed));
  timing.Set("vehicle_lag", json::Value::Number(static_cast<double>(vehicle_lag)));
  timing.Set("actor_lag", json::Value::Number(static_cast<double>(actor_lag)));
  if (passes && !passes->empty()) {
    json::Value list = json::Value::Array();
    for (const std::string& p : *passes) list.Push(json::Value::String(p));
    timing.Set("passes", std::move(list));
  }
  timing.Set("names", json::Value::String(std::filesystem::u8path(out->stem).filename().u8string() + "000001.png"));
  return ui::WriteText(out->path + "\\timing.json", json::Write(timing), error);
}

// Temporarily switches particles off and hides all soldiers (actors + level) for the entire
// sequential Clean Plate pass while keeping terrain floor (WorldGround) and sky (WorldSky) 100%
// intact and restoring every knob and actor visibility cleanly on LeaveLocked().
struct CleanPlateGuard {
  size_t particles_field = 0;
  bool particles_valid = false;
  bool particles_was_held = false;
  float particles_prev = 1.0f;
  bool active = false;

  void EnterLocked() {
    if (active || !g_supported) return;
    particles_valid = FieldOf(Knob::WorldParticles, &particles_field) && g_instance[particles_field] != 0;
    if (particles_valid) {
      particles_was_held = g_saved[particles_field].held;
      float v = 1.0f;
      FieldValue(particles_field, &v);
      particles_prev = v;
      WriteField(particles_field, 0.0f);
      Reread(particles_field);
    }
    g_clean_plate_pass = true;
    ApplyCast(actors::List());
    active = true;
  }

  void LeaveLocked() {
    if (!active) return;
    if (particles_valid) {
      if (particles_was_held) {
        WriteField(particles_field, particles_prev);
      } else {
        RestoreField(particles_field);
      }
      Reread(particles_field);
    }
    g_clean_plate_pass = false;
    ApplyCast(actors::List());
    active = false;
  }
};

void WriteVideo(const std::string& path, ExportSettings settings) {
  using Clock = std::chrono::steady_clock;
  ExportPlan plan;
  int film_fps = 60;
  double speed = 1.0;   // of the film: at 0.25 each frame of the video is a quarter of one of the film
  double time_before = 0;
  bool on_path = false; // the camera has keys: it is put on its path at each frame
  // A camera that works with an actor (core/camera_rig.h): put where the film's plan of him has it at
  // each frame. `rig_note` says when the plan does not place him and the camera flies its own path.
  bool rigged = false;
  Item rig_camera;
  SubjectPlan rig_plan;
  std::string rig_note;
  FreePose own;         // the director's own camera, to go back to when the view is not the film's
  bool interface_hidden = false;
  bool scaled = false;  // drawn larger (ExportSettings::supersample) until the end
  const float supersample = NearestSupersample(settings.supersample);
  std::string error;
  bool still_busy = false;
  {
    std::lock_guard<std::mutex> lock(g_still_mutex);
    still_busy = g_still.busy;
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    Ensure();
    ExportSource source;
    source.film_fps = std::max(1, g_doc->film().fps);
    source.film_speed = g_doc->speed();
    source.film_length = g_doc->shot().length;
    const Item* camera = CameraInUse();
    if (camera) source.camera_keys.assign(camera->keys.begin(), camera->keys.end());
    std::sort(source.camera_keys.begin(), source.camera_keys.end());
    plan = PlanExport(settings, source);
    if (!plan.ok) {
      error = plan.problem;
    } else if (!fly::Get().flying) {
      error = "the free camera is off";
    } else if (g_booth.open) {
      error = "the catalog is open";
    } else if (still_busy) {
      error = "a still is being taken";
    } else if (supersample > 1.0f && !(scaled = SetRenderScaleLocked(supersample))) {
      error = "the game's render scale cannot be reached (choose 1x)";
    } else {
      g_exporting.store(true);   // from here, until everything is put back below
      film_fps = source.film_fps;
      speed = source.film_speed;
      on_path = !source.camera_keys.empty();
      if (camera && RigsSubject(*camera)) {
        // The plan alone, and the facing of an actor without one of his own as it is now, for every
        // frame: the video is the same shot however often it is made.
        PlanSource rig_source = RigSource(RigFill::Video);
        float facing = 0;
        const bool faces = rig_source.facing(camera->subject, &facing);
        const int subject = camera->subject;
        rig_source.facing = [subject, faces, facing](int item, float* heading) {
          if (!faces || item != subject) return false;
          *heading = facing;
          return true;
        };
        rig_camera = *camera;
        rig_plan = PlanOf(g_doc->shot(), subject, rig_source);
        rigged = rig_plan && rig_plan(plan.first).known && CameraHasView(rig_camera, film_fps, rig_plan);
        if (rigged) {
          on_path = true;
        } else {
          rig_note = " " + camera->name + "'s actor has no mark: it flew its own path.";
        }
      }
      time_before = g_doc->time();
      g_doc->Stop();
      Apply(false);   // the path, as the keys are now
      if (!g_doc->looking_through()) {
        const fly::State view = fly::Get();
        own.kept = true;
        for (int i = 0; i < 3; ++i) own.position[i] = view.position[i];
        own.angles[0] = view.yaw;
        own.angles[1] = view.pitch;
        own.angles[2] = view.roll;
        own.fov = view.fov;
      }
      // The game's interface off while it is made, when the person had it showing (it is hidden
      // already otherwise), and put back after.
      size_t field = 0;
      if (settings.hide_interface && g_supported && g_interface_shown && FieldOf(Knob::WorldInterface, &field)) {
        WriteField(field, 0.0f);
        Reread(field);
        interface_hidden = true;
      }
    }
  }
  if (!error.empty()) {
    if (!error.empty() && error.back() == '.') error.pop_back();
    VideoDone(false, "No video: " + error + ".");
    return;
  }
  // Drawn larger, the game first makes its buffers again, and then draws far fewer frames a second:
  // each frame of the video is given time for several of them. Should it fail, no frame is made and
  // everything is put back below as after any video.
  double frame_seconds = VideoFrameSeconds(settings);
  if (scaled) {
    const double rate = SettleSupersample(&error);
    if (rate > 0) frame_seconds = std::max(frame_seconds, kExportFramesEach / rate * 1.15 + kVideoAfterSettle);
  }
  const double settle_seconds = std::clamp(settings.settle_ms, kExportSettleLeast, kExportSettleMost) / 1000.0;
  std::vector<SpeedKey> speed_keys;
  std::vector<double> ramped_frames;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    speed_keys = g_doc->shot().speed_keys;
  }
  if (!speed_keys.empty()) {
    ramped_frames = BuildRampedFrames(plan.first, plan.last, film_fps, plan.fps, speed, speed_keys);
    if (!ramped_frames.empty()) plan.frames = static_cast<int>(ramped_frames.size());
  }
  const bool want_matte = settings.pass_matte && g_supported;
  const int total_frames = want_matte ? plan.frames * 2 : plan.frames;
  {
    std::lock_guard<std::mutex> lock(g_video_mutex);
    g_video.frame = 0;
    g_video.frames = total_frames;
    g_video.fps = plan.fps;
    g_video.png = settings.format != ExportFormat::Mp4;
    g_video.seconds_left = plan.estimate;
    g_video.ms_wait = g_video.ms_read = g_video.ms_resize = g_video.ms_write = 0;
    g_video.hardware = false;
  }
  // The world runs, as it does while the film plays (a frozen one is frozen again after), slowed so
  // that it moves on by one frame of the video in each frame's time; world_time multiplies that by
  // the film's speed (SetTimescale), so it moves on by `speed` frames' worth of the film.
  world_time::State world = world_time::Get();
  const bool was_frozen = world.found && world.frozen;
  if (was_frozen) {
    std::string ignored;
    if (world_time::Resume(&ignored)) world = world_time::Get();
  }
  const bool running = world.found && !world.frozen;
  const float speed_before = world.held ? world.scale : world.value;
  bool export_motion = false;
  if (running) {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::string ignored;
    export_motion = g_supported && NeedsMotionClock(g_doc->shot().items, DriveTracksLocked().get());
    const float first_ramp = SampleSpeedRamp(speed_keys, plan.first);
    world_time::SetTimescale(std::clamp(g_doc->speed() * first_ramp, kMinRampSpeed, kMaxRampSpeed), export_motion, &ignored);
    world_time::SetScale(static_cast<float>(speed_before / (plan.fps * frame_seconds)), &ignored);
  }
  // The film's vehicles on a drive (core/drive_plan.h), ready at the first frame before it is taken:
  // made, the ground under their paths read (when the game's ground can be asked), and read back where
  // their tracks have them; for kVehiclePreRoll at most. A video that goes on without them says so.
  g_video_vehicle_lag.store(0);
  g_video_vehicle_frames.store(0);
  g_video_actor_lag.store(0);
  g_video_actor_frames.store(0);
  std::string vehicle_note;
  auto preroll_to_start = [&](bool clean_plate) {
    const bool ground_usable = g_supported && ground::Get().usable;
    const Clock::time_point until = Clock::now() + kVehiclePreRoll;
    bool ready = false;
    std::string waited_for;
    if (running) {
      std::string ignored;
      const float first_ramp = SampleSpeedRamp(speed_keys, plan.first);
      world_time::SetTimescale(std::clamp(static_cast<float>(speed) * first_ramp, kMinRampSpeed, kMaxRampSpeed),
                               export_motion, &ignored);
    }
    while (!ready && !g_video_cancel.load()) {
      uint64_t epoch = 0;
      uint64_t marks_asked = 0;
      bool movers = false, profiled = true;
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_doc->SetTime(plan.first);
        const std::shared_ptr<const DriveTracks> tracks = DriveTracksLocked();
        movers = g_supported && tracks && !tracks->by_item.empty();
        profiled = !ground_usable || !tracks || tracks->profiled;
        if (!clean_plate) {
          FollowClips(plan.first, running ? RunningPace(world_time::Get()) : FilmPace::ThroughFrozen);
          marks_asked = FollowMarks();
        }
        FollowLookCurves(plan.first);
        FollowScene();
        FollowVehicles();
        epoch = vehicles::SetClockFrame(plan.first, true);
      }
      const bool actors_posed = clean_plate || stage::WaitMarksPosed(marks_asked, 500);
      if (!movers && actors_posed) break;
      const bool posed = !movers || vehicles::WaitPosed(epoch, 500);
      ready = posed && profiled && actors_posed;
      waited_for = !profiled ? "the ground under a drive was still being read"
                 : !posed    ? "a vehicle on a drive was not in its place yet"
                             : "an actor was not on his mark yet";
      if (!ready && Clock::now() >= until) {
        vehicle_note = " It began before every vehicle on a drive was ready (" + waited_for + ").";
        log::Line("video: began after %d s without every vehicle on a drive ready: %s",
                  static_cast<int>(kVehiclePreRoll.count()), waited_for.c_str());
        break;
      }
      if (!ready) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
  };
  preroll_to_start(false);
  VideoOut out;
  out.png = settings.format != ExportFormat::Mp4;
  out.deep = settings.format == ExportFormat::Png16Sequence;
  out.path = path;
  bool want_depth = settings.pass_depth && g_supported;
  if (want_depth && !sl_tap::Get().on) {
    std::string ignored;
    sl_tap::Start(&ignored);
  }
  VideoOut depth_out;
  depth_out.png = out.png;
  depth_out.deep = false;   // MeasureDepth outputs 8-bit grayscale RGB
  depth_out.path = ExportPassPath(path, out.png, "depth");
  VideoOut matte_out;
  matte_out.png = out.png;
  matte_out.deep = out.deep;
  matte_out.path = ExportPassPath(path, out.png, "matte");
  std::string pass_note;
  uint32_t picture_width = 0, picture_height = 0;
  int written = 0;
  int matte_written = 0;
  int progress_written = 0;
  bool cancelled = false;
  double sum_wait = 0, sum_read = 0, sum_resize = 0, sum_write = 0;
  std::vector<uint8_t> smaller;
  std::vector<uint16_t> smaller_deep;
  std::vector<uint8_t> depth_smaller;
  const auto ms = [](Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
  const Clock::time_point began = Clock::now();
  auto run_pass = [&](VideoOut* target, bool capture_depth, bool is_clean_plate, int* pass_written) {
    Clock::time_point due = Clock::now();
    const Clock::time_point pass_began = due;
    ExportPacer pacer(speed_before / plan.fps, frame_seconds);
    for (int i = 0; i < plan.frames && error.empty(); ++i) {
      if (g_video_cancel.load()) {
        cancelled = true;
        break;
      }
      const double frame = !ramped_frames.empty()
                               ? ramped_frames[static_cast<size_t>(i)]
                               : std::min(static_cast<double>(plan.last), plan.first + i * plan.step);
      const Clock::time_point placed = Clock::now();
      if (running) {
        // The world's clock is steered by what each frame really took, not by the plan: at 2x detail a
        // frame took 0.27 s where the plan said 0.12, and the world ran 2.2 times too fast (2026-12-18).
        std::string ignored;
        world_time::SetScale(static_cast<float>(pacer.Next(i, std::chrono::duration<double>(placed - pass_began).count())), &ignored);
      }
      uint64_t marks_asked = 0;
      uint64_t lights_asked = 0;
      uint64_t vehicle_epoch = 0;
      bool has_movers = false;
      if (running && !ramped_frames.empty()) {
        std::string ignored;
        const float ramp_now = SampleSpeedRamp(speed_keys, frame);
        world_time::SetTimescale(std::clamp(static_cast<float>(speed) * ramp_now, kMinRampSpeed, kMaxRampSpeed),
                                 export_motion, &ignored);
      }
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!fly::Get().flying) {
          error = "the free camera was left";
          break;
        }
        float cam_pos[3] = {};
        bool has_cam_pos = false;
        if (rigged) {
          CameraView view;
          if (!CameraViewAt(rig_camera, frame, film_fps, rig_plan, &view)) {
            error = "the camera's view of its actor could not be read";
            break;
          }
          const float angles[3] = {view.yaw, view.pitch, view.roll};
          Force(view.position, angles, view.fov);
          for (int c = 0; c < 3; ++c) cam_pos[c] = view.position[c];
          has_cam_pos = true;
        } else if (on_path) {
          FlyPose pose;
          float fov = 0;
          if (!g_path.Sample(static_cast<float>(frame / film_fps), &pose, &fov)) {
            error = "the camera's path could not be read";
            break;
          }
          const float angles[3] = {pose.yaw, pose.pitch, pose.roll};
          Force(pose.position, angles, fov);
          for (int c = 0; c < 3; ++c) cam_pos[c] = pose.position[c];
          has_cam_pos = true;
        }
        g_doc->SetTime(frame);   // the editor's playhead shows how far it is
        Apply(false);
        FollowLookCurves(frame, has_cam_pos ? cam_pos : nullptr);
        if (!is_clean_plate) {
          // The actors' clips and travel marks (walks, root motion, blast reactions), posed frame by
          // frame before capture so exported actors never run in place.
          FollowClips(frame, running ? RunningPace(world_time::Get()) : FilmPace::ThroughFrozen);
          marks_asked = FollowMarks();
        }
        // The lights as the film has them at this frame, switched at once: a frame shows what the film
        // says there, whatever came before.
        lights_asked = FollowLights(static_cast<int>(std::floor(frame + 1e-6)), false);
        // The vehicles on a drive where their tracks have them at this frame (the film's clock stands
        // there: SetClockFrame), the same poses as the editor showed at that playhead.
        const std::shared_ptr<const DriveTracks> tracks = DriveTracksLocked();
        has_movers = g_supported && tracks && !tracks->by_item.empty();
        FollowScene();
        FollowVehicles();
        vehicle_epoch = vehicles::SetClockFrame(frame, true);
      }
      if (!is_clean_plate && marks_asked > 0) {
        g_video_actor_frames.fetch_add(1);
        if (!stage::WaitMarksPosed(marks_asked, 500)) {
          g_video_actor_lag.fetch_add(1);
        }
      }
      lights::WaitKept(lights_asked, 500);   // before the frames counted below: they show the switch
      if (has_movers) {
        // A frame taken before they are there counts against the video (`vehicle_lag`).
        g_video_vehicle_frames.fetch_add(1);
        if (!vehicles::WaitPosed(vehicle_epoch, 500)) {
          g_video_vehicle_lag.fetch_add(1);
          if (log::Tracing()) {
            for (const auto& m : vehicles::GetDrives().movers) {
              if (!m.waited || m.posed_epoch >= vehicle_epoch) continue;
              log::Trace("export_late f=%.4f id=%d epoch=%llu posed=%llu target=%.3f,%.3f,%.3f at=%.3f,%.3f,%.3f stalls=%llu",
                         frame, m.item, vehicle_epoch, m.posed_epoch, m.wanted[0], m.wanted[1], m.wanted[2],
                         m.at[0], m.at[1], m.at[2], static_cast<unsigned long long>(m.stalls));
            }
          }
        }
      }
      const uint64_t placed_presents = overlay::Get().presents;
      // A frame that took longer than its share starts the clock again from here.
      if (Clock::now() > due + std::chrono::milliseconds(40)) due = Clock::now();
      std::this_thread::sleep_until(due + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(settle_seconds)));
      // And the game has drawn the new place a few times: at 2x it draws about five frames a second.
      if (!WaitForPresents(placed_presents, kExportFramesEach, 5.0)) {
        error = "no fresh picture for export frame " + std::to_string(i);
        break;
      }
      log::Trace("export f=%.4f index=%d pass=%d epoch=%llu presents=%llu wait_ms=%.3f", frame, i,
                 is_clean_plate ? 2 : 1, vehicle_epoch, overlay::PresentCount() - placed_presents,
                 ms(placed, Clock::now()));
      const Clock::time_point settled = Clock::now();
      overlay::Stats stats;
      std::vector<uint8_t> pixels;
      std::vector<uint16_t> deep;
      std::string why;
      if (!(target->deep ? overlay::MeasureDeep(&stats, &why, &deep) : overlay::Measure(&stats, &why, &pixels, false))) {
        error = "the game's frame could not be read (" + why + ")";
        break;
      }
      const Clock::time_point read = Clock::now();
      if (!target->opened) {
        if (picture_width == 0) {
          picture_width = stats.width;
          picture_height = stats.height;
        }
        uint32_t w = 0, h = 0;
        ExportSize(stats.width, stats.height, settings.height, !target->png, &w, &h);
        if (!OpenVideoOut(target, w, h, plan, settings, &why)) {
          error = "the file could not be started (" + why + ")";
          break;
        }
        if (!is_clean_plate) {
          std::lock_guard<std::mutex> lock(g_video_mutex);
          g_video.hardware = !target->png && target->mp4.hardware();
        }
      } else if (stats.width != picture_width || stats.height != picture_height) {
        error = "the picture changed its size";
        break;
      }
      // Smaller than the picture: made so in linear light. An MP4 of the picture's size takes it as it
      // is (the writer leaves an odd column or row out).
      const uint8_t* frame_pixels = pixels.data();
      const uint16_t* frame_deep = deep.data();
      uint32_t stride = stats.width;
      const bool resized = target->height < (stats.height & ~1u) || target->width < (stats.width & ~1u);
      if (resized && target->deep) {
        ShrinkRgb16(deep.data(), stats.width, stats.height, stats.width, target->width, target->height, &smaller_deep);
        frame_deep = smaller_deep.data();
        stride = target->width;
      } else if (resized) {
        ShrinkRgb(pixels.data(), stats.width, stats.height, stats.width, target->width, target->height, &smaller);
        frame_pixels = smaller.data();
        stride = target->width;
      }
      const Clock::time_point shrunk = Clock::now();
      if (!(target->deep ? WriteVideoFrame16(target, frame_deep, stride, *pass_written, &why)
                         : WriteVideoFrame(target, frame_pixels, stride, *pass_written, &why))) {
        error = "a frame could not be written (" + why + ")";
        break;
      }
      // Companion Depth pass: captured from Streamline's depth buffer on the same rendered frame.
      if (capture_depth && want_depth) {
        overlay::DepthStats dstats;
        std::vector<uint8_t> dpixels;
        std::string dwhy;
        if (!overlay::MeasureDepth(&dstats, &dwhy, &dpixels)) {
          if (!depth_out.opened) {
            want_depth = false;
            pass_note += " Depth pass skipped (enable DLSS or DLAA in BF6 Graphics settings).";
            log::Line("video: depth pass skipped: %s", dwhy.c_str());
          } else {
            error = "the depth frame could not be read (" + dwhy + ")";
            break;
          }
        } else {
          if (!depth_out.opened) {
            if (!OpenVideoOut(&depth_out, target->width, target->height, plan, settings, &dwhy)) {
              error = "the depth file could not be started (" + dwhy + ")";
              break;
            }
          }
          const uint8_t* dp = dpixels.data();
          uint32_t dstride = dstats.width;
          if (dstats.width != depth_out.width || dstats.height != depth_out.height) {
            ShrinkRgb(dpixels.data(), dstats.width, dstats.height, dstats.width, depth_out.width, depth_out.height, &depth_smaller);
            dp = depth_smaller.data();
            dstride = depth_out.width;
          }
          if (!WriteVideoFrame(&depth_out, dp, dstride, *pass_written, &dwhy)) {
            error = "a depth frame could not be written (" + dwhy + ")";
            break;
          }
        }
      }
      const Clock::time_point wrote = Clock::now();
      ++(*pass_written);
      ++progress_written;
      sum_wait += ms(placed, settled);
      sum_read += ms(settled, read);
      sum_resize += ms(read, shrunk);
      sum_write += ms(shrunk, wrote);
      {
        std::lock_guard<std::mutex> lock(g_video_mutex);
        g_video.frame = progress_written;
        g_video.ms_wait = sum_wait / progress_written;
        g_video.ms_read = sum_read / progress_written;
        g_video.ms_resize = sum_resize / progress_written;
        g_video.ms_write = sum_write / progress_written;
        const double each = std::chrono::duration<double>(wrote - began).count() / progress_written;
        g_video.seconds_left = each * (total_frames - progress_written);
      }
      due += std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(frame_seconds));
      std::this_thread::sleep_until(due);
    }
  };
  // Pass 1: Beauty (and Streamline Depth on the same rendered frame when enabled).
  run_pass(&out, true, false, &written);
  // Pass 2: Sequential Clean Plate (particles off + all soldiers hidden, floor & sky 100% intact).
  // Running sequentially avoids per-frame SetPassFreeze(true/false) toggles that wake airborne client physics.
  if (want_matte && error.empty() && !cancelled) {
    CleanPlateGuard clean_guard;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      clean_guard.EnterLocked();
    }
    WaitForPresents(overlay::Get().presents, 4, 5.0);
    preroll_to_start(true);
    run_pass(&matte_out, false, true, &matte_written);
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      clean_guard.LeaveLocked();
    }
  }
  std::string closing;
  const uint64_t vehicle_lag = g_video_vehicle_lag.load();
  const uint64_t actor_lag = g_video_actor_lag.load();
  std::vector<std::string> passes_done;
  if (out.opened) passes_done.push_back("beauty");
  if (depth_out.opened) passes_done.push_back("depth");
  if (matte_out.opened) passes_done.push_back("matte");
  bool closed = CloseVideoOut(&out, plan, written, film_fps, speed, vehicle_lag, actor_lag, &closing, &passes_done);
  std::string extra_close;
  if (depth_out.opened && !CloseVideoOut(&depth_out, plan, written, film_fps, speed, vehicle_lag, actor_lag, &extra_close)) {
    closed = false;
    if (closing.empty()) closing = "depth: " + extra_close;
  }
  if (matte_out.opened && !CloseVideoOut(&matte_out, plan, matte_written, film_fps, speed, vehicle_lag, actor_lag, &extra_close)) {
    closed = false;
    if (closing.empty()) closing = "clean plate: " + extra_close;
  }
  if (depth_out.opened || matte_out.opened) {
    pass_note += " Passes: beauty";
    if (depth_out.opened) pass_note += " + depth";
    if (matte_out.opened) pass_note += " + clean plate";
    pass_note += ".";
  }
  world_time::SetPassFreeze(false);
  if (vehicle_lag > 0) {
    vehicle_note += " " + std::to_string(vehicle_lag) + (vehicle_lag == 1 ? " frame was" : " frames were") +
                    " taken before a vehicle on a drive was in its place.";
    log::Line("video: %llu of %llu frames with vehicles on a drive went out before they were in place",
              static_cast<unsigned long long>(vehicle_lag), static_cast<unsigned long long>(g_video_vehicle_frames.load()));
  }
  if (actor_lag > 0) {
    vehicle_note += " " + std::to_string(actor_lag) + (actor_lag == 1 ? " frame was" : " frames were") +
                    " taken before every actor was on his mark.";
    log::Line("video: %llu of %llu frames with actors went out before they were on their marks",
              static_cast<unsigned long long>(actor_lag), static_cast<unsigned long long>(g_video_actor_frames.load()));
  }
  if (!closed && error.empty()) error = "the file could not be finished (" + closing + ")";
  // Everything back as it was: the world's speed, the interface, the camera, the playhead.
  if (running) {
    std::string ignored;
    if (world.held) {
      world_time::SetScale(speed_before, &ignored);
    } else {
      world_time::Restore(&ignored);
    }
  }
  if (was_frozen) {
    std::string ignored;
    world_time::Freeze(&ignored);
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_exporting.store(false);
    Unforce();
    if (scaled) PutRenderScaleBackLocked();
    size_t field = 0;
    if (interface_hidden && g_interface_shown && FieldOf(Knob::WorldInterface, &field)) {
      RestoreField(field);
      Reread(field);
    }
    if (g_doc) {
      // The actors are taken up by the next tick, where the playhead is put back to.
      g_doc->SetTime(time_before);
      g_placed_time = -1;
      Apply();
      FollowLookCurves(time_before);
      vehicles::SetClock(time_before, 0.0);
      if (own.kept && fly::Get().flying) fly::Place(own.position, own.angles, own.fov);
    }
  }
  const size_t slash = path.find_last_of("\\/");
  const std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
  const std::string what = out.png ? "frames" : "video";
  const std::string where = SavedWhere(path, ui::VideosFolder(), "Documents\\BF6 Director\\Videos");
  const double took = std::chrono::duration<double>(Clock::now() - began).count();
  if (!error.empty()) {
    VideoDone(false, written > 0 ? "The " + what + " stopped at frame " + std::to_string(written) + " of " +
                                       std::to_string(plan.frames) + ": " + error + ". What was written is in " + file + "."
                                 : "No video: " + error + ".");
  } else if (cancelled) {
    VideoDone(true, written > 0 ? "Stopped. The first " + std::to_string(written) + " of " + std::to_string(plan.frames) +
                                      " frames are in " + file + " " + where + "."
                                : "Stopped before the first frame: no video.");
  } else {
    char text[240];
    std::snprintf(text, sizeof(text), " (%d frames, %ux%u, %d fps, %.1f s%s%s; it took %.0f s)", written, out.width, out.height,
                  plan.fps, static_cast<double>(written) / plan.fps, out.deep ? ", 16 bits a channel" : "",
                  scaled ? (supersample >= 2.0f ? ", drawn at 2x" : ", drawn at 1.5x") : "", took);
    VideoDone(true, (out.png ? "Saved the frames in " : "Saved the video ") + file + " " + where + text + "." + rig_note +
                        pass_note + vehicle_note);
  }
}

// Starts a video on its thread; false when one is being written.
bool StartVideo(const std::string& path, const ExportSettings& settings) {
  std::lock_guard<std::mutex> lock(g_video_mutex);
  if (g_video.busy) return false;
  if (g_video_thread.joinable()) g_video_thread.join();
  g_video.busy = true;
  g_video.frame = 0;
  g_video.frames = 0;
  g_video_cancel.store(false);
  g_video_thread = std::thread([path, settings]() { WriteVideo(path, settings); });
  return true;
}

uint64_t CacheRevisionLocked() {
  const uint64_t doc_rev = g_doc ? g_doc->revision() : 0;
  return (doc_rev * 0x9E3779B97F4A7C15ull) ^ (g_visual_epoch + 0x517CC1B727220A95ull);
}

bool IsVisualKnob(Knob knob) {
  return knob != Knob::FlySpeed && knob != Knob::WorldSpeed && knob != Knob::WorldFrozen;
}

void ScrubEncoderLoop(ScrubEncoder* enc) {
  while (true) {
    ScrubRawJob job;
    {
      std::unique_lock<std::mutex> lock(enc->mutex);
      enc->cv.wait(lock, [enc]() { return enc->stop || !enc->queue.empty(); });
      if (enc->stop && enc->queue.empty()) break;
      job = std::move(enc->queue.front());
      enc->queue.pop_front();
    }
    if (job.meta.doc_serial != g_active_cache_serial.load(std::memory_order_relaxed) ||
        job.meta.doc_revision != g_active_cache_rev.load(std::memory_order_relaxed) ||
        job.meta.camera_id != g_active_cache_cam.load(std::memory_order_relaxed)) {
      continue;
    }
    auto bc1 = std::make_shared<std::vector<uint8_t>>();
    if (!EncodeBc1FromSurface(job.raw.data(), job.row_pitch, job.meta.width, job.meta.height,
                              job.meta.dxgi_format, bc1.get())) {
      continue;
    }
    if (job.meta.doc_serial != g_active_cache_serial.load(std::memory_order_relaxed) ||
        job.meta.doc_revision != g_active_cache_rev.load(std::memory_order_relaxed) ||
        job.meta.camera_id != g_active_cache_cam.load(std::memory_order_relaxed)) {
      continue;
    }
    g_ram_preview.StorePassive(job.meta.frame, job.meta.doc_serial, job.meta.doc_revision, job.meta.camera_id,
                               job.meta.width, job.meta.height, job.meta.pass_id, job.meta.sweep_from,
                               std::move(bc1));
  }
}

void StartScrubEncoder() {
  std::lock_guard<std::mutex> lock(g_scrub_enc_life_mutex);
  g_scrub_enc_shutting_down = false;
}

void StopScrubEncoder() {
  overlay::SetScrubCaptureCallback(nullptr);
  ScrubEncoder* enc = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_scrub_enc_life_mutex);
    g_scrub_enc_shutting_down = true;
    enc = g_scrub_enc;
    g_scrub_enc = nullptr;
  }
  if (!enc) return;
  {
    std::lock_guard<std::mutex> lock(enc->mutex);
    enc->stop = true;
    enc->queue.clear();
  }
  enc->cv.notify_all();
  if (enc->thread.joinable()) enc->thread.join();
  delete enc;
}

void OnScrubFrameCaptured(const overlay::ScrubCaptureMeta& meta, std::vector<uint8_t>&& raw, size_t row_pitch) {
  if (raw.empty() || meta.frame < 0) return;
  std::lock_guard<std::mutex> life(g_scrub_enc_life_mutex);
  if (g_scrub_enc_shutting_down) return;
  if (!g_scrub_enc) {
    g_scrub_enc = new ScrubEncoder();
    g_scrub_enc->thread = std::thread(&ScrubEncoderLoop, g_scrub_enc);
  }
  std::lock_guard<std::mutex> lock(g_scrub_enc->mutex);
  if (g_scrub_enc->stop) return;
  constexpr size_t kMaxQueuedRaw = 8;
  while (g_scrub_enc->queue.size() >= kMaxQueuedRaw) g_scrub_enc->queue.pop_front();
  g_scrub_enc->queue.push_back(ScrubRawJob{meta, std::move(raw), row_pitch});
  g_scrub_enc->cv.notify_one();
}

void ComputeExplosionBoundsLocked(int frame, int* out_min, int* out_max) {
  int first = 0;
  int last = g_doc ? std::max(0, g_doc->shot().length - 1) : frame;
  if (g_doc) {
    for (const Item& item : g_doc->shot().items) {
      if (item.hidden || item.kind != ItemKind::Vehicle || item.kit.empty()) continue;
      const int cue = FirstExplodeFrame(LiveCues(item));
      if (cue < 0) continue;
      if (cue <= frame) first = std::max(first, cue);
      else last = std::min(last, cue - 1);
    }
  }
  *out_min = first;
  *out_max = last;
}

bool CanUseScrubCacheLocked(bool steering) {
  if (!g_doc || !g_ui) return false;
  if (g_taking || g_exporting.load(std::memory_order_acquire) || g_booth.open) return false;
  if (!g_doc->looking_through() || steering) return false;
  if (g_ui->clean() || g_ui->placing() || g_ui->placing_vehicle() || g_ui->picking_light() ||
      g_ui->catalog_open() || g_ui->vehicle_picker_open() || g_ui->DriveToolItem() != 0) {
    return false;
  }
  return true;
}

bool SyncRamPreviewFrameLocked(ImTextureID preview_tex, bool steering, ImTextureID* out_tex) {
  if (out_tex) *out_tex = nullptr;
  const Item* cam = g_doc ? CameraInUse() : nullptr;
  const int cam_id = cam ? cam->id : 0;
  const uint64_t serial = g_doc ? g_doc->serial() : 0;
  const uint64_t rev = CacheRevisionLocked();
  g_active_cache_serial.store(serial, std::memory_order_relaxed);
  g_active_cache_rev.store(rev, std::memory_order_relaxed);
  g_active_cache_cam.store(cam_id, std::memory_order_relaxed);

  const bool usable = CanUseScrubCacheLocked(steering) && cam_id > 0;
  if (!usable || g_doc->playing()) {
    g_scrub_cache_armed = false;
    if (g_doc && usable && g_doc->playing()) {
      g_last_live_frame = g_doc->playhead();
      g_last_live_serial = serial;
      g_last_live_rev = rev;
      g_last_live_cam = cam_id;
    }
    overlay::ClearRamPreviewFrame();
    g_ram_preview_showing.store(false, std::memory_order_relaxed);
    g_ram_preview_shown_frame.store(-1, std::memory_order_relaxed);
    return false;
  }

  const int playhead = g_doc->playhead();
  if (serial != g_last_live_serial || rev != g_last_live_rev || cam_id != g_last_live_cam) {
    g_scrub_cache_armed = false;
    g_last_live_frame = playhead;
    g_last_live_serial = serial;
    g_last_live_rev = rev;
    g_last_live_cam = cam_id;
  } else if (playhead != g_last_live_frame) {
    g_scrub_cache_armed = true;
  }

  if (!g_scrub_cache_armed || !g_ram_preview_enabled.load(std::memory_order_acquire) || !preview_tex) {
    overlay::ClearRamPreviewFrame();
    g_ram_preview_showing.store(false, std::memory_order_relaxed);
    g_ram_preview_shown_frame.store(-1, std::memory_order_relaxed);
    return false;
  }

  int min_bound = 0, max_bound = playhead;
  ComputeExplosionBoundsLocked(playhead, &min_bound, &max_bound);
  CachedFrame cached;
  if (!g_ram_preview.LookupNearest(playhead, serial, rev, cam_id, 4, min_bound, max_bound, &cached)) {
    overlay::ClearRamPreviewFrame();
    g_ram_preview_showing.store(false, std::memory_order_relaxed);
    g_ram_preview_shown_frame.store(-1, std::memory_order_relaxed);
    return false;
  }

  overlay::SetRamPreviewFrame(std::move(cached.bc1), cached.width, cached.height, cached.tag);
  g_ram_preview_showing.store(true, std::memory_order_relaxed);
  g_ram_preview_shown_frame.store(cached.frame, std::memory_order_relaxed);
  if (out_tex) *out_tex = preview_tex;
  return true;
}
// The camera the game drew its last frame with (sl_tap::DrawnCamera), as the editor's view. Not
// one that has stopped coming, nor one far from the flight (another view the game describes).
constexpr uint64_t kDrawnCameraAge = 250;   // milliseconds
constexpr float kDrawnCameraReach = 3.0f;   // metres from the flight's newest pose
// Which camera the editor's view was, and the most the drawn one trailed the flight since the
// last `ui state` (director::ViewsUsed): the proof the ring follows the picture, not the flight.
std::atomic<uint64_t> g_views_drawn{0}, g_views_flight{0};
std::atomic<float> g_views_apart_m{0}, g_views_apart_deg{0};
void Widest(std::atomic<float>& most, float value) {
  float seen = most.load();
  while (value > seen && !most.compare_exchange_weak(seen, value)) {
  }
}
bool DrawnView(const fly::State& flight, CameraView* view) {
  sl_tap::Camera camera;
  if (g_in_frame) {
    camera = g_snap.drawn;
    if (!camera.valid) return false;
  } else if (!sl_tap::DrawnCamera(&camera, kDrawnCameraAge)) return false;
  CameraView drawn;
  if (!ViewFromDrawnCamera(camera.position, camera.right, camera.up, camera.forward, camera.fov, &drawn)) return false;
  const float dx = drawn.position[0] - flight.position[0], dy = drawn.position[1] - flight.position[1],
              dz = drawn.position[2] - flight.position[2];
  const float apart = dx * dx + dy * dy + dz * dz;
  if (apart > kDrawnCameraReach * kDrawnCameraReach) return false;
  Widest(g_views_apart_m, std::sqrt(apart));
  float turn = std::fabs(std::remainder(drawn.yaw - flight.yaw, 6.2831853f));
  turn = std::max(turn, std::fabs(drawn.pitch - flight.pitch));
  Widest(g_views_apart_deg, turn * 57.29578f);
  *view = drawn;
  return true;
}

// The game, for the editor. Inside the editor's frame it answers from what was read for the
// frame (ReadGame), and a change it makes goes into that too; outside, as the game is now.
class GameHost : public ui::Host {
 public:
  bool Has(Knob knob) const override {
    switch (knob) {
      case Knob::CameraFov: {
        const fly::State state = Flight();
        return state.flying && state.fov > 0;
      }
      case Knob::CameraRoll:
        return Flight().flying;
      case Knob::FlySpeed:
        return true;
      case Knob::WorldFrozen:
      case Knob::WorldSpeed:
        return g_supported && Time().found;
      case Knob::WorldCanvas:
        return CanvasReached();
      case Knob::WorldSoldiers:
      case Knob::WorldOwnSoldier:
        return g_supported && soldiers_ > 0;   // as listed for this frame
      case Knob::LookGrainSaturation:
      case Knob::LookGrainHue: {   // held in the grain's colour scale
        size_t i = 0;
        return FieldOf(Knob::LookGrainAmount, &i) && g_instance[i] != 0;
      }
      case Knob::WorldNight:       // the sun and the exposure shift
        return Has(Knob::WorldSun) && Has(Knob::LookExposureShift);
      default: {
        size_t i = 0;
        return FieldOf(knob, &i) && g_instance[i] != 0;
      }
    }
  }

  float Get(Knob knob) const override {
    switch (knob) {
      case Knob::CameraFov: return Flight().fov;
      case Knob::CameraRoll: return Flight().roll * 180.0f / kPi;
      case Knob::FlySpeed: return Flight().speed;
      case Knob::WorldFrozen: return Time().frozen ? 1.0f : 0.0f;
      case Knob::WorldSpeed: return WorldSpeed();
      case Knob::WorldCanvas: return CanvasOn() ? 1.0f : 0.0f;
      case Knob::WorldSoldiers: return g_cast.level_hidden ? 0.0f : 1.0f;
      case Knob::WorldOwnSoldier: return g_cast.own_hidden ? 0.0f : 1.0f;
      case Knob::LookGrainSaturation: return GrainNow().saturation * 100.0f;
      case Knob::LookGrainHue: return GrainNow().hue;
      case Knob::WorldNight: return IsNight(Get(Knob::WorldSun) > 0.5f, g_night) ? 1.0f : 0.0f;
      default: {
        size_t i = 0;
        float value = 0;
        if (!FieldOf(knob, &i) || !FieldValue(i, &value)) return 0.0f;
        // Not set by the game (-1): shown as what switching depth of field on starts from.
        if (knob == Knob::LookDofFocus && value < 0) return kDofFocus;
        if (knob == Knob::LookDofBlur && value < 0) return kDofBlur;
        return value;
      }
    }
  }

  void Set(Knob knob, float value) override {
    if (IsVisualKnob(knob)) {
      ++g_visual_epoch;
      g_scrub_cache_armed = false;
    }
    std::string error;
    switch (knob) {
      case Knob::CameraFov:
        // The flight takes the lens on its next step; the frame shows it from now on.
        if (fly::SetFov(value)) g_snap.flight.fov = StepFlyFov(value, 0);
        return;
      case Knob::CameraRoll: {
        const fly::State state = fly::Get();   // where the camera is now, for it to stay there
        if (!state.flying) return;
        const float angles[3] = {state.yaw, state.pitch, value * kPi / 180.0f};
        fly::Place(state.position, angles, 0);
        g_snap.flight.roll = angles[2];
        return;
      }
      case Knob::FlySpeed:
        fly::SetSpeed(value);
        if (std::isfinite(value)) g_snap.flight.speed = StepFlySpeed(value, 0);
        return;
      case Knob::WorldFrozen: {
        const bool frozen = value > 0.5f;
        if (frozen ? world_time::Freeze(&error) : world_time::Resume(&error)) {
          log::Line("world: %s from the World page", frozen ? "frozen" : "running");
        }
        g_snap.time = world_time::Get();
        return;
      }
      case Knob::WorldSpeed:
        world_time::SetScale(value, &error);
        g_snap.time = world_time::Get();
        return;
      case Knob::WorldCanvas:
        SetCanvas(value > 0.5f);
        listed_once_ = false;
        return;
      case Knob::WorldSoldiers:
        SetLevelHidden(value < 0.5f);
        listed_once_ = false;
        return;
      case Knob::WorldOwnSoldier:
        SetOwnHidden(value < 0.5f);
        listed_once_ = false;
        return;
      case Knob::WorldNight: {
        if (!Has(Knob::WorldNight) || std::isnan(value)) return;
        const float shift_now = Get(Knob::LookExposureShift);
        const bool night = value > 0.5f;
        const LightWrites writes = night ? NightComes(&g_night, shift_now) : DayComes(&g_night, shift_now);
        // The day gives back the game's own sun, and its own metering when the shift was none.
        if (writes.sun) {
          Reset(Knob::WorldSun);
        } else {
          Set(Knob::WorldSun, 0.0f);
        }
        if (!night && writes.shift == 0.0f) {
          Reset(Knob::LookExposureShift);
        } else {
          Set(Knob::LookExposureShift, writes.shift);
        }
        log::Line("world: %s (exposure shift %+.2f EV)", night ? "night" : "day", writes.shift);
        return;
      }
      case Knob::WorldInterface: {
        size_t i = 0;
        if (!FieldOf(knob, &i)) return;
        g_interface_shown = value > 0.5f;
        if (g_interface_shown) {
          RestoreField(i);   // the game's own interface, as it has it
        } else {
          WriteField(i, 0.0f);
        }
        Reread(i);
        return;
      }
      case Knob::LookGrainAmount: {
        // A new amount keeps the grain's colour; below 0, the game's own grain comes back.
        if (std::isnan(value)) return;
        if (value < 0) {
          RestoreGrain();
          return;
        }
        const Grain grain = GrainNow();
        if (WriteGrain(value, grain.saturation, grain.hue)) g_grain_lent = false;   // given, not lent by a colour
        return;
      }
      case Knob::LookGrainSaturation: {
        if (!std::isfinite(value)) return;
        float saturation = std::min(1.0f, std::max(0.0f, value / 100.0f));
        if (saturation < kGrainLeastSaturation) saturation = 0;   // written as grey, and read back so
        const Grain grain = GrainNow();
        if (!grain.forced) {
          // The game's own grain is grey: a colour forces it, at the amount the level has.
          if (saturation > 0 && WriteGrain(kLevelGrain, saturation, grain.hue)) g_grain_lent = true;
          return;
        }
        if (saturation <= 0 && g_grain_lent) {
          RestoreGrain();
          return;
        }
        WriteGrain(grain.amount, saturation, grain.hue);
        return;
      }
      case Knob::LookGrainHue: {
        if (!std::isfinite(value)) return;
        const Grain grain = GrainNow();
        g_grain_hue = WrapHue(value);
        // Grey grain, or none, has no colour to change: the hue waits for a saturation.
        if (grain.forced && grain.amount > 0 && grain.saturation > 0) {
          WriteGrain(grain.amount, grain.saturation, g_grain_hue);
        }
        return;
      }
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
        Reread(i);
        return;
      }
    }
  }

  void Reset(Knob knob) override {
    if (IsVisualKnob(knob)) {
      ++g_visual_epoch;
      g_scrub_cache_armed = false;
    }
    std::string error;
    switch (knob) {
      case Knob::CameraFov:
        if (fly::SetFov(g_game_fov)) g_snap.flight.fov = StepFlyFov(g_game_fov, 0);
        return;
      case Knob::CameraRoll:
        Set(Knob::CameraRoll, 0.0f);
        return;
      case Knob::FlySpeed:
        fly::SetSpeed(kDefaultSpeed);
        g_snap.flight.speed = StepFlySpeed(kDefaultSpeed, 0);
        return;
      case Knob::WorldFrozen:
      case Knob::WorldSpeed:
        world_time::Restore(&error);
        g_snap.time = world_time::Get();
        return;
      case Knob::WorldCanvas:
        SetCanvas(false);
        listed_once_ = false;
        return;
      case Knob::WorldSoldiers:     // the director's own: only the actors are drawn
        SetLevelHidden(true);
        listed_once_ = false;
        return;
      case Knob::WorldInterface:    // the director's own: no interface
        g_interface_shown = false;
        HideInterfaceUnlessShown();
        return;
      case Knob::WorldOwnSoldier:   // the director's own: the person's soldier is not drawn
        SetOwnHidden(true);
        listed_once_ = false;
        return;
      case Knob::LookGrainAmount:
        RestoreGrain();
        return;
      case Knob::LookGrainSaturation: {
        const Grain grain = GrainNow();
        if (g_grain_lent) {
          RestoreGrain();
        } else if (grain.forced && grain.saturation > 0) {
          WriteGrain(grain.amount, 0.0f, grain.hue);
        }
        g_grain_saturation = 0;
        return;
      }
      case Knob::LookGrainHue: {
        const Grain grain = GrainNow();
        g_grain_hue = kGrainHueDefault;
        if (grain.forced && grain.amount > 0 && grain.saturation > 0) {
          WriteGrain(grain.amount, grain.saturation, kGrainHueDefault);
        }
        return;
      }
      case Knob::WorldNight:
        Set(Knob::WorldNight, 0.0f);   // the day, as the night found it
        return;
      default: {
        size_t i = 0;
        if (!FieldOf(knob, &i)) return;
        RestoreField(i);
        Reread(i);
        return;
      }
    }
  }

  bool View(CameraView* view) const override {
    const fly::State state = Flight();
    if (!state.flying) return false;
    // The camera the game drew the picture with, which trails the flight by two of its ticks: what
    // is drawn over the picture (an actor's ring) and what a click points at stay on it while the
    // camera moves.
    if (DrawnView(state, view)) {
      g_views_drawn.fetch_add(1);
      return true;
    }
    g_views_flight.fetch_add(1);
    FlyPose pose;
    for (int i = 0; i < 3; ++i) pose.position[i] = state.position[i];
    pose.yaw = state.yaw;
    pose.pitch = state.pitch;
    pose.roll = state.roll;
    *view = ViewOf(pose, state.fov >= 1.0f ? state.fov : kLensWithoutOne);
    return true;
  }

  bool CanFly() const override { return Flight().flying; }
  // Not here: the editor is drawn inside the present call, and taking it down from there
  // would wait on the very call it is in. The free camera's watcher does it.
  void Fly() override { g_fly_request.store(true); }
  // Record mode starts from the flight; the free camera's watcher carries it out.
  bool CanRecord() const override { return g_supported && Flight().flying; }
  void Record() override {
    g_take_asked = 0;   // a camera take
    g_record_request.store(true);
  }
  void RecordTake(int item) override {
    g_take_asked = item;
    g_take_asked_at = std::chrono::steady_clock::now();
    g_record_request.store(true);
  }

  // The film's actors whose soldiers are in the level. Read a few times a second, not on every
  // frame the game presents; each reading draws the soldiers as the film says, the ones new to
  // the level too (a person's soldier that came back after a death or a checkpoint is a new one).
  std::vector<ui::ActorInfo> Actors() const override {
    const auto now = std::chrono::steady_clock::now();
    if (listed_once_ && now - listed_at_ < std::chrono::milliseconds(250)) return listed_;
    listed_at_ = now;
    listed_once_ = true;
    listed_.clear();
    CheckLeases();
    // The fence the person stands in is wide while the director works: an actor's take may put his
    // soldier anywhere (plugin/mission_area.h).
    mission_area::Hold();
    std::vector<actors::Actor> all = actors::List();
    EnsureCast(all);   // an actor without his soldier gets one; a soldier of no actor's goes
    if (ApplyCast(all)) all = actors::List();
    soldiers_ = all.size();
    KeepCalm(all);
    KeepWeapons();
    const fly::State camera = fly::Get();
    for (const auto& [item, lease] : g_leases) {
      if (!ActorItem(item)) continue;
      const auto soldier = std::find_if(all.begin(), all.end(),
                                        [&](const actors::Actor& one) { return one.entity == lease.soldier; });
      if (soldier == all.end()) continue;   // gone from the level: the outliner says so
      ui::ActorInfo info;
      info.item = item;
      info.id = soldier->entity;
      info.name = SoldierName(soldier->number);
      info.visible = soldier->visible;
      info.made = stage::IsMade(soldier->entity);
      for (int i = 0; i < 3; ++i) info.position[i] = soldier->position[i];
      info.heading = soldier->heading;
      if (camera.flying) {
        const float dx = soldier->position[0] - camera.position[0];
        const float dy = soldier->position[1] - camera.position[1];
        const float dz = soldier->position[2] - camera.position[2];
        info.distance = std::sqrt(dx * dx + dy * dy + dz * dz);
      }
      listed_.push_back(std::move(info));
    }
    KeepMarks();   // an undo, a film opened, a soldier recast: the marks follow the film
    return listed_;
  }

  uint64_t SoldierInView(int item, std::string* name, std::string* error) const override {
    if (!g_supported) {
      *error = "Not the supported build of the game";
      return 0;
    }
    CameraView view;
    if (!View(&view)) {
      *error = "The free camera is off: there is no picture to take a soldier from";
      return 0;
    }
    CheckLeases();
    const std::vector<actors::Actor> all = actors::List();
    std::vector<Candidate> pool;
    for (const actors::Actor& soldier : all) {
      // Not the person's own, not another actor's, and not one the game keeps out of the picture.
      if (soldier.player || ActorOf(soldier.entity, item) || (!soldier.visible && !soldier.hid)) continue;
      Candidate candidate;
      candidate.id = soldier.entity;
      for (int i = 0; i < 3; ++i) candidate.position[i] = soldier.position[i];
      pool.push_back(candidate);
    }
    const uint64_t id = SoldierInTheMiddle(view, g_picture_aspect, pool);
    if (id == 0) {
      *error = pool.empty() ? "No soldier of the level is free to take" : "No soldier in the picture: turn the camera to one";
      return 0;
    }
    for (const actors::Actor& soldier : all) {
      if (soldier.entity == id) *name = SoldierName(soldier.number);
    }
    return id;
  }

  void GiveSoldier(int item, uint64_t id) override {
    CheckLeases();
    actors::Actor soldier;
    if (!ActorItem(item) || !actors::Find(static_cast<uintptr_t>(id), &soldier)) return;
    Give(item, soldier);
    Recast();
  }

  // Recast as another kind (actor_menu.cpp RecastActor): he lets go of the soldier he has, who goes as
  // a spare does (one of the level's own is the level's again), and the cast keeper (EnsureCast) gives
  // him a spare of his kind or has one made on his mark.
  void LetGoOfSoldier(int item) override {
    if (g_leases.erase(item) > 0) log::Line("cast: actor %d is recast: he lets go of his soldier", item);
    Recast();
  }

  void Recast() override {
    ApplyCast(actors::List());
    listed_once_ = false;
  }

  ui::NewSoldierNow NewSoldierState() const override {
    ui::NewSoldierNow out;
    const stage::Spawned last = stage::LastSpawn();
    out.can = g_supported;
    out.busy = last.busy;
    out.serial = last.serial;
    out.failed = last.failed;
    out.note = last.note;
    out.soldier = last.client_soldier;
    actors::Actor soldier;
    if (last.client_soldier && actors::Find(last.client_soldier, &soldier)) out.name = SoldierName(soldier.number);
    return out;
  }

  // The level's static world and terrain, asked of the game itself (plugin/ground.h): it answers
  // in the editor's frame, which runs on a thread of the game's.
  bool Ground(const float from[3], const float to[3], float hit[3]) const override {
    return g_supported && ground::Cast(from, to, hit);
  }

  // The kinds of soldier this level's spawners make, read at most twice a second; the level's
  // soldiers are read first when they have not been.
  // The weapons the game has loaded here, for the Actor page's Weapon list (plugin/weapons.h).
  std::vector<std::string> Weapons() const override { return g_supported ? weapons::Paths() : std::vector<std::string>(); }

  std::vector<ui::SoldierKind> SoldierKinds() const override {
    const auto now = std::chrono::steady_clock::now();
    if (kinds_once_ && now - kinds_at_ < std::chrono::milliseconds(500)) return kinds_;
    kinds_at_ = now;
    kinds_once_ = true;
    kinds_.clear();
    if (!g_supported) return kinds_;
    const stage::Status status = stage::Get();
    if (!status.ready) {
      std::string ignored;
      if (!status.scanning) stage::Refresh(&ignored);
      return kinds_;
    }
    const std::vector<stage::Made> made = stage::MadeSoldiers();
    for (const stage::Kind& kind : stage::Kinds()) {
      ui::SoldierKind one;
      one.id = kind.id;
      one.name = kind.name;
      one.ready = kind.ready > 0;
      // Of his kind in the film: the ones made from this card that an actor has (one shown in the
      // booth, or waiting to be given again, is not in the film).
      one.in_film = static_cast<int>(std::count_if(made.begin(), made.end(), [&](const stage::Made& soldier) {
        return soldier.kind == kind.id && ActorOf(soldier.client_soldier) != nullptr;
      }));
      one.kit = kind.kit;
      one.portrait = PortraitOf(kind.id, kind.kit);
      kinds_.push_back(std::move(one));
    }
    return kinds_;
  }

  // The new soldier is made by the stage with its feet at `place`, a soldier's lift over it: a few
  // centimetres on ground the game told of, else as far as a guess may be off.
  bool MakeSoldier(uint64_t kind, const float place[3], float heading, bool grounded, std::string* error) override {
    if (!g_supported) {
      *error = "Not the supported build of the game";
      return false;
    }
    if (!Flight().flying) {
      *error = "The free camera is off: there is no picture to put a new soldier in";
      return false;
    }
    CheckLeases();
    const std::vector<uintptr_t> taken = ActorsSoldiers();
    const float lift = !grounded ? 0.3f : world_time::Get().frozen ? kFrozenLift : kGroundLift;
    if (!stage::SpawnLater(place, heading, taken, kind, lift)) {
      *error = "A soldier is being made or taken away: try again in a moment";
      return false;
    }
    kinds_once_ = false;
    return true;
  }

  // The level's own soldiers taken away by the stage (stage.h ClearLevelLater), the film's actors'
  // and the one the catalog shows left where they are.
  ui::ClearNow ClearState() const override {
    ui::ClearNow out;
    const stage::Cleared last = stage::LastClear();
    if (clearing_ && last.serial != clear_asked_) clearing_ = false;
    out.can = g_supported;
    out.busy = clearing_;
    out.serial = last.serial;
    out.taken = static_cast<int>(last.soldiers);
    out.left = static_cast<int>(last.left);
    out.note = last.why;
    out.calm_clears = g_calm.on ? static_cast<int>(g_calm_clears) : 0;
    return out;
  }
  bool ClearLevel(std::string* error) override {
    if (!g_supported) {
      *error = "Not the supported build of the game";
      return false;
    }
    CheckLeases();
    // Kept by what the actors were given, not by one look alone (KeptFromAClearNow).
    std::vector<uintptr_t> looked;
    for (const actors::Actor& soldier : actors::List()) {
      if (ActorOf(soldier.entity)) looked.push_back(soldier.entity);
    }
    const std::vector<uintptr_t> keep = KeptFromAClearNow(looked);
    const uint64_t before = stage::LastClear().serial;
    if (!stage::ClearLevelLater(keep)) {
      *error = "A soldier is being made or taken away: try again in a moment";
      return false;
    }
    clear_asked_ = before;
    clearing_ = true;
    listed_once_ = false;
    return true;
  }

  bool CalmOn() const override { return g_calm.on; }
  bool SetCalm(bool on, std::string* error) override {
    if (!on) {
      if (g_calm.on) log::Line("calm stage: off after %zu clears", g_calm_clears);
      CalmSwitch(&g_calm, false);
      g_calm_waiting = false;
      return true;
    }
    const uint64_t before = stage::LastClear().serial;
    if (!ClearLevel(error)) return false;
    CalmSwitch(&g_calm, true);
    CalmAsked(&g_calm, CalmSeconds());
    g_calm_waiting = true;
    g_calm_serial = before;
    g_calm_clears = 1;
    g_interface_shown = false;   // a calm stage has no game interface over it
    HideInterfaceUnlessShown();
    log::Line("calm stage: on");
    return true;
  }

  // The calm stage (core/calm.h), each time the level's soldiers are read: the result of the clear it
  // asked for, and a new clear when the level has more soldiers than that clear left (a wave a beat
  // spawned). The film's actors' soldiers, the one the catalog shows and the director's own spares
  // are not the level's.
  void KeepCalm(const std::vector<actors::Actor>& all) const {
    if (!g_calm.on) return;
    const stage::Cleared last = stage::LastClear();
    if (g_calm_waiting && !last.busy && last.serial != g_calm_serial) {
      CalmCleared(&g_calm, last.left);
      g_calm_waiting = false;
      log::Line("calm stage: %zu soldiers taken away, %zu left", last.soldiers, last.left);
    }
    const std::vector<stage::Made> made = stage::MadeSoldiers();
    std::vector<uintptr_t> looked;
    size_t level = 0;
    for (const actors::Actor& soldier : all) {
      bool hidden = false;
      const Role role = RoleOf(soldier, &hidden);
      if (role == Role::Actor) {
        looked.push_back(soldier.entity);
      } else if (role == Role::Level && soldier.entity != (g_booth.open ? g_booth.soldier : 0) &&
                 std::none_of(made.begin(), made.end(), [&](const stage::Made& one) {
                   return one.client_soldier == soldier.entity;
                 })) {
        ++level;
      }
    }
    const double now = CalmSeconds();
    if (!CalmClearsNow(g_calm, level, last.busy || g_calm_waiting, now)) return;
    // Kept by what the actors were given, not by this one look alone (KeptFromAClearNow).
    if (!stage::ClearLevelLater(KeptFromAClearNow(looked))) return;
    CalmAsked(&g_calm, now);
    g_calm_waiting = true;
    g_calm_serial = last.serial;
    ++g_calm_clears;
    clear_asked_ = last.serial;   // the World page shows the stage at work
    clearing_ = true;
    log::Line("calm stage: %zu soldiers of the level (the last clear left %zu): taking them away", level, g_calm.left);
  }

  ui::BoothNow BoothState() const override { return BoothNowLocked(); }
  bool OpenBooth(std::string* error) override {
    if (!OpenBoothLocked(error)) return false;
    listed_once_ = false;
    return true;
  }
  void ShowInBooth(uint64_t kind) override {
    ShowInBoothLocked(kind);
    kinds_once_ = false;
  }
  void CloseBooth() override {
    CloseBoothLocked(true);
    listed_once_ = false;
  }

  std::string ResetStage() override {
    if (!g_doc) return {};
    g_doc->Stop();
    g_doc->SetTime(0);
    g_placed_time = -1;
    g_cue_wrecks.clear();
    g_rebuilding.clear();
    g_placed.clear();
    g_aimed_heading.clear();
    g_turn_backs.clear();
    DropHandCues();
    vehicles::ResetStage(0);  // non-blocking on the UI render thread
    stage::PutBackAll();
    Apply();
    FollowLookCurves(0.0);
    KeepMarks();
    FollowVehicles();
    return vehicles::LevelBlasted()
               ? "Stage reset to frame 0 (reload checkpoint for pristine level walls before final export)."
               : "Stage reset cleanly to frame 0.";
  }

  ui::VideoNow VideoState() const override {
    std::lock_guard<std::mutex> lock(g_video_mutex);
    ui::VideoNow out = g_video;
    out.can = true;
    out.level_blasted = vehicles::LevelBlasted();
    out.blast_count = vehicles::BlastCount();
    return out;
  }
  void ExportVideo(const std::string& path, const ExportSettings& settings) override { StartVideo(path, settings); }
  void CancelVideo() override { g_video_cancel.store(true); }

  ui::RamPreviewNow RamPreviewState() const override {
    ui::RamPreviewNow out;
    out.can = true;
    out.enabled = g_ram_preview_enabled.load(std::memory_order_relaxed);
    out.showing = g_ram_preview_showing.load(std::memory_order_relaxed);
    out.shown_frame = g_ram_preview_shown_frame.load(std::memory_order_relaxed);
    const uint64_t serial = g_doc ? g_doc->serial() : 0;
    const uint64_t rev = CacheRevisionLocked();
    const Item* cam = g_doc ? CameraInUse() : nullptr;
    out.snap = g_ram_preview.Snapshot(serial, rev, cam ? cam->id : 0);
    return out;
  }

  void ClearRamPreview() override {
    g_ram_preview.Clear();
    overlay::ClearRamPreviewFrame();
    g_scrub_cache_armed = false;
    g_capture_inflight = {};
    g_ram_preview_scrub_hold.store(false, std::memory_order_release);
    g_ram_preview_showing.store(false, std::memory_order_relaxed);
    g_ram_preview_shown_frame.store(-1, std::memory_order_relaxed);
  }

  void SetRamPreviewEnabled(bool enabled) override {
    g_ram_preview_enabled.store(enabled, std::memory_order_release);
    if (!enabled) {
      overlay::ClearRamPreviewFrame();
      g_ram_preview_scrub_hold.store(false, std::memory_order_release);
      g_ram_preview_showing.store(false, std::memory_order_relaxed);
      g_ram_preview_shown_frame.store(-1, std::memory_order_relaxed);
    }
  }

  bool FrameActor(uint64_t id) override {
    actors::Actor actor;
    const fly::State camera = fly::Get();
    if (!camera.flying || !actors::Find(static_cast<uintptr_t>(id), &actor)) return false;
    // The camera keeps facing the way it does and backs away from the soldier's chest.
    const float target[3] = {actor.position[0], actor.position[1] + kChest, actor.position[2]};
    const float forward[3] = {-std::sin(camera.yaw) * std::cos(camera.pitch), std::sin(camera.pitch),
                              -std::cos(camera.yaw) * std::cos(camera.pitch)};
    float position[3];
    for (int i = 0; i < 3; ++i) position[i] = target[i] - forward[i] * kFrameDistance;
    const float angles[3] = {camera.yaw, camera.pitch, camera.roll};
    fly::Place(position, angles, 0);
    listed_once_ = false;   // the distances changed
    return true;
  }
  bool FramePoint(const float point[3], float metres) override {
    const fly::State camera = fly::Get();
    if (!camera.flying || !(metres >= 0)) return false;
    const float forward[3] = {-std::sin(camera.yaw) * std::cos(camera.pitch), std::sin(camera.pitch),
                              -std::cos(camera.yaw) * std::cos(camera.pitch)};
    float position[3];
    for (int i = 0; i < 3; ++i) position[i] = point[i] - forward[i] * metres;
    const float angles[3] = {camera.yaw, camera.pitch, camera.roll};
    fly::Place(position, angles, 0);
    listed_once_ = false;
    return true;
  }

  // The film's lights (plugin/lights.h): the keeper holds them; the editor shows how they are.
  bool CanLight() const override { return g_supported; }
  std::vector<ui::LightInfo> LevelLights(float metres, size_t most) const override {
    return LevelLightsNear(metres, most);
  }
  ui::FilmLightNow FilmLight(int item) const override { return FilmLightOf(item); }

  // The film's vehicles (plugin/vehicles.h): the keeper makes and holds them; the editor shows how.
  bool CanVehicle() const override { return g_supported; }
  std::vector<VehicleKind> VehicleKinds() const override {
    std::vector<VehicleKind> kinds = vehicles::Kinds();
    for (VehicleKind& kind : kinds) kind.preview = VehiclePreviewOf(kind);
    return kinds;
  }
  ui::FilmVehicleNow FilmVehicle(int item) const override { return FilmVehicleOf(item); }
  void RemakeVehicle(int item) override { ++g_vehicle_takes[item]; }
  // The tracks the keeper moves the vehicles along, with the level's ground and the person's soldier
  // (g_drive_world): the editor draws what the game will do. Under g_mutex, as every call of the editor's.
  std::shared_ptr<const DriveTracks> DriveTracksNow(const Document& doc) const override {
    return g_drive_bakery.Get(doc, g_drive_world);
  }

  ui::AnimListing Animations(const std::string& filter, size_t most) const override {
    ui::AnimListing out;
    const anim_library::Status status = anim_library::Get();
    out.can_read = status.supported;
    out.reading = status.scanning;
    out.progress = status.progress;
    out.read = status.done;
    out.total = status.clips;
    out.generation = status.generation;
    // Asked only how things stand: with no filter every clip matches, so the count is the
    // library's own and its list need not be gone through.
    if (most == 0 && filter.empty()) {
      out.matching = status.clips;
      return out;
    }
    // The names are the library's copies, made for this answer: they are moved on, not copied.
    std::vector<anim_library::Clip> clips = anim_library::Find(filter, most, &out.matching);
    out.shown.reserve(clips.size());
    for (anim_library::Clip& clip : clips) {
      ui::AnimInfo info;
      info.id = clip.asset;
      info.name = std::move(clip.name);
      info.frames = clip.frames;
      info.fps = clip.fps;
      info.sixtieths = clip.sixtieths;
      info.loaded = clip.loaded;
      info.rig = clip.rig;
      info.dofs = clip.dofs;
      out.shown.push_back(std::move(info));
    }
    return out;
  }

  void ReadAnimations() override { anim_library::Scan(nullptr); }

  ActorRig RigOf(uint64_t id) const override { return stage::RigOf(static_cast<uintptr_t>(id)); }

  // Known once the stage and the clips are read: a path whose travel is not read yet is not kept as
  // one that goes nowhere (CueTravelOf keeps what it found).
  int ClipTravels(const std::string& path) const override {
    if (!g_supported || !stage::Get().ready || !anim_library::Get().done) return -1;
    // Read from the clip itself (kept by the stage once read): one not loaded, or whose motion
    // cannot be read, cannot be told.
    CueTravel travel;
    if (!stage::TravelOf(path, &travel, nullptr)) return -2;
    return Moves(travel) ? 1 : 0;
  }

  void StagePlayClip(uint64_t id, const std::string& path) override { PerformClipNow(static_cast<uintptr_t>(id), path); }

  ui::StageNow StageState() const override {
    ui::StageNow out;
    const stage::Status status = stage::Get();
    const stage::Outcome outcome = stage::LastOutcome();
    out.can = g_supported;
    out.scanning = status.scanning;
    out.ready = status.ready;
    out.busy = outcome.busy;
    out.serial = outcome.serial;
    out.failed = outcome.failed;
    out.note = outcome.note;
    return out;
  }

  std::vector<ui::StageCue> StageCues() const override {
    std::vector<ui::StageCue> out;
    for (const stage::Cue& cue : stage::Cues()) {
      ui::StageCue one;
      one.name = cue.name;
      one.seconds = cue.seconds;
      one.loops = cue.loops;
      out.push_back(std::move(one));
    }
    return out;
  }

  void StageRefresh() override {
    std::string error;
    stage::Refresh(&error);
  }

  void StageCue(uint64_t id, size_t cue) override { PerformNow(static_cast<uintptr_t>(id), cue); }
  void StageStop(uint64_t id) override {
    // A cue by hand that is stopped ends as one that is over: he goes back to his mark.
    if (const Item* item = ActorOf(static_cast<uintptr_t>(id))) EndHandCue(item->id);
    stage::StopLater(static_cast<uintptr_t>(id), "The actor");
  }
  // One a clip holds at the playhead's moment is not stopped by hand: the playhead moves him. One the
  // director poses through a cue by hand in a slow world is.
  bool Performing(uint64_t id) const override {
    const uintptr_t soldier = static_cast<uintptr_t>(id);
    if (const Item* item = ActorOf(soldier); item && g_hand_cues.count(item->id)) return true;
    return stage::Performing(soldier) && !stage::HeldByTheFilm(soldier);
  }

  bool StandsAt(int item, float out[3], float* heading) const override {
    const auto placed = g_placed.find(item);
    if (placed == g_placed.end()) return false;
    for (int i = 0; i < 3; ++i) out[i] = placed->second.at.position[i];
    if (heading) *heading = placed->second.at.heading;
    return true;
  }

  PlanSource CameraRigSource() const override { return RigSource(RigFill::Preview); }

  std::vector<ui::SoldierChoice> Castable() const override {
    std::vector<ui::SoldierChoice> out;
    if (!g_supported) return out;
    CheckLeases();
    const fly::State camera = fly::Get();
    for (const actors::Actor& soldier : actors::List()) {
      if (soldier.player) continue;
      ui::SoldierChoice choice;
      choice.id = soldier.entity;
      choice.name = SoldierName(soldier.number);
      if (camera.flying) {
        const float dx = soldier.position[0] - camera.position[0];
        const float dy = soldier.position[1] - camera.position[1];
        const float dz = soldier.position[2] - camera.position[2];
        choice.distance = std::sqrt(dx * dx + dy * dy + dz * dz);
      }
      if (const Item* item = ActorOf(soldier.entity)) choice.actor = item->id;
      out.push_back(std::move(choice));
    }
    std::stable_sort(out.begin(), out.end(), [](const ui::SoldierChoice& a, const ui::SoldierChoice& b) {
      return a.distance < b.distance;
    });
    return out;
  }

  void MarksChanged() override { KeepMarks(); }

  ui::StillNow StillState() const override {
    std::lock_guard<std::mutex> lock(g_still_mutex);
    ui::StillNow out = g_still;
    out.can = true;                  // any host that presents (the stand-in too)
    out.supersample = g_supported;   // drawing larger needs the game's settings
    return out;
  }

  void ExportStill(const std::string& path, const StillSettings& settings) override { StartStill(path, settings); }

  bool HasWindow() const override { return game_window::Found(); }
  // Requests only. The window belongs to the game's own thread, and the drawing call must
  // never wait on it; game_window's thread does the waiting.
  void Window(ui::WindowAct act) override {
    switch (act) {
      case ui::WindowAct::Grab:
        game_window::BeginDrag();
        return;
      case ui::WindowAct::Drag:
        game_window::Drag();
        return;
      case ui::WindowAct::Release:
        game_window::EndDrag();
        return;
      case ui::WindowAct::Minimise:
        game_window::Minimise();
        return;
      case ui::WindowAct::Close:
        game_window::Close();
        return;
      case ui::WindowAct::FullScreen:
        game_window::ToggleFullScreen();
        return;
    }
  }

  void ResizeWindow(int edges) override { game_window::BeginResize(edges); }

  ui::WindowNow WindowState() const override {
    const game_window::State s = game_window::Get();
    ui::WindowNow now;
    now.full_screen = s.full_screen;
    now.active = game_window::InFront();
    now.resizing = s.resizing;
    now.resize_width = s.resize_to.width;
    now.resize_height = s.resize_to.height;
    return now;
  }

  // The person's settings (plugin/keys.h): the keys of Settings > Keys and the editor's size.
  Settings GetSettings() const override { return keys::Get(); }
  uint64_t SettingsRevision() const override { return keys::Revision(); }
  bool SetSettings(const Settings& settings, std::string* error) override {
    mission_flow::SetWish(settings.hold_mission);
    return keys::Set(settings, error);
  }
  ui::MissionNow MissionState() const override {
    const mission_flow::State now = mission_flow::Get();
    return ui::MissionNow{now.supported, now.wish, now.held};
  }
  bool PressedChord(Chord* chord) override { return keys::PollCapture(chord); }

 private:
  mutable std::vector<ui::ActorInfo> listed_;
  mutable std::chrono::steady_clock::time_point listed_at_{};
  mutable bool listed_once_ = false;
  mutable size_t soldiers_ = 0;   // soldiers in the level, actors or not, as last listed
  mutable std::vector<ui::SoldierKind> kinds_;
  mutable std::chrono::steady_clock::time_point kinds_at_{};
  mutable bool kinds_once_ = false;
  mutable bool clearing_ = false;      // the stage was asked to take the level's soldiers away
  mutable uint64_t clear_asked_ = 0;   // stage::LastClear().serial when it was
};

GameHost g_host;

// The seconds owed to the film so far, and none owed from now on.
float TakeOwed() {
  std::lock_guard<std::mutex> owed(g_owed_mutex);
  const float seconds = g_owed;
  g_owed = 0;
  return seconds;
}

// The flight's step, a few hundred times a second. It never waits for g_mutex, which the
// editor's frame holds while it is drawn: a tick that finds the lock taken leaves its seconds to
// the next tick that gets it, so a playing film still comes as far as it would have. A tick
// that is left out has nothing to place: the film did not move on in it.
void Tick(float seconds) {
  // The booth's camera, or a video's: put there every step, whoever holds the film.
  {
    std::lock_guard<std::mutex> forced(g_forced_mutex);
    if (g_forced.on) fly::Place(g_forced.position, g_forced.angles, g_forced.fov);
  }
  const int64_t asked = overlay::Now();
  std::unique_lock<std::mutex> lock(g_mutex, std::try_to_lock);
  overlay::Took(overlay::Cost::TickWait, asked);
  if (!lock.owns_lock()) {
    log::Trace("skip dt=%.6f", seconds);
    overlay::TickSkipped();
    std::lock_guard<std::mutex> owed(g_owed_mutex);
    g_owed += seconds;
    return;
  }
  const float owed_seconds = TakeOwed();
  seconds += owed_seconds;
  if (!g_doc) return;
  // A video being written moves the film itself, frame by frame.
  if (g_exporting.load(std::memory_order_acquire)) return;
  // Keep workspace auto-loop range synced with settings whenever settings or document change
  // (without clobbering live ruler handle drags in the UI).
  {
    static uint64_t loop_settings_rev = ~uint64_t{0};
    static uint64_t loop_doc_serial = 0;
    const uint64_t rev = keys::Revision();
    const uint64_t ser = g_doc->serial();
    if (rev != loop_settings_rev || ser != loop_doc_serial) {
      loop_settings_rev = rev;
      loop_doc_serial = ser;
      const ExportSettings& vid = keys::Get().video;
      if (vid.range == ExportRange::Custom && vid.out > vid.in) {
        g_doc->SetLoopRange(vid.in, vid.out);
      } else {
        g_doc->ClearLoopRange();
      }
    }
  }
  // While the user is actively dragging the ruler over cached BC1 frames, pause redundant
  // mid-drag Frostbite seek churn (without touching SetTimelineFreeze). Once released, Tick syncs
  // the 3D scene cleanly once. Live playback ALWAYS runs in full real 3D at every speed.
  if (!g_doc->playing() && g_ram_preview_scrub_hold.load(std::memory_order_acquire)) return;
  // A held walk or a ground drive can stall at quarter speed, even while the film advances.
  const bool motion = g_supported && NeedsMotionClock(g_doc->shot().items, DriveTracksLocked().get());
  std::string error;
  const bool clearing = !g_taking && vehicles::ClearingEffects();
  const bool sought = std::fabs(g_doc->time() - g_travel_time) > 0.5;
  const bool rolling = g_doc->playing() && !g_taking;
  const bool pending = rolling && g_blast_resume.NeedsCheck(sought) && ExplosionPending(false);
  const bool reconstructing = g_blast_resume.Hold(rolling, sought, pending, SteadySeconds());
  const float seek_scale = (!g_doc->playing() || clearing || reconstructing) && !g_taking ? vehicles::SeekScale() : 0.0f;
  const float ramp = SampleSpeedRamp(g_doc->shot().speed_keys, g_doc->time());
  const float effective_speed = std::clamp(g_doc->speed() * ramp, kMinRampSpeed, kMaxRampSpeed);
  const float scale = seek_scale > 0 ? seek_scale : effective_speed;
  const auto& items = g_doc->shot().items;
  const bool effect_window = scale > 1 && rolling && !clearing && !reconstructing &&
      std::any_of(items.begin(), items.end(), [&](const Item& item) {
        return item.kind == ItemKind::Vehicle && !item.hidden && !item.kit.empty() &&
               ExplosionPlaybackWindow(LiveCues(item), g_doc->time(), g_doc->film().fps, scale);
      });
  if (!world_time::SetTimescale(scale, motion, &error, effect_window, (clearing && seek_scale > 0) || seek_scale > 4))
    log::Line("film: the world's speed: %s", error.c_str());
  if (sought) g_seek_settle.Start(SteadySeconds());
  const bool rebuilding = AwaitingRewind();
  g_wait_for_marks = sought || clearing || rebuilding || reconstructing || AwaitingActorMarks();
  if (g_doc->playing() && !g_wait_for_marks) g_doc->Advance(seconds * ramp);
  const auto begin_pose = log::Tracing() ? overlay::Now() : 0;
  log::Trace("tick f=%.4f present=%llu dt=%.6f owed=%.6f speed=%.3f playing=%d seek=%d clear=%d rewind=%d reconstruct=%d wait=%d scale=%.3f",
             g_doc->time(), overlay::PresentCount(), seconds, owed_seconds, effective_speed, rolling, sought, clearing,
             rebuilding, reconstructing, g_wait_for_marks, scale);
  FollowClips(g_doc->time(), g_wait_for_marks ? FilmPace::Standing : PaceNow());
  const auto clips = begin_pose ? overlay::Now() : 0;
  FollowMarks();
  const auto marks = begin_pose ? overlay::Now() : 0;
  Apply();
  FollowScene();
  FollowLookCurves(g_doc->time());
  FollowLights(g_doc->playhead(), g_doc->playing());
  const auto view = begin_pose ? overlay::Now() : 0;
  FollowVehicles();
  if (begin_pose) log::Trace("done f=%.4f setup=%lld clips=%lld marks=%lld view=%lld vehicles=%lld",
                             g_doc->time(), begin_pose - asked, clips - begin_pose, marks - clips, view - marks, overlay::Now() - view);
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

void LeaveForAMap() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_leaving_map = true;
}

void HoldNoFilms() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_no_films = true;
}

int FilmsMap() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_map == kMapNotTold ? -1 : g_map;
}

void Init(bool supported_build) {
  LoadPackedPortraits();
  LoadPackedVehiclePreviews();
  StartScrubEncoder();
  overlay::SetScrubCaptureCallback(&OnScrubFrameCaptured);
  std::lock_guard<std::mutex> lock(g_mutex);
  g_supported = supported_build;
  Ensure();
  fly::SetTick(&Tick);
}

void Shutdown() {
  fly::SetTick(nullptr);
  // The window's frame goes back and its thread stops, if the stop sequence has not done it
  // already: no thread of the plugin's may still run when it is unmapped. Not under the
  // lock: it waits on the game's window thread.
  game_window::Shutdown();
  anim_library::Shutdown();   // its thread too
  {
    // A still being taken waits at most 3 s for a frame.
    std::thread still;
    {
      std::lock_guard<std::mutex> lock(g_still_mutex);
      still = std::move(g_still_thread);
    }
    if (still.joinable()) still.join();
  }
  {
    // A video being written ends at its next frame; a portrait waits at most 3 s for one.
    g_video_cancel.store(true);
    std::thread video;
    {
      std::lock_guard<std::mutex> lock(g_video_mutex);
      video = std::move(g_video_thread);
    }
    if (video.joinable()) video.join();
    StopScrubEncoder();
    g_ram_preview.Clear();
    overlay::ClearRamPreviewFrame();
    std::thread portrait;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      portrait = std::move(g_portrait_thread);
    }
    if (portrait.joinable()) portrait.join();
    // The film being kept on disk: one small file.
    std::thread kept;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      kept = std::move(g_kept_thread);
    }
    if (kept.joinable()) kept.join();
  }
  RestoreLook();
  // The lights are the level's again before the film is written for the next plugin: one that opened
  // it while a light still stood as this film had it would take that for the level's own state, and
  // leave the light so when its film let go (2026-12-09).
  if (!lights::GiveBackAll(2500)) log::Line("lights: not every light was given back before the film was kept");
  // And the vehicles taken away: the next plugin makes its own from the film, and two keepers never
  // take turns with one spawner.
  if (!vehicles::GiveBackAll(6000)) log::Line("vehicles: not every vehicle was taken away before the film was kept");
  std::lock_guard<std::mutex> lock(g_mutex);
  CarryFilmOut();
  g_ui.reset();
}

void RestoreLook() {
  std::lock_guard<std::mutex> lock(g_mutex);
  // The vehicle worker outlives the fly tick. Retire its stopped preview
  // before giving the level back, even if the last frame held a blast.
  if (g_doc) vehicles::SetClock(g_doc->time(), 0.0);
  for (size_t i = 0; i < kFieldCount; ++i) RestoreField(i);
  g_clean_plate_pass = false;
  for (bool& held : g_look_curve_held) held = false;
  PutRenderScaleBackLocked();   // an export drawn larger ends drawn at the game's own size
  // The grain's colour goes with the grain: the game's own is grey.
  g_grain_saturation = 0;
  g_grain_hue = kGrainHueDefault;
  g_grain_lent = false;
  g_night = Night{};   // the sun and the exposure shift went back with the fields
  CalmSwitch(&g_calm, false);   // the level is the person's again: nobody is taken away while they play
  g_calm_waiting = false;
  CloseBoothLocked(false);  // the catalog's booth goes with the free camera
  LeaveScene();     // a recorded scene is shown in a flight only
  ShowEveryone();   // every soldier the plugin hid is drawn again, the person's own too
  LeaveClips();     // what the film's clips had the actors at ends
  DropHandCues();
  g_placed.clear();
  stage::KeepMarks({});   // and the actors are let go where they stand: the level is the person's again
  weapons::Keep({}, false);   // nothing more is handed to them
  lights::Keep({}, false);   // the lights go back to the level's state
}

void FlightStarted() {
  std::lock_guard<std::mutex> lock(g_mutex);
  const fly::State state = fly::Get();
  if (state.fov >= 1.0f) g_game_fov = state.fov;
  TakeOwed();     // seconds a tick left over from an earlier flight are not this one's
  Apply(false);   // the camera starts where it is, not where the film was left
  ApplyCast(actors::List());   // only the actors are drawn, unless the World page says otherwise
  HideInterfaceUnlessShown();
  KeepMarks();
  // The camera the game draws each frame with is heard of from here on (DrawnView).
  if (g_supported && !sl_tap::Get().on) {
    std::string error;
    if (!sl_tap::Start(&error)) log::Line("director: the camera each frame is drawn with is not heard of: %s", error.c_str());
  }
}

namespace {

std::atomic<bool> g_fault_next{false};   // `ui fault`: the next editor frame faults (loop test)
std::vector<ui::DirectorUi*> g_faulted;  // editors that faulted: never used nor taken apart again
std::string g_fault_notice;              // said by the editor made after one faulted

struct EditorFrameArgs {
  const ui::Fonts* fonts = nullptr;
  const FrameArgs* args = nullptr;
};

void EditorFrame(void* context);

// On its own, so the structured exception handling has no C++ objects to unwind around it.
// Under /EHsc a structured exception runs no destructor in the frames it leaves, so the lock
// is held by the caller, above the handler, and EditorFrame holds nothing that must be let go.
uint32_t RunGuarded(void (*body)(void*), void* context) {
  __try {
    body(context);
    return 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return GetExceptionCode();
  }
}

// Under g_mutex, after EditorFrame faulted.
void EditorFaulted(uint32_t fault) {
  g_in_frame = false;            // InFrame's destructor did not run
  g_faulted.push_back(g_ui.release());
  g_actions.clear();             // an action asked for by command may have been the cause
  g_fault_notice = "The editor ran into an error and was started again. The film is as it was.";
  log::Line("director: the editor faulted (0x%08X); a new one takes its place (%zu so far)", fault, g_faulted.size());
}

}  // namespace

void FaultNextFrame() { g_fault_next.store(true); }

uint32_t Frame(const ui::Fonts& fonts, const FrameArgs& args) {
  const int64_t started = overlay::Now();
  // The frame is drawn inside the game's present, on a thread of the game's: the ground can be
  // asked from here. A cast another thread waits for is made first, before the lock that thread
  // may hold is taken.
  const ground::GameThread game_thread;
  ground::Pump();
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  // The ground under the film's drives, while this is a thread of the game's (ReadDriveGround).
  ReadDriveGround();
  EditorFrameArgs pass;
  pass.fonts = &fonts;
  pass.args = &args;
  if (const uint32_t fault = RunGuarded(&EditorFrame, &pass)) {
    EditorFaulted(fault);
    return fault;
  }
  overlay::Took(overlay::Cost::Frame, started);
  return 0;
}

namespace {

// The editor's part of a frame, under g_mutex (Frame), through RunGuarded.
void EditorFrame(void* context) {
  const ui::Fonts& fonts = *static_cast<EditorFrameArgs*>(context)->fonts;
  const FrameArgs& args = *static_cast<EditorFrameArgs*>(context)->args;
  if (!g_ui) g_ui = std::make_unique<ui::DirectorUi>(g_doc.get(), &g_host);
  if (!g_fault_notice.empty()) {
    g_ui->Notify(g_fault_notice, 2);
    g_fault_notice.clear();
  }
  if (!g_kept_notice.empty()) {
    g_ui->Notify(g_kept_notice, 1);
    g_kept_notice.clear();
  }
  // The game's values are read once for the whole frame, and the editor is answered from them.
  const int64_t reading = overlay::Now();
  ReadGame();
  g_snap.drawn = args.drawn;
  overlay::Took(overlay::Cost::Reads, reading);
  const InFrame in_frame;
  g_ui->SetFonts(fonts);
  // Actions asked for by command run here, where the editor runs its own.
  for (const std::string& id : g_actions) g_ui->RunAction(id);
  g_actions.clear();
  ui::FrameInput input;
  input.width = args.width;
  input.height = args.height;
  input.scale = args.scale;
  input.dt = args.dt;
  input.picture = args.picture;
  input.retain_picture = args.retain_picture;
  input.steering = g_snap.flight.steering;
  // Only a stopped editor can show a cached exposure. A cinematic starting
  // over waits at its first key until the old ground fire has run out.
  input.clearing_effects = vehicles::ClearingEffects() || !g_rebuilding.empty();
  const bool paused_seek = (!g_doc->playing() || g_blast_resume.waiting) && !g_exporting.load();
  if (!paused_seek && !g_exporting.load()) {
    for (const auto& item : g_doc->shot().items) {
      if (item.hidden || item.kind != ItemKind::Vehicle || (item.cues.empty() && item.spin_out < 0) || item.kit.empty()) continue;
      // Use the existing sheet at full cadence only around ignition. A
      // neighbouring tile may show an intact vehicle in place of a burst.
      const int cue = FirstExplodeFrame(LiveCues(item));
      const int fps = g_doc->film().fps;
      if (cue >= 0 && g_doc->playhead() >= cue - fps / 2 && g_doc->playhead() <= cue + 2 * fps) {
        input.near_explosion = true;
        break;
      }
    }
  }
  // Server acknowledgement precedes the client picture by a few presents.
  static double effect_ready_at = 0, waiting_since = 0;
  static int waiting_frame = -1;
  const double now = SteadySeconds();
  if (!paused_seek) effect_ready_at = 0;
  else if (g_blast_resume.waiting || ExplosionPending(true)) effect_ready_at = now + 0.16;
  input.effects_pending = input.clearing_effects || (paused_seek && now < effect_ready_at);
  // Missing vehicles or a frozen level must never lock the editor picture.
  if (!input.effects_pending) waiting_since = 0;
  else if (waiting_since == 0 || waiting_frame != g_doc->playhead()) {
    waiting_since = now;
    waiting_frame = g_doc->playhead();
  }
  else if (now - waiting_since > 9.0) input.effects_pending = false;
  input.path_frames = args.path_frames;
  input.path_sheet = args.path_sheet;
  input.picture_aspect = args.picture_aspect;
  input.portraits = args.portraits;
  input.vehicle_previews = args.vehicle_previews;
  SyncRamPreviewFrameLocked(args.ram_preview, input.steering, &input.ram_preview);
  if (std::isfinite(args.picture_aspect) && args.picture_aspect > 0.1f) g_picture_aspect = args.picture_aspect;
  input.connected = true;
  input.link = g_snap.flight.flying ? "In the game: hold the right mouse button to fly" : "In the game";
  input.own_clock = !g_snap.flight.flying;   // while flying, the flight moves the film on
  // Minus or plus changed the flight's speed (plugin/fly.cpp): the editor says the new one.
  static uint32_t speed_keyed_seen = fly::SpeedKeyed();
  if (const uint32_t keyed = fly::SpeedKeyed(); keyed != speed_keyed_seen) {
    speed_keyed_seen = keyed;
    char said[64];
    std::snprintf(said, sizeof(said), "Fly speed %.1f m/s", fly::Speed());
    g_ui->NotifyOf("fly-speed", said);
  }
  if (g_fault_next.exchange(false)) {
    // `ui fault`: a fault in the middle of a window, with a colour and a font pushed, as a bug of
    // the editor's would leave it.
    ImGui::Begin("##fault-test");
    ImGui::PushStyleColor(ImGuiCol_Text, 0xFFFFFFFFu);
    ImGui::PushFont(ImGui::GetFont());
    volatile int* volatile nowhere = nullptr;
    *nowhere = 1;
  }
  g_ui->Frame(input);
  // Re-sync cached frame immediately after UI input so ruler drags upload and display the exact
  // new playhead frame on THIS very present (0-frame scrub latency).
  const bool cached_now = SyncRamPreviewFrameLocked(args.ram_preview, input.steering, nullptr);
  const bool scrub_hold = cached_now && g_ui->scrubbing();
  g_ram_preview_scrub_hold.store(scrub_hold, std::memory_order_release);
  // Schedule zero-stall passive GPU capture whenever a clean, settled live frame is shown in Camera view.
  if (args.scrub_capture) {
    *args.scrub_capture = ScrubCaptureRequest{};
    const Item* cam = CameraInUse();
    const int cam_id = cam ? cam->id : 0;
    const uint64_t serial = g_doc->serial();
    const uint64_t rev = CacheRevisionLocked();
    const int frame = g_doc->playhead();
    const int fps = std::max(1, g_doc->film().fps);
    const bool playing_now = g_doc->playing();
    const bool live_clean = CanUseScrubCacheLocked(input.steering) && cam_id > 0 && !cached_now &&
                            !g_ui->scrubbing() && !input.effects_pending && !input.clearing_effects &&
                            !AwaitingRewind() && (playing_now || !g_wait_for_marks) &&
                            !(args.retain_picture && *args.retain_picture) &&
                            args.picture != nullptr && args.width >= 64.0f && args.height >= 64.0f;
    const bool identity_changed =
        serial != g_capture_last_serial || rev != g_capture_last_rev || cam_id != g_capture_last_cam;
    if (playing_now) {
      const bool new_pass = !g_capture_was_playing || identity_changed || frame < g_capture_last_frame ||
                            std::fabs(g_doc->speed() - g_capture_pass_speed) > 0.001f;
      if (new_pass) {
        ++g_capture_pass_id;
        if (g_capture_pass_id == 0) g_capture_pass_id = 1;
        g_capture_pass_start_frame = frame;
        g_capture_pass_last_sent_frame = -1;
        g_capture_inflight = {};
        g_capture_pass_speed = g_doc->speed();
      }
      g_capture_was_playing = true;
    } else {
      g_capture_was_playing = false;
      g_capture_pass_start_frame = -1;
      g_capture_pass_last_sent_frame = -1;
    }

    if (!live_clean || identity_changed) {
      g_capture_stable_presents = 0;
    } else {
      const int delta = std::abs(frame - g_capture_last_frame);
      const int max_step = playing_now
                               ? std::max(3, static_cast<int>(std::ceil(static_cast<float>(fps) *
                                                                        std::max(0.1f, g_doc->speed()) * 0.25f)))
                               : 0;
      if (delta <= max_step) {
        if (g_capture_stable_presents < 100) ++g_capture_stable_presents;
      } else {
        g_capture_stable_presents = 0;
      }
    }
    g_capture_last_serial = serial;
    g_capture_last_rev = rev;
    g_capture_last_cam = cam_id;
    g_capture_last_frame = frame;

    const int need_presents = playing_now ? 2 : 4;
    const uint64_t pass_id = playing_now ? g_capture_pass_id : 0ull;
    const bool already_stored = playing_now ? g_ram_preview.HasFrameFromPass(frame, serial, rev, cam_id, pass_id)
                                            : g_ram_preview.HasFrame(frame, serial, rev, cam_id);
    if (live_clean && g_capture_stable_presents >= need_presents && !already_stored) {
      bool inflight = false;
      for (const RecentScrubCapture& rc : g_capture_inflight) {
        if (rc.serial == serial && rc.rev == rev && rc.cam_id == cam_id && rc.pass_id == pass_id &&
            rc.frame == frame) {
          inflight = true;
          break;
        }
      }
      uint32_t tw = 0, th = 0;
      if (!inflight &&
          ScrubTargetDimensions(static_cast<uint32_t>(args.width), static_cast<uint32_t>(args.height),
                                kDefaultRamPreviewHeight, &tw, &th)) {
        const int sweep_from =
            playing_now
                ? (g_capture_pass_last_sent_frame >= 0 && g_capture_pass_last_sent_frame < frame
                       ? g_capture_pass_last_sent_frame + 1
                       : (g_capture_pass_start_frame >= 0 && g_capture_pass_start_frame <= frame
                              ? g_capture_pass_start_frame
                              : frame))
                : -1;
        args.scrub_capture->want = true;
        args.scrub_capture->doc_serial = serial;
        args.scrub_capture->doc_revision = rev;
        args.scrub_capture->camera_id = cam_id;
        args.scrub_capture->frame = frame;
        args.scrub_capture->width = tw;
        args.scrub_capture->height = th;
        args.scrub_capture->pass_id = pass_id;
        args.scrub_capture->sweep_from = sweep_from;
        if (playing_now) g_capture_pass_last_sent_frame = frame;
        g_capture_inflight[g_capture_inflight_next % g_capture_inflight.size()] =
            RecentScrubCapture{serial, rev, cam_id, pass_id, frame};
        ++g_capture_inflight_next;
      }
    }
  }
  // The editor, and with it the top bar that stands in for the window's caption, is on the
  // screen: the window may go without its own frame now.
  game_window::Drawn();
  g_typing.store(g_ui->typing() || ImGui::GetIO().WantTextInput);
  const Rect& monitor = g_ui->monitor();
  g_monitor[0] = monitor.x;
  g_monitor[1] = monitor.y;
  g_monitor[2] = monitor.w;
  g_monitor[3] = monitor.h;
  if (!scrub_hold) {
    FollowTravel(args.dt);
    if (!g_doc->playing() || !g_hand_cues.empty()) FollowMarks();
    // Terrain casts are available on the editor thread only. Refresh the
    // sampled ground without advancing a mark or resending the previous pose.
    if (g_doc->playing()) {
      for (const auto& [id, placed] : g_placed) {
        const Item* actor = ActorItem(id);
        if (!actor || actor->walks.empty()) continue;
        float point[3] = {placed.at.position[0], placed.at.position[1], placed.at.position[2]};
        float height = 0;
        FloorAt(id, point, &height, true);
      }
    }
    Apply();
  }
}

}  // namespace

bool Typing() { return g_typing.load(); }

bool TakeFlyRequest() { return g_fly_request.exchange(false); }

bool TakeRecordRequest() { return g_record_request.exchange(false); }

void RecordingStarted() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_doc) g_doc->Stop();
  // The film's vehicles on a drive stand where the stopped film has them while the person plays: the
  // flight's ticks that anchor their clock stop with the flight.
  if (g_doc) vehicles::SetClock(g_doc->time(), 0.0);
  // Whose take it is, and where on the timeline it begins.
  const bool asked = g_take_asked != 0 && std::chrono::steady_clock::now() - g_take_asked_at < kTakeAskedFor;
  g_take_actor = asked && ActorItem(g_take_asked) ? g_take_asked : 0;
  g_take_asked = 0;
  g_take_frame = g_doc ? g_doc->playhead() : 0;
  g_taking = true;
  g_take_place = TakePlace{};
  LeaveScene();   // the person plays in the level as it is, not in a recording of it
  if (g_take_actor) log::Line("take: for actor %d, from frame %d", g_take_actor, g_take_frame);
  CloseBoothLocked(false);
  // In first person the person plays, and the level is theirs: everyone the plugin hid is drawn,
  // the person's own soldier too. The World page's switches keep their settings, and the next
  // flight hides again whom they say (FlightStarted). Not drawn (core/cast.h DrawnInTake): a
  // soldier the director made that no actor has, who is no part of the level nor of the film, and
  // an actor whose row hides him.
  CheckLeases();
  const std::vector<stage::Made> made = stage::MadeSoldiers();
  std::vector<uintptr_t> stay;
  for (const actors::Actor& soldier : actors::List()) {
    bool hidden = false;
    const Role role = RoleOf(soldier, &hidden);
    const bool spare = role == Role::Level && std::any_of(made.begin(), made.end(), [&](const stage::Made& one) {
                         return one.client_soldier == soldier.entity;
                       });
    if (DrawnInTake(role, hidden, spare)) continue;
    // Hidden by the plugin, so that he is drawn again when the plugin goes; one the game itself
    // keeps out of the picture is left to the game.
    if (soldier.visible) actors::SetVisible(soldier.entity, false);
    if (soldier.visible || soldier.hid) stay.push_back(soldier.entity);
  }
  actors::ShowAllBut(stay);
  KeepMarks();   // the actors stay where the film has them while the person plays among them
}

void RecordTakeFor(int item) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_take_asked = item;
  g_take_asked_at = std::chrono::steady_clock::now();
}

int TakeActor() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_taking ? g_take_actor : 0;
}

// The stage's moves wait for a brain's update (up to a tick): they are made outside the lock.
bool StepIntoTheActor(std::string* why) {
  int actor = 0;
  uintptr_t soldier = 0;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    actor = g_taking ? g_take_actor : 0;
    if (!actor) return true;
    CheckLeases();
    const auto lease = g_leases.find(actor);
    if (lease != g_leases.end()) soldier = lease->second.soldier;
  }
  if (!g_supported) {
    *why = "not the supported build";
    return false;
  }
  if (!soldier) {
    *why = "he has no soldier in the level";
    return false;
  }
  // Nothing moves unless the person's soldier can be moved too (he would wait where they stand, and
  // push them).
  if (!stage::CanMoveOwn(why)) return false;
  const uintptr_t mine = actors::Mine();
  StandIn in;
  float body[3] = {};
  float body_heading = 0;
  if (!mine || !actors::Place(mine, in.person_was, &in.person_heading)) {
    *why = "your soldier is not in the level";
    return false;
  }
  if (!actors::Place(soldier, body, &body_heading)) {
    *why = "his soldier could not be read";
    return false;
  }
  in.actor = actor;
  in.soldier = soldier;
  for (size_t i = 0; i < 3; ++i) in.body[i] = body[i];
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_stand_in = in;
    KeepMarks();
  }
  // He leaves first, so that the person's soldier does not land on him (soldiers push each other).
  actors::SetVisible(soldier, false);
  std::string error;
  const bool parked = stage::Mark(soldier, in.person_was, &error);
  const bool ok = parked && stage::MoveOwn(soldier, body, body_heading, &error);
  if (!ok) {
    std::string ignored;
    if (parked) stage::Mark(soldier, body, &ignored);   // straight back where he stood
    std::lock_guard<std::mutex> lock(g_mutex);
    g_stand_in = StandIn{};
    KeepMarks();   // and kept on his mark
    actors::SetVisible(soldier, true);
    *why = error;
    return false;
  }
  // The server has him there; the person's own soldier (what the take samples and the view follows)
  // follows a few ticks later. The take's timer starts once it is there (and its samples before that
  // are left out all the same, AddTake).
  const auto asked = std::chrono::steady_clock::now();
  float now[3] = {};
  float now_heading = 0;
  bool there = false;
  while (std::chrono::steady_clock::now() - asked < std::chrono::milliseconds(1500)) {
    if (actors::Place(mine, now, &now_heading)) {
      double apart = 0;
      for (int i = 0; i < 3; ++i) apart += (static_cast<double>(now[i]) - body[i]) * (static_cast<double>(now[i]) - body[i]);
      if (std::sqrt(apart) <= kArrivedWithin) {
        there = true;
        break;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  log::Line("take: the person stands in for actor %d at %.2f %.2f %.2f (heading %.1f deg; theirs %.1f deg, %s after %lld ms); "
            "he waits at %.2f %.2f %.2f",
            actor, body[0], body[1], body[2], body_heading / kRadians, now_heading / kRadians, there ? "there" : "NOT there",
            static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - asked).count()),
            in.person_was[0], in.person_was[1], in.person_was[2]);
  return true;
}

void StepOutOfTheActor() {
  StandIn in;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    in = g_stand_in;
  }
  if (!in.actor) return;
  // The person's soldier goes back first: he is still there, and is pushed aside on his way to his
  // mark next, where the take ended near enough for the person's soldier to have pushed him.
  std::string error;
  if (!stage::MoveOwn(in.soldier, in.person_was, in.person_heading, &error)) {
    log::Line("take: the person's soldier stays where the take ended: %s", error.c_str());
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  g_stand_in = StandIn{};
  KeepMarks();
  ApplyCast(actors::List());   // drawn again as the film has him
}

CastKept CastKeeping() {
  std::lock_guard<std::mutex> lock(g_mutex);
  CastKept out = g_keeper.told;
  out.asked = g_keeper.asked;
  out.item = g_keeper.asked ? g_keeper.asked_item : 0;
  return out;
}

void KeepCast(bool on) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_keeper.told.on = on;
  if (on) {   // said anew: what was asked too often may be asked again
    g_keeper.actors.clear();
    g_keeper.spawners.clear();
  }
}

namespace {
int AddActorTakeLocked(int item, int start, const std::vector<BodyKey>& keys, std::string* error);
}  // namespace

int AddTake(const std::vector<TakeSample>& samples, const std::vector<BodySample>& body, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  g_taking = false;
  // An actor's take: on his track from where the take began, the actor picked, the playhead there.
  if (const int actor = std::exchange(g_take_actor, 0); actor != 0) {
    // From his body: what came before is the person on the way there (core/walk_plan.h FromArrival).
    const std::vector<BodySample> taken = g_stand_in.actor == actor ? FromArrival(body, g_stand_in.body, kArrivedWithin) : body;
    if (AddActorTakeLocked(actor, g_take_frame, KeysOfBody(taken), error) < 0) return 0;
    // His track begins where the person arrived in his place: what was recorded before is the lead.
    g_take_place = TakePlace{actor, g_take_frame,
                             !taken.empty() && !body.empty() ? std::max(0.0, taken.front().seconds - body.front().seconds) : 0.0};
    g_doc->Select(actor);
    g_doc->SetPlayhead(g_take_frame);
    Apply();
    return actor;
  }
  Document& doc = *g_doc;
  const int fps = std::max(1, doc.film().fps);
  const std::vector<TakeKey> keys = KeysOfTake(samples, fps);
  if (keys.empty()) {
    *error = "the take has no views: the game showed none the recorder could read";
    return 0;
  }
  const double seconds = samples.size() > 1 ? samples.back().seconds - samples.front().seconds : 0;
  const int id = bf6d::AddTake(&doc, NextTakeName(doc.shot()), keys, seconds);
  g_take_place = TakePlace{id, keys.front().frame, 0.0};
  // The camera goes to the take's first frame, where the playhead is.
  Apply();
  return id;
}

void SceneTaken(double seconds) {
  std::lock_guard<std::mutex> lock(g_mutex);
  const TakePlace place = std::exchange(g_take_place, TakePlace{});
  LeaveScene();
  g_scene = FilmScene{};
  if (!g_doc || place.item == 0 || !(seconds > place.lead)) return;
  g_scene.span.item = place.item;
  g_scene.span.start = place.start;
  g_scene.span.fps = std::max(1, g_doc->film().fps);
  g_scene.span.lead = place.lead;
  g_scene.span.seconds = seconds;
  g_scene.serial = g_doc->serial();
  g_scene.generation = scene_take::Generation();
  log::Line("film: the scene was recorded with the take: %.1f s, frames %d to %.0f of item %d", seconds - place.lead,
            place.start, EndOf(g_scene.span), place.item);
  if (g_ui) g_ui->NotifyOf("scene-take", "The scene was recorded too: move the playhead through the take to see it again", 1);
}

SceneOnFilm Scene() {
  std::lock_guard<std::mutex> lock(g_mutex);
  SceneOnFilm out;
  out.item = g_scene.span.item;
  out.start = g_scene.span.start;
  out.end = EndOf(g_scene.span);
  out.seconds = g_scene.span.seconds;
  out.lead = g_scene.span.lead;
  out.on = g_scene.on;
  out.shown = g_scene.shown;
  out.at = g_scene.shown ? g_scene.at : 0;
  return out;
}

void ShowScene(bool on) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_scene.on = on;
  if (!on) LeaveScene();
}

void Monitor(float* x, float* y, float* w, float* h) {
  std::lock_guard<std::mutex> lock(g_mutex);
  *x = g_monitor[0];
  *y = g_monitor[1];
  *w = g_monitor[2];
  *h = g_monitor[3];
}

namespace {
constexpr std::pair<ui::DirectorUi::Page, const char*> kPages[] = {
    {ui::DirectorUi::Page::Camera, "camera"},
    {ui::DirectorUi::Page::Look, "look"},
    {ui::DirectorUi::Page::World, "world"},
    {ui::DirectorUi::Page::Actor, "actor"},
    {ui::DirectorUi::Page::Light, "light"},
    {ui::DirectorUi::Page::Vehicle, "vehicle"},
};
}  // namespace

// Only the page is set here: the editor reads it when it draws, under the same lock.
bool ShowPage(const std::string& name, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  for (const auto& page : kPages) {
    if (name != page.second) continue;
    if (!g_ui) {
      *error = "the editor has not been drawn yet";
      return false;
    }
    g_ui->ShowPage(page.first);
    return true;
  }
  *error = "no such page: camera, look, world, actor or light";
  return false;
}

std::string PageName() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_ui) return {};
  for (const auto& page : kPages) {
    if (g_ui->page() == page.first) return page.second;
  }
  return {};
}

bool RunAction(const std::string& id, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_ui) {
    *error = "the editor has not been drawn yet";
    return false;
  }
  if (!g_ui->HasAction(id)) {
    *error = "no such action: " + id;
    return false;
  }
  if (g_actions.size() >= 16) {
    *error = "the editor has not run the last actions yet";
    return false;
  }
  g_actions.push_back(id);
  return true;
}

bool BrowserOpen() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_ui && g_ui->browser_open();
}

std::vector<std::string> PopOuts() {
  std::lock_guard<std::mutex> lock(g_mutex);
  std::vector<std::string> out;
  if (!g_ui) return out;
  for (const Knob knob : g_ui->popouts()) out.push_back(knob == Knob::Count ? "animations" : KnobName(knob));
  // The export windows are not knobs' windows; named after their ids ("##export", "##still").
  if (g_ui->export_open()) out.push_back("export");
  if (g_ui->still_open()) out.push_back("still");
  if (g_ui->vehicle_picker_open()) out.push_back("vehicles");
  return out;
}

std::map<std::string, ui::DirectorUi::Spill> PopOutSpills() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_ui ? g_ui->popout_spills() : std::map<std::string, ui::DirectorUi::Spill>{};
}

ViewsUsed TakeViewsUsed() {
  ViewsUsed used;
  used.drawn = g_views_drawn.exchange(0);
  used.flight = g_views_flight.exchange(0);
  used.apart_m = g_views_apart_m.exchange(0);
  used.apart_deg = g_views_apart_deg.exchange(0);
  return used;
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
  const Item kept = *camera;   // as it is before the edits below
  Document& doc = *g_doc;
  // A playing film plays on. On the playhead; a key already there takes the new view.
  const int frame = doc.playhead();
  // A key past the end makes the film longer, in the same undo step as the key.
  constexpr char kGesture[] = "flight-key";
  if (frame >= doc.shot().length) doc.EditShot("Add key", kGesture)->length = frame + 1;
  if (!doc.playing()) doc.SetPlayhead(frame);
  // A camera with an actor marks the key with where he is then (core/camera_rig.h AnchoredView).
  doc.KeyCamera(id, AnchoredView(kept, view, frame, RigPlan(kept, RigFill::Preview)), kGesture);
  doc.EndGesture();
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

bool PlayCinematic(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (!g_doc->PlayCinematic()) {
    *error = "no camera has a path to play: place three keys or more";
    return false;
  }
  Apply();
  return true;
}

void Stop() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_doc) g_doc->Stop();
}

bool TogglePlay() {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  g_doc->TogglePlay();
  Apply();
  return g_doc->playing();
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
  state.paused = doc.paused();
  state.cinematic = doc.cinematic();
  state.speed = doc.speed();
  state.looking_through = doc.looking_through();
  for (const Item& item : doc.shot().items) state.cameras += item.kind == ItemKind::Camera ? 1 : 0;
  if (const Item* camera = CameraInUse()) {
    state.camera = camera->id;
    state.camera_name = camera->name;
    state.keys = camera->keys;
    for (const CameraView& view : camera->views) state.eases.push_back(view.ease);
  }
  return state;
}

bool SetSpeed(float speed, std::string* error) {
  if (!(speed > 0.0f) || speed > Document::kFastest) {
    *error = "the speed is a number above 0, 4 at most";
    return false;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  g_doc->SetSpeed(speed);
  return true;
}

void SetLookingThrough(bool on) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  g_doc->SetLookingThrough(on);
  Apply();
}

bool SetPlayhead(int frame, std::string* error, bool as_drag) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (as_drag) g_command_drag_until.store(SteadySeconds() + 0.3, std::memory_order_relaxed);
  if (frame < 0 || frame >= g_doc->shot().length) {
    *error = "the film is " + std::to_string(g_doc->shot().length) + " frames long";
    return false;
  }
  log::Trace("seek from=%.4f to=%d", g_doc->time(), frame);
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

bool EaseKey(int frame, KeyEase ease, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* camera = CameraInUse();
  if (!camera || !std::binary_search(camera->keys.begin(), camera->keys.end(), frame)) {
    *error = "no key of the camera at frame " + std::to_string(frame);
    return false;
  }
  g_doc->SetKeyEase(camera->id, {frame}, ease);   // false when it is eased that way already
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
  g_path = CameraPath();
  g_path_camera = 0;
  g_cue_wrecks.clear();
  g_rebuilding.clear();
  g_placed.clear();
  g_aimed_heading.clear();
  Apply(false);
}

std::string ResetStage() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    Ensure();
    g_doc->Stop();
    g_doc->SetTime(0);
    g_placed_time = -1;
    g_cue_wrecks.clear();
    g_rebuilding.clear();
    g_placed.clear();
    g_aimed_heading.clear();
    g_turn_backs.clear();
    DropHandCues();
  }
  // Wait cleanly outside g_mutex for wrecks to unspawn and explosion emitters to flush.
  vehicles::ResetStage(3000);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    stage::PutBackAll();
    Apply();
    FollowLookCurves(0.0);
    KeepMarks();
    FollowVehicles();
  }
  return vehicles::LevelBlasted()
             ? "Stage reset to frame 0 (vehicles & actors restored; reload checkpoint to restore blown-up level walls)."
             : "Stage reset cleanly to frame 0.";
}

bool SetRig(CameraRig rig, int subject, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* camera = CameraInUse();
  if (!camera) {
    *error = "the film has no camera";
    return false;
  }
  const int id = camera->id;
  const int who = subject != 0 ? subject : camera->subject;
  if (rig != CameraRig::Own && who == 0) {
    *error = "name the actor: film rig " + std::string(CameraRigName(rig)) + " <actor item>";
    return false;
  }
  if (who != 0) {
    const Item* actor = ActorItem(who);
    if (!actor) {
      *error = "no actor " + std::to_string(who) + " in this shot";
      return false;
    }
  }
  if (camera->rig == rig && camera->subject == who) return true;   // as asked already
  if (!SetCameraRig(g_doc.get(), id, rig, who, RigSource(RigFill::Preview))) {
    *error = "the camera could not be changed";
    return false;
  }
  Apply();
  return true;
}

bool Rig(double frame, bool video, RigState* out, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* camera = CameraInUse();
  if (!camera) {
    *error = "the film has no camera";
    return false;
  }
  RigState state;
  state.camera = camera->id;
  state.camera_name = camera->name;
  state.rig = camera->rig;
  state.subject = camera->subject;
  state.frame = frame >= 0 ? frame : g_doc->time();
  if (const Item* actor = ActorItem(camera->subject)) state.subject_name = actor->name;
  for (const CameraView& view : camera->views) state.anchored += view.anchored ? 1 : 0;
  const SubjectPlan plan = RigPlan(*camera, video ? RigFill::Video : RigFill::Preview);
  if (plan) {
    const SubjectAt at = plan(state.frame);
    state.known = at.known;
    state.planned = at.planned;
    state.at = at.place;
  }
  state.seen = CameraViewAt(*camera, state.frame, std::max(1, g_doc->film().fps), plan, &state.view);
  *out = state;
  return true;
}

int AddMarkedActor(const float position[3], float degrees, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(position[i])) {
      *error = "not a place";
      return 0;
    }
  }
  if (!std::isfinite(degrees)) {
    *error = "not a facing";
    return 0;
  }
  int actors = 0;
  for (const Item& item : g_doc->shot().items) actors += item.kind == ItemKind::Actor ? 1 : 0;
  constexpr char kGesture[] = "add-marked-actor";
  const int id = g_doc->AddItem(ItemKind::Actor, "Actor " + std::to_string(actors + 1), kGesture, false);
  Item* item = g_doc->EditItem(id, "Add actor", kGesture);
  if (!item) {
    g_doc->EndGesture();
    *error = "the actor could not be added";
    return 0;
  }
  for (int i = 0; i < 3; ++i) item->position[i] = position[i];
  item->marked = true;
  item->heading = degrees;
  item->faced = true;
  g_doc->EndGesture();
  return id;
}

std::vector<KnobState> Knobs() {
  std::lock_guard<std::mutex> lock(g_mutex);
  FindInstances();
  g_host.Actors();   // what WorldSoldiers is reached through
  std::vector<KnobState> out;
  for (int k = 0; k < static_cast<int>(Knob::Count); ++k) {
    const Knob knob = static_cast<Knob>(k);
    KnobState state;
    state.name = KnobName(knob);
    state.reached = g_host.Has(knob);
    if (state.reached) state.value = g_host.Get(knob);
    size_t i = 0;
    state.changed = FieldOf(knob, &i) && g_saved[i].held;
    if (knob == Knob::WorldSoldiers) state.changed = g_cast.level_hidden;
    if (knob == Knob::WorldOwnSoldier) state.changed = g_cast.own_hidden;
    // The grain's colour is changed while the grain has one, or a hue other than its first.
    if (knob == Knob::LookGrainSaturation) state.changed = state.reached && state.value > 0;
    if (knob == Knob::LookGrainHue) state.changed = state.reached && std::fabs(state.value - kGrainHueDefault) >= 0.5f;
    if (knob == Knob::WorldNight) state.changed = state.reached && state.value > 0.5f;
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
  g_host.Actors();
  if (!g_host.Has(knob)) {
    *error = name + " cannot be reached now";
    return false;
  }
  g_host.Set(knob, value);
  return true;
}

bool SetCalm(bool on, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_host.SetCalm(on, error);
}

CalmState CalmNow() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_host.Actors();   // the calm stage looks at the level's soldiers when they are read
  CalmState state;
  state.on = g_calm.on;
  state.known = g_calm.known;
  state.left = g_calm.left;
  state.waiting = g_calm_waiting;
  state.clears = g_calm_clears;
  return state;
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

std::vector<ui::ActorInfo> Actors() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_host.Actors();
}

bool FrameActor(uint64_t id, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_host.FrameActor(id)) {
    *error = fly::Get().flying ? "no such soldier in the level" : "not flying: there is no camera to move";
    return false;
  }
  return true;
}

bool ShowActor(int item, bool visible, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (!ActorItem(item)) {
    *error = "no actor " + std::to_string(item) + " in the film";
    return false;
  }
  g_doc->EditItem(item, visible ? "Show actor" : "Hide actor")->hidden = !visible;
  g_host.Recast();
  return true;
}

bool MarkActor(int item, const float* position, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (!ActorItem(item)) {
    *error = "no actor " + std::to_string(item) + " in the film";
    return false;
  }
  if (position) {
    for (int i = 0; i < 3; ++i) {
      if (!std::isfinite(position[i])) {
        *error = "not a place";
        return false;
      }
    }
  }
  Item* edited = g_doc->EditItem(item, position ? "Place actor" : "Let go of actor");
  if (position) {
    for (int i = 0; i < 3; ++i) edited->position[i] = position[i];
  }
  edited->marked = position != nullptr;
  KeepMarks();
  return true;
}

bool FaceActor(int item, float degrees, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (!ActorItem(item)) {
    *error = "no actor " + std::to_string(item) + " in the film";
    return false;
  }
  if (!std::isfinite(degrees)) {
    *error = "not a heading";
    return false;
  }
  degrees = std::fmod(degrees, 360.0f);
  if (degrees < 0) degrees += 360.0f;
  Item* edited = g_doc->EditItem(item, "Turn actor");
  edited->heading = degrees;
  edited->faced = true;
  edited->aim_target = 0;
  edited->aim_has_point = false;
  KeepMarks();
  return true;
}

bool AimActor(int item, int target_item, const float* point, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (!ActorItem(item)) {
    if (error) *error = "no actor " + std::to_string(item) + " in the film";
    return false;
  }
  if (target_item > 0) {
    if (target_item == item) {
      if (error) *error = "an actor cannot aim at himself";
      return false;
    }
    const bool exists = std::any_of(g_doc->shot().items.begin(), g_doc->shot().items.end(), [&](const Item& one) {
      return one.id == target_item &&
             (one.kind == ItemKind::Actor || one.kind == ItemKind::Vehicle || one.kind == ItemKind::Camera);
    });
    if (!exists) {
      if (error) *error = "no target item " + std::to_string(target_item) + " in the film";
      return false;
    }
  }
  Item* edited = g_doc->EditItem(item, (target_item > 0 || point) ? "Aim actor" : "Clear actor aim");
  edited->aim_target = std::max(0, target_item);
  edited->aim_has_point = point != nullptr;
  if (point) {
    for (int i = 0; i < 3; ++i) edited->aim_point[i] = point[i];
  }
  g_aimed_heading.erase(item);
  KeepMarks();
  return true;
}

bool ArmActor(int item, const std::string& path, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor) {
    if (error) *error = "no actor " + std::to_string(item) + " in the film";
    return false;
  }
  if (!IsWeaponChoice(path)) {
    if (error) *error = "not a weapon: " + path;
    return false;
  }
  if (SameWeapon(actor->weapon, path)) return true;
  Item* edited = g_doc->EditItem(item, path.empty() ? "Actor's own weapon" : path == kUnarmed ? "Disarm actor" : "Give actor a weapon");
  edited->weapon = path;
  KeepWeapons();
  return true;
}

bool ActorWeapon(int item, std::string* weapon, std::string* carried) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor) return false;
  if (carried) {
    const auto lease = g_leases.find(item);
    *carried = lease != g_leases.end() && lease->second.soldier ? weapons::FirstOf(lease->second.soldier) : std::string();
  }
  if (weapon) *weapon = actor->weapon;
  return true;
}

bool PerformActor(int item, size_t cue, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  CheckLeases();
  const auto lease = g_leases.find(item);
  if (!ActorItem(item) || lease == g_leases.end()) {
    *error = "no actor " + std::to_string(item) + " with a soldier in the film";
    return false;
  }
  if (cue >= stage::Cues().size()) {
    *error = "no such cue";
    return false;
  }
  if (stage::LastOutcome().busy) {
    *error = "the stage is busy";
    return false;
  }
  PerformNow(lease->second.soldier, cue);
  return true;
}

bool PerformActorClip(int item, const std::string& path, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  CheckLeases();
  const auto lease = g_leases.find(item);
  if (!ActorItem(item) || lease == g_leases.end()) {
    *error = "no actor " + std::to_string(item) + " with a soldier in the film";
    return false;
  }
  anim_library::Clip clip;
  if (!anim_library::Lookup(path, &clip) || clip.sixtieths <= 0) {
    *error = "no clip of that path is loaded with a length (anim scan, then anim list)";
    return false;
  }
  PerformClipNow(lease->second.soldier, path);
  return true;
}

bool ActorWhereabouts(int item, Whereabouts* out) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  CheckLeases();
  const auto lease = g_leases.find(item);
  const Item* actor = ActorItem(item);
  if (!actor || lease == g_leases.end()) return false;
  Placement at;
  if (!PlacementOf(*actor, lease->second.soldier, &at)) return false;
  for (int i = 0; i < 3; ++i) out->position[i] = at.position[i];
  out->heading = at.heading;
  const auto placed = g_placed.find(item);
  out->travels = placed != g_placed.end() && std::chrono::steady_clock::now() - placed->second.changed < kStillTravelling;
  return true;
}

int AddClip(int item, const std::string& cue, int start, int length, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor) {
    *error = "no actor " + std::to_string(item) + " in the film";
    return -1;
  }
  const int fps = std::max(1, g_doc->film().fps);
  Clip clip;
  clip.start = start;
  clip.label = cue;
  clip.length = length;
  if (length <= 0) {
    float seconds = 2.0f;
    for (const stage::Cue& one : stage::Cues()) {
      if (one.name == cue && one.seconds > 0) seconds = one.seconds;
    }
    // A clip of the animation browser, by its path: its own length.
    anim_library::Clip found;
    if (IsClipPath(cue) && anim_library::Lookup(cue, &found) && found.sixtieths > 0) seconds = found.sixtieths / 60.0f;
    clip.length = std::max(1, static_cast<int>(std::lround(seconds * static_cast<float>(fps))));
  }
  std::vector<Clip> clips = actor->clips;
  const int index = PlaceClip(&clips, clip, g_doc->shot().length);
  if (index < 0) {
    *error = "no room for it on the actor's track there";
    return -1;
  }
  g_doc->EditItem(item, "Add performance")->clips = std::move(clips);
  return index;
}

bool RemoveClip(int item, int index, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor || index < 0 || index >= static_cast<int>(actor->clips.size())) {
    *error = "no such performance";
    return false;
  }
  Item* edit = g_doc->EditItem(item, "Remove performance");
  edit->clips.erase(edit->clips.begin() + index);
  return true;
}

bool EditClip(int item, int index, const std::function<bool(Clip*, std::string*)>& change, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor || index < 0 || index >= static_cast<int>(actor->clips.size())) {
    *error = "no such performance";
    return false;
  }
  Clip clip = actor->clips[static_cast<size_t>(index)];
  if (!change(&clip, error)) return false;
  g_doc->EditItem(item, "Change performance's timing")->clips[static_cast<size_t>(index)] = std::move(clip);
  return true;
}

std::vector<ClipState> Clips() {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  std::vector<ClipState> out;
  for (const Item& item : g_doc->shot().items) {
    if (item.kind != ItemKind::Actor) continue;
    for (size_t i = 0; i < item.clips.size(); ++i) {
      ClipState clip;
      clip.item = item.id;
      clip.index = static_cast<int>(i);
      clip.start = item.clips[i].start;
      clip.length = item.clips[i].length;
      clip.cue = item.clips[i].label;
      clip.speed = ClipSpeed(item.clips[i].speed);
      clip.reverse = item.clips[i].reverse;
      clip.in = item.clips[i].in;
      clip.hold = item.clips[i].hold;
      out.push_back(std::move(clip));
    }
  }
  return out;
}

namespace {

std::vector<Clip> g_copied_clips;   // film clip copy's run, for film clip paste

}  // namespace

int DuplicateActor(int item, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor) {
    *error = "no actor " + std::to_string(item) + " in the film";
    return 0;
  }
  if (actor->kit.empty()) {
    *error = actor->name + " is one of the level's own soldiers: a copy needs a kind (actor recast first)";
    return 0;
  }
  if (!actor->marked) {
    *error = actor->name + " has no mark: a copy is set down beside his mark (actor mark first)";
    return 0;
  }
  Item copy = CopyOfActor(*actor, BesideOffset(*actor));
  // On the floor there, as the editor sets it down.
  const float from[3] = {copy.position[0], copy.position[1] + 1.0f, copy.position[2]};
  const float to[3] = {copy.position[0], copy.position[1] - 2.0f, copy.position[2]};
  float hit[3];
  if (g_host.Ground(from, to, hit)) copy.position[1] = hit[1];
  copy.name = FreeActorName(g_doc->shot());
  const int made = g_doc->AddCopy(copy, "Duplicate actor", "duplicate-actors");
  g_doc->EndGesture();
  KeepMarks();
  g_host.Recast();
  return made;
}

bool ShiftActor(int item, int frames, int* moved, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor) {
    *error = "no actor " + std::to_string(item) + " in the film";
    return false;
  }
  Item shifted = *actor;
  *moved = ShiftPerformances(&shifted, frames);
  if (*moved == 0) return true;   // nothing to move, or at the film's start already
  const int fps = std::max(1, g_doc->film().fps);
  const int end = std::max(ClipsEnd(shifted.clips), WalksEnd(WalkBlocksOf(shifted, fps, MeasuredGaits())));
  const char* label = "Move performances in time";
  Item* edit = g_doc->EditItem(item, label, "shift-actor");
  edit->clips = std::move(shifted.clips);
  edit->walks = std::move(shifted.walks);
  if (end > g_doc->shot().length) g_doc->EditShot(label, "shift-actor")->length = end;
  g_doc->EndGesture();
  KeepMarks();
  return true;
}

bool RecastActor(int item, size_t kind, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor) {
    *error = "no actor " + std::to_string(item) + " in the film";
    return false;
  }
  const std::vector<stage::Kind> kinds = stage::Kinds();
  if (kind >= kinds.size() || kinds[kind].kit.empty()) {
    *error = "no such kind (stage kinds)";
    return false;
  }
  if (actor->kit == kinds[kind].kit) {
    *error = actor->name + " is of that kind already";
    return false;
  }
  if (!actor->marked) {
    *error = actor->name + " has no mark: his new soldier is made on it (actor mark first)";
    return false;
  }
  g_doc->EditItem(item, "Recast actor")->kit = kinds[kind].kit;
  g_host.LetGoOfSoldier(item);
  KeepMarks();
  return true;
}

int CopyActorClips(int item, int first, int last, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor) {
    *error = "no actor " + std::to_string(item) + " in the film";
    return -1;
  }
  std::vector<Clip> copied = CopyClips(actor->clips, first, last);
  if (copied.empty()) {
    *error = "no such performances (film clip list)";
    return -1;
  }
  g_copied_clips = std::move(copied);
  return static_cast<int>(g_copied_clips.size());
}

int PasteActorClips(int item, int at, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor) {
    *error = "no actor " + std::to_string(item) + " in the film";
    return -1;
  }
  if (g_copied_clips.empty()) {
    *error = "nothing copied (film clip copy first)";
    return -1;
  }
  const int from = at >= 0 ? at : g_doc->playhead();
  const int length = std::max(g_doc->shot().length, from + CopiedSpan(g_copied_clips));
  std::vector<Clip> clips = actor->clips;
  const int count = PasteClips(&clips, g_copied_clips, from, length);
  if (count == 0) {
    *error = "no room on his track there";
    return -1;
  }
  const bool grows = length > g_doc->shot().length;
  g_doc->EditItem(item, "Paste performances", "paste-performances")->clips = std::move(clips);
  if (grows) g_doc->EditShot("Paste performances", "paste-performances")->length = length;
  g_doc->EndGesture();
  return count;
}

bool KeepActorPose(int item, int index, const std::string& name, std::string* kept, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor || index < 0 || index >= static_cast<int>(actor->clips.size())) {
    *error = "no such performance (film clip list)";
    return false;
  }
  const Clip& clip = actor->clips[static_cast<size_t>(index)];
  Pose pose;
  pose.name = name;
  pose.clip = clip.label;
  // The moment of it the playhead shows, as Keep a pose takes it (actor_menu.cpp PoseAtPlayhead).
  pose.moment = clip.hold ? clip.in : SixtiethsInto(clip, static_cast<double>(g_doc->playhead()), std::max(1, g_doc->film().fps));
  Settings settings = keys::Get();
  int at = -1;
  if (!KeepPose(&settings.shelf, pose, &at)) {
    *error = "the shelf is full: take a pose off it first (shelf remove)";
    return false;
  }
  *kept = settings.shelf.poses[static_cast<size_t>(at)].name;
  return keys::Set(settings, error);
}

bool PutActorPose(int item, const std::string& name, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor) {
    *error = "no actor " + std::to_string(item) + " in the film";
    return false;
  }
  const Settings settings = keys::Get();
  const Pose* pose = FindPose(settings.shelf, name);
  if (!pose) {
    *error = "no pose " + name + " on the shelf (shelf list)";
    return false;
  }
  // Only a clip the level has in its memory can be posed (the browser greys the others).
  if (IsClipPath(pose->clip)) {
    anim_library::Clip found;
    if (!anim_library::Lookup(pose->clip, &found) || found.sixtieths <= 0) {
      *error = "its clip is not in the level's memory now (anim list)";
      return false;
    }
  }
  const int fps = std::max(1, g_doc->film().fps);
  std::vector<Clip> clips = actor->clips;
  const Clip held = HeldClip(*pose, g_doc->playhead(), static_cast<int>(std::lround(kPoseSeconds * static_cast<float>(fps))));
  if (PlaceClip(&clips, held, g_doc->shot().length) < 0) {
    *error = "no room on his track at the playhead";
    return false;
  }
  g_doc->EditItem(item, "Put pose")->clips = std::move(clips);
  return true;
}

namespace {

// An actor's walks put in order and apart (core/walk_plan.h SettleWalks), and the shot made long
// enough for the last, in the edit `label`. False when there is no such actor or he has no mark.
bool StoreWalks(int item, std::vector<Walk> walks, const char* label, std::string* error) {
  const Item* actor = ActorItem(item);
  if (!actor) {
    *error = "no actor " + std::to_string(item) + " in the film";
    return false;
  }
  if (!actor->marked) {
    *error = "place him first: a walk sets off from his mark";
    return false;
  }
  const int fps = std::max(1, g_doc->film().fps);
  SettleWalks(&walks, MarkOf(*actor), MarkHeading(*actor), fps, MeasuredGaits());
  Item copy = *actor;
  copy.walks = walks;
  const int end = WalksEnd(WalkBlocksOf(copy, fps, MeasuredGaits()));
  // One undo step for both.
  g_doc->EditItem(item, label, "director-walk")->walks = std::move(walks);
  if (end > g_doc->shot().length) g_doc->EditShot(label, "director-walk")->length = end;
  g_doc->EndGesture();
  KeepMarks();
  return true;
}

int AddActorTakeLocked(int item, int start, const std::vector<BodyKey>& keys, std::string* error) {
  const Item* actor = ActorItem(item);
  if (!actor) {
    *error = "no actor " + std::to_string(item) + " in the film";
    return -1;
  }
  if (keys.size() < 2) {
    *error = "the take has nothing of the person's soldier: the game showed none the recorder could read";
    return -1;
  }
  Walk take;
  take.start = std::max(0, start);
  take.name = NextTakeName(g_doc->shot());
  take.take = keys;
  // He plays it from where he stands when it begins, turned as he faces then (PathOfWalk), as the
  // person did it from his body (StepIntoTheActor): his mark stays. Only an actor with no mark gets
  // the take's first place as his, in the same undo step.
  if (!actor->marked) {
    Item* marked = g_doc->EditItem(item, "Record a take", "director-walk");
    for (int i = 0; i < 3; ++i) marked->position[i] = keys.front().place[static_cast<size_t>(i)];
    marked->marked = true;
    marked->faced = true;
    marked->heading = keys.front().heading / kRadians;
    actor = ActorItem(item);
  }
  std::vector<Walk> walks = actor->walks;
  const int fps = std::max(1, g_doc->film().fps);
  const int index = PlaceWalk(&walks, std::move(take), MarkOf(*actor), MarkHeading(*actor), fps, MeasuredGaits());
  if (!StoreWalks(item, std::move(walks), "Record a take", error)) return -1;
  log::Line("take: actor %d has it from frame %d, %zu keys, %.1f s", item, std::max(0, start), keys.size(),
            static_cast<double>(keys.back().seconds));
  return index;
}

}  // namespace

int AddActorTake(int item, int start, const std::vector<BodyKey>& keys, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  return AddActorTakeLocked(item, start, keys, error);
}

int AddWalk(int item, int start, Gait gait, const std::vector<WalkPoint>& points, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor) {
    *error = "no actor " + std::to_string(item) + " in the film";
    return -1;
  }
  if (points.empty() || points.size() > kMostMovePoints) {
    *error = "a walk has 1 to " + std::to_string(kMostMovePoints) + " points";
    return -1;
  }
  std::vector<Walk> walks = actor->walks;
  Walk walk;
  walk.start = std::max(0, start);
  walk.gait = gait;
  walk.points = points;
  const int fps = std::max(1, g_doc->film().fps);
  const int index = PlaceWalk(&walks, walk, MarkOf(*actor), MarkHeading(*actor), fps, MeasuredGaits());
  if (!StoreWalks(item, std::move(walks), "Add walk", error)) return -1;
  return index;
}

bool EditWalk(int item, int index, const Walk& walk, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor || index < 0 || index >= static_cast<int>(actor->walks.size())) {
    *error = "no such walk";
    return false;
  }
  if (!IsTake(walk) && (walk.points.empty() || walk.points.size() > kMostMovePoints)) {
    *error = "a walk has 1 to " + std::to_string(kMostMovePoints) + " points";
    return false;
  }
  std::vector<Walk> walks = actor->walks;
  walks[static_cast<size_t>(index)] = walk;
  walks[static_cast<size_t>(index)].start = std::max(0, walk.start);
  return StoreWalks(item, std::move(walks), "Edit walk", error);
}

bool RemoveWalk(int item, int index, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor || index < 0 || index >= static_cast<int>(actor->walks.size())) {
    *error = "no such walk";
    return false;
  }
  Item* edit = g_doc->EditItem(item, "Remove walk");
  edit->walks.erase(edit->walks.begin() + index);
  KeepMarks();
  return true;
}

std::vector<WalkState> Walks() {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const int fps = std::max(1, g_doc->film().fps);
  std::vector<WalkState> out;
  for (const Item& item : g_doc->shot().items) {
    if (item.kind != ItemKind::Actor || item.walks.empty()) continue;
    const std::vector<WalkBlock> blocks = WalkBlocksOf(item, fps, MeasuredGaits());
    const int walking = g_walk_follower.Walking(item.id) ? WalkAt(blocks, g_travel_time) : -1;
    for (size_t i = 0; i < item.walks.size(); ++i) {
      WalkState state;
      state.item = item.id;
      state.index = static_cast<int>(i);
      state.walk = item.walks[i];
      state.frames = blocks[i].frames;
      state.metres = blocks[i].metres;
      state.seconds = blocks[i].seconds;
      state.walking = walking == static_cast<int>(i);
      out.push_back(std::move(state));
    }
  }
  return out;
}

bool WalkStand(int item, double frame, Stand* out) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* actor = ActorItem(item);
  if (!actor) return false;
  *out = StandOf(*actor, frame, std::max(1, g_doc->film().fps), MeasuredGaits());
  return true;
}

namespace {

const Item* LightItem(int item) {
  for (const Item& one : g_doc->shot().items) {
    if (one.id == item && one.kind == ItemKind::Light) return &one;
  }
  return nullptr;
}

}  // namespace

int AddLight(uintptr_t entity, std::string* error) {
  lights::Light light;
  if (!lights::Read(entity, &light)) {
    *error = "that is no light of the level (light list shows them)";
    return 0;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (const int already = FilmLightItemAt(light.kind, light.position)) {
    *error = "that light is the film's light " + std::to_string(already) + " already";
    return 0;
  }
  int number = 1;
  const auto used = [](const std::string& name) {
    for (const Item& item : g_doc->shot().items) {
      if (item.kind == ItemKind::Light && item.name == name) return true;
    }
    return false;
  };
  while (used("Light " + std::to_string(number))) ++number;
  // As the editor's + does: one undo step, the selection left on its camera.
  const int id = g_doc->AddItem(ItemKind::Light, "Light " + std::to_string(number), "add-light", false);
  if (Item* item = g_doc->EditItem(id, "Add light", "add-light")) {
    item->light = light.kind;
    for (int i = 0; i < 3; ++i) item->position[i] = light.position[i];
    item->detail = LightKindTitle(light.kind);
  }
  g_doc->EndGesture();
  return id;
}

bool KeyLight(int item, int frame, bool on, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (!LightItem(item)) {
    *error = "no light " + std::to_string(item) + " in the film";
    return false;
  }
  // A key at another frame is put there as the editor puts it at the playhead, and the playhead (with
  // a playing film's part of a frame) goes back where it was under the same lock.
  const double time = g_doc->time();
  if (frame >= 0) {
    if (frame >= g_doc->shot().length) {
      *error = "the film is " + std::to_string(g_doc->shot().length) + " frames long";
      return false;
    }
    g_doc->SetPlayhead(frame);
  }
  const bool keyed = g_doc->KeyLight(item, on);
  if (frame >= 0) g_doc->SetTime(time);
  if (!keyed) {
    *error = std::string("it is keyed ") + (on ? "on" : "off") + " there already";
    return false;
  }
  return true;
}

bool RemoveLight(int item, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (!LightItem(item)) {
    *error = "no light " + std::to_string(item) + " in the film";
    return false;
  }
  Shot* shot = g_doc->EditShot("Remove light");
  shot->items.erase(std::remove_if(shot->items.begin(), shot->items.end(), [&](const Item& one) { return one.id == item; }),
                    shot->items.end());
  return true;
}

bool UseLight(int item, bool used, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (!LightItem(item)) {
    *error = "no light " + std::to_string(item) + " in the film";
    return false;
  }
  g_doc->EditItem(item, used ? "Switch light by the film" : "Leave light to the level")->hidden = !used;
  return true;
}

std::vector<LightState> FilmLights() {
  std::vector<LightState> out;
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  for (const Item& item : g_doc->shot().items) {
    if (item.kind != ItemKind::Light) continue;
    LightState state;
    state.item = item.id;
    state.name = item.name;
    state.kind = item.light;
    for (int i = 0; i < 3; ++i) state.position[i] = item.position[i];
    state.used = !item.hidden;
    state.keys = item.keys;
    state.switches = item.switches;
    state.switches.resize(item.keys.size(), 1);
    state.here = LightAt(item, g_doc->playhead());
    state.now = FilmLightOf(item.id);
    out.push_back(std::move(state));
  }
  return out;
}

namespace {

const Item* VehicleItem(int item) {
  for (const Item& one : g_doc->shot().items) {
    if (one.id == item && one.kind == ItemKind::Vehicle) return &one;
  }
  return nullptr;
}

// The kind `words` names, from what the game has; false with the reason.
bool VehicleKindNamed(const std::string& words, VehicleKind* out, std::string* error) {
  const std::vector<VehicleKind> kinds = vehicles::Kinds();
  if (kinds.empty()) {
    *error = "the game's vehicle catalog cannot be read here";
    return false;
  }
  const int found = FindVehicleKind(kinds, words);
  if (found < 0) {
    *error = "no vehicle of the game's is '" + words + "' (vehicle kinds lists them)";
    return false;
  }
  *out = kinds[static_cast<size_t>(found)];
  return true;
}

bool FinitePlace(const float ground[3]) {
  return std::isfinite(ground[0]) && std::isfinite(ground[1]) && std::isfinite(ground[2]);
}

float WrappedDegrees(float degrees) {
  degrees = std::fmod(degrees, 360.0f);
  return degrees < 0 ? degrees + 360.0f : degrees;
}

// The film's shown vehicle, other than `except`, whose ground a vehicle of `path` at `ground` turned
// `degrees` would meet; 0 for none. Under g_mutex.
int VehicleInTheWay(int except, const std::string& path, const float ground[3], float degrees, std::string* error) {
  const float heading = degrees * 3.14159265f / 180.0f;
  for (const Item& other : g_doc->shot().items) {
    if (other.kind != ItemKind::Vehicle || other.hidden || other.id == except) continue;
    if (VehiclesOverlap(ground, heading, VehicleSizeOf(path), other.position, other.heading * 3.14159265f / 180.0f,
                        VehicleSizeOf(other.kit))) {
      *error = "it would stand inside " + other.name + " (item " + std::to_string(other.id) +
               "): the game wrecks vehicles made inside each other";
      return other.id;
    }
  }
  return 0;
}

}  // namespace

int AddVehicle(const std::string& kind_words, const float ground[3], float degrees, std::string* error) {
  if (!g_supported) {
    *error = "vehicles cannot be made on this build";
    return 0;
  }
  if (!FinitePlace(ground) || !std::isfinite(degrees)) {
    *error = "the place is no number";
    return 0;
  }
  VehicleKind kind;
  if (!VehicleKindNamed(kind_words, &kind, error)) return 0;
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (VehicleInTheWay(0, kind.path, ground, degrees, error)) return 0;
  std::vector<std::string> taken;
  for (const Item& item : g_doc->shot().items) {
    if (item.kind == ItemKind::Vehicle) taken.push_back(item.name);
  }
  // As the editor's Place does: one undo step, the selection left on its camera.
  const int id = g_doc->AddItem(ItemKind::Vehicle, NewVehicleName(taken, kind.title), "add-vehicle", false);
  if (Item* item = g_doc->EditItem(id, "Add vehicle", "add-vehicle")) {
    item->kit = kind.path;
    item->detail = kind.version;
    for (int i = 0; i < 3; ++i) item->position[i] = ground[i];
    item->heading = WrappedDegrees(degrees);
  }
  g_doc->EndGesture();
  return id;
}

bool MoveVehicle(int item, const float ground[3], float degrees, std::string* error) {
  if (!FinitePlace(ground) || !std::isfinite(degrees)) {
    *error = "the place is no number";
    return false;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* old = VehicleItem(item);
  if (!old) {
    *error = "no vehicle " + std::to_string(item) + " in the film";
    return false;
  }
  if (VehicleInTheWay(item, old->kit, ground, degrees > -1000.0f ? degrees : old->heading, error)) return false;
  Item* edit = g_doc->EditItem(item, "Move vehicle");
  for (int i = 0; i < 3; ++i) edit->position[i] = ground[i];
  if (degrees > -1000.0f) edit->heading = WrappedDegrees(degrees);
  return true;
}

bool RemakeVehicle(int item, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (!VehicleItem(item)) {
    *error = "no vehicle " + std::to_string(item) + " in the film";
    return false;
  }
  ++g_vehicle_takes[item];
  return true;
}

// A vehicle's Explode cues, for commands; the editor edits them in the film itself. Each is one undo step.
bool AddVehicleCue(int item, int frame, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (!VehicleItem(item)) {
    *error = "no vehicle " + std::to_string(item) + " in the film";
    return false;
  }
  if (frame < 0) {
    *error = "a frame is 0 or more";
    return false;
  }
  Item* edit = g_doc->EditItem(item, "Add an explosion");
  edit->cues.push_back(VehicleCue{frame, VehicleCueKind::Explode});
  SettleVehicleCues(&edit->cues);
  g_doc->EndGesture();
  return true;
}

bool RemoveVehicleCue(int item, int frame, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* found = VehicleItem(item);
  if (!found) {
    *error = "no vehicle " + std::to_string(item) + " in the film";
    return false;
  }
  const bool has = std::any_of(found->cues.begin(), found->cues.end(), [&](const VehicleCue& cue) { return cue.frame == frame; });
  if (!has) {
    *error = "that vehicle has no cue at frame " + std::to_string(frame);
    return false;
  }
  Item* edit = g_doc->EditItem(item, "Remove an explosion");
  edit->cues.erase(std::remove_if(edit->cues.begin(), edit->cues.end(), [&](const VehicleCue& cue) { return cue.frame == frame; }),
                   edit->cues.end());
  g_doc->EndGesture();
  return true;
}

std::vector<VehicleCue> VehicleCuesOf(int item) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* found = VehicleItem(item);
  return found ? found->cues : std::vector<VehicleCue>{};
}

bool RemoveVehicle(int item, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (!VehicleItem(item)) {
    *error = "no vehicle " + std::to_string(item) + " in the film";
    return false;
  }
  Shot* shot = g_doc->EditShot("Remove vehicle");
  shot->items.erase(std::remove_if(shot->items.begin(), shot->items.end(), [&](const Item& one) { return one.id == item; }),
                    shot->items.end());
  return true;
}

bool ShowVehicle(int item, bool shown, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (!VehicleItem(item)) {
    *error = "no vehicle " + std::to_string(item) + " in the film";
    return false;
  }
  g_doc->EditItem(item, shown ? "Show vehicle" : "Hide vehicle")->hidden = !shown;
  return true;
}

bool SetVehicleEngine(int item, bool on, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (!VehicleItem(item)) {
    *error = "no vehicle " + std::to_string(item) + " in the film";
    return false;
  }
  g_doc->EditItem(item, on ? "Start engine" : "Stop engine")->engine = on;
  return true;
}

bool RecastVehicle(int item, const std::string& kind_words, std::string* error) {
  VehicleKind kind;
  if (!VehicleKindNamed(kind_words, &kind, error)) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* old = VehicleItem(item);
  if (!old) {
    *error = "no vehicle " + std::to_string(item) + " in the film";
    return false;
  }
  if (VehicleInTheWay(item, kind.path, old->position, old->heading, error)) return false;
  Item* edit = g_doc->EditItem(item, "Change vehicle version");
  edit->kit = kind.path;
  edit->detail = kind.version;
  return true;
}

std::vector<VehicleState> FilmVehicles() {
  std::vector<VehicleState> out;
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  for (const Item& item : g_doc->shot().items) {
    if (item.kind != ItemKind::Vehicle) continue;
    VehicleState state;
    state.item = item.id;
    state.name = item.name;
    state.kit = item.kit;
    state.label = VehicleLabel(item.kit);
    for (int i = 0; i < 3; ++i) state.position[i] = item.position[i];
    state.heading = item.heading;
    state.hidden = item.hidden;
    state.engine = item.engine;
    state.now = FilmVehicleOf(item.id);
    out.push_back(std::move(state));
  }
  return out;
}

namespace {

// The film's vehicle `item`, whose drives are read (`editing` false) or changed; null with the reason.
// A gun has none: it stays where it is put.
const Item* DrivenItem(int item, bool editing, std::string* error) {
  const Item* found = nullptr;
  for (const Item& one : g_doc->shot().items) {
    if (one.id == item) found = &one;
  }
  if (!found) {
    *error = "no vehicle " + std::to_string(item) + " in the film";
    return nullptr;
  }
  if (found->kind != ItemKind::Vehicle) {
    *error = "item " + std::to_string(item) + " is not a vehicle";
    return nullptr;
  }
  if (editing && MoverOf(found->kit) == VehicleMover::Fixed) {
    *error = "a gun stays where it is put: it has no drives";
    return nullptr;
  }
  return found;
}

bool FinitePoints(const std::vector<WalkPoint>& points) {
  for (const WalkPoint& point : points) {
    if (!std::isfinite(point[0]) || !std::isfinite(point[1]) || !std::isfinite(point[2])) return false;
  }
  return true;
}

std::string Metres(float value) {
  char text[32];
  std::snprintf(text, sizeof(text), "%g", static_cast<double>(value));
  return text;
}

// Whether a drive's own speed (0: its kind's) and curve are ones it may have; false with the reason.
bool DriveFits(const Item& vehicle, const Drive& drive, std::string* error) {
  if (drive.take.empty() && (drive.points.empty() || drive.points.size() > kMostMovePoints)) {
    *error = "a drive has 1 to " + std::to_string(kMostMovePoints) + " points";
    return false;
  }
  if (!FinitePoints(drive.points)) {
    *error = "a point is no number";
    return false;
  }
  if (!(drive.curve >= 0.0f && drive.curve <= 1.0f)) {
    *error = "a curve is 0 (straight) to 1";
    return false;
  }
  const DriveTiming timing = DriveTimingOf(vehicle.kit);
  if (drive.speed != 0.0f && !(drive.speed >= timing.slowest && drive.speed <= timing.fastest)) {
    *error = vehicle.name + " goes " + Metres(timing.slowest) + " to " + Metres(timing.fastest) + " m/s; 0 for its own " +
             Metres(timing.cruise);
    return false;
  }
  return true;
}

// A vehicle's drives put in order and apart (core/drive_plan.h SettleDrives), and the shot made long
// enough for the last, in one undo step labelled `label`. False when it has none to change.
bool StoreDrives(int item, std::vector<Drive> drives, const char* label, std::string* error) {
  const Item* vehicle = DrivenItem(item, true, error);
  if (!vehicle) return false;
  const int fps = std::max(1, g_doc->film().fps);
  Item copy = *vehicle;
  copy.drives = std::move(drives);
  SettleDrives(&copy, fps);
  const int end = DrivesEnd(DriveBlocks(copy, fps));
  g_doc->EditItem(item, label, "director-drive")->drives = std::move(copy.drives);
  if (end > g_doc->shot().length) g_doc->EditShot(label, "director-drive")->length = end;
  g_doc->EndGesture();
  return true;
}

// "Drive take N", N one more than the highest of the shot's drive takes.
std::string NextDriveTakeName() {
  int highest = 0;
  for (const Item& item : g_doc->shot().items) {
    for (const Drive& drive : item.drives) {
      static const std::string kPrefix = "Drive take ";
      if (drive.name.compare(0, kPrefix.size(), kPrefix) != 0) continue;
      const long n = std::strtol(drive.name.c_str() + kPrefix.size(), nullptr, 10);
      if (n > 0 && n < 1000000) highest = std::max(highest, static_cast<int>(n));
    }
  }
  return "Drive take " + std::to_string(highest + 1);
}

}  // namespace

bool DriveListingOf(int item, DriveListing* out, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* vehicle = DrivenItem(item, false, error);
  if (!vehicle) return false;
  const int fps = std::max(1, g_doc->film().fps);
  out->item = item;
  out->name = vehicle->name;
  out->kit = vehicle->kit;
  out->mover = MoverOf(vehicle->kit);
  out->size = VehicleSizeOf(vehicle->kit);
  out->fps = fps;
  out->timing = DriveTimingOf(vehicle->kit);
  out->drives = vehicle->drives;
  out->blocks = DriveBlocks(*vehicle, fps);
  const std::shared_ptr<const DriveTracks> tracks = DriveTracksLocked();
  const std::shared_ptr<const DriveTrack> track = tracks ? TrackOf(*tracks, item) : nullptr;
  out->track = track != nullptr;
  out->profiled = track ? track->profiled : true;
  out->clash = DriveClash{};
  if (tracks) {
    for (const DriveClash& clash : tracks->clashes) {
      if (clash.item == item) out->clash = clash;
    }
  }
  return true;
}

int AddDrive(int item, int start, const std::vector<WalkPoint>& points, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* vehicle = DrivenItem(item, true, error);
  if (!vehicle) return -1;
  Drive drive = NewDrive(DriveTimingOf(vehicle->kit));
  drive.start = std::max(0, start);
  drive.points = points;
  if (!DriveFits(*vehicle, drive, error)) return -1;
  Item copy = *vehicle;
  const int index = PlaceDrive(&copy, drive, std::max(1, g_doc->film().fps));
  if (!StoreDrives(item, std::move(copy.drives), "Add drive", error)) return -1;
  return index;
}

bool EditDrive(int item, int index, const Drive& drive, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* vehicle = DrivenItem(item, true, error);
  if (!vehicle) return false;
  if (index < 0 || index >= static_cast<int>(vehicle->drives.size())) {
    *error = "no such drive";
    return false;
  }
  if (!DriveFits(*vehicle, drive, error)) return false;
  std::vector<Drive> drives = vehicle->drives;
  drives[static_cast<size_t>(index)] = drive;
  drives[static_cast<size_t>(index)].start = std::max(0, drive.start);
  return StoreDrives(item, std::move(drives), "Edit drive", error);
}

bool SetDriveSeconds(int item, int index, double seconds, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* vehicle = DrivenItem(item, true, error);
  if (!vehicle) return false;
  if (index < 0 || index >= static_cast<int>(vehicle->drives.size())) {
    *error = "no such drive";
    return false;
  }
  if (!std::isfinite(seconds) || seconds <= 0) {
    *error = "a drive lasts more than no time";
    return false;
  }
  Drive drive = vehicle->drives[static_cast<size_t>(index)];
  if (!drive.take.empty()) {
    *error = "a drive taken by hand goes at the pace it was taken";
    return false;
  }
  const std::vector<DriveBlock> blocks = DriveBlocks(*vehicle, std::max(1, g_doc->film().fps));
  if (index >= static_cast<int>(blocks.size())) {
    *error = "no such drive";
    return false;
  }
  drive.speed = SpeedForSeconds(blocks[static_cast<size_t>(index)].metres, seconds, drive, DriveTimingOf(vehicle->kit));
  std::vector<Drive> drives = vehicle->drives;
  drives[static_cast<size_t>(index)] = drive;
  return StoreDrives(item, std::move(drives), "Change drive's length", error);
}

bool LiftDrive(int item, int index, float metres, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* vehicle = DrivenItem(item, true, error);
  if (!vehicle) return false;
  if (MoverOf(vehicle->kit) != VehicleMover::Air) {
    *error = "only a flight's points are lifted: " + vehicle->name + " keeps to the ground or the water";
    return false;
  }
  if (index < 0 || index >= static_cast<int>(vehicle->drives.size())) {
    *error = "no such drive";
    return false;
  }
  if (!std::isfinite(metres)) {
    *error = "a height is a number of metres";
    return false;
  }
  std::vector<Drive> drives = vehicle->drives;
  for (WalkPoint& point : drives[static_cast<size_t>(index)].points) point[1] += metres;
  return StoreDrives(item, std::move(drives), "Lift drive", error);
}

bool SetSpinOut(int item, int frame, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* vehicle = DrivenItem(item, false, error);
  if (!vehicle) return false;
  VehicleKind kind;
  if (!ParseVehicleKind(vehicle->kit, &kind) || kind.group != VehicleGroup::Helicopters) {
    *error = "choose a helicopter";
    return false;
  }
  const auto blocks = DriveBlocks(*vehicle, std::max(1, g_doc->film().fps));
  if (frame >= 0 && (blocks.empty() || frame < blocks.front().start || frame >= DrivesEnd(blocks))) {
    *error = "choose a frame on the flight";
    return false;
  }
  if (vehicle->spin_out != frame) {
    g_doc->EditItem(item, "Set spin out")->spin_out = frame;
    g_doc->EndGesture();
  }
  return true;
}

bool RemoveDrive(int item, int index, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* vehicle = DrivenItem(item, false, error);
  if (!vehicle) return false;
  if (index < 0 || index >= static_cast<int>(vehicle->drives.size())) {
    *error = "no such drive";
    return false;
  }
  Item* edit = g_doc->EditItem(item, "Remove drive");
  edit->drives.erase(edit->drives.begin() + index);
  return true;
}

int AddDriveTake(int item, int start, const std::vector<BodyKey>& keys, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* vehicle = DrivenItem(item, true, error);
  if (!vehicle) return -1;
  if (keys.size() < 2) {
    *error = "the take has nothing of the vehicle's way: fewer than two keys";
    return -1;
  }
  Drive drive = NewDrive(DriveTimingOf(vehicle->kit));
  drive.start = std::max(0, start);
  drive.name = NextDriveTakeName();
  drive.take = keys;
  Item copy = *vehicle;
  const int index = PlaceDrive(&copy, drive, std::max(1, g_doc->film().fps));
  if (!StoreDrives(item, std::move(copy.drives), "Record a drive", error)) return -1;
  log::Line("drive: vehicle %d has a take from frame %d, %zu keys, %.1f s", item, std::max(0, start), keys.size(),
            static_cast<double>(keys.back().seconds));
  return index;
}

bool DrivePoseAt(int item, double frame, DrivePose* out, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Item* vehicle = DrivenItem(item, false, error);
  if (!vehicle) return false;
  if (!std::isfinite(frame)) {
    *error = "a frame is a number";
    return false;
  }
  const int fps = std::max(1, g_doc->film().fps);
  const std::shared_ptr<const DriveTracks> tracks = DriveTracksLocked();
  const std::shared_ptr<const DriveTrack> track = tracks ? TrackOf(*tracks, item) : nullptr;
  *out = DrivePose{};
  if (track) {
    out->track = true;
    out->pose = TrackAt(*track, frame);
    out->profiled = track->profiled;
    out->held = track->clash.frame >= 0 && frame >= track->clash.frame;
  } else {
    // On its mark: its rest over the ground, upright.
    for (int i = 0; i < 3; ++i) out->pose.position[i] = vehicle->position[i];
    out->pose.position[1] += kVehicleRest;
    out->pose.heading = vehicle->heading * 3.14159265f / 180.0f;
    VehicleAttitude(out->pose.heading, 0, 0, out->pose.rotation);
    if (tracks) {
      for (const DriveClash& clash : tracks->clashes) {
        if (clash.item == item && clash.still) out->held = true;
      }
    }
  }
  out->drive = DriveAt(DriveBlocks(*vehicle, fps), frame);
  return true;
}

DriveClashes DriveClashesNow() {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  DriveClashes out;
  const std::shared_ptr<const DriveTracks> tracks = DriveTracksLocked();
  if (!tracks) return out;
  out.profiled = tracks->profiled;
  out.clashes = tracks->clashes;
  out.warnings = tracks->warnings;
  return out;
}

DriveGround DriveGroundState() {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  DriveGround out;
  out.reading = g_drive_reader != nullptr;
  out.profiles = g_drive_world.profiles.size();
  out.wanted = g_drive_wants.size();
  out.casts = g_drive_casts;
  const std::shared_ptr<const DriveTracks> tracks = DriveTracksLocked();
  out.profiled = !tracks || tracks->profiled;
  out.has_own = g_drive_world.has_own;
  for (int i = 0; i < 3; ++i) out.own[i] = g_drive_world.own[i];
  out.tilt = g_drive_world.tilt;
  out.world_serial = g_drive_world.serial;
  out.bakes = g_drive_bakery.bakes();
  return out;
}

void SetDriveTilt(bool on) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_drive_world.tilt == on) return;
  g_drive_world.tilt = on;
  ++g_drive_world.serial;
  log::Line("drive: vehicles %s on their drives", on ? "lean" : "are kept upright");
}

void ReadDriveGroundAgain() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_drive_reader.reset();
  g_drive_world.profiles.clear();
  ++g_drive_world.serial;
  log::Line("drive: the ground under every drive is read again");
}

int DriveToolItem() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_ui) return 0;
  return g_ui->DriveToolItem();
}

bool PickedDrive(int* item, int* index) {
  std::lock_guard<std::mutex> lock(g_mutex);
  *item = 0;
  *index = -1;
  if (!g_ui) return false;
  return g_ui->PickedDrive(item, index);
}

uint64_t VideoVehicleLag() { return g_video_vehicle_lag.load(); }
uint64_t VideoVehicleFrames() { return g_video_vehicle_frames.load(); }
uint64_t VideoActorLag() { return g_video_actor_lag.load(); }
uint64_t VideoActorFrames() { return g_video_actor_frames.load(); }

namespace {

std::vector<LookKey>* LookChannelKeys(Shot* shot, LookChannel channel) {
  if (!shot) return nullptr;
  switch (channel) {
    case LookChannel::DofFocus: return &shot->dof_focus_keys;
    case LookChannel::DofBlur: return &shot->dof_blur_keys;
    case LookChannel::Exposure: return &shot->exposure_keys;
    case LookChannel::Fade: return &shot->fade_keys;
  }
  return nullptr;
}

}  // namespace

LookCurvesState LookCurves() {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  LookCurvesState out;
  const Shot& shot = g_doc->shot();
  out.dof_focus = shot.dof_focus_keys;
  out.dof_blur = shot.dof_blur_keys;
  out.exposure = shot.exposure_keys;
  out.fade = shot.fade_keys;
  out.speed = shot.speed_keys;
  out.dof_focus_actor = shot.dof_focus_actor;
  out.active_ramp = SampleSpeedRamp(shot.speed_keys, g_doc->time());
  return out;
}

bool SetLookCurveKey(LookChannel channel, int frame, float value, KeyEase ease, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (frame < 0) {
    if (error) *error = "frame must be 0 or above";
    return false;
  }
  Shot* shot = g_doc->EditShot("Key " + std::string(LookChannelName(channel)));
  if (frame >= shot->length) shot->length = frame + 1;
  SetLookKey(LookChannelKeys(shot, channel), frame, ClampLookValue(channel, value), ease);
  FollowLookCurves(g_doc->time());
  return true;
}

bool RemoveLookCurveKey(LookChannel channel, int frame, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const Shot& cur = g_doc->shot();
  const std::vector<LookKey>* existing = nullptr;
  switch (channel) {
    case LookChannel::DofFocus: existing = &cur.dof_focus_keys; break;
    case LookChannel::DofBlur: existing = &cur.dof_blur_keys; break;
    case LookChannel::Exposure: existing = &cur.exposure_keys; break;
    case LookChannel::Fade: existing = &cur.fade_keys; break;
  }
  const bool found = existing && std::any_of(existing->begin(), existing->end(), [frame](const LookKey& k) { return k.frame == frame; });
  if (!found) {
    if (error) *error = "no " + std::string(LookChannelName(channel)) + " key at frame " + std::to_string(frame);
    return false;
  }
  Shot* shot = g_doc->EditShot("Remove " + std::string(LookChannelName(channel)) + " key");
  RemoveLookKey(LookChannelKeys(shot, channel), frame);
  FollowLookCurves(g_doc->time());
  return true;
}

bool ClearLookCurve(bool all, LookChannel channel, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  (void)error;
  Shot* shot = g_doc->EditShot(all ? "Clear look curves" : "Clear " + std::string(LookChannelName(channel)) + " keys");
  if (all) {
    shot->dof_focus_keys.clear();
    shot->dof_blur_keys.clear();
    shot->exposure_keys.clear();
    shot->fade_keys.clear();
    shot->dof_focus_actor = 0;
  } else {
    LookChannelKeys(shot, channel)->clear();
  }
  FollowLookCurves(g_doc->time());
  return true;
}

bool SetLookAutoFocus(int actor_item, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (actor_item > 0 && !ActorItem(actor_item)) {
    if (error) *error = "no actor " + std::to_string(actor_item) + " in the film";
    return false;
  }
  Shot* shot = g_doc->EditShot(actor_item > 0 ? "Set DoF auto-focus" : "Clear DoF auto-focus");
  shot->dof_focus_actor = std::max(0, actor_item);
  FollowLookCurves(g_doc->time());
  return true;
}

bool SetSpeedRampKey(int frame, float speed, KeyEase ease, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  if (frame < 0) {
    if (error) *error = "frame must be 0 or above";
    return false;
  }
  if (!std::isfinite(speed) || speed < kMinRampSpeed || speed > kMaxRampSpeed) {
    if (error) *error = "speed must be 0.05 to 4";
    return false;
  }
  Shot* shot = g_doc->EditShot("Key speed ramp");
  if (frame >= shot->length) shot->length = frame + 1;
  SetSpeedKey(&shot->speed_keys, frame, speed, ease);
  return true;
}

bool RemoveSpeedRampKey(int frame, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  const auto& existing = g_doc->shot().speed_keys;
  const bool found = std::any_of(existing.begin(), existing.end(), [frame](const SpeedKey& k) { return k.frame == frame; });
  if (!found) {
    if (error) *error = "no speed ramp key at frame " + std::to_string(frame);
    return false;
  }
  Shot* shot = g_doc->EditShot("Remove speed ramp key");
  RemoveSpeedKey(&shot->speed_keys, frame);
  return true;
}

bool ClearSpeedRamp(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  Ensure();
  (void)error;
  g_doc->EditShot("Clear speed ramp")->speed_keys.clear();
  return true;
}

bool ExportVideo(const std::string& path, const ExportSettings& settings, std::string* error) {
  std::string to = path;
  if (to.empty()) {
    const std::string folder = ui::VideosFolder();
    if (folder.empty()) {
      *error = "Windows did not say where Documents is";
      return false;
    }
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch());
    to = folder + "\\Video " + std::to_string(now.count()) + (settings.format == ExportFormat::Mp4 ? ".mp4" : "");
  }
  if (!StartVideo(to, settings)) {
    *error = "a video is being written";
    return false;
  }
  return true;
}

ui::VideoNow VideoState() { return g_host.VideoState(); }

bool ExportStill(const std::string& path, const StillSettings& settings, std::string* error) {
  std::string to = path;
  if (to.empty()) {
    const std::string folder = ui::StillsFolder();
    if (folder.empty()) {
      *error = "Windows did not say where Documents is";
      return false;
    }
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch());
    to = folder + "\\Still " + std::to_string(now.count()) + ".png";
  }
  if (!StartStill(to, settings)) {
    *error = "a still is being taken";
    return false;
  }
  return true;
}

ui::StillNow StillState() { return g_host.StillState(); }

void CancelVideo() { g_video_cancel.store(true); }

ui::RamPreviewNow RamPreviewState() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_host.RamPreviewState();
}

void ClearRamPreview() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_host.ClearRamPreview();
}

void SetRamPreviewEnabled(bool enabled) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_host.SetRamPreviewEnabled(enabled);
}

ui::BoothNow BoothState() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return BoothNowLocked();
}

BoothInfo Booth() {
  std::lock_guard<std::mutex> lock(g_mutex);
  BoothInfo out;
  out.open = g_booth.open;
  for (int i = 0; i < 3; ++i) {
    out.spot[i] = g_booth.spot[i];
    out.camera[i] = g_booth.view.camera[i];
  }
  out.soldier = g_booth.soldier;
  std::lock_guard<std::mutex> portraits(g_portrait_mutex);
  out.portraits = g_portrait_cells.size() + std::min(g_packed.size(), static_cast<size_t>(kPortraitCells));
  return out;
}

std::vector<Soldier> Soldiers() {
  std::lock_guard<std::mutex> lock(g_mutex);
  CheckLeases();
  std::vector<Soldier> out;
  for (const actors::Actor& one : actors::List()) {
    Soldier soldier;
    soldier.id = one.entity;
    soldier.number = one.number;
    soldier.player = one.player;
    soldier.visible = one.visible;
    soldier.hid = one.hid;
    if (const Item* item = ActorOf(one.entity)) soldier.actor = item->id;
    for (int i = 0; i < 3; ++i) soldier.position[i] = one.position[i];
    out.push_back(soldier);
  }
  return out;
}

}  // namespace bf6d::director
