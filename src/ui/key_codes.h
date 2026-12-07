#pragma once

// Keys by two names: Windows' virtual-key codes, which the keymap (core/keymap.h) and the
// host read the keyboard with, and Dear ImGui's, which the editor's actions are pressed with.

#include "imgui.h"

namespace bf6d::ui {

// Dear ImGui's key for a virtual-key code; ImGuiKey_None for one it has no key for (the mouse
// buttons, F13 and above). The generic modifier codes (Ctrl, Shift, Alt) give the left one.
ImGuiKey ImGuiKeyOfVk(int vk);

// The virtual-key code of a Dear ImGui key; 0 for none. The left and right modifiers give the
// generic code (Ctrl 0x11, Shift 0x10, Alt 0x12), as the keymap keeps them.
int VkOfImGuiKey(ImGuiKey key);

// Every virtual-key code that has a Dear ImGui key, in one list, for a host that reads them.
// `count` is set to its length.
const int* ImGuiVks(int* count);

// The Dear ImGui mouse button of a chord's mouse key (middle 2, side buttons 3 and 4); -1 for a
// key that is no mouse button.
int ImGuiMouseButtonOfVk(int vk);

}  // namespace bf6d::ui
