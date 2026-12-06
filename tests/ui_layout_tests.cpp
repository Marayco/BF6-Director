#include <cmath>

#include "check.h"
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

// Every pixel of the window belongs to exactly one region.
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
}

void TestAutoScale() {
  CHECK(AutoScale(1080) == 1.0f);
  CHECK(AutoScale(720) == 0.8f);                       // never smaller than readable
  CHECK(std::fabs(AutoScale(1440) - 1.35f) < 1e-4f);   // quantised to 0.05
  CHECK(AutoScale(2160) == 2.0f);
  CHECK(AutoScale(4320) == 2.5f);
}

void TestFullHd() {
  const Layout l = ComputeLayout(1920, 1080, 1.0f, PanelState{});
  CHECK(l.top.h == 44 && l.top.w == 1920 && l.top.y == 0);
  CHECK(l.status.h == 26 && l.status.bottom() == 1080);
  CHECK(l.timeline.h == 270 && l.timeline.w == 1920 && l.timeline.bottom() == l.status.y);
  CHECK(l.left.w == 280 && l.left.x == 0 && l.left.y == 44);
  CHECK(l.right.w == 346 && l.right.right() == 1920);
  CHECK(l.picture.x == 280 && l.picture.y == 44 && l.picture.w == 1920 - 280 - 346 && l.picture.h == 1080 - 44 - 26 - 270);
  CheckTiling(l, 1920, 1080);
}

void TestSmallAndLarge() {
  const Layout small = ComputeLayout(1280, 720, AutoScale(720), PanelState{});
  CHECK(small.left.w == 192 && small.right.w == 240);   // the minimums, at scale 0.8
  CHECK(small.top.h == 35);
  CheckTiling(small, 1280, 720);

  const Layout big = ComputeLayout(3840, 2160, AutoScale(2160), PanelState{});
  CHECK(big.top.h == 88 && big.status.h == 52 && big.left.w == 560 && big.timeline.h == 540);
  CheckTiling(big, 3840, 2160);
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
  const Layout l = ComputeLayout(1920, 1080, 1.0f, panels);
  CHECK(l.picture.x == 0 && l.picture.y == 0 && l.picture.w == 1920 && l.picture.h == 1080);
  CHECK(l.top.h == 0 && l.left.w == 0 && l.right.w == 0 && l.timeline.h == 0 && l.status.h == 0);
}

void TestNarrowWindowKeepsThePicture() {
  const Layout l = ComputeLayout(640, 480, 0.8f, PanelState{});
  CHECK(l.picture.w >= 640 * 0.45f);
  CHECK(l.picture.h >= 480 * 0.30f);
  CHECK(l.left.w > 0 && l.right.w > 0);
  CheckTiling(l, 640, 480);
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

}  // namespace

int main() {
  TestAutoScale();
  TestFullHd();
  TestSmallAndLarge();
  TestCollapsedPanels();
  TestCleanView();
  TestNarrowWindowKeepsThePicture();
  TestFitAspect();
  return test::Finish("ui_layout_tests");
}
