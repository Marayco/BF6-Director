#include "plugin/log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace bf6d::log {
namespace {

std::mutex g_mutex;
HANDLE g_file = INVALID_HANDLE_VALUE;

}  // namespace

void Open(const std::wstring& path) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_file != INVALID_HANDLE_VALUE) return;
  g_file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                       OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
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
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_file == INVALID_HANDLE_VALUE) return;
  CloseHandle(g_file);
  g_file = INVALID_HANDLE_VALUE;
}

}  // namespace bf6d::log
