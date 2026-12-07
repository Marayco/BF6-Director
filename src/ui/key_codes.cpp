#include "ui/key_codes.h"

namespace bf6d::ui {
namespace {

struct Pair {
  int vk;
  ImGuiKey key;
};

// Letters, digits, the F keys and the number pad come in runs and are added below.
const Pair kPairs[] = {
    {0x08, ImGuiKey_Backspace},    {0x09, ImGuiKey_Tab},          {0x0D, ImGuiKey_Enter},
    {0x13, ImGuiKey_Pause},        {0x14, ImGuiKey_CapsLock},     {0x1B, ImGuiKey_Escape},
    {0x20, ImGuiKey_Space},        {0x21, ImGuiKey_PageUp},       {0x22, ImGuiKey_PageDown},
    {0x23, ImGuiKey_End},          {0x24, ImGuiKey_Home},         {0x25, ImGuiKey_LeftArrow},
    {0x26, ImGuiKey_UpArrow},      {0x27, ImGuiKey_RightArrow},   {0x28, ImGuiKey_DownArrow},
    {0x2C, ImGuiKey_PrintScreen},  {0x2D, ImGuiKey_Insert},       {0x2E, ImGuiKey_Delete},
    {0x5B, ImGuiKey_LeftSuper},    {0x5C, ImGuiKey_RightSuper},   {0x5D, ImGuiKey_Menu},
    {0x6A, ImGuiKey_KeypadMultiply}, {0x6B, ImGuiKey_KeypadAdd},  {0x6D, ImGuiKey_KeypadSubtract},
    {0x6E, ImGuiKey_KeypadDecimal}, {0x6F, ImGuiKey_KeypadDivide}, {0x90, ImGuiKey_NumLock},
    {0x91, ImGuiKey_ScrollLock},   {0xA0, ImGuiKey_LeftShift},    {0xA1, ImGuiKey_RightShift},
    {0xA2, ImGuiKey_LeftCtrl},     {0xA3, ImGuiKey_RightCtrl},    {0xA4, ImGuiKey_LeftAlt},
    {0xA5, ImGuiKey_RightAlt},     {0xBA, ImGuiKey_Semicolon},    {0xBB, ImGuiKey_Equal},
    {0xBC, ImGuiKey_Comma},        {0xBD, ImGuiKey_Minus},        {0xBE, ImGuiKey_Period},
    {0xBF, ImGuiKey_Slash},        {0xC0, ImGuiKey_GraveAccent},  {0xDB, ImGuiKey_LeftBracket},
    {0xDC, ImGuiKey_Backslash},    {0xDD, ImGuiKey_RightBracket}, {0xDE, ImGuiKey_Apostrophe},
};

struct Table {
  ImGuiKey of_vk[256] = {};
  int vks[256] = {};
  int count = 0;

  Table() {
    for (int i = 0; i < 256; ++i) of_vk[i] = ImGuiKey_None;
    for (const Pair& pair : kPairs) Add(pair.vk, pair.key);
    for (int i = 0; i < 26; ++i) Add('A' + i, static_cast<ImGuiKey>(ImGuiKey_A + i));
    for (int i = 0; i < 10; ++i) Add('0' + i, static_cast<ImGuiKey>(ImGuiKey_0 + i));
    for (int i = 0; i < 10; ++i) Add(0x60 + i, static_cast<ImGuiKey>(ImGuiKey_Keypad0 + i));
    for (int i = 0; i < 12; ++i) Add(0x70 + i, static_cast<ImGuiKey>(ImGuiKey_F1 + i));
  }

  void Add(int vk, ImGuiKey key) {
    of_vk[vk] = key;
    vks[count++] = vk;
  }
};

const Table& Keys() {
  static const Table table;
  return table;
}

}  // namespace

ImGuiKey ImGuiKeyOfVk(int vk) {
  switch (vk) {
    case 0x10:   // Shift, Ctrl and Alt without a side
      return ImGuiKey_LeftShift;
    case 0x11:
      return ImGuiKey_LeftCtrl;
    case 0x12:
      return ImGuiKey_LeftAlt;
    default:
      return vk > 0 && vk < 256 ? Keys().of_vk[vk] : ImGuiKey_None;
  }
}

int VkOfImGuiKey(ImGuiKey key) {
  switch (key) {
    case ImGuiKey_None:
      return 0;
    case ImGuiKey_LeftShift:
    case ImGuiKey_RightShift:
      return 0x10;
    case ImGuiKey_LeftCtrl:
    case ImGuiKey_RightCtrl:
      return 0x11;
    case ImGuiKey_LeftAlt:
    case ImGuiKey_RightAlt:
      return 0x12;
    default:
      break;
  }
  const Table& table = Keys();
  for (int i = 0; i < table.count; ++i) {
    if (table.of_vk[table.vks[i]] == key) return table.vks[i];
  }
  return 0;
}

const int* ImGuiVks(int* count) {
  *count = Keys().count;
  return Keys().vks;
}

int ImGuiMouseButtonOfVk(int vk) {
  switch (vk) {
    case 0x04:
      return 2;
    case 0x05:
      return 3;
    case 0x06:
      return 4;
    default:
      return -1;
  }
}

}  // namespace bf6d::ui
