#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <vector>

#include "check.h"
#include "core/settings_io.h"
#include "core/ui_layout.h"

using namespace bf6d;

namespace {

bool Whole(const Rect& r) {
  return r.x == std::floor(r.x) && r.y == std::floor(r.y) && r.w == std::floor(r.w) && r.h == std::floor(r.h);
}

bool Overlap(const Rect& a, const Rect& b) {
  if (a.w <= 0 || a.h <= 0 || b.w <= 0 || b.h <= 0) return false;
  return a.x < b.right() && b.x < a.right() && a.y < b.bottom() && b.y < a.bottom();
}

// Every pixel of the window belongs to exactly one region, and the monitor lies in the
// picture's.
void CheckTiling(const Layout& l, float width, float height) {
  const Rect* parts[] = {&l.top, &l.left, &l.right, &l.timeline, &l.status, &l.picture};
  float area = 0;
  for (const Rect* a : parts) {
    CHECK(Whole(*a));
    CHECK(a->x >= 0 && a->y >= 0 && a->right() <= width && a->bottom() <= height);
    area += a->w * a->h;
    for (const Rect* b : parts) {
      if (a != b) CHECK(!Overlap(*a, *b));
    }
  }
  CHECK(area == width * height);
  CHECK(Whole(l.monitor));
  CHECK(l.monitor.x >= l.picture.x && l.monitor.y >= l.picture.y && l.monitor.right() <= l.picture.right() &&
        l.monitor.bottom() <= l.picture.bottom());
}

// The same as CheckTiling without a check per region, for the sweeps, which try too many
// windows to report each region of each.
bool Tiles(const Layout& l, float width, float height) {
  const Rect* parts[] = {&l.top, &l.left, &l.right, &l.timeline, &l.status, &l.picture};
  double area = 0;
  for (const Rect* a : parts) {
    if (!Whole(*a) || a->x < 0 || a->y < 0 || a->right() > width || a->bottom() > height) return false;
    area += static_cast<double>(a->w) * static_cast<double>(a->h);
    for (const Rect* b : parts) {
      if (a != b && Overlap(*a, *b)) return false;
    }
  }
  const Rect& m = l.monitor;
  if (!Whole(m) || m.x < l.picture.x || m.y < l.picture.y || m.right() > l.picture.right() ||
      m.bottom() > l.picture.bottom()) {
    return false;
  }
  return area == static_cast<double>(width) * static_cast<double>(height);
}

// The window shapes the sweeps try, width over height: 16:9, 16:10, the user's 1552x930, 4:3
// and 21:9.
constexpr float kShapes[] = {16.0f / 9.0f, 16.0f / 10.0f, 1552.0f / 930.0f, 4.0f / 3.0f, 21.0f / 9.0f};

bool Near(float a, float b, float tolerance) { return std::fabs(a - b) <= tolerance; }

void TestAutoScale() {
  // Full HD is the reference; other sizes follow it in steps of 0.05.
  CHECK(AutoScale(1920, 1080) == 1.0f);
  CHECK(Near(AutoScale(2560, 1440), 1.35f, 1e-4f));
  CHECK(Near(AutoScale(1600, 900), 0.85f, 1e-4f));
  CHECK(AutoScale(3840, 2160) == 2.0f);
  CHECK(AutoScale(7680, 4320) == 2.5f);   // the largest the fonts are made at

  // A lower resolution gets a smaller editor, not a bigger share of the screen: at 1280x720
  // it is about two thirds of the 1080p one.
  CHECK(Near(AutoScale(1280, 720), 2.0f / 3.0f, 0.05f));
  CHECK(AutoScale(1280, 720) < AutoScale(1920, 1080));

  // The tighter side decides: an ultra-wide window by its height, a 4:3 or narrow one by its
  // width.
  CHECK(AutoScale(2560, 1080) == 1.0f);
  CHECK(AutoScale(1920, 1440) == 1.0f);
  CHECK(AutoScale(1280, 1080) == AutoScale(1280, 720));

  // The floor, for 960x540 and anything smaller: the smallest text, the 13-unit caption face
  // (ui_style.cpp), stays at 9 pixels or more, and the floor is no higher than that needs.
  const float lowest = AutoScale(960, 540);
  CHECK(std::round(13.0f * lowest) >= 9.0f);
  CHECK(std::round(13.0f * (lowest - 0.05f)) < 9.0f);
  CHECK(AutoScale(640, 480) == lowest);
  CHECK(AutoScale(320, 240) == lowest);
  CHECK(AutoScale(0, 0) == lowest);
}

void TestFullHd() {
  const Layout l = ComputeLayout(1920, 1080, 1.0f, PanelState{});
  CHECK(l.top.h == 32 && l.top.w == 1920 && l.top.y == 0);
  CHECK(l.status.h == 26 && l.status.bottom() == 1080);
  CHECK(l.timeline.h == 270 && l.timeline.w == 1920 && l.timeline.bottom() == l.status.y);
  CHECK(l.left.w == 280 && l.left.x == 0 && l.left.y == 32);
  CHECK(l.right.w == 346 && l.right.right() == 1920);
  CHECK(l.picture.x == 280 && l.picture.y == 32 && l.picture.w == 1920 - 280 - 346 && l.picture.h == 1080 - 32 - 26 - 270);
  CheckTiling(l, 1920, 1080);
}

// The top bar, the window's title bar in the game, is as thin as the caption Windows 11 gives a
// window: 32 units (user, 2026-12-07, beside After Effects: "our title bar is EXTREMELY thick
// IMO, it doesnt look natural"). It was 44. It keeps that height with a frame to fit and with
// the panels hidden, and only clean view, which has no bar, takes it away.
void TestTopBarIsAsThinAsACaption() {
  CHECK(ComputeLayout(1920, 1080, 1.0f, PanelState{}).top.h == 32);
  CHECK(ComputeLayout(1782, 903, AutoScale(1782, 903), PanelState{}).top.h == 27);   // the user's window, at 0.85
  CHECK(ComputeLayout(1280, 720, AutoScale(1280, 720), PanelState{}).top.h == 22);
  CHECK(ComputeLayout(3840, 2160, AutoScale(3840, 2160), PanelState{}).top.h == 64);
  CHECK(ComputeLayout(1782, 903, 0.85f, PanelState{}, 1782.0f / 903.0f, kWellPad).top.h == 27);
  PanelState bare;
  bare.left = false;
  bare.right = false;
  bare.timeline = false;
  const Layout l = ComputeLayout(1920, 1080, 1.0f, bare, 1920.0f / 1080.0f, kWellPad);
  CHECK(l.top.h == 32 && l.picture.y == 32 && l.left.y == 32 && l.right.y == 32);
  CheckTiling(l, 1920, 1080);
}

void TestSmallAndLarge() {
  const Layout small = ComputeLayout(1280, 720, AutoScale(1280, 720), PanelState{});
  CHECK(small.left.w == 192 && small.right.w == 230);   // 15% and 18% of the width, as at 1080p
  CHECK(small.top.h == 22 && small.status.h == 18 && small.timeline.h == 180);
  CheckTiling(small, 1280, 720);

  const Layout big = ComputeLayout(3840, 2160, AutoScale(3840, 2160), PanelState{});
  CHECK(big.top.h == 64 && big.status.h == 52 && big.left.w == 560 && big.timeline.h == 540);
  CheckTiling(big, 3840, 2160);
}

// At every 16:9 size the editor takes about the share of the window it takes at 1080p: a
// smaller window gets a smaller editor, not a fuller screen.
void TestSameShareAtEverySize() {
  const Layout hd = ComputeLayout(1920, 1080, AutoScale(1920, 1080), PanelState{});
  const float sizes[][2] = {{1280, 720}, {1366, 768}, {1600, 900}, {2560, 1440}, {3840, 2160}};
  for (const auto& size : sizes) {
    const float w = size[0];
    const float h = size[1];
    const Layout l = ComputeLayout(w, h, AutoScale(w, h), PanelState{});
    CHECK(Near(l.left.w / w, hd.left.w / 1920, 0.01f));
    CHECK(Near(l.right.w / w, hd.right.w / 1920, 0.01f));
    CHECK(Near(l.timeline.h / h, hd.timeline.h / 1080, 0.01f));
    CHECK(Near(l.top.h / h, hd.top.h / 1080, 0.005f));
    CHECK(Near(l.status.h / h, hd.status.h / 1080, 0.005f));
    CHECK(Near(l.picture.w / w, hd.picture.w / 1920, 0.015f));
    CheckTiling(l, w, h);
  }
}

// At the floor the panels sit at their minimums, and the picture still gets most of the window
// without the small-window rule squeezing them.
void TestFloorWindow() {
  const float s = AutoScale(960, 540);
  const Layout l = ComputeLayout(960, 540, s, PanelState{});
  CHECK(l.left.w == std::round(240 * s) && l.right.w == std::round(300 * s));
  CHECK(l.timeline.h == std::round(200 * s));
  CHECK(l.picture.w >= 960 * 0.6f && l.picture.h >= 540 * 0.6f);
  CheckTiling(l, 960, 540);
}

void TestCollapsedPanels() {
  PanelState panels;
  panels.left = false;
  Layout l = ComputeLayout(1920, 1080, 1.0f, panels);
  CHECK(l.left.w == 0 && l.picture.x == 0);
  CheckTiling(l, 1920, 1080);

  panels = PanelState{};
  panels.right = false;
  l = ComputeLayout(1920, 1080, 1.0f, panels);
  CHECK(l.right.w == 0 && l.picture.right() == 1920);
  CheckTiling(l, 1920, 1080);

  // A collapsed timeline keeps its transport strip: play and the timecode stay reachable.
  panels = PanelState{};
  panels.timeline = false;
  l = ComputeLayout(1920, 1080, 1.0f, panels);
  CHECK(l.timeline.h == 40);
  CheckTiling(l, 1920, 1080);
}

void TestCleanView() {
  PanelState panels;
  panels.clean = true;
  Layout l = ComputeLayout(1920, 1080, 1.0f, panels);
  CHECK(l.picture.x == 0 && l.picture.y == 0 && l.picture.w == 1920 && l.picture.h == 1080);
  CHECK(l.top.h == 0 && l.left.w == 0 && l.right.w == 0 && l.timeline.h == 0 && l.status.h == 0);
  CHECK(l.monitor.x == 0 && l.monitor.y == 0 && l.monitor.w == 1920 && l.monitor.h == 1080);

  // The monitor has no margin in clean view: a frame of the window's shape fills the window.
  l = ComputeLayout(1920, 1080, 1.0f, panels, 1920.0f / 1080.0f, kWellPad);
  CHECK(l.monitor.x == 0 && l.monitor.y == 0 && l.monitor.w == 1920 && l.monitor.h == 1080);
}

void TestNarrowWindowKeepsThePicture() {
  const Layout l = ComputeLayout(640, 480, AutoScale(640, 480), PanelState{});
  CHECK(l.picture.w >= 640 * 0.45f);
  CHECK(l.picture.h >= 480 * 0.30f);
  CHECK(l.left.w > 0 && l.right.w > 0);
  CheckTiling(l, 640, 480);
}

// The bars a layout leaves: what the monitor leaves empty, across and along, of the picture's
// region less the well's margin.
void BarsOf(const Layout& l, float* across, float* along) {
  const float pad = std::round(kWellPad * l.scale);
  *across = (l.picture.w - pad * 2) - l.monitor.w;
  *along = (l.picture.h - pad * 2) - l.monitor.h;
}

// The monitor has the frame's shape, so it shows the whole frame: nothing is cut off its sides
// or its top and bottom.
bool WholeFrame(const Layout& l, float aspect) {
  return l.monitor.h > 0 && std::fabs(l.monitor.w / aspect - l.monitor.h) <= 1;
}

// The user dragged the window to 1552x930 and saw black bars above and below the monitor
// (2026-12-06). The game's frame has the window's shape, and with it given the picture's
// region is cut to it: the timeline takes the height the picture does not need, the side
// panels the width.
void TestNoBarsAtCommonSizes() {
  const float sizes[][2] = {{1552, 930},  {1280, 720},  {1366, 768},  {1600, 900},  {1920, 1080},
                            {2560, 1440}, {3840, 2160}, {1280, 800},  {1680, 1050}, {1920, 1200},
                            {2560, 1080}, {3440, 1440}, {1024, 768},  {1920, 900},  {1347, 752}};
  for (const auto& size : sizes) {
    const float w = size[0];
    const float h = size[1];
    const Layout l = ComputeLayout(w, h, AutoScale(w, h), PanelState{}, w / h, kWellPad);
    float across = 0;
    float along = 0;
    BarsOf(l, &across, &along);
    CHECK(across <= 1 && along <= 1);
    CHECK(WholeFrame(l, w / h));
    // The timeline keeps room for its transport strip, its ruler and a track or two.
    CHECK(l.timeline.h >= std::round(140 * l.scale));
    CheckTiling(l, w, h);
  }
  // A frame of another shape than the window (the game's picture in the middle of a resize):
  // the monitor still fills its region, and the timeline grows.
  for (const float aspect : {1.85f, 2.39f}) {
    const Layout l = ComputeLayout(1920, 1080, 1.0f, PanelState{}, aspect, kWellPad);
    float across = 0;
    float along = 0;
    BarsOf(l, &across, &along);
    CHECK(across <= 1 && along <= 1 && WholeFrame(l, aspect));
    CheckTiling(l, 1920, 1080);
  }
}

// Every window from 960 pixels wide to 3840 in each shape, 540 or more high, with a frame of
// its own shape: the monitor shows the whole frame with no bars, the timeline stays between
// its smallest and its largest, and the regions tile the window.
void TestNoBarsAtAnySize() {
  int tried = 0;
  int failed = 0;
  for (const float shape : kShapes) {
    for (int wide = 960; wide <= 3840; wide += 8) {
      const float w = static_cast<float>(wide);
      const float h = std::round(w / shape);
      if (h < 540) continue;
      const float aspect = w / h;
      const Layout l = ComputeLayout(w, h, AutoScale(w, h), PanelState{}, aspect, kWellPad);
      const float scale = l.scale;
      const auto px = [scale](float units) { return std::round(units * scale); };
      const float largest = std::max(px(40), std::floor((h - l.top.h - l.status.h) * 0.6f));
      const float smallest = std::min(px(140), largest);
      float across = 0;
      float along = 0;
      BarsOf(l, &across, &along);
      const bool ok = across <= 1 && along <= 1 && WholeFrame(l, aspect) && l.timeline.h >= smallest &&
                      l.timeline.h <= largest && Tiles(l, w, h);
      ++tried;
      if (!ok && failed++ == 0) {
        std::printf("  first window that fails: %.0fx%.0f (bars %.0f across, %.0f along; timeline %.0f)\n", w, h,
                    across, along, l.timeline.h);
      }
    }
  }
  CHECK(tried > 1500);
  CHECK(failed == 0);
}

// The user's window (2026-12-06): the monitor shows the whole 1552x930 frame at 1026x615 with
// no bars, where a 16:9 monitor left bars above and below.
void TestUsersWindowShowsTheWholeFrame() {
  const float w = 1552;
  const float h = 930;
  const Layout l = ComputeLayout(w, h, AutoScale(w, h), PanelState{}, w / h, kWellPad);
  CHECK(l.timeline.h == 246 && l.left.w == 224 && l.right.w == 280);
  CHECK(l.monitor.x == 235 && l.monitor.y == 37 && l.monitor.w >= 1026 && l.monitor.h >= 615);
  float across = 0;
  float along = 0;
  BarsOf(l, &across, &along);
  CHECK(across <= 1 && along <= 1 && WholeFrame(l, w / h));
  CheckTiling(l, w, h);
}

// A collapsed timeline cannot take the height the frame does not need: the bars go above and
// below, and the frame is still whole.
void TestCollapsedTimelineKeepsTheWholeFrame() {
  PanelState panels;
  panels.timeline = false;
  const Layout l = ComputeLayout(1552, 930, AutoScale(1552, 930), panels, 1552.0f / 930.0f, kWellPad);
  float across = 0;
  float along = 0;
  BarsOf(l, &across, &along);
  CHECK(l.timeline.h == 32 && across <= 1 && along > 1 && WholeFrame(l, 1552.0f / 930.0f));
  CheckTiling(l, 1552, 930);
}

// At 1080p the side panels keep the widths they have without a frame to fit, and the monitor
// is 1266 x 712, a well's margin under the bar. The timeline takes the height the 16:9 frame
// does not need: 282, a little more than its quarter of the window.
void TestFittingAtFullHd() {
  const Layout plain = ComputeLayout(1920, 1080, 1.0f, PanelState{});
  const Layout fitted = ComputeLayout(1920, 1080, 1.0f, PanelState{}, 1920.0f / 1080.0f, kWellPad);
  CHECK(fitted.left.w == plain.left.w && fitted.right.w == plain.right.w);
  CHECK(fitted.timeline.h == 282 && plain.timeline.h == 270);
  CHECK(fitted.monitor.x == 294 && fitted.monitor.y == 46 && fitted.monitor.w == 1266 && fitted.monitor.h == 712);
}

// A window too wide for its height, with a frame of its shape: the timeline stops at its
// smallest and the side panels take the width the picture cannot use, so the picture stays in
// the middle with no bars.
void TestWideWindowWidensThePanels() {
  const Layout plain = ComputeLayout(3840, 1080, 1.0f, PanelState{});
  const Layout l = ComputeLayout(3840, 1080, 1.0f, PanelState{}, 3840.0f / 1080.0f, kWellPad);
  CHECK(l.timeline.h == 140);
  CHECK(l.left.w > plain.left.w && l.right.w > plain.right.w);
  CHECK(std::fabs((l.left.w - plain.left.w) - (l.right.w - plain.right.w)) <= 1);
  float across = 0;
  float along = 0;
  BarsOf(l, &across, &along);
  CHECK(across <= 1 && along <= 1 && WholeFrame(l, 3840.0f / 1080.0f));
  CheckTiling(l, 3840, 1080);
}

// A window too tall for its width shows a tall frame, and the timeline takes the height the
// frame does not need without passing its largest. A frame wider than such a window stops the
// timeline at its largest, and the bars that are left go above and below; nothing else gives
// way.
void TestTallWindowKeepsTheTimelineBounded() {
  const float w = 800;
  const float h = 1200;
  Layout l = ComputeLayout(w, h, AutoScale(w, h), PanelState{}, w / h, kWellPad);
  const float largest = std::floor((h - l.top.h - l.status.h) * 0.6f);
  float across = 0;
  float along = 0;
  BarsOf(l, &across, &along);
  CHECK(l.timeline.h <= largest && across <= 1 && along <= 1 && WholeFrame(l, w / h));
  CheckTiling(l, w, h);

  l = ComputeLayout(w, h, AutoScale(w, h), PanelState{}, 16.0f / 9.0f, kWellPad);
  CHECK(l.timeline.h == largest);
  BarsOf(l, &across, &along);
  CHECK(across <= 1 && along > 1 && WholeFrame(l, 16.0f / 9.0f));
  CheckTiling(l, w, h);
}

// A hidden panel gives its share to the one that is shown; a collapsed timeline cannot take
// height, so the bars stay above and below.
void TestFittingWithHiddenPanels() {
  const float aspect = 1920.0f / 1080.0f;
  PanelState panels;
  panels.left = false;
  Layout l = ComputeLayout(1920, 1080, 1.0f, panels, aspect, kWellPad);
  float across = 0;
  float along = 0;
  BarsOf(l, &across, &along);
  CHECK(l.left.w == 0 && l.picture.x == 0 && across <= 1 && along <= 1);
  CheckTiling(l, 1920, 1080);

  // With both side panels hidden nothing can take the width: the picture is as tall as the
  // smallest timeline lets it be, and the bars go to its sides.
  panels = PanelState{};
  panels.left = false;
  panels.right = false;
  l = ComputeLayout(1920, 1080, 1.0f, panels, aspect, kWellPad);
  BarsOf(l, &across, &along);
  CHECK(l.left.w == 0 && l.right.w == 0 && l.picture.w == 1920 && along <= 1 && l.timeline.h == 140);
  CHECK(WholeFrame(l, aspect));
  CheckTiling(l, 1920, 1080);

  panels = PanelState{};
  panels.timeline = false;
  l = ComputeLayout(1920, 1080, 1.0f, panels, aspect, kWellPad);
  CHECK(l.timeline.h == 40 && WholeFrame(l, aspect));
  CheckTiling(l, 1920, 1080);
}

void TestFitAspect() {
  const Rect area{100, 50, 1000, 500};
  const Rect wide = FitAspect(area, 2.39f);
  CHECK(wide.w == 1000 && wide.x == 100);
  CHECK(std::fabs(wide.h - 418) <= 1 && std::fabs((wide.y - 50) - (500 - wide.h) / 2) <= 1);
  const Rect hd = FitAspect(area, 16.0f / 9.0f);
  CHECK(hd.h == 500 && hd.y == 50 && std::fabs(hd.w - 889) <= 1);
  CHECK(std::fabs((hd.x - 100) - (1000 - hd.w) / 2) <= 1);
  CHECK(Whole(wide) && Whole(hd));
  const Rect none = FitAspect(Rect{0, 0, 0, 0}, 1.0f);
  CHECK(none.w == 0 && none.h == 0);
}

// A row of choices lights one, the nearest to the value (user, 2026-12-06: "i only want one
// option to light up when i choose it !"). Editor sizes 1.15, 1.3 and 1.5 all lit at 1.5 when
// "within half" stood for "chosen".
void TestOneChoiceIsLit() {
  const float sizes[] = {0.75f, 0.9f, 1.0f, 1.15f, 1.3f, 1.5f};
  CHECK(NearestChoice(sizes, 6, 1.5f) == 5);
  CHECK(NearestChoice(sizes, 6, 1.3f) == 4);
  CHECK(NearestChoice(sizes, 6, 1.15f) == 3);
  CHECK(NearestChoice(sizes, 6, 1.0f) == 2);
  CHECK(NearestChoice(sizes, 6, 0.75f) == 0);
  CHECK(NearestChoice(sizes, 6, 1.07f) == 2);    // a size typed into the file: the nearest one
  CHECK(NearestChoice(sizes, 6, 9.0f) == 5);
  for (const float value : sizes) {
    int lit = 0;
    for (int i = 0; i < 6; ++i) lit += NearestChoice(sizes, 6, value) == i ? 1 : 0;
    CHECK(lit == 1);
  }
  const float tones[] = {0, 1, 2};
  CHECK(NearestChoice(tones, 3, 1.0f) == 1);
  CHECK(NearestChoice(tones, 3, 2.0f) == 2);
  CHECK(NearestChoice(tones, 0, 1.0f) == -1);    // no choices, none lit
  CHECK(NearestChoice(tones, 3, std::nanf("")) == -1);
}

void TestTabCells() {
  // Camera, Look, World and Actor as the body face sets them at 1080p, about.
  const float words[] = {52, 31, 40, 36};

  // With width to spare the tabs are even, as at full screen.
  std::vector<float> cells = TabCells(words, 4, 400, 13, 9);
  CHECK(cells.size() == 4 && cells[0] == 100 && cells[1] == 100 && cells[2] == 100 && cells[3] == 100);

  // With less, the narrow tabs widen first; the widest keeps its word and the most room.
  cells = TabCells(words, 4, 280, 13, 9);
  CHECK(cells.size() == 4 && cells[0] == 78 && cells[1] == 68 && cells[2] == 67 && cells[3] == 67);

  // Tighter, every word keeps the same room, 10 here, and the pixel left over goes to the
  // narrowest.
  cells = TabCells(words, 4, 240, 13, 9);
  CHECK(cells.size() == 4 && cells[0] == 72 && cells[1] == 52 && cells[2] == 60 && cells[3] == 56);

  // Too narrow for the least room: every cell shrinks in proportion to what it needs.
  cells = TabCells(words, 4, 180, 13, 9);
  CHECK(cells.size() == 4 && cells[0] == 55 && cells[1] == 38 && cells[2] == 45 && cells[3] == 42);
  for (size_t i = 0; i < cells.size(); ++i) {
    const float need = words[i] + 18;
    CHECK(cells[i] < need && Near(cells[i], 180 * need / 231, 1));
  }

  // The cells always fill the strip exactly; all but the last are whole pixels.
  for (const float width : {400.0f, 280.0f, 240.0f, 180.0f, 300.5f, 61.0f, 0.0f}) {
    cells = TabCells(words, 4, width, 13, 9);
    float sum = 0;
    for (size_t i = 0; i < cells.size(); ++i) {
      sum += cells[i];
      if (i + 1 < cells.size()) CHECK(cells[i] >= 0 && cells[i] == std::floor(cells[i]));
    }
    CHECK(cells.size() == 4 && sum == width);
  }
  CHECK(TabCells(words, 4, 0, 13, 9) == std::vector<float>(4, 0.0f));
  CHECK(TabCells(words, 0, 400, 13, 9).empty());
  CHECK(TabCells(nullptr, 4, 400, 13, 9).empty());

  // A word with a fraction of a pixel counts as the next whole pixel, as in TabCells.
  const float measured[] = {52.2f, 31, 40, 36};
  CHECK(CellsNeed(measured, 4, 9) == 232);
  CHECK(CellsNeed(measured, 0, 9) == 0);
  cells = TabCells(measured, 4, 232, 13, 9);
  CHECK(cells.size() == 4 && cells[0] == 71 && cells[1] == 49 && cells[2] == 58 && cells[3] == 54);
}

// Camera, Look, World and Actor in ems of the body face: a little wider than Bahnschrift and
// Segoe UI set them.
constexpr float kTabEms[] = {3.6f, 2.4f, 3.0f, 2.6f};

// Whether the page tabs of a window, at an editor scale, fill their strip (the properties
// panel less its margins, DirectorUi::DrawProperties) exactly, and each word keeps at least
// max(2, px(3)) of room either side of it inside the box drawn in its cell, which sits px(2)
// and a hairline in from the cell (DirectorUi::PageStrip).
bool TabsFit(float w, float h, float editor_scale) {
  const Layout l = ComputeLayout(w, h, editor_scale, PanelState{}, w / h, kWellPad);
  const float scale = l.scale;
  const auto px = [scale](float units) { return std::round(units * scale); };
  const float pixel = scale >= 1.5f ? std::round(scale) : 1.0f;   // ui::Pixel
  const float face = std::round(15.0f * scale);                     // the body face, ui::LoadFonts
  float words[4] = {};
  for (int i = 0; i < 4; ++i) words[i] = std::ceil(kTabEms[i] * face);
  const float strip = l.right.w - px(14) * 2;
  const std::vector<float> cells = TabCells(words, 4, strip, px(kCellRoomMost), px(kCellRoomLeast));
  if (cells.size() != 4) return false;
  const float inset = px(2) + pixel;
  const float least_air = std::max(2.0f, px(3));
  float sum = 0;
  for (size_t i = 0; i < cells.size(); ++i) {
    sum += cells[i];
    if (cells[i] != std::floor(cells[i]) || std::floor((cells[i] - words[i]) / 2) - inset < least_air) return false;
  }
  return sum == strip;
}

// The page tabs at every window size from 960x540 and every editor size the settings offer:
// no word is cut or touches its box (user, 2026-12-06: "the word camera is almost falling out
// of its box").
void TestPageTabsFitAtAnySize() {
  int tried = 0;
  int failed = 0;
  for (const float size : {kInterfaceSizeLeast, 1.0f, 1.25f, kInterfaceSizeMost}) {
    for (const float shape : kShapes) {
      for (int wide = 960; wide <= 4800; wide += 16) {
        const float w = static_cast<float>(wide);
        const float h = std::round(w / shape);
        if (h < 540) continue;
        // The editor's scale as the plugin sets it (plugin/overlay.cpp).
        const float scale = EditorScale(AutoScale(w, h), size);
        ++tried;
        if (!TabsFit(w, h, scale) && failed++ == 0) {
          std::printf("  first window whose tabs fail: %.0fx%.0f at scale %.2f\n", w, h, scale);
        }
      }
    }
  }
  CHECK(tried > 4000);
  CHECK(failed == 0);
}

}  // namespace

int main() {
  TestAutoScale();
  TestFullHd();
  TestTopBarIsAsThinAsACaption();
  TestSmallAndLarge();
  TestSameShareAtEverySize();
  TestFloorWindow();
  TestCollapsedPanels();
  TestCleanView();
  TestNarrowWindowKeepsThePicture();
  TestNoBarsAtCommonSizes();
  TestNoBarsAtAnySize();
  TestUsersWindowShowsTheWholeFrame();
  TestCollapsedTimelineKeepsTheWholeFrame();
  TestFittingAtFullHd();
  TestWideWindowWidensThePanels();
  TestTallWindowKeepsTheTimelineBounded();
  TestFittingWithHiddenPanels();
  TestFitAspect();
  TestTabCells();
  TestOneChoiceIsLit();
  TestPageTabsFitAtAnySize();
  return test::Finish("ui_layout_tests");
}
