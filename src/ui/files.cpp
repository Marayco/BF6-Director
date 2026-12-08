#include "ui/files.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <ctime>

namespace bf6d::ui {
namespace {

std::wstring Wide(const std::string& text) {
  if (text.empty()) return {};
  const int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(std::max(0, count)), L'\0');
  if (count > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), count);
  return out;
}

std::string Narrow(const std::wstring& text) {
  if (text.empty()) return {};
  const int count =
      WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<size_t>(std::max(0, count)), '\0');
  if (count > 0) {
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), count, nullptr, nullptr);
  }
  return out;
}

std::string SystemMessage(DWORD code) {
  wchar_t* text = nullptr;
  const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                          FORMAT_MESSAGE_IGNORE_INSERTS,
                                      nullptr, code, 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
  std::wstring message = length && text ? std::wstring(text, length) : std::wstring();
  if (text) LocalFree(text);
  while (!message.empty() && (message.back() == L'\n' || message.back() == L'\r' || message.back() == L'.')) {
    message.pop_back();
  }
  return message.empty() ? "Windows error " + std::to_string(code) : Narrow(message);
}

bool MakeFolder(const std::wstring& folder) {
  if (CreateDirectoryW(folder.c_str(), nullptr)) return true;
  return GetLastError() == ERROR_ALREADY_EXISTS;
}

// Seconds since 1970 from a FILETIME (100 ns steps since 1601).
int64_t UnixSeconds(const FILETIME& time) {
  const uint64_t ticks = (static_cast<uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
  return static_cast<int64_t>(ticks / 10000000ull) - 11644473600ll;
}

}  // namespace

std::string HomeFolder() {
  // Asked once: the answer does not change while the game runs.
  static const std::string home = [] {
    PWSTR documents = nullptr;
    std::wstring folder;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_CREATE, nullptr, &documents)) && documents) {
      folder = std::wstring(documents) + L"\\BF6 Director";
    }
    if (documents) CoTaskMemFree(documents);
    if (folder.empty() || !MakeFolder(folder)) return std::string();
    return Narrow(folder);
  }();
  return home;
}

std::string FilmsFolder() {
  const std::string home = HomeFolder();
  if (home.empty()) return {};
  const std::string films = home + "\\Films";
  return MakeFolder(Wide(films)) ? films : std::string();
}

std::string StillsFolder() {
  const std::string home = HomeFolder();
  if (home.empty()) return {};
  const std::string stills = home + "\\Stills";
  return MakeFolder(Wide(stills)) ? stills : std::string();
}

std::string VideosFolder() {
  const std::string home = HomeFolder();
  if (home.empty()) return {};
  const std::string videos = home + "\\Videos";
  return MakeFolder(Wide(videos)) ? videos : std::string();
}

bool ReadText(const std::string& path, std::string* text, std::string* error) {
  const HANDLE file = CreateFileW(Wide(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    *error = SystemMessage(GetLastError());
    return false;
  }
  LARGE_INTEGER size{};
  bool ok = GetFileSizeEx(file, &size) != FALSE;
  constexpr LONGLONG kMostBytes = 64ll << 20;   // no film comes near this; anything larger is not one
  if (ok && size.QuadPart > kMostBytes) {
    CloseHandle(file);
    *error = "The file is too large to be a film";
    return false;
  }
  std::string out(ok ? static_cast<size_t>(size.QuadPart) : 0, '\0');
  DWORD read = 0;
  if (ok && !out.empty()) ok = ReadFile(file, out.data(), static_cast<DWORD>(out.size()), &read, nullptr) != FALSE;
  const DWORD code = GetLastError();
  CloseHandle(file);
  if (!ok || read != out.size()) {
    *error = ok ? "The file changed while it was read" : SystemMessage(code);
    return false;
  }
  *text = std::move(out);
  return true;
}

bool WriteText(const std::string& path, const std::string& text, std::string* error) {
  const std::wstring target = Wide(path);
  const std::wstring temporary = target + L".saving";
  const HANDLE file =
      CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    *error = SystemMessage(GetLastError());
    return false;
  }
  DWORD written = 0;
  bool ok = text.empty() || WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) != FALSE;
  ok = ok && written == text.size() && FlushFileBuffers(file) != FALSE;
  const DWORD code = GetLastError();
  CloseHandle(file);
  if (ok) ok = MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
  if (!ok) {
    *error = SystemMessage(code != 0 ? code : GetLastError());
    DeleteFileW(temporary.c_str());
    return false;
  }
  return true;
}

bool FileExists(const std::string& path) {
  const DWORD attributes = GetFileAttributesW(Wide(path).c_str());
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::vector<SavedFilm> SavedFilms() {
  std::vector<SavedFilm> films;
  const std::string folder = FilmsFolder();
  if (folder.empty()) return films;
  WIN32_FIND_DATAW found{};
  const std::wstring pattern = Wide(folder) + L"\\*" + Wide(kFilmExtension);
  const HANDLE search = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &found, FindExSearchNameMatch, nullptr, 0);
  if (search == INVALID_HANDLE_VALUE) return films;
  const size_t extension = sizeof(kFilmExtension) - 1;
  do {
    if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    const std::string name = Narrow(found.cFileName);
    if (name.size() <= extension) continue;
    SavedFilm film;
    film.name = name.substr(0, name.size() - extension);
    film.path = folder + "\\" + name;
    film.modified = UnixSeconds(found.ftLastWriteTime);
    films.push_back(std::move(film));
  } while (FindNextFileW(search, &found));
  FindClose(search);
  std::sort(films.begin(), films.end(), [](const SavedFilm& a, const SavedFilm& b) { return a.modified > b.modified; });
  return films;
}

std::string WhenText(int64_t seconds) {
  const std::time_t at = static_cast<std::time_t>(seconds);
  const std::time_t now = std::time(nullptr);
  std::tm when{};
  std::tm today{};
  if (localtime_s(&when, &at) != 0 || localtime_s(&today, &now) != 0) return {};
  char text[48];
  // The day before today, counted on the calendar rather than as 24 hours back.
  std::tm yesterday = today;
  yesterday.tm_mday -= 1;
  std::mktime(&yesterday);
  if (when.tm_year == today.tm_year && when.tm_yday == today.tm_yday) {
    std::snprintf(text, sizeof(text), "Today %02d:%02d", when.tm_hour, when.tm_min);
  } else if (when.tm_year == yesterday.tm_year && when.tm_yday == yesterday.tm_yday) {
    std::snprintf(text, sizeof(text), "Yesterday %02d:%02d", when.tm_hour, when.tm_min);
  } else {
    static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    std::snprintf(text, sizeof(text), "%d %s %d", when.tm_mday, kMonths[when.tm_mon % 12], when.tm_year + 1900);
  }
  return text;
}

bool ShowFolder(const std::string& folder, std::string* error) {
  wchar_t windows[MAX_PATH] = {};
  if (!GetWindowsDirectoryW(windows, MAX_PATH)) {
    *error = SystemMessage(GetLastError());
    return false;
  }
  const std::wstring program = std::wstring(windows) + L"\\explorer.exe";
  std::wstring line = L"\"" + program + L"\" \"" + Wide(folder) + L"\"";
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
    *error = SystemMessage(GetLastError());
    return false;
  }
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return true;
}

bool ProcessRunning(uint32_t pid) {
  const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (!process) return false;
  const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
  CloseHandle(process);
  return running;
}

}  // namespace bf6d::ui
