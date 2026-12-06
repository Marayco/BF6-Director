#include "tool/process.h"

#include <tlhelp32.h>

#include <algorithm>
#include <cwctype>

namespace bf6d::tool {
namespace {

bool EqualNoCase(const std::wstring& a, const std::wstring& b) {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(),
                    [](wchar_t x, wchar_t y) { return std::towlower(x) == std::towlower(y); });
}

struct WindowSearch {
  DWORD pid;
  HWND best;
  long best_area;
};

BOOL CALLBACK EnumProc(HWND hwnd, LPARAM param) {
  auto* search = reinterpret_cast<WindowSearch*>(param);
  DWORD owner_pid = 0;
  GetWindowThreadProcessId(hwnd, &owner_pid);
  if (owner_pid != search->pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER)) return TRUE;
  RECT rect{};
  if (!GetClientRect(hwnd, &rect)) return TRUE;
  const long area = (rect.right - rect.left) * (rect.bottom - rect.top);
  if (area > search->best_area) {
    search->best = hwnd;
    search->best_area = area;
  }
  return TRUE;
}

}  // namespace

std::string Narrow(const std::wstring& wide) {
  if (wide.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                    nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<size_t>(n > 0 ? n : 0), '\0');
  if (n > 0) {
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), n,
                        nullptr, nullptr);
  }
  return out;
}

std::wstring Widen(const std::string& text) {
  if (text.empty()) return {};
  const int n =
      MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(n > 0 ? n : 0), L'\0');
  if (n > 0) {
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
  }
  return out;
}

std::vector<DWORD> FindProcesses(const std::wstring& exe_name) {
  std::vector<DWORD> pids;
  const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return pids;
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL more = Process32FirstW(snap, &entry); more; more = Process32NextW(snap, &entry)) {
    if (EqualNoCase(entry.szExeFile, exe_name)) pids.push_back(entry.th32ProcessID);
  }
  CloseHandle(snap);
  return pids;
}

std::vector<ProcessEntry> ChildProcesses(DWORD parent) {
  std::vector<ProcessEntry> children;
  const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return children;
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL more = Process32FirstW(snap, &entry); more; more = Process32NextW(snap, &entry)) {
    if (entry.th32ParentProcessID == parent) children.push_back({entry.th32ProcessID, entry.szExeFile});
  }
  CloseHandle(snap);
  return children;
}

bool ProcessRunning(DWORD pid) {
  const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (!process) return false;
  const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
  CloseHandle(process);
  return running;
}

std::wstring ProcessImagePath(DWORD pid) {
  const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!process) return {};
  wchar_t path[MAX_PATH * 2]{};
  DWORD size = static_cast<DWORD>(std::size(path));
  const bool ok = QueryFullProcessImageNameW(process, 0, path, &size) != 0;
  CloseHandle(process);
  return ok ? std::wstring(path, size) : std::wstring();
}

bool ListModules(DWORD pid, std::vector<ModuleEntry>* out) {
  out->clear();
  HANDLE snap = INVALID_HANDLE_VALUE;
  // The snapshot fails with ERROR_BAD_LENGTH while the loader is changing the module list.
  for (int attempt = 0; attempt < 20 && snap == INVALID_HANDLE_VALUE; ++attempt) {
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) {
      if (GetLastError() != ERROR_BAD_LENGTH) return false;
      Sleep(10);
    }
  }
  if (snap == INVALID_HANDLE_VALUE) return false;
  MODULEENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL more = Module32FirstW(snap, &entry); more; more = Module32NextW(snap, &entry)) {
    out->push_back({entry.szModule, entry.szExePath, reinterpret_cast<uintptr_t>(entry.modBaseAddr)});
  }
  CloseHandle(snap);
  return true;
}

bool FindPlugin(DWORD pid, ModuleEntry* out) {
  std::vector<ModuleEntry> modules;
  if (!ListModules(pid, &modules)) return false;
  const std::wstring prefix = L"bf6director";
  for (const auto& m : modules) {
    if (m.name.size() >= prefix.size() && EqualNoCase(m.name.substr(0, prefix.size()), prefix)) {
      if (out) *out = m;
      return true;
    }
  }
  return false;
}

bool InjectLibrary(DWORD pid, const std::wstring& dll_path, std::string* error) {
  const HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                                         PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                                     FALSE, pid);
  if (!process) {
    *error = "cannot open process (error " + std::to_string(GetLastError()) + ")";
    return false;
  }
  bool ok = false;
  void* remote = nullptr;
  HANDLE thread = nullptr;
  do {
    BOOL wow64 = FALSE;
    if (IsWow64Process(process, &wow64) && wow64) {
      *error = "target is a 32-bit process";
      break;
    }
    const size_t bytes = (dll_path.size() + 1) * sizeof(wchar_t);
    remote = VirtualAllocEx(process, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote || !WriteProcessMemory(process, remote, dll_path.c_str(), bytes, nullptr)) {
      *error = "cannot write the library path into the process (error " +
               std::to_string(GetLastError()) + ")";
      break;
    }
    // kernel32 is mapped at the same address in every process of a boot session.
    const auto load_library = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    thread = CreateRemoteThread(process, nullptr, 0, load_library, remote, 0, nullptr);
    if (!thread) {
      *error = "cannot start the loader thread (error " + std::to_string(GetLastError()) + ")";
      break;
    }
    if (WaitForSingleObject(thread, 20000) != WAIT_OBJECT_0) {
      *error = "the loader thread did not finish";
      remote = nullptr;  // still in use by the thread; leave it
      break;
    }
    DWORD exit_code = 0;
    if (!GetExitCodeThread(thread, &exit_code) || exit_code == 0) {
      *error = "LoadLibrary failed inside the process";
      break;
    }
    ok = true;
  } while (false);
  if (thread) CloseHandle(thread);
  if (remote) VirtualFreeEx(process, remote, 0, MEM_RELEASE);
  CloseHandle(process);
  return ok;
}

bool FindMainWindow(DWORD pid, WindowInfo* out) {
  WindowSearch search{pid, nullptr, 0};
  EnumWindows(EnumProc, reinterpret_cast<LPARAM>(&search));
  if (!search.best) return false;
  out->hwnd = search.best;
  wchar_t title[256]{};
  const int n = GetWindowTextW(search.best, title, static_cast<int>(std::size(title)));
  out->title.assign(title, static_cast<size_t>(n > 0 ? n : 0));
  RECT rect{};
  GetClientRect(search.best, &rect);
  POINT top_left{rect.left, rect.top};
  POINT bottom_right{rect.right, rect.bottom};
  ClientToScreen(search.best, &top_left);
  ClientToScreen(search.best, &bottom_right);
  out->client = {top_left.x, top_left.y, bottom_right.x, bottom_right.y};
  return true;
}

}  // namespace bf6d::tool
