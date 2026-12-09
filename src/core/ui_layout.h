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

// The sizes the person gave the panels by dragging their inner edges, in units, so that they follow
// the scale. 0 leaves a panel's size to the layout.
struct PanelSizes {
  float left = 0;       // the outliner's width
  float right = 0;      // the properties panel's width
  float timeline = 0;   // the timeline's height
};

struct PanelState {
  bool left = true;       // the outliner: cameras and their keys
  bool right = true;      // properties
  bool timeline = true;   // false leaves the transport strip only
  bool clean = false;     // nothing but the picture
  PanelSizes sized;       // kept while a panel is hidden, for when it comes back
};

// The least a panel the person sized keeps, in units: what its content needs. The outliner's rows
// keep their number, timecode and remove button; the properties panel is no narrower than the
// layout ever makes it by itself, where its page tabs keep their words (ui_layout_tests
// TestPageTabsFitInPanelsSizedByHand) and its rows their controls; the timeline keeps its
// transport strip, its ruler and a track or two, as the smallest the layout gives it.
constexpr float kOutlinerLeast = 200.0f;
constexpr float kPropertiesLeast = 300.0f;
constexpr float kTimelineLeast = 140.0f;
// The most a size is taken as, in units: more is a mistake in the settings file.
constexpr float kPanelMost = 4000.0f;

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

// The editor's scale is the size of its units in pixels. At 1 the editor is as it was drawn for a
// 1920x1080 picture: its top bar 32 pixels high, its body text 15.
//
// Its fonts are rasterised at the scale: above kMaxScale the atlas grows large for little gain.
// At kMinScale the smallest face, the 13-unit caption, is 9 pixels, body text 11 and titles 13;
// one step lower the captions drop to 8 pixels and blur, and the status line and the ruler are
// set in captions.
constexpr float kMinScale = 0.7f;
constexpr float kMaxScale = 2.5f;

// The Windows DPI of a screen at 100 percent in Display settings.
constexpr unsigned kBaseDpi = 96;

// The scale a window's DPI gives the editor before the person's editor size: as Windows gives an
// app its size, 1 at 96 DPI (100 percent), 1.25 at 120, 1.5 at 144, so the editor has the same size
// on the screen whatever the size of the game's window. A DPI that cannot be read (0) counts as 96.
float DpiScale(unsigned dpi);

// The room the editor needs, in units. As wide as the top bar's controls need in the game's
// window, beside its window buttons and undo and redo, with the search field at its narrowest
// (DirectorUi::DrawTopBar; ui lab, state "window"): narrower, they met. That leaves the side panels
// at their least (540 units) less than half the width. As high as leaves the picture 247 units
// under the top bar with the timeline at its largest share.
constexpr float kRoomWidth = 1280.0f;
constexpr float kRoomHeight = 675.0f;

// The largest scale at which a window holds the editor's room: the tighter of width and height
// against kRoomWidth x kRoomHeight, in steps of 0.05 rounded down (a drag of the window's side
// does not make the fonts again at every pixel), between kMinScale and kMaxScale. 1 at 1280x720,
// 0.75 at 960x540, 1.5 at 1920x1030.
float RoomScale(float width, float height);

// Regions in whole pixels that tile the window exactly.
//
// With `aspect` (the game's frame's, width over height) the picture's region is cut so that
// the monitor, set `pad` units in from each side, shows the whole frame with no bars: the
// timeline takes the height the picture does not need, between its smallest (140 units) and
// its largest (six tenths of the height under the top bar), and the side panels the width it
// cannot use. Only a window too tall for its width, or a collapsed timeline, leaves bars,
// above and below. Without it, the regions are the 1080p proportions scaled to the window and
// the monitor is the whole region less the pad.
//
// A panel the person sized (panels.sized) keeps its size instead, held at its least (kOutlinerLeast
// and kin) and where the picture keeps its share: the side panels together at most 55 percent of
// the width, the timeline at most 60 percent of the height under the top bar. Where the sides
// have to give way, the widths the person gave give way first, each in proportion to what it has
// above its least, so a side the layout sizes keeps its own. Only the panels the layout sizes
// take the height or width the frame does not need: two sized sides leave bars beside the
// picture, and a timeline sized lower than the frame needs leaves them above and below.
Layout ComputeLayout(float width, float height, float scale, const PanelState& panels, float aspect = 0,
                     float pad = 0);

// The inner edges of the panels, which drag their sizes: the outliner's right edge, the properties
// panel's left edge and the timeline's top. The top bar is the window's title bar and keeps the
// height of a Windows caption, so it has none.
enum class Splitter { None, Left, Right, Timeline };

// The band where an edge is taken hold of: its seam, and on the far side of the panel a grip of
// max(4, 5 units) pixels: into the picture's well for the sides (the panel keeps every pixel of
// its scroll bar), into the timeline's transport strip, above its buttons, for the timeline (the
// panels beside the picture keep their last rows). The sides' bands stop where the timeline's
// begins. Empty for a hidden panel, a collapsed timeline and clean view.
Rect SplitterBand(const Layout& layout, const PanelState& panels, Splitter which);

// The size, in whole units, that puts the dragged edge at `edge` (an x for the sides, a y for the
// timeline) in a `width` x `height` window laid out as `now`: held at the panel's least and where
// the picture keeps its share, with the other panels as they are in `now`. 0 for Splitter::None.
float SplitterSize(Splitter which, float edge, const Layout& now, float width, float height);

// The top bar's middle, in pixels: Record, the search field, Play Cine and Camera, between the
// menus at the left and, at the right end, undo and redo (and the window's buttons in the game)
// with the panels' buttons before them when there is room.
struct TopBarParts {
  float width = 0;           // the bar's
  float start = 0;           // the first x the middle may take: past the menus
  float record = 0;          // the pills' widths
  float cine = 0;
  float camera = 0;
  float gap = 0;             // between two of them
  float search_most = 0;     // the search field's width in a wide bar
  float search_least = 0;    // its words and its key
  float history_left = 0;    // where undo and redo begin
  float views_left = 0;      // where the panels' buttons would begin
  float margin = 0;          // kept between the middle and what is at its right
};
struct TopBarPlaces {
  float search_x = 0;
  float search_w = 0;
  bool views = false;        // the panels' buttons are drawn
};

// The search field centred in the bar at its most, Record before it and Play Cine and Camera
// after it; moved right past the menus, and left from the right end, as each needs. A narrow bar
// narrows the search field first, down to its least, so that nothing meets; the panels' buttons
// stay while it keeps that much beside them. Only a bar too narrow even then lets the middle run
// under the right end.
TopBarPlaces PlaceTopBar(const TopBarParts& parts);

// Where a window of its own (Settings, an effect's window) first opens in a `width` x `height`
// window laid out as `layout`: `w` x `h` (no larger than the window), over the middle of the
// picture, moved as little as keeps it wholly on the screen and under the top bar where it fits
// there. In whole pixels.
Rect FirstPlace(const Layout& layout, float width, float height, float w, float h);

// The keyboard shortcuts sheet (F1): its groups, `heights` each in their order, go into columns,
// the same number of groups to each but the last. SheetHeight is the tallest column and `chrome`
// (its title and margins). SheetColumns is how many: two where `most` (as many as the window is
// wide enough for, 1 to 3) allows, three only where two would leave the sheet taller than `room`,
// so a wide window keeps the sheet it had and a short one keeps the whole sheet on the screen.
float SheetHeight(const std::vector<float>& heights, int columns, float chrome);
int SheetColumns(const std::vector<float>& heights, int most, float chrome, float room);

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

// Which of a row of choices is lit for `value`: the nearest one, the first of two as near. -1 when
// there are none or the value cannot be read. One and only one is lit otherwise.
int NearestChoice(const float* values, int count, float value);

}  // namespace bf6d
