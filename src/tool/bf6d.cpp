// bf6d: the command-line side of the BF6 Director live workflow.
//
// Every verb prints exactly one JSON object on stdout and exits 0 when "ok" is true.
// Run `bf6d help` for the verbs.

#include <windows.h>

#include <cstdio>
#include <cwchar>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/game_build.h"
#include "core/map_load.h"
#include "core/mission_hold.h"
#include "core/protocol.h"
#include "tool/capture.h"
#include "tool/input.h"
#include "tool/pipe_client.h"
#include "tool/process.h"

namespace {

using bf6d::protocol::Reply;
using namespace bf6d::tool;

constexpr wchar_t kDefaultProcess[] = L"bf6.exe";

struct Args {
  std::wstring verb;
  std::map<std::wstring, std::wstring> options;
  std::set<std::wstring> flags;
  std::vector<std::wstring> rest;

  bool Has(const wchar_t* flag) const { return flags.count(flag) != 0; }
  std::wstring Get(const wchar_t* key, const wchar_t* fallback = L"") const {
    const auto it = options.find(key);
    return it == options.end() ? std::wstring(fallback) : it->second;
  }
  bool GetNumber(const wchar_t* key, uint64_t fallback, uint64_t* out) const {
    const auto it = options.find(key);
    if (it == options.end()) {
      *out = fallback;
      return true;
    }
    return bf6d::protocol::ParseU64(Narrow(it->second), out);
  }
};

const std::set<std::wstring> kFlags = {L"--kill", L"--screen", L"--right", L"--no-click",
                                       L"--as-invoker", L"--beside"};

bool ParseArgs(int argc, wchar_t** argv, Args* out, std::string* error) {
  if (argc < 2) {
    *error = "no verb given; try: bf6d help";
    return false;
  }
  out->verb = argv[1];
  bool literal = false;
  for (int i = 2; i < argc; ++i) {
    const std::wstring arg = argv[i];
    if (literal || arg.rfind(L"--", 0) != 0) {
      out->rest.push_back(arg);
    } else if (arg == L"--") {
      literal = true;
    } else if (kFlags.count(arg)) {
      out->flags.insert(arg);
    } else if (i + 1 < argc) {
      out->options[arg] = argv[++i];
    } else {
      *error = "option needs a value: " + Narrow(arg);
      return false;
    }
  }
  return true;
}

int Print(const std::string& json) {
  std::printf("%s\n", json.c_str());
  return json.rfind("{\"ok\":true", 0) == 0 ? 0 : 1;
}

int Fail(const std::string& message) { return Print(bf6d::protocol::Error(message)); }

// The target process: --pid, or the single running process named --name (default bf6.exe).
bool ResolvePid(const Args& args, bool must_run, DWORD* pid, std::string* error) {
  uint64_t value = 0;
  if (args.options.count(L"--pid")) {
    if (!args.GetNumber(L"--pid", 0, &value) || value == 0 || value > MAXDWORD) {
      *error = "bad --pid";
      return false;
    }
    *pid = static_cast<DWORD>(value);
    if (must_run && !ProcessRunning(*pid)) {
      *error = "process " + std::to_string(*pid) + " is not running";
      return false;
    }
    return true;
  }
  const std::wstring name = args.Get(L"--name", kDefaultProcess);
  const auto pids = FindProcesses(name);
  if (pids.empty()) {
    *error = Narrow(name) + " is not running";
    return false;
  }
  if (pids.size() > 1) {
    *error = "more than one " + Narrow(name) + " is running; pass --pid";
    return false;
  }
  *pid = pids[0];
  return true;
}

std::wstring DirectoryOf(const std::wstring& path) {
  const size_t slash = path.find_last_of(L"\\/");
  return slash == std::wstring::npos ? std::wstring(L".") : path.substr(0, slash);
}

std::wstring FullPath(const std::wstring& path) {
  wchar_t buffer[MAX_PATH * 2]{};
  const DWORD n = GetFullPathNameW(path.c_str(), static_cast<DWORD>(std::size(buffer)), buffer, nullptr);
  return n > 0 && n < std::size(buffer) ? std::wstring(buffer, n) : path;
}

// The supported-build verdict for a process, read from its executable file's header.
const bf6d::KnownBuild* BuildOfProcess(DWORD pid) {
  const std::wstring path = ProcessImagePath(pid);
  if (path.empty()) return nullptr;
  FILE* file = nullptr;
  if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || !file) return nullptr;
  uint8_t header[0x1000];
  const size_t got = std::fread(header, 1, sizeof(header), file);
  std::fclose(file);
  bf6d::ImageIdentity identity;
  if (!bf6d::ReadImageIdentity(header, got, &identity)) return nullptr;
  return bf6d::MatchBuild(identity);
}

// Removes earlier live copies of the plugin. Copies still loaded somewhere are locked and
// simply stay, and so does `keep`: the plugin about to be copied may have been handed in from
// this very folder.
void PruneLiveCopies(const std::wstring& live_dir, const std::wstring& keep) {
  WIN32_FIND_DATAW found{};
  const HANDLE search = FindFirstFileW((live_dir + L"\\bf6director-*.dll").c_str(), &found);
  if (search == INVALID_HANDLE_VALUE) return;
  do {
    const std::wstring path = live_dir + L"\\" + found.cFileName;
    if (_wcsicmp(path.c_str(), keep.c_str()) != 0) DeleteFileW(path.c_str());
  } while (FindNextFileW(search, &found));
  FindClose(search);
}

struct LoadedCopy {
  std::wstring copy;       // the file the game loaded
  std::wstring live_dir;
  const bf6d::KnownBuild* build = nullptr;
};

// Copies the plugin at `dll` into the live folder under a name of its own, loads that copy into the
// process and waits until it answers on its pipe. `tag` ends the copy's name: a copy named
// ...-bare.dll holds nothing of the level.
bool LoadCopy(DWORD pid, const std::wstring& dll, std::wstring live_dir, const std::wstring& tag, LoadedCopy* out,
              std::string* error) {
  // The game loads a private copy, so the build output is never locked by a running game
  // and can be rebuilt while the plugin is loaded.
  if (live_dir.empty()) live_dir = DirectoryOf(DirectoryOf(dll)) + L"\\live";
  live_dir = FullPath(live_dir);
  CreateDirectoryW(live_dir.c_str(), nullptr);
  PruneLiveCopies(live_dir, dll);
  if (tag.size() > 24 ||
      tag.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789") != std::wstring::npos) {
    *error = "--tag takes up to 24 small letters and digits";
    return false;
  }
  wchar_t name[96];
  swprintf_s(name, L"bf6director-%lu-%llx%s%s.dll", pid, GetTickCount64(),
             tag.empty() ? L"" : L"-", tag.c_str());
  const std::wstring copy = live_dir + L"\\" + name;
  if (!CopyFileW(dll.c_str(), copy.c_str(), FALSE)) {
    *error = "cannot copy the plugin to " + Narrow(copy) + " (error " + std::to_string(GetLastError()) + ")";
    return false;
  }

  const bf6d::KnownBuild* build = BuildOfProcess(pid);
  if (!InjectLibrary(pid, copy, error)) {
    DeleteFileW(copy.c_str());
    return false;
  }

  // Loaded. Now the plugin either starts answering on its pipe or decides to leave.
  const ULONGLONG deadline = GetTickCount64() + 10000;
  int missing = 0;
  while (GetTickCount64() < deadline) {
    std::string reply;
    if (PipeRequest(pid, "ping", 500, &reply, error) && reply.rfind("{\"ok\":true", 0) == 0) {
      out->copy = copy;
      out->live_dir = live_dir;
      out->build = build;
      return true;
    }
    if (!ProcessRunning(pid)) {
      *error = "the process exited during injection";
      return false;
    }
    missing = FindPlugin(pid, nullptr) ? 0 : missing + 1;
    if (missing >= 3) {
      DeleteFileW(copy.c_str());
      const std::string log = Narrow(live_dir + L"\\bf6director.log");
      *error = build ? "the plugin unloaded itself during startup; see " + log
                     : "unsupported executable: the plugin refused this process and "
                       "unloaded itself; see " + log;
      return false;
    }
    Sleep(50);
  }
  *error = "the plugin loaded but its command pipe never answered";
  return false;
}

int Inject(const Args& args, DWORD pid) {
  // A copy that could not take its picture hook out stays in the process for good, without a
  // pipe (the hook's code lives in it). --beside loads the next copy next to such a one.
  ModuleEntry loaded;
  std::string ping, ping_error;
  const bool answers = PipeRequest(pid, "ping", 1000, &ping, &ping_error);
  if (args.Has(L"--beside")) {
    if (answers) return Fail("a plugin answers in this process; use reload, or load and unload");
  } else if (FindPlugin(pid, &loaded)) {
    return Fail("plugin is already loaded (" + Narrow(loaded.path) + "); use " +
                (answers ? "reload" : "inject --beside: that copy does not answer"));
  }
  const std::wstring dll = FullPath(args.Get(L"--dll"));
  if (args.Get(L"--dll").empty() || GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
    return Fail("plugin DLL not found; pass --dll <path to bf6director.dll>");
  }
  LoadedCopy loaded_now;
  std::string error;
  if (!LoadCopy(pid, dll, args.Get(L"--live-dir"), args.Get(L"--tag"), &loaded_now, &error)) return Fail(error);
  return Print(Reply()
                   .Bool("ok", true)
                   .U64("pid", pid)
                   .Str("module", Narrow(loaded_now.copy))
                   .Bool("supported", loaded_now.build != nullptr)
                   .Str("build", loaded_now.build ? loaded_now.build->version : "unknown")
                   .Str("log", Narrow(loaded_now.live_dir + L"\\bf6director.log"))
                   .Done());
}

int Eject(DWORD pid, bool quiet_if_absent, std::string* error) {
  ModuleEntry loaded;
  if (!FindPlugin(pid, &loaded)) {
    if (quiet_if_absent) return 0;
    *error = "plugin is not loaded";
    return 1;
  }
  std::string reply;
  if (!PipeRequest(pid, "unload", 5000, &reply, error)) return 1;
  // The plugin takes the soldiers it made out of the level before it goes: with two dozen of them
  // that took 5.5 s (measured 2026-12-08), and a wait of 5 s here left the game without a plugin.
  const ULONGLONG deadline = GetTickCount64() + 20000;
  while (FindPlugin(pid, nullptr)) {
    if (GetTickCount64() > deadline) {
      *error = "the plugin acknowledged the unload but is still loaded";
      return 1;
    }
    Sleep(25);
  }
  DeleteFileW(loaded.path.c_str());
  return 0;
}

// --- another map (core/map_load.h) ---

// Campaign build 1.0.387.51411 (no ASLR: static addresses hold).
constexpr uint64_t kGamePointer = 0x149875B30;         // the server-side game context
constexpr uint64_t kServerAt = 0xC8;                   // its BFServer
constexpr uint64_t kServerTable = 0x1485FB110;
constexpr uint64_t kLevelAt = 0x80;                    // the level the server runs, 0 while there is none
constexpr uint64_t kSaveManagerPointer = 0x149852BC8;  // BFSaveGameManager
constexpr uint64_t kMissionAt = 0xE0;                  // u32: the mission "start mission" starts
constexpr uint64_t kLoadingCount = 0x149FC8058;        // u32: levels being loaded now
constexpr uint64_t kStartMission = 0x141299D90;        // (manager): the game's own "start mission N"
constexpr uint64_t kHarmless = 0x1435AF270;            // (server): reads one byte of it
constexpr int kServerUpdateSlot = 20;                  // called about 30 times a second
constexpr uint64_t kBeatDirectorPointer = 0x1498564A0; // the level's beat director (plugin/mission_flow.h)
constexpr uint64_t kBeatDirectorTable = 0x148713248;
constexpr uint64_t kBeatFlagsAt = 0x28;                // byte: core kFlowRuns is the bit its update asks for

std::string Hex(uint64_t value) {
  char text[32];
  sprintf_s(text, "0x%llX", static_cast<unsigned long long>(value));
  return text;
}

// One request to a plugin known to be there. Between two clients its pipe is gone for a moment (it
// serves one at a time and makes the next instance after the last client left): a pipe not found is
// asked for again for up to a second, where PipeRequest alone says at once that no plugin is loaded.
bool Request(DWORD pid, const std::string& line, DWORD timeout_ms, std::string* reply, std::string* error) {
  const ULONGLONG patience = GetTickCount64() + 1000;
  for (;;) {
    if (PipeRequest(pid, line, timeout_ms, reply, error)) return true;
    if (error->find("not found") == std::string::npos || GetTickCount64() >= patience) return false;
    Sleep(15);
  }
}

// `said`, when given, is told which read failed and how.
bool ReadWord(DWORD pid, uint64_t address, int bytes, uint64_t* value, std::string* said = nullptr) {
  std::string reply, error;
  const bool asked = Request(pid, "r " + Hex(address) + " " + std::to_string(bytes), 3000, &reply, &error);
  if (asked && bf6d::WordOfReply(reply, bytes, value)) return true;
  if (said) *said = "r " + Hex(address) + ": " + (asked ? reply : error);
  return false;
}

// One command to the plugin that must answer ok; `said` is its reply or what went wrong.
bool Asked(DWORD pid, const std::string& line, DWORD timeout_ms, std::string* said) {
  std::string error;
  if (!Request(pid, line, timeout_ms, said, &error)) {
    *said = error;
    return false;
  }
  return said->rfind("{\"ok\":true", 0) == 0;
}

size_t PluginCopies(DWORD pid) {
  std::vector<ModuleEntry> modules;
  if (!ListModules(pid, &modules)) return 0;
  size_t count = 0;
  for (const auto& m : modules) count += _wcsnicmp(m.name.c_str(), L"bf6director", 11) == 0 ? 1 : 0;
  return count;
}

// Tells the plugin that answers to leave (`line`: unload, or unload map) and waits until its copy is
// out of the process: only then are its hooks out, and the next copy may put its own in (a copy
// loaded while the one before it still leaves made that one stay for good, 2026-12-14). False when
// it did not leave in time; `stayed` when it stopped answering but its copy is still there.
bool SendAway(DWORD pid, const std::string& line, bool* stayed, std::string* error) {
  *stayed = false;
  const size_t before = PluginCopies(pid);
  std::string reply;
  if (!Request(pid, line, 5000, &reply, error)) return false;
  const ULONGLONG deadline = GetTickCount64() + 40000;
  while (GetTickCount64() < deadline) {
    if (!ProcessRunning(pid)) {
      *error = "the game closed";
      return false;
    }
    if (PluginCopies(pid) < before) return true;
    Sleep(100);
  }
  std::string ping;
  if (PipeRequest(pid, "ping", 1000, &ping, error)) {
    *error = "the plugin was told to leave and still answers";
    return false;
  }
  *stayed = true;
  return true;
}

// A mission the director held (it stays held when the director leaves for a map) runs again from
// here on: a level left with its flow held took the game down as the next level started
// (2026-12-15, twice). Called just before the game is asked, so that the mission's script has no
// time to fail the mission before the request is in. False when a held flow could not be let run.
bool LetTheMissionRun(DWORD pid, std::string* said) {
  uint64_t director = 0, table = 0, flags = 0;
  if (!ReadWord(pid, kBeatDirectorPointer, 8, &director, said)) return false;
  if (!director) return true;
  if (!ReadWord(pid, director, 8, &table, said) || table != kBeatDirectorTable) {
    *said = "what the game holds as its beat director is not one";
    return false;
  }
  if (!ReadWord(pid, director + kBeatFlagsAt, 8, &flags, said)) return false;
  const uint8_t now = static_cast<uint8_t>(flags & 0xFF);
  if ((now & bf6d::kFlowRuns) != 0) return true;
  if (!Asked(pid, "wb " + Hex(director + kBeatFlagsAt) + " " + std::to_string(bf6d::FlagsRunning(now)), 3000, said)) return false;
  if (!ReadWord(pid, director + kBeatFlagsAt, 8, &flags, said)) return false;
  if ((flags & bf6d::kFlowRuns) == 0) {
    *said = "the bit did not stay set";
    return false;
  }
  return true;
}

// The plugin beside this tool: build\tool\bf6d.exe -> build\plugin\bf6director.dll.
std::wstring PluginBesideTheTool() {
  wchar_t self[MAX_PATH * 2]{};
  GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
  return DirectoryOf(DirectoryOf(self)) + L"\\plugin\\bf6director.dll";
}

int MapList() {
  std::string list = "[";
  for (const bf6d::Mission& m : bf6d::Missions()) {
    if (m.index) list += ",";
    list += Reply().U64("mission", static_cast<uint64_t>(m.index)).Str("name", m.key).Str("title", m.title).Done();
  }
  return Print(Reply().Bool("ok", true).Raw("missions", list + "]").Done());
}

// bf6d map <mission>: the game loads another of the campaign's maps by its own "start mission", and
// the director is there when it is up. The director proper holds pieces of the level (probes on its
// objects, soldiers, a camera), so it leaves first and a bare copy of the plugin asks; the director
// comes back in once the level stands. Each map has its own film (core/map_load.h MapFileSuffix).
int Map(const Args& args, DWORD pid) {
  const char* usage = "usage: bf6d map <mission number or name> | bf6d map list";
  if (args.rest.size() != 1) return Fail(usage);
  if (args.rest[0] == L"list") return MapList();
  int mission = -1;
  if (!bf6d::MissionOf(Narrow(args.rest[0]), &mission)) {
    return Fail("no such mission: " + Narrow(args.rest[0]) + " (bf6d map list names them)");
  }
  const bf6d::Mission& wanted = bf6d::Missions()[static_cast<size_t>(mission)];
  if (!BuildOfProcess(pid)) return Fail("unsupported executable: maps are loaded in the campaign build only");
  std::wstring dll = args.Get(L"--dll");
  dll = FullPath(dll.empty() ? PluginBesideTheTool() : dll);
  if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
    return Fail("plugin DLL not found; pass --dll <path to bf6director.dll>");
  }
  const std::wstring live_dir = args.Get(L"--live-dir");
  std::string error, said;

  // 1. The director leaves, its film kept on disk as this map's.
  bool stayed = false;
  std::string ping;
  if (PipeRequest(pid, "ping", 1000, &ping, &error)) {
    if (!SendAway(pid, "unload map", &stayed, &error)) return Fail("the director did not leave: " + error);
  }

  // 2. A bare copy: it holds nothing of the level and asks the game for the map.
  LoadedCopy bare;
  if (!LoadCopy(pid, dll, live_dir, L"bare", &bare, &error)) return Fail("no bare copy of the plugin: " + error);
  const auto give_up = [&](const std::string& why, bool director_back) {
    bool ignored = false;
    std::string e;
    SendAway(pid, "unload", &ignored, &e);
    LoadedCopy back;
    if (director_back && !LoadCopy(pid, dll, live_dir, L"", &back, &e)) return Fail(why + "; and the director did not come back: " + e);
    return Fail(why);
  };

  uint64_t game = 0, server = 0, table = 0, manager = 0, loading = 0;
  if (!ReadWord(pid, kGamePointer, 8, &game, &said) || !game || !ReadWord(pid, game + kServerAt, 8, &server, &said) ||
      !server || !ReadWord(pid, server, 8, &table, &said)) {
    return give_up("the game's server was not found: is a campaign level up?" + (said.empty() ? said : " (" + said + ")"), true);
  }
  if (table != kServerTable) return give_up("what the game holds as its server is not one (" + Hex(table) + ")", true);
  if (!ReadWord(pid, kSaveManagerPointer, 8, &manager) || !manager) return give_up("the game's save manager was not found", true);
  if (!ReadWord(pid, kLoadingCount, 4, &loading) || loading != 0) return give_up("the game is loading a level now: ask again once it is up", true);

  // 3. A point on the server's own update, proven with a call that changes nothing.
  if (!Asked(pid, "vprobe add " + Hex(server), 5000, &said)) return give_up("no call point on the server: " + said, true);
  const std::string at = "vcall " + Hex(server) + " " + std::to_string(kServerUpdateSlot) + " ";
  if (!Asked(pid, at + Hex(kHarmless) + " " + Hex(server), 8000, &said)) {
    return give_up("the server's update is not being called: " + said, true);
  }

  // 4. The mission's number, then the game's own "start mission".
  if (!Asked(pid, "wd " + Hex(manager + kMissionAt) + " " + std::to_string(mission), 3000, &said)) {
    return give_up("the mission's number could not be written: " + said, true);
  }
  if (!LetTheMissionRun(pid, &said)) return give_up("the held mission could not be let run, so the game was not asked: " + said, true);
  const ULONGLONG asked_at = GetTickCount64();
  if (!Asked(pid, at + Hex(kStartMission) + " " + Hex(manager), 8000, &said)) {
    return give_up("the game was not asked: " + said, true);
  }

  // 5. The level goes and the new one comes: about 18 s.
  bf6d::LoadWatch watch(mission);
  bf6d::LoadPhase phase = bf6d::LoadPhase::Asked;
  double seconds = 0;
  while (phase != bf6d::LoadPhase::Done && phase != bf6d::LoadPhase::Failed) {
    Sleep(200);
    seconds = static_cast<double>(GetTickCount64() - asked_at) / 1000.0;
    if (!ProcessRunning(pid)) return Fail("the game closed while it loaded " + std::string(wanted.title));
    bf6d::LoadSample sample{seconds, 0, 0, 0};
    uint64_t g = 0, s = 0, level = 0, count = 0, now = 0;
    bool read = ReadWord(pid, kLoadingCount, 4, &count) && ReadWord(pid, kSaveManagerPointer, 8, &manager) && manager &&
                ReadWord(pid, manager + kMissionAt, 4, &now) && ReadWord(pid, kGamePointer, 8, &g);
    if (read && g && ReadWord(pid, g + kServerAt, 8, &s) && s) read = ReadWord(pid, s + kLevelAt, 8, &level);
    if (!read) {
      phase = watch.Missed(seconds);
      continue;
    }
    sample.level = level;
    sample.loading = static_cast<uint32_t>(count);
    sample.mission = static_cast<uint32_t>(now);
    phase = watch.Feed(sample);
  }
  if (phase == bf6d::LoadPhase::Failed) {
    // A request the game never took leaves the level as it was: the director may come back. A load
    // that did not end is left alone, the bare copy still in the game for a look.
    if (seconds <= bf6d::LoadWatch::kTaken + 5.0) {
      return give_up(watch.why() + " (it takes none while a mission-failed menu is up: restart the checkpoint, then ask again)", true);
    }
    return Fail(watch.why() + "; the bare copy of the plugin is still in the game");
  }

  // 6. The bare copy leaves (the game put the server's own table back during the load: its probe is
  // stale) and the director comes into the new map.
  if (!SendAway(pid, "unload", &stayed, &error)) return Fail(std::string(wanted.title) + " is up, but the bare copy did not leave: " + error);
  LoadedCopy director;
  if (!LoadCopy(pid, dll, live_dir, L"", &director, &error)) {
    return Fail(std::string(wanted.title) + " is up, but the director did not come in: " + error);
  }
  char took[32];
  sprintf_s(took, "%.1f", seconds);
  return Print(Reply()
                   .Bool("ok", true)
                   .U64("pid", pid)
                   .U64("mission", static_cast<uint64_t>(mission))
                   .Str("title", wanted.title)
                   .Raw("seconds", took)
                   .Str("module", Narrow(director.copy))
                   .Done());
}

int Status(const Args& args) {
  DWORD pid = 0;
  std::string error;
  if (!ResolvePid(args, false, &pid, &error) || !ProcessRunning(pid)) {
    return Print(Reply().Bool("ok", true).Bool("running", false).Done());
  }
  ModuleEntry loaded;
  const bool has_plugin = FindPlugin(pid, &loaded);
  std::string reply;
  const bool pipe = has_plugin && PipeRequest(pid, "ping", 1000, &reply, &error);
  const bf6d::KnownBuild* build = BuildOfProcess(pid);
  WindowInfo window;
  const bool has_window = FindMainWindow(pid, &window);
  Reply out;
  out.Bool("ok", true)
      .Bool("running", true)
      .U64("pid", pid)
      .Str("exe", Narrow(ProcessImagePath(pid)))
      .Bool("supported", build != nullptr)
      .Str("build", build ? build->version : "unknown")
      .Bool("loaded", has_plugin)
      .Bool("pipe", pipe)
      .Bool("window", has_window);
  if (has_plugin) out.Str("module", Narrow(loaded.path));
  if (has_window) out.Str("title", Narrow(window.title));
  return Print(out.Done());
}

// Quotes one argument the way CommandLineToArgvW and the C runtime split a command line.
std::wstring QuoteArgument(const std::wstring& arg) {
  if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
  std::wstring out = L"\"";
  for (size_t i = 0;; ++i) {
    size_t backslashes = 0;
    while (i < arg.size() && arg[i] == L'\\') {
      ++i;
      ++backslashes;
    }
    if (i == arg.size()) {
      out.append(backslashes * 2, L'\\');  // they precede the closing quote
      break;
    }
    if (arg[i] == L'"') {
      out.append(backslashes * 2 + 1, L'\\');
    } else {
      out.append(backslashes, L'\\');
    }
    out.push_back(arg[i]);
  }
  out.push_back(L'"');
  return out;
}

int Launch(const Args& args) {
  const std::wstring exe = FullPath(args.Get(L"--exe"));
  if (args.Get(L"--exe").empty() || GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
    return Fail("executable not found; pass --exe <path>");
  }
  const std::wstring cwd = args.options.count(L"--cwd") ? FullPath(args.Get(L"--cwd")) : DirectoryOf(exe);
  const bool wait_for_window = args.options.count(L"--wait-window") != 0;
  uint64_t wait_seconds = 0;
  if (wait_for_window &&
      (!args.GetNumber(L"--wait-window", 0, &wait_seconds) || wait_seconds == 0 || wait_seconds > 3600)) {
    return Fail("--wait-window takes 1..3600 seconds");
  }
  std::wstring command = QuoteArgument(exe);
  for (const auto& extra : args.rest) command += L" " + QuoteArgument(extra);

  // An executable flagged "Run as administrator" in its compatibility properties cannot be
  // started from an unelevated session without a prompt. Windows' RunAsInvoker layer starts
  // it with the caller's rights for this one launch; the flag itself is left alone. The tool,
  // the plugin and the game have to run at the same integrity level anyway, or injection,
  // the command pipe and synthetic input are all refused.
  if (args.Has(L"--as-invoker")) SetEnvironmentVariableW(L"__COMPAT_LAYER", L"RunAsInvoker");

  // The target gets no standard handles and no console of ours. By default Windows copies
  // this tool's standard handles into a child, and then a caller that captures bf6d's output
  // stays blocked on that pipe until the target exits, which for a game is the whole session.
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  startup.dwFlags = STARTF_USESTDHANDLES;
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr,
                      cwd.c_str(), &startup, &process)) {
    const DWORD code = GetLastError();
    if (code == ERROR_ELEVATION_REQUIRED) {
      return Fail("the executable is set to run as administrator (error 740); pass --as-invoker "
                  "to start it without elevation");
    }
    return Fail("cannot start the executable (error " + std::to_string(code) + ")");
  }
  CloseHandle(process.hThread);
  const DWORD launched_pid = process.dwProcessId;
  if (!wait_for_window) {
    CloseHandle(process.hProcess);
    return Print(Reply().Bool("ok", true).U64("pid", launched_pid).Str("exe", Narrow(exe)).Done());
  }

  // Wait here, holding the process handle, so that a target which quits early can be
  // reported with its exit code, its lifetime and whatever it started on the way out.
  //
  // Some targets hand over: the first process starts a second one and exits (the campaign
  // executable does, with exit code 0x1337 after about three seconds). Then the second
  // process is the one to wait for, and the one whose pid is reported.
  const ULONGLONG started = GetTickCount64();
  const ULONGLONG deadline = started + wait_seconds * 1000;
  const auto json_list = [](const std::vector<std::string>& items) {
    std::string list = "[";
    for (const auto& item : items) {
      if (list.size() > 1) list.push_back(',');
      list += "\"" + bf6d::protocol::Escape(item) + "\"";
    }
    return list + "]";
  };
  const std::wstring exe_name = exe.substr(exe.find_last_of(L"\\/") + 1);
  HANDLE current = process.hProcess;
  DWORD pid = launched_pid;
  ULONGLONG current_started = started;
  std::vector<std::string> handovers;
  std::vector<ProcessEntry> children;
  const auto finish = [&](Reply& reply) {
    CloseHandle(current);
    reply.U64("pid", pid).U64("launched_pid", launched_pid).Raw("handovers", json_list(handovers));
    std::vector<std::string> names;
    for (const auto& child : children) {
      names.push_back(Narrow(child.name) + " (pid " + std::to_string(child.pid) + ")");
    }
    reply.Raw("children", json_list(names));
    return Print(reply.Done());
  };
  for (;;) {
    WindowInfo window;
    if (FindMainWindow(pid, &window) && window.client.right - window.client.left >= 320) {
      Reply reply;
      reply.Bool("ok", true)
          .Str("exe", Narrow(exe))
          .Str("title", Narrow(window.title))
          .U64("width", static_cast<uint64_t>(window.client.right - window.client.left))
          .U64("height", static_cast<uint64_t>(window.client.bottom - window.client.top))
          .U64("waited_ms", GetTickCount64() - started);
      return finish(reply);
    }
    const bool exited = WaitForSingleObject(current, 200) == WAIT_OBJECT_0;
    // A process keeps its parent's id after the parent is gone, so this still finds what
    // the process started in its last moments.
    children = ChildProcesses(pid);
    if (exited) {
      DWORD exit_code = 0;
      GetExitCodeProcess(current, &exit_code);
      const ULONGLONG ran = GetTickCount64() - current_started;
      char text[200];

      // Prefer a successor with the same file name; otherwise any child that is still alive.
      HANDLE next = nullptr;
      DWORD next_pid = 0;
      for (int pass = 0; pass < 2 && !next; ++pass) {
        for (const auto& child : children) {
          if (pass == 0 && _wcsicmp(child.name.c_str(), exe_name.c_str()) != 0) continue;
          const HANDLE handle =
              OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, child.pid);
          if (!handle) continue;
          if (WaitForSingleObject(handle, 0) == WAIT_TIMEOUT || pass == 0) {
            next = handle;
            next_pid = child.pid;
            break;
          }
          CloseHandle(handle);
        }
      }
      if (next) {
        sprintf_s(text, "pid %lu exited with exit code %lu (0x%lX) after %.1f s and handed over to pid %lu",
                  pid, exit_code, exit_code, static_cast<double>(ran) / 1000.0, next_pid);
        handovers.push_back(text);
        CloseHandle(current);
        current = next;
        pid = next_pid;
        current_started = GetTickCount64();
        children.clear();
        continue;
      }
      sprintf_s(text, "the process exited with exit code %lu (0x%lX) after %.1f s before showing a window",
                exit_code, exit_code, static_cast<double>(ran) / 1000.0);
      Reply reply;
      reply.Bool("ok", false).Str("error", text).U64("exit_code", exit_code).U64("ran_ms", ran);
      return finish(reply);
    }
    if (GetTickCount64() > deadline) {
      Reply reply;
      reply.Bool("ok", false).Str("error", "no window appeared in " + std::to_string(wait_seconds) +
                                               " s; the process is still running");
      return finish(reply);
    }
  }
}

std::string WindowJson(const WindowInfo& w) {
  return Reply()
      .Bool("ok", true)
      .Addr("hwnd", reinterpret_cast<uintptr_t>(w.hwnd))
      .Str("title", Narrow(w.title))
      .U64("width", static_cast<uint64_t>(w.client.right - w.client.left))
      .U64("height", static_cast<uint64_t>(w.client.bottom - w.client.top))
      .Bool("foreground", GetForegroundWindow() == w.hwnd)
      .Done();
}

int WaitWindow(const Args& args, DWORD pid) {
  uint64_t seconds = 0;
  if (!args.GetNumber(L"--timeout", 120, &seconds)) return Fail("bad --timeout");
  const ULONGLONG deadline = GetTickCount64() + seconds * 1000;
  for (;;) {
    WindowInfo window;
    if (FindMainWindow(pid, &window) && window.client.right - window.client.left >= 320) {
      return Print(WindowJson(window));
    }
    if (!ProcessRunning(pid)) return Fail("the process exited before showing a window");
    if (GetTickCount64() > deadline) return Fail("no window appeared in time");
    Sleep(250);
  }
}

int Close(const Args& args, DWORD pid) {
  uint64_t seconds = 0;
  if (!args.GetNumber(L"--timeout", 20, &seconds)) return Fail("bad --timeout");
  const HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid);
  if (!process) return Fail("cannot open process (error " + std::to_string(GetLastError()) + ")");
  WindowInfo window;
  if (FindMainWindow(pid, &window)) PostMessageW(window.hwnd, WM_CLOSE, 0, 0);
  bool exited = WaitForSingleObject(process, static_cast<DWORD>(seconds * 1000)) == WAIT_OBJECT_0;
  bool killed = false;
  if (!exited && args.Has(L"--kill")) {
    killed = TerminateProcess(process, 1) != 0;
    exited = killed && WaitForSingleObject(process, 10000) == WAIT_OBJECT_0;
  }
  CloseHandle(process);
  if (!exited) return Fail("the process is still running (pass --kill to terminate it)");
  return Print(Reply().Bool("ok", true).Bool("exited", true).Bool("killed", killed).Done());
}

int Shot(const Args& args, DWORD pid) {
  const std::wstring out = args.Get(L"--out");
  if (out.empty()) return Fail("pass --out <file.png>");
  uint64_t max_width = 0;
  if (!args.GetNumber(L"--max-width", 0, &max_width) || max_width > 16384) return Fail("bad --max-width");
  WindowInfo window;
  if (!FindMainWindow(pid, &window)) return Fail("the process has no visible window");
  CaptureResult result;
  std::string error;
  const std::wstring path = FullPath(out);
  if (!CaptureWindowPng(window.hwnd, path, static_cast<int>(max_width), args.Has(L"--screen"), &result,
                        &error)) {
    return Fail(error);
  }
  return Print(Reply()
                   .Bool("ok", true)
                   .Str("file", Narrow(path))
                   .U64("width", static_cast<uint64_t>(result.width))
                   .U64("height", static_cast<uint64_t>(result.height))
                   .Str("source", result.from_screen ? "screen" : "window")
                   .Done());
}

int Input(const Args& args, DWORD pid) {
  WindowInfo window;
  if (!FindMainWindow(pid, &window)) return Fail("the process has no visible window");
  if (!FocusWindow(window.hwnd)) return Fail("could not bring the window to the foreground");
  if (args.verb == L"focus") return Print(WindowJson(window));
  Sleep(80);

  std::string error;
  if (args.verb == L"key") {
    if (args.rest.empty()) return Fail("usage: bf6d key <name>... [--hold ms] [--gap ms]");
    uint64_t hold = 0;
    uint64_t gap = 0;
    if (!args.GetNumber(L"--hold", 70, &hold) || hold > 60000) return Fail("bad --hold");
    if (!args.GetNumber(L"--gap", 150, &gap) || gap > 60000) return Fail("bad --gap");
    for (size_t i = 0; i < args.rest.size(); ++i) {
      if (i) Sleep(static_cast<DWORD>(gap));
      if (!SendKey(args.rest[i], static_cast<DWORD>(hold), &error)) {
        return Fail(error + ": " + Narrow(args.rest[i]));
      }
    }
    return Print(Reply().Bool("ok", true).U64("keys", args.rest.size()).Done());
  }
  if (args.verb == L"type") {
    if (args.rest.size() != 1) return Fail("usage: bf6d type <text>");
    SendText(args.rest[0]);
    return Print(Reply().Bool("ok", true).U64("chars", args.rest[0].size()).Done());
  }
  if (args.verb == L"click") {
    uint64_t x = 0;
    uint64_t y = 0;
    if (args.rest.size() != 2 || !bf6d::protocol::ParseU64(Narrow(args.rest[0]), &x) ||
        !bf6d::protocol::ParseU64(Narrow(args.rest[1]), &y) || x > 100000 || y > 100000) {
      return Fail("usage: bf6d click <x> <y> [--right] [--no-click]   (client-area pixels)");
    }
    if (!SendPointer(window.hwnd, static_cast<int>(x), static_cast<int>(y), !args.Has(L"--no-click"),
                     args.Has(L"--right"))) {
      return Fail("could not move the pointer");
    }
    return Print(Reply().Bool("ok", true).U64("x", x).U64("y", y).Done());
  }
  return Fail("unknown input verb");
}

// Rebuilds one request line from argv, quoting what the plugin's tokenizer would split.
std::string JoinCommand(const std::vector<std::wstring>& parts) {
  std::string line;
  for (const auto& wide : parts) {
    const std::string part = Narrow(wide);
    if (!line.empty()) line.push_back(' ');
    if (!part.empty() && part.find_first_of(" \t\"\\") == std::string::npos) {
      line += part;
      continue;
    }
    line.push_back('"');
    for (const char c : part) {
      if (c == '"' || c == '\\') line.push_back('\\');
      line.push_back(c);
    }
    line.push_back('"');
  }
  return line;
}

int Help() {
  std::puts(
      "bf6d <verb> [options]      target: --pid N, or the one running --name (default bf6.exe)\n"
      "\n"
      "  status                              is the game running, is the plugin loaded\n"
      "  launch --exe <path> [--cwd <dir>] [--as-invoker] [--wait-window s] [-- args...]\n"
      "                                      start an executable, print its pid; --as-invoker\n"
      "                                      declines a 'Run as administrator' flag;\n"
      "                                      --wait-window also waits for its main window and\n"
      "                                      reports the exit code if it quits first\n"
      "  wait-window [--timeout s]           wait for the main window\n"
      "  inject --dll <path> [--tag t]       load a private copy of the plugin (--beside: next to\n"
      "                                      a copy that stayed loaded and does not answer)\n"
      "  eject                               unload the plugin, leave the game running\n"
      "  reload --dll <path>                 eject if loaded, then inject\n"
      "  cmd <command...> [--timeout ms]     send one command to the plugin, print the reply\n"
      "  map <mission> | map list            load another of the campaign's maps (number or name):\n"
      "                                      the director leaves, the game loads it, the director\n"
      "                                      comes back; each map has its own film [--dll <path>]\n"
      "  shot --out <png> [--max-width n] [--screen]\n"
      "  focus | key <name>... [--hold ms] [--gap ms] | type <text> | click <x> <y> [--right]\n"
      "  close [--timeout s] [--kill]        ask the game to close; --kill ends it if it does not\n"
      "\n"
      "Plugin commands (through cmd): ping, info, mods, r <addr> <len>, w <addr> <hex>,\n"
      "  str <addr> [max], q <addr>, scan <pattern> [section] [max],\n"
      "  find <hex> [max] [align] [rw|private|image|any], log <text>, unload\n"
      "Addresses: 0x1234, exe+0x1234, some.dll+0x10");
  return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  Args args;
  std::string error;
  if (!ParseArgs(argc, argv, &args, &error)) return Fail(error);
  const std::wstring& verb = args.verb;

  if (verb == L"help" || verb == L"--help" || verb == L"-h") return Help();
  if (verb == L"status") return Status(args);
  if (verb == L"launch") return Launch(args);
  if (verb == L"map" && args.rest.size() == 1 && args.rest[0] == L"list") return MapList();

  DWORD pid = 0;
  if (!ResolvePid(args, true, &pid, &error)) return Fail(error);

  if (verb == L"inject") return Inject(args, pid);
  if (verb == L"eject") {
    if (Eject(pid, false, &error) != 0) return Fail(error);
    return Print(Reply().Bool("ok", true).U64("pid", pid).Bool("loaded", false).Done());
  }
  if (verb == L"reload") {
    if (Eject(pid, true, &error) != 0) return Fail(error);
    return Inject(args, pid);
  }
  if (verb == L"cmd") {
    if (args.rest.empty()) return Fail("usage: bf6d cmd <command...>");
    uint64_t timeout = 0;
    if (!args.GetNumber(L"--timeout", 30000, &timeout) || timeout > 600000) return Fail("bad --timeout");
    std::string reply;
    if (!PipeRequest(pid, JoinCommand(args.rest), static_cast<DWORD>(timeout), &reply, &error)) {
      return Fail(error);
    }
    return Print(reply);
  }
  if (verb == L"map") return Map(args, pid);
  if (verb == L"wait-window") return WaitWindow(args, pid);
  if (verb == L"close") return Close(args, pid);
  if (verb == L"shot") return Shot(args, pid);
  if (verb == L"focus" || verb == L"key" || verb == L"type" || verb == L"click") return Input(args, pid);
  return Fail("unknown verb: " + Narrow(verb));
}
