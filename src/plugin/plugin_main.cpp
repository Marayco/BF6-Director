// BF6 Director plugin entry point.
//
// DllMain only starts a worker thread. The worker fingerprints the host executable, refuses
// anything that is not the supported campaign build, and then serves the command pipe until
// it is told to unload. Unloading always happens from the worker with
// FreeLibraryAndExitThread, never from DllMain and never from another process calling
// FreeLibrary, so no plugin thread is ever left running in freed code.

#include <windows.h>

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
#include "plugin/overlay.h"
#include "plugin/physics_guard.h"
#include "plugin/pipe_server.h"
#include "plugin/safe_point.h"
#include "plugin/scratch_memory.h"
#include "plugin/replay_player.h"
#include "plugin/replay_tap.h"
#include "plugin/sl_tap.h"
#include "plugin/tweaks.h"
#include "plugin/vtable_probe.h"
#include "plugin/walker.h"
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

// A process that is not the supported build is only entered when it asks for it itself,
// through its own environment. The offline loop test uses this with a stand-in process.
bool ForeignHostAllowed() {
  wchar_t value[8]{};
  const DWORD n = GetEnvironmentVariableW(L"BF6D_ALLOW_FOREIGN", value, 8);
  return n == 1 && value[0] == L'1';
}

DWORD WINAPI Worker(LPVOID) {
  using namespace bf6d;
  log::Open(ModuleDirectory(g_self) + L"\\bf6director.log");
  // From here an abort in the plugin's code leaves its stack in the log.
  last_words::Install();

  Context context;
  context.self = g_self;
  context.pid = GetCurrentProcessId();
  const bool queried = xhook::target::QueryMainModule(&context.exe);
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

  // The person's keys and editor size first: the watcher, the flight and the editor read them.
  keys::Load();
  // Before anything that makes or takes away a vehicle: the game's own fault it guards against.
  physics_guard::Init(context.build != nullptr);
  world_time::Init(context.build != nullptr);
  tweaks::Init(context.build != nullptr);
  actors::Init(context.build != nullptr);
  stage::Init(context.build != nullptr);
  ground::Init(context.build != nullptr);
  anim_library::Init(context.build != nullptr);
  lights::Init(context.build != nullptr);
  vehicles::Init(context.build != nullptr);
  sl_tap::Init(context.build != nullptr);
  replay_tap::Init(context.build != nullptr);
  replay_player::Init(context.build != nullptr);
  director::Init(context.build != nullptr);
  // Before the free camera: it comes on by itself within moments, and its first Block puts
  // the input hooks in.
  game_input::Init(context.build != nullptr);
  free_camera::Init(context.build != nullptr);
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
  replay_player::Shutdown();
  const bool picture_clean = overlay::Shutdown();
  // The recorder's end-of-tick job gets the game's own function back the same way.
  const bool tap_clean = sl_tap::Stop() & replay_tap::Stop();
  const bool window_clean = game_window::Shutdown();
  free_camera::Shutdown();
  const bool input_clean = game_input::Shutdown();
  tweaks::RestoreAll();
  director::Shutdown();
  lights::Shutdown();  // the lights back to the level's state, through the game view's probe
  const bool vehicles_clean = vehicles::Shutdown();  // take the film's vehicles away through the stage's call point
  walker::Shutdown();  // its thread calls into the stage
  const bool stage_clean = stage::Shutdown();  // before the seek: its thread waits on a scan
  seek::Shutdown();   // a scan's thread must not outlive the plugin
  data_watch::Stop();  // the threads' debug registers, and the handler that is our code
  physics_guard::Shutdown();  // after the vehicles are gone; its handler is our code too
  scratch_memory::Shutdown();  // blocks still out stay: the game may hold on to them
  world_time::Shutdown();
  const bool tables_clean = vtable_probe::RemoveAll();
  if (!safe_point::RemoveAll() || !tables_clean || !picture_clean || !tap_clean || !window_clean || !input_clean ||
      !stage_clean || !vehicles_clean) {
    // Mapped for good, with threads of ours perhaps still in it: its last words stay in.
    log::Line("a probe could not be removed: staying mapped, no longer serving");
    log::Close();
    ExitThread(0);
  }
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
