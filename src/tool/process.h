#pragma once

// Process-side helpers for bf6d: finding the target, loading the plugin into it, and
// locating its window.

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace bf6d::tool {

std::string Narrow(const std::wstring& wide);
std::wstring Widen(const std::string& text);

struct ModuleEntry {
  std::wstring name;
  std::wstring path;
  uintptr_t base{0};
};

struct WindowInfo {
  HWND hwnd{nullptr};
  std::wstring title;
  RECT client{};  // client area in screen coordinates
};

struct ProcessEntry {
  DWORD pid{0};
  std::wstring name;
};

std::vector<DWORD> FindProcesses(const std::wstring& exe_name);

// Processes whose parent is `parent`, as of now.
std::vector<ProcessEntry> ChildProcesses(DWORD parent);
bool ProcessRunning(DWORD pid);
std::wstring ProcessImagePath(DWORD pid);

bool ListModules(DWORD pid, std::vector<ModuleEntry>* out);

// The loaded plugin module, recognised by its file name prefix "bf6director".
bool FindPlugin(DWORD pid, ModuleEntry* out);

// Loads `dll_path` into the process with a remote LoadLibraryW call.
bool InjectLibrary(DWORD pid, const std::wstring& dll_path, std::string* error);

// The largest visible, unowned top-level window of the process.
bool FindMainWindow(DWORD pid, WindowInfo* out);

}  // namespace bf6d::tool
