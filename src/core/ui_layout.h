#pragma once

// Where the editor's regions go. One function decides it for every window size, so the
// picture is never covered: panels are docked to the edges and the picture gets the rest.

#include <vector>

namespace bf6d {

struct Rect {
  float x = 0;
  float y = 0;
  float w = 0;
  float h = 0;
  float right() const { return x + w; }
  float bottom() const { return y + h; }
};

struct PanelState {
  bool left = true;       // the outliner: cameras and their keys
  bool right = true;      // properties
  bool timeline = true;   // false leaves the transport strip only
  bool clean = false;     // nothing but the picture
};

struct Layout {
  float scale = 1.0f;
  Rect top;
  Rect left;
  Rect right;
  Rect timeline;
  Rect status;
  Rect picture;
  // Where the monitor shows the game's frame: the largest rectangle of the frame's aspect set
  // `pad` units in from each side of the picture's region (no pad in clean view).
  Rect monitor;
};

// How far in units the monitor sits from each side of the picture's region.
constexpr float kWellPad = 14.0f;

// Room in units on either side of the word in a cell of a tab strip or a row of choices, the
// inset of what is drawn in the cell included: the most a cell is given when the strip has
// width to spare, and the least it keeps before every cell shrinks.
constexpr float kCellRoomMost = 13.0f;
constexpr float kCellRoomLeast = 9.0f;

// The interface scale for a window: 1.0 at 1920x1080, and otherwise the tighter of width and
// height against that, in steps of 0.05, so the editor takes the share of the window it takes
// at 1080p. Never below 0.7, where the smallest text is 9 pixels (1280x720 and anything
// smaller get 0.7), nor above 2.5.
float AutoScale(float width, float height);

// Regions in whole pixels that tile the window exactly.
//
// With `aspect` (the game's frame's, width over height) the picture's region is cut so that
// the monitor, set `pad` units in from each side, shows the whole frame with no bars: the
// timeline takes the height the picture does not need, between its smallest (140 units) and
// its largest (six tenths of the height under the top bar), and the side panels the width it
// cannot use. Only a window too tall for its width, or a collapsed timeline, leaves bars,
// above and below. Without it, the regions are the 1080p proportions scaled to the window and
// the monitor is the whole region less the pad.
Layout ComputeLayout(float width, float height, float scale, const PanelState& panels, float aspect = 0,
                     float pad = 0);

// The largest rectangle of the given aspect ratio centred in `area`, in whole pixels.
Rect FitAspect(const Rect& area, float aspect);

// The widths of the cells of a strip of words, such as page tabs or a row of choices, that
// together fill `width` (in pixels) exactly. `words` are the widths of the words; a word or a
// room with a fraction of a pixel counts as the next whole pixel. Each cell gets its word and
// `room_most` pixels either side when that fits; with width to spare the
// narrowest cells widen first, so the cells are even when the strip is wide. When less fits,
// every cell keeps its word and the same room, down to `room_least`; below that every cell
// shrinks in proportion to its word and its least room. All but the last cell are whole
// pixels; the last takes what is left.
std::vector<float> TabCells(const float* words, int count, float width, float room_most, float room_least);

// The width that `count` words need with `room` pixels either side of each, in the whole
// pixels TabCells counts in: when it is more than the strip, the cells will shrink.
float CellsNeed(const float* words, int count, float room);

// Which of a row of choices is lit for `value`: the nearest one, the first of two as near. -1
// when there are none or the value cannot be read. One and only one is lit otherwise (user,
// 2026-12-06: "i only want one option to light up when i choose it !").
int NearestChoice(const float* values, int count, float value);

}  // namespace bf6d
