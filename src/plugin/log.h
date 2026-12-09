#pragma once

// Append-only text log beside the injected DLL. Safe to call from any thread.

#include <string>

namespace bf6d::log {

void Open(const std::wstring& path);
void Line(const char* format, ...);
// A line written as the process ends (plugin/last_words.h): it does not wait for the log's lock,
// which the dying thread may hold itself.
void Fatal(const char* text);
void Close();

}  // namespace bf6d::log
