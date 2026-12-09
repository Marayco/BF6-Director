#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <utility>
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

// The Windows DPI of a screen at 100, 125, 150 and 200 percent in Display settings.
constexpr unsigned kDpi100 = 96;
constexpr unsigned kDpi125 = 120;
constexpr unsigned kDpi150 = 144;
constexpr unsigned kDpi200 = 192;

// A window's DPI gives the editor its size, as Windows gives any app its own: 1 at 96 DPI (100
// percent), 1.25 at 120, 1.5 at 144. A DPI that cannot be read is taken as 96.
void TestDpiScale() {
  CHECK(DpiScale(kDpi100) == 1.0f);
  CHECK(DpiScale(kDpi125) == 1.25f);
  CHECK(DpiScale(kDpi150) == 1.5f);
  CHECK(DpiScale(kDpi200) == 2.0f);
  CHECK(DpiScale(0) == 1.0f);
}

// How large the editor may be in a window: as large as leaves it 1280 x 675 of the editor's units,
// in steps of 0.05 rounded down, never below the scale its smallest words need nor above the
// largest its fonts are made at.
void TestRoomScale() {
  CHECK(Near(RoomScale(1280, 720), 1.0f, 1e-4f));
  CHECK(Near(RoomScale(960, 540), 0.75f, 1e-4f));
  CHECK(Near(RoomScale(1600, 900), 1.25f, 1e-4f));
  CHECK(Near(RoomScale(1920, 1030), 1.5f, 1e-4f));     // full screen beside the taskbar
  CHECK(Near(RoomScale(1920, 1080), 1.5f, 1e-4f));
  CHECK(Near(RoomScale(2560, 1440), 2.0f, 1e-4f));
  CHECK(Near(RoomScale(1280, 675), 1.0f, 1e-4f));      // exactly the room: no step lost to rounding
  CHECK(RoomScale(3840, 2160) == kMaxScale);
  // The tighter side decides.
  CHECK(Near(RoomScale(2560, 675), RoomScale(1280, 675), 1e-4f));
  CHECK(Near(RoomScale(1280, 1440), RoomScale(1280, 720), 1e-4f));
  CHECK(Near(RoomScale(1920, 800), 1.15f, 1e-4f));     // a wide, short window: its height
  // A window too small even for that keeps the smallest words readable: the 13-unit caption face
  // (ui_style.cpp) at 9 pixels or more, and the floor no higher than that needs.
  CHECK(RoomScale(640, 480) == kMinScale);
  CHECK(RoomScale(0, 0) == kMinScale);
  CHECK(std::round(13.0f * kMinScale) >= 9.0f);
  CHECK(std::round(13.0f * (kMinScale - 0.05f)) < 9.0f);
  // Never more than the window holds.
  int over = 0;
  for (int w = 800; w <= 4000; w += 7) {
    for (int h = 450; h <= 2400; h += 11) {
      const float s = RoomScale(static_cast<float>(w), static_cast<float>(h));
      if (s > kMinScale && (kRoomWidth * s > static_cast<float>(w) + 0.01f || kRoomHeight * s > static_cast<float>(h) + 0.01f)) {
        ++over;
      }
    }
  }
  CHECK(over == 0);
}

// The regression of 2026-12-09: "what ever resolution its on my desktop is WAY too small and
// everything is tiny, but the project looks fine full scren". The editor took its size from the
// window's (min(w/1920, h/1080)), so the person's 90 percent came out 0.63 in a 1280x720 window
// and 0.86 at full screen. It takes the window's DPI now, as a Windows app does: the same size
// on the screen in a window as at full screen.
void TestTheEditorKeepsItsSizeInAWindow() {
  // The person's: two 1920x1080 screens at 100 percent, editor size 90 percent.
  CHECK(Near(EditorScaleFor(kDpi100, 0.9f, 1280, 720), 0.9f, 1e-4f));
  CHECK(Near(EditorScaleFor(kDpi100, 0.9f, 1920, 1030), 0.9f, 1e-4f));
  CHECK(Near(EditorScaleFor(kDpi100, 0.9f, 1600, 900), 0.9f, 1e-4f));
  // 100 percent at 96 DPI is the editor as it was drawn for 1920x1080, in any window that holds it.
  for (const auto& size : {std::pair<float, float>{1280.0f, 720.0f}, {1366.0f, 768.0f}, {1600.0f, 900.0f},
                           {1920.0f, 1030.0f}, {1920.0f, 1080.0f}, {2560.0f, 1440.0f}, {3840.0f, 2160.0f}}) {
    CHECK(EditorScaleFor(kDpi100, 1.0f, size.first, size.second) == 1.0f);
    const Layout l = ComputeLayout(size.first, size.second, EditorScaleFor(kDpi100, 1.0f, size.first, size.second),
                                   PanelState{});
    CHECK(l.top.h == 32 && l.status.h == 26);   // the same pixels in every window
  }
  // A screen at 125 or 150 percent makes it larger in step, as it makes every app.
  CHECK(Near(EditorScaleFor(kDpi125, 1.0f, 1920, 1080), 1.25f, 1e-4f));
  CHECK(Near(EditorScaleFor(kDpi150, 1.0f, 2560, 1440), 1.5f, 1e-4f));
  CHECK(Near(EditorScaleFor(kDpi150, 0.9f, 3840, 2160), 1.35f, 1e-4f));
  CHECK(Near(EditorScaleFor(kDpi200, 1.0f, 3840, 2160), 2.0f, 1e-4f));
  // The person's size still makes it larger or smaller (Settings > Editor), to the percent.
  CHECK(Near(EditorScaleFor(kDpi100, 0.87f, 1920, 1080), 0.87f, 1e-4f));
  CHECK(Near(EditorScaleFor(kDpi100, 1.3f, 1920, 1080), 1.3f, 1e-4f));
  CHECK(Near(EditorScaleFor(kDpi100, kInterfaceSizeLeast, 1920, 1080), 0.6f, 1e-4f));   // its words still read
}

// A window too small for the editor at its size makes it smaller, so that the top bar's controls
// keep apart and the picture keeps more than half of the window's width, but never so small that
// its words cannot be read.
void TestASmallWindowGetsASmallerEditor() {
  CHECK(Near(EditorScaleFor(kDpi100, 1.0f, 960, 540), 0.75f, 1e-4f));
  CHECK(Near(EditorScaleFor(kDpi150, 1.0f, 1280, 720), 1.0f, 1e-4f));
  CHECK(Near(EditorScaleFor(kDpi150, 1.0f, 1920, 1030), 1.5f, 1e-4f));   // full screen at 150 percent keeps it
  CHECK(Near(EditorScaleFor(kDpi150, 1.5f, 960, 540), 0.75f, 1e-4f));
  CHECK(Near(EditorScaleFor(kDpi100, 0.9f, 960, 540), 0.75f, 1e-4f));
  CHECK(Near(EditorScaleFor(kDpi100, 0.9f, 1152, 648), 0.9f, 1e-4f));    // the person's 90 percent from 1152 wide
  // A size the person made smaller than the room is theirs.
  CHECK(Near(EditorScaleFor(kDpi100, 0.7f, 960, 540), 0.7f, 1e-4f));
  CHECK(Near(EditorScaleFor(kDpi100, 1.0f, 640, 480), kMinScale, 1e-4f));
  // At the smallest window the panels keep their least widths and the picture more than half.
  for (const unsigned dpi : {kDpi100, kDpi125, kDpi150, kDpi200}) {
    const float s = EditorScaleFor(dpi, 1.0f, 960, 540);
    const Layout l = ComputeLayout(960, 540, s, PanelState{}, 960.0f / 540.0f, kWellPad);
    CHECK(l.left.w >= std::round(240 * s) && l.right.w >= std::round(300 * s));
    CHECK(l.picture.w >= 960 * 0.55f);
    CheckTiling(l, 960, 540);
  }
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
// window: 32 units. It was 44. It keeps that height with a frame to fit and with the panels hidden,
// and only clean view, which has no bar, takes it away.
void TestTopBarIsAsThinAsACaption() {
  CHECK(ComputeLayout(1920, 1080, 1.0f, PanelState{}).top.h == 32);
  CHECK(ComputeLayout(1782, 903, 0.85f, PanelState{}).top.h == 27);   // the user's window, at 0.85
  CHECK(ComputeLayout(1280, 720, 0.7f, PanelState{}).top.h == 22);
  CHECK(ComputeLayout(3840, 2160, 2.0f, PanelState{}).top.h == 64);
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
  const Layout small = ComputeLayout(1280, 720, 0.7f, PanelState{});
  CHECK(small.left.w == 192 && small.right.w == 230);   // 15% and 18% of the width, as at 1080p
  CHECK(small.top.h == 22 && small.status.h == 18 && small.timeline.h == 180);
  CheckTiling(small, 1280, 720);

  const Layout big = ComputeLayout(3840, 2160, 2.0f, PanelState{});
  CHECK(big.top.h == 64 && big.status.h == 52 && big.left.w == 560 && big.timeline.h == 540);
  CheckTiling(big, 3840, 2160);
}

// At the smallest window the panels sit at their minimums, and the picture still gets more than
// half of the window without the small-window rule squeezing them.
void TestFloorWindow() {
  const float s = EditorScaleFor(96, 1.0f, 960, 540);
  const Layout l = ComputeLayout(960, 540, s, PanelState{});
  CHECK(l.left.w == std::round(240 * s) && l.right.w == std::round(300 * s));
  CHECK(l.timeline.h == std::round(200 * s));
  CHECK(l.picture.w >= 960 * 0.55f && l.picture.h >= 540 * 0.6f);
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
  const Layout l = ComputeLayout(640, 480, EditorScaleFor(96, 1.0f, 640, 480), PanelState{});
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
  for (const unsigned dpi : {kDpi100, kDpi150}) {
    for (const auto& size : sizes) {
      const float w = size[0];
      const float h = size[1];
      const Layout l = ComputeLayout(w, h, EditorScaleFor(dpi, 1.0f, w, h), PanelState{}, w / h, kWellPad);
      float across = 0;
      float along = 0;
      BarsOf(l, &across, &along);
      CHECK(across <= 1 && along <= 1);
      CHECK(WholeFrame(l, w / h));
      // The timeline keeps room for its transport strip, its ruler and a track or two.
      CHECK(l.timeline.h >= std::round(140 * l.scale));
      CheckTiling(l, w, h);
    }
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
  for (const unsigned dpi : {kDpi100, kDpi150}) {
    for (const float shape : kShapes) {
      for (int wide = 960; wide <= 3840; wide += 8) {
        const float w = static_cast<float>(wide);
        const float h = std::round(w / shape);
        if (h < 540) continue;
        const float aspect = w / h;
        const Layout l = ComputeLayout(w, h, EditorScaleFor(dpi, 1.0f, w, h), PanelState{}, aspect, kWellPad);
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
          std::printf("  first window that fails: %.0fx%.0f at %u DPI (bars %.0f across, %.0f along; timeline %.0f)\n", w,
                      h, dpi, across, along, l.timeline.h);
        }
      }
    }
  }
  CHECK(tried > 3000);
  CHECK(failed == 0);
}

// The user's window (2026-12-06): the monitor shows the whole 1552x930 frame at 1026x615 with
// no bars, where a 16:9 monitor left bars above and below.
void TestUsersWindowShowsTheWholeFrame() {
  const float w = 1552;
  const float h = 930;
  const Layout l = ComputeLayout(w, h, 0.8f, PanelState{}, w / h, kWellPad);   // the scale it had then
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
  const Layout l = ComputeLayout(1552, 930, 0.8f, panels, 1552.0f / 930.0f, kWellPad);   // as above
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
  Layout l = ComputeLayout(w, h, EditorScaleFor(96, 1.0f, w, h), PanelState{}, w / h, kWellPad);
  const float largest = std::floor((h - l.top.h - l.status.h) * 0.6f);
  float across = 0;
  float along = 0;
  BarsOf(l, &across, &along);
  CHECK(l.timeline.h <= largest && across <= 1 && along <= 1 && WholeFrame(l, w / h));
  CheckTiling(l, w, h);

  l = ComputeLayout(w, h, EditorScaleFor(96, 1.0f, w, h), PanelState{}, 16.0f / 9.0f, kWellPad);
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

// A row of choices lights one, the nearest to the value. Editor sizes 1.15, 1.3 and 1.5 all lit at
// 1.5 when "within half" stood for "chosen".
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
bool TabsFit(float w, float h, float editor_scale, const PanelState& panels = PanelState{}) {
  const Layout l = ComputeLayout(w, h, editor_scale, panels, w / h, kWellPad);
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

// The page tabs at every window size from 960x540, on screens at 100 to 200 percent, and every
// editor size the settings take, the choices and numbers of one's own between them: no word is cut
// or touches its box.
void TestPageTabsFitAtAnySize() {
  int tried = 0;
  int failed = 0;
  for (const unsigned dpi : {kDpi100, kDpi125, kDpi150, kDpi200}) {
    for (const float size : {kInterfaceSizeLeast, 0.63f, 0.75f, 0.81f, 0.87f, 0.9f, 0.93f, 1.0f, 1.07f, 1.15f, 1.25f, 1.3f,
                             1.41f, kInterfaceSizeMost}) {
      for (const float shape : kShapes) {
        for (int wide = 960; wide <= 4800; wide += 16) {
          const float w = static_cast<float>(wide);
          const float h = std::round(w / shape);
          if (h < 540) continue;
          // The editor's scale as the plugin sets it (plugin/overlay.cpp).
          const float scale = EditorScaleFor(dpi, size, w, h);
          ++tried;
          if (!TabsFit(w, h, scale) && failed++ == 0) {
            std::printf("  first window whose tabs fail: %.0fx%.0f at scale %.2f\n", w, h, scale);
          }
        }
      }
    }
  }
  CHECK(tried > 56000);
  CHECK(failed == 0);
}

// The same with the panels sized by hand: a properties panel dragged to its least, or the
// outliner dragged wide, still leaves the tabs their room.
void TestPageTabsFitInPanelsSizedByHand() {
  int tried = 0;
  int failed = 0;
  const PanelSizes sizes[] = {{0, kPropertiesLeast, 0}, {0, 420, 0}, {kOutlinerLeast, kPropertiesLeast, 0},
                              {900, 0, 0}, {900, kPropertiesLeast, 0}, {3000, 3000, 0}, {0, 3000, 0}};
  for (const unsigned dpi : {kDpi100, kDpi150}) {
    for (const float size : {0.75f, 1.0f, kInterfaceSizeMost}) {
      for (const PanelSizes& sized : sizes) {
        for (const float shape : kShapes) {
          for (int wide = 960; wide <= 3840; wide += 32) {
            const float w = static_cast<float>(wide);
            const float h = std::round(w / shape);
            if (h < 540) continue;
            PanelState panels;
            panels.sized = sized;
            const float scale = EditorScaleFor(dpi, size, w, h);
            ++tried;
            if (!TabsFit(w, h, scale, panels) && failed++ == 0) {
              std::printf("  first window whose tabs fail: %.0fx%.0f at scale %.2f, panels %.0f %.0f\n", w, h, scale,
                          sized.left, sized.right);
            }
          }
        }
      }
    }
  }
  CHECK(tried > 10000);
  CHECK(failed == 0);
}

// --- panels sized by hand ----------------------------------------------------------------------

// A panel the person sized keeps that size, in units: it follows the scale. The others are sized
// by the layout as before.
void TestASizedPanelKeepsItsSize() {
  PanelState panels;
  panels.sized.left = 330;
  Layout l = ComputeLayout(1920, 1080, 1.0f, panels);
  CHECK(l.left.w == 330 && l.right.w == 346 && l.timeline.h == 270);
  CheckTiling(l, 1920, 1080);
  l = ComputeLayout(1920, 1080, 1.5f, panels);
  CHECK(l.left.w == 495);
  CheckTiling(l, 1920, 1080);

  panels = PanelState{};
  panels.sized.right = 420;
  l = ComputeLayout(1920, 1080, 1.0f, panels);
  CHECK(l.right.w == 420 && l.right.right() == 1920 && l.left.w == 280);
  CheckTiling(l, 1920, 1080);

  panels = PanelState{};
  panels.sized.timeline = 360;
  l = ComputeLayout(1920, 1080, 1.0f, panels);
  CHECK(l.timeline.h == 360 && l.timeline.bottom() == l.status.y);
  CheckTiling(l, 1920, 1080);
  // With a frame to fit, a sized timeline keeps its height too.
  l = ComputeLayout(1920, 1080, 1.0f, panels, 1920.0f / 1080.0f, kWellPad);
  CHECK(l.timeline.h == 360);
  CheckTiling(l, 1920, 1080);
}

// A size below what the panel's content needs is held at that least; a size the picture has no
// room for is held where the picture keeps its share: the sides at most 55 percent of the width
// together, the timeline at most 60 percent of the height under the top bar.
void TestASizedPanelKeepsItsContentAndThePicturesRoom() {
  PanelState panels;
  panels.sized = {20, 20, 20};
  Layout l = ComputeLayout(1920, 1080, 1.0f, panels);
  CHECK(l.left.w == kOutlinerLeast && l.right.w == kPropertiesLeast && l.timeline.h == kTimelineLeast);
  CheckTiling(l, 1920, 1080);

  panels.sized = {0, 3000, 3000};
  l = ComputeLayout(1920, 1080, 1.0f, panels);
  CHECK(l.left.w == 280);                                       // the outliner keeps its own
  CHECK(l.left.w + l.right.w == std::floor(1920 * 0.55f));      // the properties take the rest of the room
  CHECK(l.timeline.h == std::floor((1080 - 32 - 26) * 0.6f));
  CheckTiling(l, 1920, 1080);

  // Both sides sized past the room give way in proportion to what each has above its least.
  panels.sized = {1200, 1200, 0};
  l = ComputeLayout(1920, 1080, 1.0f, panels);
  CHECK(l.left.w + l.right.w == std::floor(1920 * 0.55f));
  CHECK(l.left.w >= kOutlinerLeast && l.right.w >= kPropertiesLeast);
  CHECK(Near((1200 - l.left.w) / (1200 - kOutlinerLeast), (1200 - l.right.w) / (1200 - kPropertiesLeast), 0.01f));
  CheckTiling(l, 1920, 1080);
  panels.sized = {3000, kPropertiesLeast, 0};
  l = ComputeLayout(1920, 1080, 1.0f, panels);
  CHECK(l.right.w == kPropertiesLeast && l.left.w == std::floor(1920 * 0.55f) - kPropertiesLeast);
  CheckTiling(l, 1920, 1080);
}

// A hidden panel takes no room whatever its size; a collapsed timeline keeps only its transport
// strip. The size waits for the panel to come back.
void TestAHiddenPanelLeavesItsSize() {
  PanelState panels;
  panels.sized = {400, 400, 400};
  panels.left = false;
  panels.timeline = false;
  const Layout l = ComputeLayout(1920, 1080, 1.0f, panels);
  CHECK(l.left.w == 0 && l.timeline.h == 40 && l.right.w == 400);
  CheckTiling(l, 1920, 1080);
}

// With a frame to fit, the layout still fits it around what the person sized: a sized side
// leaves the spare width to the other, a sized timeline leaves the sides to take the width the
// picture cannot use. Only sides that are both sized leave bars beside the picture, and a
// timeline sized lower than the frame needs leaves them above and below, as a collapsed one does.
void TestTheFrameFitsAroundSizedPanels() {
  const float aspect = 1920.0f / 1080.0f;
  const PanelSizes cases[] = {{360, 0, 0}, {0, 460, 0}, {0, 0, 420}, {360, 0, 420}};
  for (const PanelSizes& sized : cases) {
    PanelState panels;
    panels.sized = sized;
    const Layout l = ComputeLayout(1920, 1080, 1.0f, panels, aspect, kWellPad);
    float across = 0;
    float along = 0;
    BarsOf(l, &across, &along);
    CHECK(WholeFrame(l, aspect));
    CHECK(across <= 1 && along <= 1);
    if (sized.left > 0) CHECK(l.left.w == sized.left);
    if (sized.right > 0) CHECK(l.right.w == sized.right);
    if (sized.timeline > 0) CHECK(l.timeline.h == sized.timeline);
    CheckTiling(l, 1920, 1080);
  }
  PanelState both;
  both.sized = {300, 320, 420};
  Layout l = ComputeLayout(1920, 1080, 1.0f, both, aspect, kWellPad);
  float across = 0;
  float along = 0;
  BarsOf(l, &across, &along);
  CHECK(l.left.w == 300 && l.right.w == 320 && l.timeline.h == 420);
  CHECK(WholeFrame(l, aspect) && across > 1);
  CheckTiling(l, 1920, 1080);

  PanelState low;
  low.sized.timeline = 200;
  l = ComputeLayout(1920, 1080, 1.0f, low, aspect, kWellPad);
  BarsOf(l, &across, &along);
  CHECK(l.timeline.h == 200 && WholeFrame(l, aspect) && across <= 1 && along > 1);
  CheckTiling(l, 1920, 1080);
}

// Whatever the person sized, at any window and scale, the regions tile the window, the timeline
// stays under its largest, and the picture shows the whole frame at no less than three tenths of
// the window's width.
void TestSizedPanelsTileAnyWindow() {
  const PanelSizes cases[] = {{1, 1, 1}, {200, 300, 140}, {500, 0, 0}, {0, 900, 0}, {0, 0, 900}, {4000, 4000, 4000},
                              {kOutlinerLeast, 4000, 140}};
  int tried = 0;
  int failed = 0;
  for (const PanelSizes& sized : cases) {
    for (const float shape : kShapes) {
      for (int wide = 960; wide <= 3840; wide += 24) {
        const float w = static_cast<float>(wide);
        const float h = std::round(w / shape);
        if (h < 540) continue;
        for (const unsigned dpi : {kDpi100, kDpi150}) {
          PanelState panels;
          panels.sized = sized;
          const Layout l = ComputeLayout(w, h, EditorScaleFor(dpi, 1.0f, w, h), panels, w / h, kWellPad);
          const bool ok = Tiles(l, w, h) &&
                          l.timeline.h <= std::max(std::round(40 * l.scale), std::floor((h - l.top.h - l.status.h) * 0.6f)) &&
                          WholeFrame(l, w / h) && l.monitor.w >= w * 0.3f;
          ++tried;
          if (!ok && failed++ == 0) {
            std::printf("  first window that fails: %.0fx%.0f at %u DPI, sizes %.0f %.0f %.0f\n", w, h, dpi, sized.left,
                        sized.right, sized.timeline);
          }
        }
      }
    }
  }
  CHECK(tried > 4000);
  CHECK(failed == 0);
}

// --- the panels' edges -------------------------------------------------------------------------

// Each inner edge has a thin band to take hold of: on the panel's seam and in the picture's well
// beside it, so the panel's own scroll bar keeps every pixel. A hidden panel or a collapsed
// timeline has none, nor does clean view.
void TestEachInnerEdgeHasABand() {
  PanelState panels;
  const Layout l = ComputeLayout(1920, 1080, 1.0f, panels, 1920.0f / 1080.0f, kWellPad);
  const Rect left = SplitterBand(l, panels, Splitter::Left);
  const Rect right = SplitterBand(l, panels, Splitter::Right);
  const Rect timeline = SplitterBand(l, panels, Splitter::Timeline);
  CHECK(left.x == l.left.right() - 1 && left.w == 6 && left.y == l.left.y && left.bottom() == l.timeline.y);
  CHECK(right.x == l.right.x - 5 && right.w == 6 && right.y == l.right.y && right.bottom() == l.timeline.y);
  // The timeline's runs along its top seam and the strip under it, above its transport buttons:
  // the panels beside the picture keep their last rows.
  CHECK(timeline.y == l.timeline.y && timeline.h == 6 && timeline.x == 0 && timeline.w == 1920);
  CHECK(!Overlap(timeline, l.left) && !Overlap(timeline, l.right) && !Overlap(timeline, l.picture));
  // Wholly in the picture's well and on the seam: nothing of the monitor.
  CHECK(!Overlap(left, l.monitor) && !Overlap(right, l.monitor) && !Overlap(timeline, l.monitor));
  CHECK(Whole(left) && Whole(right) && Whole(timeline));

  // Larger at a larger scale, with the seam two pixels wide from 1.5.
  const Layout big = ComputeLayout(3840, 2160, 2.0f, panels, 3840.0f / 2160.0f, kWellPad);
  const Rect big_left = SplitterBand(big, panels, Splitter::Left);
  CHECK(big_left.x == big.left.right() - 2 && big_left.w == 12);

  PanelState hidden;
  hidden.left = false;
  hidden.timeline = false;
  const Layout h = ComputeLayout(1920, 1080, 1.0f, hidden, 1920.0f / 1080.0f, kWellPad);
  CHECK(SplitterBand(h, hidden, Splitter::Left).w == 0);
  CHECK(SplitterBand(h, hidden, Splitter::Timeline).w == 0);
  const Rect alone = SplitterBand(h, hidden, Splitter::Right);
  CHECK(alone.w == 6 && alone.bottom() == h.right.bottom());   // no timeline's band to leave room for
  PanelState clean;
  clean.clean = true;
  const Layout c = ComputeLayout(1920, 1080, 1.0f, clean);
  CHECK(SplitterBand(c, clean, Splitter::Right).w == 0 && SplitterBand(c, clean, Splitter::Timeline).w == 0);
}

// An edge dragged to a place gives its panel the size, in whole units, that puts the edge there,
// held between what the panel's content needs and the room the picture keeps, with the other
// panels where they are.
void TestAnEdgeDraggedGivesItsPanelASize() {
  PanelState panels;
  const Layout l = ComputeLayout(1920, 1080, 1.0f, panels, 1920.0f / 1080.0f, kWellPad);
  CHECK(SplitterSize(Splitter::Left, 400, l, 1920, 1080) == 400);
  CHECK(SplitterSize(Splitter::Left, 10, l, 1920, 1080) == kOutlinerLeast);
  CHECK(SplitterSize(Splitter::Left, 1900, l, 1920, 1080) == std::floor(1920 * 0.55f) - l.right.w);
  CHECK(SplitterSize(Splitter::Right, 1920 - 450, l, 1920, 1080) == 450);
  CHECK(SplitterSize(Splitter::Right, 1910, l, 1920, 1080) == kPropertiesLeast);
  CHECK(SplitterSize(Splitter::Right, 0, l, 1920, 1080) == std::floor(1920 * 0.55f) - l.left.w);
  CHECK(SplitterSize(Splitter::Timeline, l.status.y - 333, l, 1920, 1080) == 333);
  CHECK(SplitterSize(Splitter::Timeline, l.status.y - 5, l, 1920, 1080) == kTimelineLeast);
  CHECK(SplitterSize(Splitter::Timeline, 0, l, 1920, 1080) == std::floor((1080 - 32 - 26) * 0.6f));
  CHECK(SplitterSize(Splitter::None, 400, l, 1920, 1080) == 0);

  // In units, at another scale: the same edge in pixels is fewer units at a larger scale.
  const Layout big = ComputeLayout(3840, 2160, 2.0f, panels, 3840.0f / 2160.0f, kWellPad);
  CHECK(SplitterSize(Splitter::Left, 800, big, 3840, 2160) == 400);
  CHECK(SplitterSize(Splitter::Left, 801, big, 3840, 2160) == 401);   // to the nearest unit

  // And the layout puts the edge where it was dragged.
  for (const float x : {420.0f, 517.0f, 640.0f}) {
    PanelState sized = panels;
    sized.sized.left = SplitterSize(Splitter::Left, x, l, 1920, 1080);
    CHECK(ComputeLayout(1920, 1080, 1.0f, sized, 1920.0f / 1080.0f, kWellPad).left.right() == x);
  }
  for (const float y : {600.0f, 700.0f, 781.0f}) {
    PanelState sized = panels;
    sized.sized.timeline = SplitterSize(Splitter::Timeline, y, l, 1920, 1080);
    CHECK(ComputeLayout(1920, 1080, 1.0f, sized, 1920.0f / 1080.0f, kWellPad).timeline.y == y);
  }
}

// The top bar as the lab measured it, in units (scale 1, the game's window): the menus end at 420,
// Record is 114 wide, Play Cine 127, Camera 104; the search field's words and key take 190; at the
// right end the window's three 46-unit buttons, undo and redo, the panels' buttons.
TopBarParts BarOfWidth(float width, bool in_game) {
  TopBarParts p;
  p.width = width;
  p.start = 424;
  p.record = 114;
  p.cine = 127;
  p.camera = 104;
  p.gap = 8;
  p.search_most = std::min(340.0f, width * 0.28f);
  p.search_least = 190;
  const float right_end = width - (in_game ? 46.0f * 3 + 4 : 8.0f) - 1;
  p.history_left = right_end - 10 - (26 * 2 - 1);
  p.views_left = p.history_left - 10 - (26 * 3 - 2);
  p.margin = 10;
  return p;
}

float MiddleEnd(const TopBarParts& p, const TopBarPlaces& at) {
  return at.search_x + at.search_w + p.gap + p.cine + p.gap + p.camera;
}

// Found in the lab on 2026-12-09, with the editor at its own size in a window: in the game's 1280x720
// window at 100 percent the top bar's undo and redo and its minimise button lay over Camera. The bar
// was laid out for at least 1920 units, which the old scale always gave a 16:9 window.
void TestTheTopBarsControlsNeverMeet() {
  // The user's case and the room's: the middle ends before the right end, the search field keeps
  // its words, and Record stays past the menus.
  for (const bool in_game : {true, false}) {
    for (float width = kRoomWidth; width <= 4000; width += 1) {
      const TopBarParts p = BarOfWidth(width, in_game);
      const TopBarPlaces at = PlaceTopBar(p);
      const float right = (at.views ? p.views_left : p.history_left) - p.margin;
      if (MiddleEnd(p, at) > right + 0.5f || at.search_w < p.search_least || at.search_x - p.gap - p.record < p.start - 0.5f) {
        std::printf("  the top bar's controls meet at %.0f units%s\n", width, in_game ? " in the game" : "");
        CHECK(false);
        break;
      }
    }
  }
  // At 1280 in the game the search field gave way: narrower than its most, and the panels' buttons
  // went before anything met.
  const TopBarParts tight = BarOfWidth(1280, true);
  const TopBarPlaces at = PlaceTopBar(tight);
  CHECK(at.search_w < tight.search_most && at.search_w >= tight.search_least && !at.views);
  // Wide, the bar is as it was: the search field at its most, centred, every button there.
  const TopBarParts wide = BarOfWidth(1920, true);
  const TopBarPlaces full = PlaceTopBar(wide);
  CHECK(full.search_w == 340 && full.views && full.search_x == std::round((1920 - 340) / 2.0f));
}

// Found in the lab on 2026-12-09, with the editor at its own size in a window: in a 1280x720 window
// Settings (820 x 620 units) opened centred on the picture, which lies high in a short window, with
// its title strip above the screen's top and out of reach.
void TestAWindowOfItsOwnOpensOnTheScreen() {
  const Layout l = ComputeLayout(1280, 720, 1.0f, PanelState{}, 1280.0f / 720.0f, kWellPad);
  const Rect settings = FirstPlace(l, 1280, 720, 820, 620);
  CHECK(settings.y >= l.top.bottom() && settings.bottom() <= 720 && settings.x >= 0 && settings.right() <= 1280);
  CHECK(settings.w == 820 && settings.h == 620);
  // Where it fits, it stands over the middle of the picture, as before.
  const Layout big = ComputeLayout(1920, 1080, 1.0f, PanelState{}, 1920.0f / 1080.0f, kWellPad);
  const Rect small = FirstPlace(big, 1920, 1080, 400, 300);
  CHECK(Near(small.x + 200, big.picture.x + big.picture.w * 0.5f, 0.5f) &&
        Near(small.y + 150, big.picture.y + big.picture.h * 0.5f, 0.5f));
  // Too tall to go under the top bar: from the screen's top. Larger than the window: the window.
  const Rect tall = FirstPlace(l, 1280, 720, 600, 700);
  CHECK(tall.y == 0 && tall.bottom() <= 720);
  const Rect huge = FirstPlace(l, 1280, 720, 2000, 2000);
  CHECK(huge.x == 0 && huge.y == 0 && huge.w == 1280 && huge.h == 720);
  // At any window and DPI, any first size: wholly on the screen, in whole pixels.
  int off = 0;
  for (int wide = 960; wide <= 3840; wide += 80) {
    const float w = static_cast<float>(wide);
    const float h = std::round(w * 9.0f / 16.0f);
    for (const unsigned dpi : {kDpi100, kDpi150}) {
      const float s = EditorScaleFor(dpi, 1.0f, w, h);
      const Layout at = ComputeLayout(w, h, s, PanelState{}, w / h, kWellPad);
      for (const float units : {300.0f, 560.0f, 820.0f}) {
        const Rect r = FirstPlace(at, w, h, std::min(std::round(units * s), w), std::min(std::round(units * 0.75f * s), h));
        if (r.x < 0 || r.y < 0 || r.right() > w || r.bottom() > h || !Whole(r)) ++off;
      }
    }
  }
  CHECK(off == 0);
}

// Found in the lab on 2026-12-09, with the editor at its own size in a window: in a 1280x720 window
// the keyboard shortcuts sheet (F1) ran past the window's foot, its last rows and its edge cut off.
// Two columns made it 753 units high.
void TestTheShortcutSheetFitsAShortWindow() {
  // Its groups as the editor has them: Playback, Camera, Actor, Edit, View, File, Settings, Window,
  // each a title and its rows (DirectorUi::DrawShortcutSheet, at scale 1).
  std::vector<float> groups;
  for (const int rows : {9, 4, 1, 3, 7, 4, 1, 1}) groups.push_back(36.0f + 29.0f * static_cast<float>(rows) + 10.0f);
  const float chrome = 76;
  CHECK(SheetHeight(groups, 2, chrome) > 720 - 40);   // what was drawn
  CHECK(SheetColumns(groups, 3, chrome, 720 - 40) == 3);
  CHECK(SheetHeight(groups, 3, chrome) <= 720 - 40);
  // A window tall enough keeps the two columns it had; one too narrow for three keeps two.
  CHECK(SheetColumns(groups, 3, chrome, 1080 - 40) == 2);
  CHECK(SheetColumns(groups, 2, chrome, 720 - 40) == 2);
  CHECK(SheetColumns(groups, 1, chrome, 720 - 40) == 1);
  float all = chrome;
  for (const float g : groups) all += g;
  CHECK(SheetHeight(groups, 1, chrome) == all);
}

}  // namespace

int main() {
  TestDpiScale();
  TestRoomScale();
  TestTheEditorKeepsItsSizeInAWindow();
  TestASmallWindowGetsASmallerEditor();
  TestFullHd();
  TestTopBarIsAsThinAsACaption();
  TestSmallAndLarge();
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
  TestPageTabsFitInPanelsSizedByHand();
  TestASizedPanelKeepsItsSize();
  TestASizedPanelKeepsItsContentAndThePicturesRoom();
  TestAHiddenPanelLeavesItsSize();
  TestTheFrameFitsAroundSizedPanels();
  TestSizedPanelsTileAnyWindow();
  TestEachInnerEdgeHasABand();
  TestAnEdgeDraggedGivesItsPanelASize();
  TestTheTopBarsControlsNeverMeet();
  TestAWindowOfItsOwnOpensOnTheScreen();
  TestTheShortcutSheetFitsAShortWindow();
  return test::Finish("ui_layout_tests");
}
