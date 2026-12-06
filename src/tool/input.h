#pragma once

// Synthetic keyboard and mouse input for driving menus during an unattended live session.

#include <windows.h>

#include <string>

namespace bf6d::tool {

// Brings the window to the foreground. Input goes to whatever has focus, so every input verb
// calls this first.
bool FocusWindow(HWND hwnd);

// Presses a named key ("enter", "esc", "f5", "w", "7", ...) for `hold_ms`.
bool SendKey(const std::wstring& name, DWORD hold_ms, std::string* error);

// Types text as Unicode characters.
void SendText(const std::wstring& text);

// Moves the pointer to a client-area position of `hwnd` and optionally clicks there.
bool SendPointer(HWND hwnd, int x, int y, bool click, bool right_button);

}  // namespace bf6d::tool
