// BF6 Director plugin entry point.
//
// DllMain only starts a worker thread. The worker fingerprints the host executable, refuses
// anything that is not the supported campaign build, and then serves the command pipe until
// it is told to unload. Unloading always happens from the worker with
// FreeLibraryAndExitThread, never from DllMain and never from another process calling
// FreeLibrary, so no plugin thread is ever left running in freed code.

#include <windows.h>

#include <atomic>
#include <string>

#include "core/game_build.h"
#include "plugin/commands.h"
#include "plugin/actors.h"
#include "plugin/anim_library.h"
#include "plugin/data_watch.h"
#include "plugin/seek.h"
#include "plugin/ground.h"
#include "plugin/stage.h"
#include "plugin/director.h"
#include "plugin/free_camera.h"
#include "plugin/game_input.h"
#include "plugin/game_window.h"
#include "plugin/keys.h"
#include "plugin/last_words.h"
#include "plugin/lights.h"
#include "plugin/vehicles.h"
#include "plugin/log.h"
#include "plugin/current_map.h"
#include "plugin/mission_area.h"
#include "plugin/mission_flow.h"
#include "plugin/overlay.h"
#include "plugin/physics_guard.h"
#include "plugin/pipe_server.h"
#include "plugin/safe_point.h"
#include "plugin/scratch_memory.h"
#include "plugin/replay_census.h"
#include "plugin/replay_player.h"
#include "plugin/replay_tap.h"
#include "plugin/drawn_pins.h"
#include "plugin/sandbox.h"
#include "plugin/scene_take.h"
#include "plugin/sl_tap.h"
#include "plugin/tweaks.h"
#include "plugin/vtable_probe.h"
#include "plugin/walker.h"
#include "plugin/weapons.h"
#include "plugin/world_time.h"

namespace {

HMODULE g_self = nullptr;

std::wstring ModuleDirectory(HMODULE module) {
  wchar_t path[MAX_PATH * 2]{};
  const DWORD n = GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
  std::wstring full(path, n < std::size(path) ? n : 0);
  const size_t slash = full.find_last_of(L"\\/");
  return slash == std::wstring::npos ? std::wstring(L".") : full.substr(0, slash);
}

// Whether this copy's file is named as a bare one (`bf6director-<pid>-bare.dll`): see Worker.
bool IsBareCopy(HMODULE module) {
  wchar_t path[MAX_PATH * 2]{};
  const DWORD n = GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
  std::wstring full(path, n < std::size(path) ? n : 0);
  const size_t slash = full.find_last_of(L"\\/");
  const std::wstring name = slash == std::wstring::npos ? full : full.substr(slash + 1);
  return name.find(L"-bare") != std::wstring::npos;
}

// A process that is not the supported build is only entered when it asks for it itself,
// through its own environment. The offline loop test uses this with a stand-in process.
bool ForeignHostAllowed() {
  wchar_t value[8]{};
  const DWORD n = GetEnvironmentVariableW(L"BF6D_ALLOW_FOREIGN", value, 8);
  return n == 1 && value[0] == L'1';
}

// An unload that does not finish says where it stands. Each step of the way out names itself first;
// a watcher of its own says, every five seconds the unload is still going, which step that is. (The
// loop test has seen an unload hang with nothing in the log: REGRESSIONS, "Open".)
std::atomic<const char*> g_leaving{"nothing yet"};
HANDLE g_left = nullptr;
HANDLE g_leaving_watch = nullptr;

DWORD WINAPI WatchLeaving(LPVOID) {
  for (unsigned waited = 5; WaitForSingleObject(g_left, 5000) == WAIT_TIMEOUT; waited += 5) {
    bf6d::log::Line("unload: after %u s still at: %s", waited, g_leaving.load(std::memory_order_acquire));
  }
  return 0;
}

void Leaving(const char* step) { g_leaving.store(step, std::memory_order_release); }

void StartWatchingTheWayOut() {
  g_left = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (g_left) g_leaving_watch = CreateThread(nullptr, 0, &WatchLeaving, nullptr, 0, nullptr);
}

// Before the plugin's code goes, or its log closes: the watcher is no longer in either.
void StopWatchingTheWayOut() {
  if (g_left) SetEvent(g_left);
  if (g_leaving_watch) {
    WaitForSingleObject(g_leaving_watch, INFINITE);
    CloseHandle(g_leaving_watch);
    g_leaving_watch = nullptr;
  }
  if (g_left) {
    CloseHandle(g_left);
    g_left = nullptr;
  }
}

DWORD WINAPI Worker(LPVOID) {
  using namespace bf6d;
  log::Open(ModuleDirectory(g_self) + L"\\bf6director.log");
  // From here an abort in the plugin's code leaves its stack in the log.
  last_words::Install();

  Context context;
  context.self = g_self;
  context.pid = GetCurrentProcessId();
  const bool queried = kinhook::target::QueryMainModule(&context.exe);
  if (queried) {
    context.build = MatchBuild({context.exe.timestamp, context.exe.size_of_image});
  }

  if (!context.build) {
    if (!ForeignHostAllowed()) {
      log::Line("refusing: unsupported executable %s (timestamp %u, image size 0x%X)",
                context.exe.name.c_str(), context.exe.timestamp, context.exe.size_of_image);
      last_words::Uninstall();
      log::Close();
      FreeLibraryAndExitThread(g_self, 0);
    }
    log::Line("loaded %s in foreign host %s: probe commands only", kPluginVersion,
              context.exe.name.c_str());
  } else {
    log::Line("loaded %s in %s, build %s, base 0x%llX", kPluginVersion, context.exe.name.c_str(),
              context.build->version, static_cast<unsigned long long>(context.exe.base));
  }

  // A copy whose file is named `...-bare...` holds nothing of the level: no free camera, no stage,
  // no vehicles, no film at work. It is the copy to have in the game while a level goes and another
  // comes: only the commands that read, write and call are its own, and the film a swap carries
  // passes through it untouched.
  const bool bare = IsBareCopy(g_self);
  if (bare) log::Line("bare: this copy holds nothing of the level");
  const bool level = context.build != nullptr && !bare;

  // The person's keys and editor size first: the watcher, the flight and the editor read them.
  keys::Load();
  // Before anything that makes or takes away a vehicle: the game's own fault it guards against.
  physics_guard::Init(level);
  world_time::Init(context.build != nullptr);
  tweaks::Init(context.build != nullptr);
  actors::Init(level);
  stage::Init(level);
  weapons::Init(level);
  ground::Init(level);
  anim_library::Init(level);
  lights::Init(level);
  mission_area::Init(level);
  sandbox::Init(level);
  mission_flow::Init(level);
  mission_flow::SetWish(keys::Get().hold_mission);
  current_map::Init(context.build != nullptr);   // read only: a bare copy may say where the game is
  vehicles::Init(level);
  sl_tap::Init(level);
  replay_tap::Init(level);
  replay_player::Init(level);
  replay_census::Init(level);
  scene_take::Init(level);
  drawn_pins::Init(level);
  if (bare) director::HoldNoFilms();
  director::Init(level);
  // Before the free camera: it comes on by itself within moments, and its first Block puts
  // the input hooks in.
  game_input::Init(level);
  free_camera::Init(level);
  const bool served = RunPipeServer(context.pid, [&context](const std::string& line, bool* stop) {
    return Execute(context, line, stop);
  });
  // Every probe comes out before the code they call into is unmapped. If one will not come
  // out cleanly, this copy stays mapped (and idle) for the rest of the process's life.
  // The free camera leaves first: it needs its table probe to hand the view back, and the
  // mouse and keyboard go back to the host. Then the world gets its own speed back.
  // The interface goes before any of that: the host's present call gets its own bytes back.
  // The director puts the game's look back once nothing draws or flies any more.
  // The window gets its own frame back once nothing draws the editor's top bar; its thread
  // waits on the game's window thread, and if that does not answer this copy stays mapped.
  // The game's own reads of the mouse and keyboard come back before the table probes go: a
  // copy swapped in after this one puts its input hooks in only once its own probes are in.
  // The game's table of Streamline calls gets its own entries back once nothing draws.
  // A take that is being shown goes first: the world gets its own transforms back in the game's
  // ticks, and the manager its own end-of-tick call, while everything else still runs.
  StartWatchingTheWayOut();
  Leaving("the replay player");
  replay_player::Shutdown();
  Leaving("the census");
  replay_census::Shutdown();  // the stream's five calls are the game's own again
  Leaving("the vehicles' pins");
  drawn_pins::Shutdown();     // before the hook they stand on: the vehicles are drawn as the game has them
  Leaving("the scene take");
  scene_take::Shutdown();     // a take that is recorded or shown lets go of the game's calls
  Leaving("the interface");
  const bool picture_clean = overlay::Shutdown();
  // The recorder's end-of-tick job gets the game's own function back the same way.
  Leaving("the Streamline and recorder taps");
  const bool tap_clean = sl_tap::Stop() & replay_tap::Stop();
  Leaving("the window");
  const bool window_clean = game_window::Shutdown();
  Leaving("the free camera");
  free_camera::Shutdown();
  Leaving("the sandbox");
  sandbox::Release();   // after the free camera's watcher, which ticks it: his own health again
  Leaving("the game's input");
  const bool input_clean = game_input::Shutdown();
  Leaving("the settings");
  tweaks::RestoreAll();
  Leaving("the director");
  director::Shutdown();
  Leaving("the lights");
  lights::Shutdown();  // the lights back to the level's state, through the game view's probe
  Leaving("the vehicles");
  const bool vehicles_clean = vehicles::Shutdown();  // take the film's vehicles away through the stage's call point
  Leaving("the walker");
  walker::Shutdown();  // its thread calls into the stage
  Leaving("the weapons");
  weapons::Shutdown();  // its keeper calls into the stage too
  Leaving("the stage");
  const bool stage_clean = stage::Shutdown();  // before the seek: its thread waits on a scan
  Leaving("the mission's area");
  mission_area::Release();  // after the stage: no scan can hand it areas any more
  Leaving("the mission's script");
  mission_flow::Shutdown();  // a mission this director held runs again
  Leaving("the seek");
  seek::Shutdown();   // a scan's thread must not outlive the plugin
  Leaving("the data watch");
  data_watch::Stop();  // the threads' debug registers, and the handler that is our code
  Leaving("the physics guard");
  physics_guard::Shutdown();  // after the vehicles are gone; its handler is our code too
  Leaving("the scratch memory");
  scratch_memory::Shutdown();  // blocks still out stay: the game may hold on to them
  Leaving("the world's time");
  world_time::Shutdown();
  Leaving("the table probes");
  const bool tables_clean = vtable_probe::RemoveAll();
  Leaving("the safe points");
  const bool points_clean = safe_point::RemoveAll();
  StopWatchingTheWayOut();
  if (!points_clean || !tables_clean || !picture_clean || !tap_clean || !window_clean || !input_clean ||
      !stage_clean || !vehicles_clean) {
    // Mapped for good, with threads of ours perhaps still in it: its last words stay in.
    log::Line("a probe could not be removed: staying mapped, no longer serving");
    log::Close();
    ExitThread(0);
  }
  replay_census::Free();  // no call of the game's can still be inside
  scene_take::Free();
  log::Line(served ? "unloading on request" : "unloading: command pipe unavailable");
  last_words::Uninstall();
  log::Close();
  FreeLibraryAndExitThread(g_self, 0);
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_self = module;
    DisableThreadLibraryCalls(module);
    const HANDLE thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    if (!thread) return FALSE;
    CloseHandle(thread);
  }
  return TRUE;
}
