#include "core/ram_preview.h"

#include "check.h"

namespace {

using namespace bf6d;

void PlanRespectsAspectStepAndBudget() {
  RamPreviewRequest req;
  req.start_frame = 0;
  req.end_frame = 600;
  req.step = 2;
  req.max_height = 540;
  req.budget_bytes = 1024ull * 1024ull * 1024ull;

  const RamPreviewPlan p = PlanRamPreview(req, 1920, 1080);
  CHECK(p.width == 960);
  CHECK(p.height == 540);
  CHECK(p.total_frames == 301);
  CHECK(p.end_frame == 600);
  CHECK(!p.capped_by_budget);
  CHECK(p.estimated_bytes <= req.budget_bytes);

  // Tight budget scales height down before capping frames.
  RamPreviewRequest tight = req;
  tight.budget_bytes = 300ull * 1024ull * 1024ull;
  const RamPreviewPlan pt = PlanRamPreview(tight, 1920, 1080);
  CHECK(pt.height >= kMinRamPreviewHeight);
  CHECK(pt.height < 540);
  CHECK(pt.estimated_bytes <= tight.budget_bytes);

  // Tiny budget caps total frames at 360p cleanly.
  RamPreviewRequest tiny = req;
  tiny.end_frame = 3600;
  tiny.step = 1;
  tiny.budget_bytes = 64ull * 1024ull * 1024ull;
  const RamPreviewPlan pn = PlanRamPreview(tiny, 1920, 1080);
  CHECK(pn.height == kMinRamPreviewHeight);
  CHECK(pn.capped_by_budget);
  CHECK(pn.estimated_bytes <= tiny.budget_bytes);
}

void DownsampleRgbProducesAccurateRgba() {
  // 4x2 solid red/green checkerboard -> 2x1 output.
  std::vector<uint8_t> rgb(4 * 2 * 3, 0);
  for (int y = 0; y < 2; ++y) {
    for (int x = 0; x < 4; ++x) {
      const size_t idx = static_cast<size_t>(y * 4 + x) * 3;
      rgb[idx + 0] = x < 2 ? 200 : 40;
      rgb[idx + 1] = x < 2 ? 20 : 220;
      rgb[idx + 2] = 100;
    }
  }
  std::vector<uint8_t> rgba;
  CHECK(DownsampleRgbToRgba(rgb.data(), 4, 2, 2, 1, &rgba));
  CHECK(rgba.size() == 2 * 1 * 4);
  CHECK(rgba[0] == 200 && rgba[1] == 20 && rgba[2] == 100 && rgba[3] == 255);
  CHECK(rgba[4] == 40 && rgba[5] == 220 && rgba[6] == 100 && rgba[7] == 255);
}

void StoreLookupSnapsRangesAndDetectsStaleness() {
  RamPreviewRequest req;
  req.start_frame = 10;
  req.end_frame = 20;
  req.step = 2;
  req.max_height = 360;
  const RamPreviewPlan plan = PlanRamPreview(req, 640, 360);

  RamPreviewStore store;
  store.Begin(plan, /*doc_revision=*/42, /*camera_id=*/2);

  auto make_frame = [&](uint8_t marker) {
    auto buf = std::make_shared<std::vector<uint8_t>>(plan.frame_bytes, marker);
    return buf;
  };
  CHECK(store.Store(10, make_frame(10)));
  CHECK(store.Store(12, make_frame(12)));
  CHECK(store.Store(14, make_frame(14)));
  CHECK(store.Store(18, make_frame(18)));
  store.Finish(false);

  // Ranges merge adjacent step=2 slots and split gaps.
  const RamPreviewSnapshot snap = store.Snapshot(42, 2);
  CHECK(!snap.caching);
  CHECK(!snap.stale);
  CHECK(snap.cached_frames == 4);
  CHECK(snap.ranges.size() == 2);
  CHECK(snap.ranges[0] == (FrameRange{10, 15}));
  CHECK(snap.ranges[1] == (FrameRange{18, 19}));

  // Exact hit & odd-frame nearest snap (prefer <= frame on tie).
  CachedFrame hit;
  CHECK(store.Lookup(10, 42, 2, false, &hit));
  CHECK(hit.frame == 10 && (*hit.pixels)[0] == 10 && !hit.stale);
  CHECK(store.Lookup(11, 42, 2, false, &hit));
  CHECK(hit.frame == 10);  // equidistant 10 vs 12 -> prefers 10
  CHECK(store.Lookup(13, 42, 2, false, &hit));
  CHECK(hit.frame == 12);

  // Edit invalidates freshness; allow_stale=false rejects, allow_stale=true returns stale=true.
  CHECK(!store.Lookup(10, 43, 2, false, &hit));
  CHECK(store.Lookup(10, 43, 2, true, &hit));
  CHECK(hit.stale);
  CHECK(store.Snapshot(43, 2).stale);

  // Different camera rejects.
  CHECK(!store.Lookup(10, 42, 99, true, &hit));

  // Clear frees everything.
  store.Clear();
  CHECK(store.Snapshot(42, 2).cached_frames == 0);
  CHECK(store.Snapshot(42, 2).bytes_used == 0);
}

}  // namespace

int main() {
  PlanRespectsAspectStepAndBudget();
  DownsampleRgbProducesAccurateRgba();
  StoreLookupSnapsRangesAndDetectsStaleness();
  return test::Finish("ram_preview_tests");
}
