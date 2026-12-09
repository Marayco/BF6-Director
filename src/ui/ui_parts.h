#pragma once

// Small pieces the editor's panels and its animation browser both draw with.

#include <string>

#include "imgui.h"

namespace bf6d::ui {

// printf into a string, for one number.
std::string Format(const char* format, double value);

// A cue as it is shown: without the long prefix the level's names share, its marks as spaces; an
// animation clip by the last part of its path (director_panels.cpp).
std::string CueTitle(const std::string& name);

// A stock text input on a std::string of up to 255 bytes. True when the text changed.
bool InputString(const char* id, std::string* text, ImGuiInputTextFlags flags = 0);

// A stock text input placed inside a well the editor has drawn: no frame of its own, the text
// centred on the well's height. Pop after the input.
void PushWellStyle(float pad_x, float height);
void PopWellStyle();

// The well that has the keyboard: a rim in the accent.
void FocusRim(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding);

// Faint text that wraps inside `width` from `x`, at `y`, in the current window.
void Note(ImFont* font, float x, float y, float width, const char* text);
// The same in another colour, for a note that must be read.
void Note(ImFont* font, float x, float y, float width, const char* text, ImU32 colour);

}  // namespace bf6d::ui
