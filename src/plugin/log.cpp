#include "plugin/log.h"

#include <windows.h>

#include "plugin/playback_trace.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <process.h>

namespace bf6d::log {
namespace {

std::mutex g_mutex;
HANDLE g_file = INVALID_HANDLE_VALUE;

// The game threads never wait for the disk. Swap buffers under a short
// lock, count dropped samples and bound each session to 64 MiB.
std::atomic<bool> tracing{false};
std::atomic<unsigned> dropped{0};
std::mutex trace_mutex;
char buffers[2][65536];
size_t used = 0;
unsigned active = 0;
HANDLE writer = nullptr;

unsigned __stdcall Drain(void* file) {
  DWORD total = 0;
  for (;;) {
    const bool finishing = !tracing.load();
    unsigned read;
    DWORD size;
    {
      std::lock_guard<std::mutex> lock(trace_mutex);
      read = active;
      active ^= 1;
      size = static_cast<DWORD>(used);
      used = 0;
    }
    DWORD wrote = 0;
    if (size && (!WriteFile(file, buffers[read], size, &wrote, nullptr) || wrote != size)) {
      tracing = false;
      Line("trace: write failed at %lu bytes", total);
      break;
    }
    total += wrote;
    if (finishing) break;
    if (total >= 64 * 1024 * 1024) {
      tracing = false;
      Line("trace: reached session limit");
      break;
    }
    Sleep(25);
  }
  CloseHandle(file);
  return 0;
}

}  // namespace

bool Tracing() { return tracing.load(std::memory_order_relaxed); }

void Trace(const char* format, ...) {
  if (!Tracing()) return;
  LARGE_INTEGER now{};
  QueryPerformanceCounter(&now);
  char message[512];
  va_list args;
  va_start(args, format);
  std::vsnprintf(message, sizeof(message), format, args);
  va_end(args);
  std::unique_lock<std::mutex> lock(trace_mutex, std::try_to_lock);
  if (!lock || sizeof(buffers[0]) - used < 640) {
    ++dropped;
    return;
  }
  const int n = std::snprintf(buffers[active] + used, 640, "%lld %lu %u %s\n",
                              now.QuadPart, GetCurrentThreadId(), dropped.load(), message);
  if (n > 0 && n < 640) used += n;
}

void Open(const std::wstring& path) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_file != INVALID_HANDLE_VALUE) return;
  g_file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                       OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (GetFileAttributesW((path + L".trace").c_str()) == INVALID_FILE_ATTRIBUTES) return;
  const std::wstring name = path + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                            std::to_wstring(GetTickCount64()) + L".trace";
  HANDLE file = CreateFileW(name.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return;
  tracing = true;
  writer = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, Drain, file, 0, nullptr));
  if (!writer) {
    tracing = false;
    CloseHandle(file);
    return;
  }
  LARGE_INTEGER hz{};
  QueryPerformanceFrequency(&hz);
  Trace("start pid=%lu frequency=%lld", GetCurrentProcessId(), hz.QuadPart);
}

namespace {

// The log line of `message`, with its time and the process; its length, or 0.
int Format(const char* message, char (&line)[1200]) {
  SYSTEMTIME t;
  GetLocalTime(&t);
  const int n = std::snprintf(line, sizeof(line), "%04u-%02u-%02uT%02u:%02u:%02u.%03u [pid %lu] %s\r\n", t.wYear,
                              t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
                              GetCurrentProcessId(), message);
  if (n <= 0) return 0;
  return n < static_cast<int>(sizeof(line)) ? n : static_cast<int>(sizeof(line)) - 1;
}

}  // namespace

void Fatal(const char* text) {
  char line[1200];
  const int n = Format(text, line);
  if (n <= 0) return;
  // Taken when it is free, so lines do not mix; written anyway when it is not (this thread may hold
  // it). The file handle is only ever closed at unload, by the thread that serves the pipe.
  std::unique_lock<std::mutex> lock(g_mutex, std::try_to_lock);
  const HANDLE file = g_file;
  if (file == INVALID_HANDLE_VALUE) return;
  DWORD written = 0;
  WriteFile(file, line, static_cast<DWORD>(n), &written, nullptr);
  FlushFileBuffers(file);
}

void Line(const char* format, ...) {
  char message[1024];
  va_list args;
  va_start(args, format);
  std::vsnprintf(message, sizeof(message), format, args);
  va_end(args);

  SYSTEMTIME t;
  GetLocalTime(&t);
  char line[1200];
  const int n = std::snprintf(line, sizeof(line),
                              "%04u-%02u-%02uT%02u:%02u:%02u.%03u [pid %lu] %s\r\n", t.wYear,
                              t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
                              GetCurrentProcessId(), message);
  if (n <= 0) return;

  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_file == INVALID_HANDLE_VALUE) return;
  DWORD written = 0;
  const DWORD size = static_cast<DWORD>(n < static_cast<int>(sizeof(line)) ? n : sizeof(line) - 1);
  WriteFile(g_file, line, size, &written, nullptr);
}

void Close() {
  Trace("close");
  tracing = false;
  if (writer) {
    WaitForSingleObject(writer, INFINITE);
    CloseHandle(writer);
    writer = nullptr;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_file == INVALID_HANDLE_VALUE) return;
  CloseHandle(g_file);
  g_file = INVALID_HANDLE_VALUE;
}

}  // namespace bf6d::log
