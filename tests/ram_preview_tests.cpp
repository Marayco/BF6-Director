#include "core/ram_preview.h"

#include <cmath>
#include <cstdlib>

#include "check.h"

namespace {

using namespace bf6d;

void TargetDimensionsAndBc1Sizing() {
  uint32_t w = 0, h = 0;
  CHECK(ScrubTargetDimensions(1920, 1080, kDefaultRamPreviewHeight, &w, &h));
  CHECK(w == 960 && h == 540);
  CHECK((w & 3u) == 0 && (h & 3u) == 0);
  CHECK(Bc1ByteSize(w, h) == 259200u);  // 8x smaller than 960*540*4 RGBA8

  // Maximized windowed BF6 (1920x1030) produces multiple-of-4 dimensions preserving aspect.
  CHECK(ScrubTargetDimensions(1920, 1030, kDefaultRamPreviewHeight, &w, &h));
  CHECK(w == 1008 && h == 540);
  CHECK(Bc1ByteSize(w, h) == 272160u);

  // Smaller source clamps to source height without upscaling.
  CHECK(ScrubTargetDimensions(640, 300, kDefaultRamPreviewHeight, &w, &h));
  CHECK(h == 300 && w == 640);

  // Invalid inputs rejected cleanly.
  CHECK(!ScrubTargetDimensions(2, 2, 540, &w, &h));
  CHECK(Bc1ByteSize(100, 102) == 0);
  CHECK(Bc1ByteSize(0, 540) == 0);
}

void EncodeDecodeRoundTripFormats() {
  constexpr uint32_t W = 12, H = 8;
  // Padded row pitch (> W*4) verifies stride handling.
  constexpr size_t Pitch = W * 4 + 32;

  auto test_format = [&](uint32_t fmt) {
    std::vector<uint8_t> surf(Pitch * H, 0xCC);
    std::vector<uint8_t> expected(W * H * 3, 0);
    for (uint32_t y = 0; y < H; ++y) {
      for (uint32_t x = 0; x < W; ++x) {
        uint8_t r = 0, g = 0, b = 0;
        if (x < 4) {
          // Block col 0: uniform solid color (tests fast path & exact R/G/B channel order).
          r = 212;
          g = 108;
          b = 36;
        } else if (x < 8) {
          // Block col 1: anti-correlated orange-fireball -> cool-sky gradient (tests PCA + least-squares).
          const float t = static_cast<float>((x - 4) + y) / 10.0f;
          r = static_cast<uint8_t>(240.0f * (1.0f - t) + 24.0f * t);
          g = static_cast<uint8_t>(140.0f * (1.0f - t) + 88.0f * t);
          b = static_cast<uint8_t>(20.0f * (1.0f - t) + 228.0f * t);
        } else {
          // Block col 2: sharp two-tone edge (crimson vs teal).
          const bool left = (x - 8) < 2;
          r = left ? 228 : 24;
          g = left ? 36 : 196;
          b = left ? 44 : 208;
        }
        expected[(y * W + x) * 3 + 0] = r;
        expected[(y * W + x) * 3 + 1] = g;
        expected[(y * W + x) * 3 + 2] = b;

        uint8_t* p = surf.data() + static_cast<size_t>(y) * Pitch + static_cast<size_t>(x) * 4u;
        if (fmt == kDxgiFormatR8G8B8A8Unorm) {
          p[0] = r;
          p[1] = g;
          p[2] = b;
          p[3] = 255;
        } else if (fmt == kDxgiFormatB8G8R8A8Unorm) {
          p[0] = b;
          p[1] = g;
          p[2] = r;
          p[3] = 255;
        } else if (fmt == kDxgiFormatR10G10B10A2Unorm) {
          const uint32_t r10 = static_cast<uint32_t>(r) << 2;
          const uint32_t g10 = static_cast<uint32_t>(g) << 2;
          const uint32_t b10 = static_cast<uint32_t>(b) << 2;
          const uint32_t v = r10 | (g10 << 10) | (b10 << 20) | (3u << 30);
          p[0] = static_cast<uint8_t>(v & 0xFFu);
          p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
          p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
          p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
        }
      }
    }

    std::vector<uint8_t> bc1;
    CHECK(EncodeBc1FromSurface(surf.data(), Pitch, W, H, fmt, &bc1));
    CHECK(bc1.size() == Bc1ByteSize(W, H));

    std::vector<uint8_t> rgba;
    CHECK(DecodeBc1ToRgba(bc1.data(), bc1.size(), W, H, &rgba));
    CHECK(rgba.size() == W * H * 4);

    double err_sum = 0.0;
    for (uint32_t i = 0; i < W * H; ++i) {
      CHECK(rgba[i * 4 + 3] == 255);
      err_sum += std::abs(static_cast<int>(rgba[i * 4 + 0]) - static_cast<int>(expected[i * 3 + 0]));
      err_sum += std::abs(static_cast<int>(rgba[i * 4 + 1]) - static_cast<int>(expected[i * 3 + 1]));
      err_sum += std::abs(static_cast<int>(rgba[i * 4 + 2]) - static_cast<int>(expected[i * 3 + 2]));
    }
    const double mae = err_sum / static_cast<double>(W * H * 3);
    CHECK(mae < 4.5);
  };

  test_format(kDxgiFormatR8G8B8A8Unorm);
  test_format(kDxgiFormatB8G8R8A8Unorm);
  test_format(kDxgiFormatR10G10B10A2Unorm);

  // Unsupported format (e.g. DXGI_FORMAT_R16G16B16A16_FLOAT = 10) fails cleanly.
  std::vector<uint8_t> dummy(Pitch * H, 0);
  std::vector<uint8_t> bc1;
  CHECK(!EncodeBc1FromSurface(dummy.data(), Pitch, W, H, 10, &bc1));
}

void PassiveStoreBoundsInvalidationAndEviction() {
  constexpr uint32_t W = 64, H = 64;
  const size_t frame_bytes = Bc1ByteSize(W, H);
  CHECK(frame_bytes == 2048u);

  RamPreviewStore store;
  auto make_bc1 = [&](uint8_t marker) { return std::make_shared<std::vector<uint8_t>>(frame_bytes, marker); };

  // Pass 1 stores frames 10, 12, 14, 20.
  CHECK(store.StorePassive(10, 1, 42, 2, W, H, 1, 10, make_bc1(10)));
  CHECK(store.StorePassive(12, 1, 42, 2, W, H, 1, 11, make_bc1(12)));
  CHECK(store.StorePassive(14, 1, 42, 2, W, H, 1, 13, make_bc1(14)));
  CHECK(store.StorePassive(20, 1, 42, 2, W, H, 1, 15, make_bc1(20)));

  CHECK(store.HasFrame(10, 1, 42, 2));
  CHECK(store.HasFrameFromPass(10, 1, 42, 2, 1));
  CHECK(!store.HasFrameFromPass(10, 1, 42, 2, 2));
  CHECK(!store.HasFrame(11, 1, 42, 2));
  CHECK(!store.HasFrame(10, 1, 43, 2));

  // Settled paused frame (pass_id=0) never clobbers an existing playback-pass frame.
  CHECK(!store.StorePassive(10, 1, 42, 2, W, H, 0, -1, make_bc1(99)));
  CachedFrame hit;
  CHECK(store.LookupNearest(10, 1, 42, 2, 2, 0, 100, &hit));
  CHECK((*hit.bc1)[0] == 10);
  const uint64_t tag_pass1 = hit.tag;

  // Snapshot merges <= 3-frame gaps cleanly into emerald hairline spans.
  const RamPreviewSnapshot snap = store.Snapshot(1, 42, 2);
  CHECK(snap.cached_frames == 4);
  CHECK(snap.width == W && snap.height == H);
  CHECK(snap.bytes_used == 4 * frame_bytes);
  CHECK(snap.ranges.size() == 2);
  CHECK(snap.ranges[0] == (FrameRange{10, 14}));
  CHECK(snap.ranges[1] == (FrameRange{20, 20}));

  // Nearest lookup within tolerance and clamped by explosion cue boundary.
  CHECK(store.LookupNearest(11, 1, 42, 2, 2, 0, 100, &hit));
  CHECK(hit.frame == 10 || hit.frame == 12);
  // Boundary at frame 12 prevents frame 11 from snapping forward across a detonation at 12.
  CHECK(store.LookupNearest(11, 1, 42, 2, 2, 0, 11, &hit));
  CHECK(hit.frame == 10);
  // Out of tolerance misses.
  CHECK(!store.LookupNearest(17, 1, 42, 2, 2, 0, 100, &hit));

  // Coherent Pass 2 sweeps odd/even Pass-1 frames even if intermediate jobs were dropped from the
  // encoder queue (so caller passed sweep_from=13 instead of 12, store still sweeps from last_pass_frame+1!).
  CHECK(store.StorePassive(11, 1, 42, 2, W, H, 2, 10, make_bc1(111)));
  CHECK(store.StorePassive(13, 1, 42, 2, W, H, 2, 13, make_bc1(113)));
  CHECK(!store.HasFrame(10, 1, 42, 2));  // Pass 1 frame 10 swept by pass_start
  CHECK(!store.HasFrame(12, 1, 42, 2));  // Pass 1 frame 12 swept despite dropped intermediate job!
  CHECK(store.HasFrameFromPass(11, 1, 42, 2, 2));
  CHECK(store.HasFrameFromPass(13, 1, 42, 2, 2));
  CHECK(store.HasFrameFromPass(14, 1, 42, 2, 1));  // Untouched outside [10, 13]
  CHECK(store.StorePassive(10, 1, 42, 2, W, H, 2, 10, make_bc1(210)));
  CHECK(store.LookupNearest(10, 1, 42, 2, 0, 0, 100, &hit));
  CHECK((*hit.bc1)[0] == 210 && hit.tag != tag_pass1);

  // Revision / serial / camera mismatch returns empty snapshot and misses lookup.
  CHECK(!store.LookupNearest(10, 1, 43, 2, 2, 0, 100, &hit));
  CHECK(!store.LookupNearest(10, 2, 42, 2, 2, 0, 100, &hit));
  CHECK(!store.LookupNearest(10, 1, 42, 99, 2, 0, 100, &hit));
  CHECK(store.Snapshot(1, 43, 2).cached_frames == 0);

  // Storing a frame for a new revision automatically resets prior stale frames.
  CHECK(store.StorePassive(30, 1, 43, 2, W, H, 1, 30, make_bc1(30)));
  CHECK(store.Snapshot(1, 43, 2).cached_frames == 1);
  CHECK(!store.HasFrame(10, 1, 42, 2));

  // Eviction under budget keeps frames closest to active playhead.
  // SetBudget floors at 16 MiB, so construct large BC1 frames (4096x2048 -> 4 MiB each).
  RamPreviewStore tight(16ull * 1024ull * 1024ull);
  const size_t big_bytes = Bc1ByteSize(4096, 2048);  // 4 MiB
  CHECK(big_bytes == 4ull * 1024ull * 1024ull);
  auto make_big = [&](uint8_t m) { return std::make_shared<std::vector<uint8_t>>(big_bytes, m); };
  for (int f = 0; f < 6; ++f) {
    CHECK(tight.StorePassive(f * 10, 1, 1, 1, 4096, 2048, 1, f * 10, make_big(static_cast<uint8_t>(f))));
  }
  const RamPreviewSnapshot tsnap = tight.Snapshot(1, 1, 1);
  CHECK(tsnap.cached_frames == 4);
  CHECK(tsnap.bytes_used <= 16ull * 1024ull * 1024ull);
  // Furthest low frames (0, 10) evicted; newest frames (20, 30, 40, 50) kept hot.
  CHECK(!tight.HasFrame(0, 1, 1, 1));
  CHECK(!tight.HasFrame(10, 1, 1, 1));
  CHECK(tight.HasFrame(50, 1, 1, 1));

  tight.Clear();
  CHECK(tight.Snapshot(1, 1, 1).cached_frames == 0);
  CHECK(tight.Snapshot(1, 1, 1).bytes_used == 0);
}

}  // namespace

int main() {
  TargetDimensionsAndBc1Sizing();
  EncodeDecodeRoundTripFormats();
  PassiveStoreBoundsInvalidationAndEviction();
  return test::Finish("ram_preview_tests");
}
