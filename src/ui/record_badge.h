#pragma once

// What is drawn over the game while a take is recorded (record mode): at the top right of the
// picture, a red dot that breathes and the time the take has run. Nothing else, and nothing that
// takes the mouse: the person is playing.

#include "ui/ui_style.h"

namespace bf6d::ui {

// Draws into the foreground of the current Dear ImGui frame. `width` and `height` are the
// picture's, `scale` the editor's (ui_style.h AutoScale), `seconds` the take's so far.
void DrawRecordBadge(const Fonts& fonts, float width, float height, float scale, double seconds);

}  // namespace bf6d::ui
