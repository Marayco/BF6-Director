#include "tool/input.h"

#include <cwctype>

namespace bf6d::tool {
namespace {

struct NamedKey {
  const wchar_t* name;
  WORD vk;
  bool extended;
};

constexpr NamedKey kKeys[] = {
    {L"enter", VK_RETURN, false}, {L"esc", VK_ESCAPE, false},   {L"space", VK_SPACE, false},
    {L"tab", VK_TAB, false},      {L"backspace", VK_BACK, false}, {L"shift", VK_LSHIFT, false},
    {L"ctrl", VK_LCONTROL, false}, {L"alt", VK_LMENU, false},   {L"up", VK_UP, true},
    {L"down", VK_DOWN, true},     {L"left", VK_LEFT, true},     {L"right", VK_RIGHT, true},
    {L"home", VK_HOME, true},     {L"end", VK_END, true},       {L"pgup", VK_PRIOR, true},
    {L"pgdn", VK_NEXT, true},     {L"ins", VK_INSERT, true},    {L"del", VK_DELETE, true},
};

bool LookupKey(const std::wstring& name, WORD* vk, bool* extended) {
  std::wstring lower;
  for (const wchar_t c : name) lower.push_back(static_cast<wchar_t>(std::towlower(c)));
  for (const NamedKey& key : kKeys) {
    if (lower == key.name) {
      *vk = key.vk;
      *extended = key.extended;
      return true;
    }
  }
  *extended = false;
  if (lower.size() == 1) {
    const wchar_t c = lower[0];
    if (c >= L'a' && c <= L'z') {
      *vk = static_cast<WORD>('A' + (c - L'a'));
      return true;
    }
    if (c >= L'0' && c <= L'9') {
      *vk = static_cast<WORD>(c);
      return true;
    }
  }
  if (lower.size() >= 2 && lower[0] == L'f') {
    const int n = _wtoi(lower.c_str() + 1);
    if (n >= 1 && n <= 12) {
      *vk = static_cast<WORD>(VK_F1 + n - 1);
      return true;
    }
  }
  return false;
}

void SendKeyEvent(WORD vk, bool extended, bool up) {
  INPUT input{};
  input.type = INPUT_KEYBOARD;
  // Scan codes: games that read raw input ignore virtual-key-only events.
  input.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
  input.ki.dwFlags = KEYEVENTF_SCANCODE | (extended ? KEYEVENTF_EXTENDEDKEY : 0) |
                     (up ? KEYEVENTF_KEYUP : 0);
  SendInput(1, &input, sizeof(input));
}

}  // namespace

bool FocusWindow(HWND hwnd) {
  if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
  if (GetForegroundWindow() == hwnd) return true;
  // Windows only lets the foreground thread hand focus over, so borrow its input queue.
  const DWORD self = GetCurrentThreadId();
  const DWORD foreground = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
  const bool attached = foreground && foreground != self && AttachThreadInput(self, foreground, TRUE);
  BringWindowToTop(hwnd);
  SetForegroundWindow(hwnd);
  if (attached) AttachThreadInput(self, foreground, FALSE);
  for (int i = 0; i < 20 && GetForegroundWindow() != hwnd; ++i) Sleep(25);
  return GetForegroundWindow() == hwnd;
}

bool SendKey(const std::wstring& name, DWORD hold_ms, std::string* error) {
  WORD vk = 0;
  bool extended = false;
  if (!LookupKey(name, &vk, &extended)) {
    *error = "unknown key name";
    return false;
  }
  SendKeyEvent(vk, extended, false);
  Sleep(hold_ms);
  SendKeyEvent(vk, extended, true);
  return true;
}

void SendText(const std::wstring& text) {
  for (const wchar_t c : text) {
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wScan = c;
    inputs[0].ki.dwFlags = KEYEVENTF_UNICODE;
    inputs[1] = inputs[0];
    inputs[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
    Sleep(15);
  }
}

bool SendPointer(HWND hwnd, int x, int y, bool click, bool right_button) {
  POINT point{x, y};
  if (!ClientToScreen(hwnd, &point)) return false;
  const int left = GetSystemMetrics(SM_XVIRTUALSCREEN);
  const int top = GetSystemMetrics(SM_YVIRTUALSCREEN);
  const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
  const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
  if (width <= 1 || height <= 1) return false;

  INPUT move{};
  move.type = INPUT_MOUSE;
  move.mi.dx = static_cast<LONG>((static_cast<long long>(point.x - left) * 65535) / (width - 1));
  move.mi.dy = static_cast<LONG>((static_cast<long long>(point.y - top) * 65535) / (height - 1));
  move.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
  SendInput(1, &move, sizeof(move));
  if (!click) return true;

  Sleep(60);
  INPUT button{};
  button.type = INPUT_MOUSE;
  button.mi.dwFlags = right_button ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN;
  SendInput(1, &button, sizeof(button));
  Sleep(60);
  button.mi.dwFlags = right_button ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;
  SendInput(1, &button, sizeof(button));
  return true;
}

}  // namespace bf6d::tool
