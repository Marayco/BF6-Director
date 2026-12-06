#pragma once

// Append-only text log beside the injected DLL. Safe to call from any thread.

#include <string>

namespace bf6d::log {

void Open(const std::wstring& path);
void Line(const char* format, ...);
void Close();

}  // namespace bf6d::log
