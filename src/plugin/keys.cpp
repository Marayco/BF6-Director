#include "plugin/keys.h"

#include <windows.h>

#include <atomic>
#include <mutex>

#include "core/chord_reader.h"
#include "core/director_keys.h"
#include "plugin/log.h"
#include "ui/files.h"

namespace bf6d::keys {
namespace {

std::mutex g_mutex;                    // g_settings, g_path, g_problem
Settings g_settings;
std::string g_path;
std::string g_problem;
bool g_unreadable = false;             // the file was there and could not be read
std::atomic<uint64_t> g_revision{1};
std::atomic<float> g_interface_size{1.0f};   // g_settings.interface_size, for a reader on every frame
std::mutex g_file_mutex;               // one writer of the file at a time

std::mutex g_capture_mutex;            // the reader and the time of the last poll
ChordReader g_reader;
ULONGLONG g_last_poll = 0;
std::atomic<ULONGLONG> g_capture_until{0};
// A wait that has not been polled for this long is over: the next poll starts a new one, and
// the director's keys work again.
constexpr ULONGLONG kCaptureRestMs = 400;

bool InFront() {
  const HWND front = GetForegroundWindow();
  if (!front) return false;
  DWORD pid = 0;
  GetWindowThreadProcessId(front, &pid);
  return pid == GetCurrentProcessId();
}

std::wstring Wide(const std::string& text) {
  const int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  std::wstring wide(static_cast<size_t>(count > 0 ? count : 0), L'\0');
  if (count > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), count);
  return wide;
}

}  // namespace

void Load() {
  const std::string home = ui::HomeFolder();
  const std::string path = home.empty() ? std::string() : home + "\\settings.json";
  Settings settings;
  std::string problem;
  bool unreadable = false;
  if (path.empty()) {
    problem = "Windows did not say where Documents is";
  } else if (ui::FileExists(path)) {
    std::string text;
    if (!ui::ReadText(path, &text, &problem) || !SettingsFromText(text, &settings, &problem)) unreadable = true;
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_settings = settings;
    g_path = path;
    g_problem = problem;
    g_unreadable = unreadable;
    g_interface_size.store(settings.interface_size);
  }
  g_revision.fetch_add(1);
  if (problem.empty()) {
    log::Line("keys: settings from %s", path.c_str());
  } else {
    log::Line("keys: the default keys; %s (%s)", problem.c_str(), path.c_str());
  }
}

Settings Get() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_settings;
}

uint64_t Revision() { return g_revision.load(); }

float InterfaceSize() { return g_interface_size.load(); }

bool Set(const Settings& settings, std::string* error) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_settings = settings;
    g_interface_size.store(settings.interface_size);
  }
  g_revision.fetch_add(1);
  std::lock_guard<std::mutex> file(g_file_mutex);
  // What is written is what is there by now, so a later change is never overwritten by an
  // earlier one.
  Settings now;
  std::string path;
  bool unreadable = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    now = g_settings;
    path = g_path;
    unreadable = g_unreadable;
    g_unreadable = false;
  }
  if (path.empty()) {
    *error = "the keys are kept until the game closes: Windows did not say where Documents is";
    return false;
  }
  if (unreadable) {
    // A file that could not be read is kept beside the new one, for whoever wants it back.
    const std::wstring from = Wide(path);
    const std::wstring to = from + L".unreadable";
    if (CopyFileW(from.c_str(), to.c_str(), FALSE)) log::Line("keys: the old settings are kept as %s.unreadable", path.c_str());
  }
  return ui::WriteText(path, SettingsToText(now), error);
}

std::string Path() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_path;
}

std::string LoadProblem() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_problem;
}

bool WatcherTakes(const Chord& pressed) {
  std::lock_guard<std::mutex> lock(g_mutex);
  const KeyBinding* binding = BindingForPress(g_settings.keys, pressed, false, true);
  return binding && binding->scope == KeyScope::Director;
}

bool PollCapture(Chord* out) {
  const ULONGLONG now = GetTickCount64();
  g_capture_until.store(now + kCaptureRestMs);
  std::lock_guard<std::mutex> lock(g_capture_mutex);
  if (now - g_last_poll > kCaptureRestMs) g_reader.Reset();   // a new wait: first learn what is down
  g_last_poll = now;
  if (!InFront()) {
    g_reader.Reset();
    return false;
  }
  bool down[256] = {};
  for (int key = 1; key < 256; ++key) down[key] = (GetAsyncKeyState(key) & 0x8000) != 0;
  return g_reader.Feed(down, out);
}

bool Capturing() { return GetTickCount64() < g_capture_until.load(); }

}  // namespace bf6d::keys
