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
                                       L"--as-invoker"};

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

int Inject(const Args& args, DWORD pid) {
  ModuleEntry loaded;
  if (FindPlugin(pid, &loaded)) {
    return Fail("plugin is already loaded (" + Narrow(loaded.path) + "); use reload");
  }
  const std::wstring dll = FullPath(args.Get(L"--dll"));
  if (args.Get(L"--dll").empty() || GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
    return Fail("plugin DLL not found; pass --dll <path to bf6director.dll>");
  }

  // The game loads a private copy, so the build output is never locked by a running game
  // and can be rebuilt while the plugin is loaded.
  std::wstring live_dir = args.Get(L"--live-dir");
  if (live_dir.empty()) live_dir = DirectoryOf(DirectoryOf(dll)) + L"\\live";
  live_dir = FullPath(live_dir);
  CreateDirectoryW(live_dir.c_str(), nullptr);
  PruneLiveCopies(live_dir, dll);
  wchar_t name[96];
  swprintf_s(name, L"bf6director-%lu-%llx.dll", pid, GetTickCount64());
  const std::wstring copy = live_dir + L"\\" + name;
  if (!CopyFileW(dll.c_str(), copy.c_str(), FALSE)) {
    return Fail("cannot copy the plugin to " + Narrow(copy) + " (error " +
                std::to_string(GetLastError()) + ")");
  }

  const bf6d::KnownBuild* build = BuildOfProcess(pid);
  std::string error;
  if (!InjectLibrary(pid, copy, &error)) {
    DeleteFileW(copy.c_str());
    return Fail(error);
  }

  // Loaded. Now the plugin either starts answering on its pipe or decides to leave.
  const ULONGLONG deadline = GetTickCount64() + 10000;
  int missing = 0;
  while (GetTickCount64() < deadline) {
    std::string reply;
    if (PipeRequest(pid, "ping", 500, &reply, &error) && reply.rfind("{\"ok\":true", 0) == 0) {
      return Print(Reply()
                       .Bool("ok", true)
                       .U64("pid", pid)
                       .Str("module", Narrow(copy))
                       .Bool("supported", build != nullptr)
                       .Str("build", build ? build->version : "unknown")
                       .Str("log", Narrow(live_dir + L"\\bf6director.log"))
                       .Done());
    }
    if (!ProcessRunning(pid)) return Fail("the process exited during injection");
    missing = FindPlugin(pid, nullptr) ? 0 : missing + 1;
    if (missing >= 3) {
      DeleteFileW(copy.c_str());
      const std::string log = Narrow(live_dir + L"\\bf6director.log");
      return Fail(build ? "the plugin unloaded itself during startup; see " + log
                        : "unsupported executable: the plugin refused this process and "
                          "unloaded itself; see " + log);
    }
    Sleep(50);
  }
  return Fail("the plugin loaded but its command pipe never answered");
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
      "  inject --dll <path>                 load a private copy of the plugin\n"
      "  eject                               unload the plugin, leave the game running\n"
      "  reload --dll <path>                 eject if loaded, then inject\n"
      "  cmd <command...> [--timeout ms]     send one command to the plugin, print the reply\n"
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
  if (verb == L"wait-window") return WaitWindow(args, pid);
  if (verb == L"close") return Close(args, pid);
  if (verb == L"shot") return Shot(args, pid);
  if (verb == L"focus" || verb == L"key" || verb == L"type" || verb == L"click") return Input(args, pid);
  return Fail("unknown verb: " + Narrow(verb));
}
