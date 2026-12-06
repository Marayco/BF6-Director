#pragma once

// Window capture to PNG, so a live session can be observed without a person at the screen.

#include <windows.h>

#include <string>

namespace bf6d::tool {

struct CaptureResult {
  int width{0};
  int height{0};
  bool from_screen{false};  // true: copied from the desktop, so the window had to be visible
};

// Captures the client area of `hwnd` to a PNG file. `max_width` > 0 scales the image down.
// `force_screen` copies from the desktop instead of asking the window to render itself.
bool CaptureWindowPng(HWND hwnd, const std::wstring& path, int max_width, bool force_screen,
                      CaptureResult* result, std::string* error);

}  // namespace bf6d::tool
