#pragma once

// The look of BF6 Director in one place: colours, type, the icon set and the depth cues.
// Everything is drawn from these, at one scale factor, so 720p and 4K get the same layout.

#include <cstdint>
#include <string>

#include "imgui.h"

namespace bf6d::ui {

constexpr ImU32 Hex(uint32_t rgb, uint32_t alpha = 255) {
  return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, alpha);
}

// Neutral greys, as in a grading suite: the interface must not tint how the picture reads.
// Colour is kept for meaning. The accent: where you are (selection, playhead, timecode), amber
// unless the person chooses another (Settings > Editor > Accent, core/accent.h). Red: recording
// and removal, nothing else. Green: go and done: the play mark of Play Cine and the bar of a note
// that something worked.
//
// The greys are levels of height, lowest first. Light comes from above, so a surface is
// lighter the higher it sits.
namespace color {
// The accent, as SetAccent last made it (amber until then).
ImU32 Accent();
constexpr ImU32 kSeam = Hex(0x050505);         // the dark line where two surfaces meet
constexpr ImU32 kWell = Hex(0x111111);         // the floor the picture stands on
constexpr ImU32 kInset = Hex(0x141414);        // recessed: fields, lanes, the timecode display
constexpr ImU32 kInsetHover = Hex(0x1B1B1B);
constexpr ImU32 kBase = Hex(0x1A1A1A);         // the status bar, the ruler
constexpr ImU32 kPanel = Hex(0x232323);        // panels, the middle of their shading
constexpr ImU32 kPanelTop = Hex(0x282828);
constexpr ImU32 kPanelBottom = Hex(0x1F1F1F);
constexpr ImU32 kBarTop = Hex(0x303030);       // the top bar and the transport strip
constexpr ImU32 kBarBottom = Hex(0x242424);
constexpr ImU32 kRaised = Hex(0x2D2D2D);       // hovered rows
constexpr ImU32 kLine = Hex(0x363636);         // separators
constexpr ImU32 kLineStrong = Hex(0x4E4E4E);
constexpr ImU32 kWindowOutline = Hex(0x595959);       // the window's hairline while it is in front
constexpr ImU32 kWindowOutlineAway = Hex(0x3C3C3C);   // and while another window is
constexpr ImU32 kText = Hex(0xECECEC);
constexpr ImU32 kTextDim = Hex(0xABABAB);
constexpr ImU32 kTextFaint = Hex(0x838383);
constexpr ImU32 kRecord = Hex(0xE5484D);
constexpr ImU32 kGo = Hex(0x46C37B);
}  // namespace color

// Makes `rgb` (0xRRGGBB) the accent, for everything drawn from now on: the editor's own drawing
// and the stock widgets' (text selection, keyboard focus) in the current ImGui context.
void SetAccent(uint32_t rgb);

// Mark tape: every actor, vehicle and camera gets one colour, and keeps it in the list, on
// its mark in the picture and on its track in the timeline.
constexpr int kTapeCount = 8;
ImU32 Tape(int index, uint32_t alpha = 255);

struct Fonts {
  ImFont* body = nullptr;    // 15 px at scale 1
  ImFont* caption = nullptr; // 13 px
  ImFont* title = nullptr;   // 19 px
  ImFont* display = nullptr; // 30 px: a name that is the subject of a whole screen (the catalog)
};

// Loads the interface fonts for `scale` into the atlas (Bahnschrift, else Segoe UI, else the
// built-in font) and returns them. Call again, after clearing the atlas, when the scale changes.
Fonts LoadFonts(ImGuiIO& io, float scale);

// Sets the style of the stock widgets the editor uses (fields, popups, scrollbars).
void ApplyStyle(float scale);

enum class Icon {
  Play, Pause, StepBack, StepForward, ToStart, ToEnd, Record, Stop, Key, Plus, Search, Undo, Redo,
  Eye, EyeOff, Lock, Unlock, PanelLeft, PanelRight, PanelBottom, PanelNone, Expand, Actor, Camera,
  Vehicle, Tank, Helicopter, Jet, Car, Boat, Drone, Stationary,
  World, Close, Shot, Look, Minimise, Sliders, FullScreen, LeaveFullScreen, Light,
  Star, StarOutline,   // a starred clip of the animation browser, and one that is not
};

Icon VehicleIcon(const std::string& kit);

// Draws an icon centred on `center` inside a square of `size` pixels.
void DrawIcon(ImDrawList* list, Icon icon, ImVec2 center, float size, ImU32 colour);

// Text whose digits are all as wide as the widest, so a count that runs (the timecode) keeps
// still while it changes.
float DigitsWidth(ImFont* font, const std::string& text);
void DrawDigits(ImDrawList* list, ImFont* font, ImVec2 pos, ImU32 colour, const std::string& text);

// Text that ends in an ellipsis when it does not fit `max_width`.
void DrawTextFit(ImDrawList* list, ImFont* font, ImVec2 pos, float max_width, ImU32 colour,
                 const std::string& text);
float TextWidth(ImFont* font, const std::string& text);

// --- depth -----------------------------------------------------------------------------------
// Three cues, used the same way everywhere, say how high something sits. A raised surface is
// shaded lighter towards the top, catches light along its top edge and throws a soft shadow.
// A recessed one is darker than what surrounds it and shaded under its top rim. Where two
// surfaces meet there is a dark seam.

// One device pixel at scale 1, two from scale 1.5: the width of seams and edge lights.
void SetPixel(float scale);
float Pixel();

ImU32 Shade(ImU32 colour, float factor);          // darker below 1, lighter above; keeps alpha
ImU32 Blend(ImU32 a, ImU32 b, float t);
constexpr ImU32 WithAlpha(ImU32 colour, uint32_t alpha) {
  return (colour & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
}

void HLine(ImDrawList* list, float x0, float x1, float y, ImU32 colour);
void VLine(ImDrawList* list, float x, float y0, float y1, ImU32 colour);
// A groove: a dark line with light caught on its far side.
void EtchH(ImDrawList* list, float x0, float x1, float y);
void EtchV(ImDrawList* list, float x, float y0, float y1);

// A rectangle shaded from `top` to `bottom`, rounded if asked. Alpha comes from `top`.
void FillV(ImDrawList* list, ImVec2 min, ImVec2 max, ImU32 top, ImU32 bottom, float rounding = 0,
           ImDrawFlags flags = 0);

// A raised surface: seam, shaded face, light along the top edge.
void Raised(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, ImU32 top, ImU32 bottom,
            ImDrawFlags flags = 0);

// A recessed surface: seam, fill shaded under the top rim, light on the lip below it.
void Recessed(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, ImU32 fill, ImDrawFlags flags = 0);

// A swatch of a colour (0xRRGGBB): a small square `half` from its middle to each side, its corners
// rounded in step with its size, raised in its own colour, with a seam around it. Its square goes
// to `min` and `max` when asked for.
void Swatch(ImDrawList* list, ImVec2 centre, float half, uint32_t rgb, ImVec2* min = nullptr, ImVec2* max = nullptr);

// The face of a button in each of its states.
enum class Face { Rest, Hover, Held, On };
void ButtonFace(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, Face face, ImDrawFlags flags = 0);
// The face at rest lit toward the hover face by `lit`, 0 to 1: a hover that fades in and out.
void ButtonFaceLit(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, float lit, ImDrawFlags flags = 0);

// A soft shadow around a rounded rectangle, heavier below it; `size` is how far it reaches.
// Draw it before the thing that throws it.
void SoftShadow(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, float size, uint32_t alpha);
// The same shadow for a surface drawn opaque over it, such as a window or the picture: only the
// band outside the surface is drawn, which is all of the shadow that shows, so the layers do
// not fill the whole surface again and again. The surface must cover its rectangle, all but
// its rounded corners.
void SoftShadowOutside(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, float size, uint32_t alpha);
// SoftShadow's shape in a colour and without the drop: light spilling from something lit.
void Glow(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, float size, ImU32 colour, uint32_t alpha);

// A shadow lying inside a rectangle against one of its sides and fading towards the other.
enum class Side { Top, Bottom, Left, Right };
void EdgeShadow(ImDrawList* list, ImVec2 min, ImVec2 max, Side side, uint32_t alpha);

// Dark glass over the picture, for the few labels that sit on it.
void Glass(ImDrawList* list, ImVec2 min, ImVec2 max, float rounding, uint32_t alpha);

// Scales the alpha of everything drawn into `list` since vertex `first`.
void Fade(ImDrawList* list, int first, float alpha);
// Moves everything drawn into `list` since vertex `first` by `by`. Where it is clipped, and
// where the pointer finds its controls, stay; give it only small moves for a moment.
void Shift(ImDrawList* list, int first, ImVec2 by);

}  // namespace bf6d::ui
