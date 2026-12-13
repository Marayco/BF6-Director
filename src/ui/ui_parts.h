#pragma once

// Small pieces the editor's panels and its animation browser both draw with.

#include <string>
#include <vector>

#include "imgui.h"
#include "core/film.h"
#include "core/ui_layout.h"

namespace bf6d::ui {

// printf into a string, for one number.
std::string Format(const char* format, double value);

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

// A path on the ground in the picture, in runs of the points of it that are in view: a soft glow under
// it, widest and faintest first and brighter when `lit` (in the accent then, else white), a dark edge,
// then the line itself in `line`, `width` pixels wide. `scale`: the editor's size (DirectorUi::px).
// An actor's walks and a vehicle's drives are drawn with it, so they look alike.
std::vector<std::vector<ImVec2>> ProjectPath(const CameraView& view, float aspect, const Rect& area,
                                             const std::vector<WalkPoint>& path);
void GlowPath(ImDrawList* list, const std::vector<std::vector<ImVec2>>& runs, ImU32 line, float width, bool lit, float scale);
// Fade the path geometry added since `first`, including its glow, markers, and shadows.
void FadePathVertices(ImDrawList* list, int first);

// A key on the timeline: a small lit diamond of radius `r` in `fill`, with a dark rim, so it reads on any lane.
void KeyDiamond(ImDrawList* list, ImVec2 c, float r, ImU32 fill);

}  // namespace bf6d::ui
