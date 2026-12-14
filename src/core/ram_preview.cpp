#include "core/ram_preview.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace bf6d {

namespace {

uint32_t Mult4(uint32_t v) { return std::max<uint32_t>(4u, (v + 2u) & ~3u); }

inline uint16_t Pack565(uint8_t r, uint8_t g, uint8_t b) {
  return static_cast<uint16_t>((static_cast<uint16_t>(r >> 3) << 11) |
                               (static_cast<uint16_t>(g >> 2) << 5) |
                               static_cast<uint16_t>(b >> 3));
}

inline void Unpack565(uint16_t c, int& r, int& g, int& b) {
  const int r5 = (c >> 11) & 31;
  const int g6 = (c >> 5) & 63;
  const int b5 = c & 31;
  r = (r5 << 3) | (r5 >> 2);
  g = (g6 << 2) | (g6 >> 4);
  b = (b5 << 3) | (b5 >> 2);
}

inline void ReadPixelRgb(const uint8_t* p, uint32_t dxgi_format, uint8_t& r, uint8_t& g, uint8_t& b) {
  switch (dxgi_format) {
    case kDxgiFormatR10G10B10A2Unorm: {
      uint32_t v = 0;
      std::memcpy(&v, p, sizeof(v));
      r = static_cast<uint8_t>((v & 0x3FFu) >> 2);
      g = static_cast<uint8_t>(((v >> 10) & 0x3FFu) >> 2);
      b = static_cast<uint8_t>(((v >> 20) & 0x3FFu) >> 2);
      return;
    }
    case kDxgiFormatB8G8R8A8Unorm:
    case kDxgiFormatB8G8R8A8UnormSrgb:
      r = p[2];
      g = p[1];
      b = p[0];
      return;
    case kDxgiFormatR8G8B8A8Unorm:
    case kDxgiFormatR8G8B8A8UnormSrgb:
    default:
      r = p[0];
      g = p[1];
      b = p[2];
      return;
  }
}

bool SupportedFormat(uint32_t dxgi_format) {
  return dxgi_format == kDxgiFormatR10G10B10A2Unorm ||
         dxgi_format == kDxgiFormatR8G8B8A8Unorm ||
         dxgi_format == kDxgiFormatR8G8B8A8UnormSrgb ||
         dxgi_format == kDxgiFormatB8G8R8A8Unorm ||
         dxgi_format == kDxgiFormatB8G8R8A8UnormSrgb;
}

}  // namespace

bool ScrubTargetDimensions(uint32_t src_width, uint32_t src_height, uint32_t target_height,
                           uint32_t* out_width, uint32_t* out_height) {
  if (!out_width || !out_height || src_width < 4 || src_height < 4) return false;
  const uint32_t clamped_h = std::min(src_height, std::clamp(target_height, kMinRamPreviewHeight, kMaxRamPreviewHeight));
  const uint32_t h = Mult4(clamped_h);
  const double aspect = static_cast<double>(src_width) / static_cast<double>(src_height);
  const uint32_t w = Mult4(static_cast<uint32_t>(std::lround(static_cast<double>(h) * aspect)));
  *out_width = w;
  *out_height = h;
  return true;
}

size_t Bc1ByteSize(uint32_t width, uint32_t height) {
  if (width == 0 || height == 0 || (width & 3u) != 0 || (height & 3u) != 0) return 0;
  return static_cast<size_t>(width / 4u) * static_cast<size_t>(height / 4u) * 8u;
}

bool EncodeBc1FromSurface(const uint8_t* src, size_t src_row_pitch, uint32_t width, uint32_t height,
                          uint32_t dxgi_format, std::vector<uint8_t>* out_bc1) {
  if (!src || !out_bc1 || !SupportedFormat(dxgi_format)) return false;
  const size_t total = Bc1ByteSize(width, height);
  if (total == 0 || src_row_pitch < static_cast<size_t>(width) * 4u) return false;

  out_bc1->resize(total);
  uint8_t* dst = out_bc1->data();
  const uint32_t blocks_x = width / 4u;
  const uint32_t blocks_y = height / 4u;

  for (uint32_t by = 0; by < blocks_y; ++by) {
    const uint8_t* row0 = src + static_cast<size_t>(by * 4u + 0u) * src_row_pitch;
    const uint8_t* row1 = src + static_cast<size_t>(by * 4u + 1u) * src_row_pitch;
    const uint8_t* row2 = src + static_cast<size_t>(by * 4u + 2u) * src_row_pitch;
    const uint8_t* row3 = src + static_cast<size_t>(by * 4u + 3u) * src_row_pitch;
    const uint8_t* rows[4] = {row0, row1, row2, row3};

    for (uint32_t bx = 0; bx < blocks_x; ++bx) {
      uint8_t br[16], bg[16], bb[16];
      uint8_t min_r = 255, min_g = 255, min_b = 255;
      uint8_t max_r = 0, max_g = 0, max_b = 0;
      const size_t xoff = static_cast<size_t>(bx) * 16u;

      int idx = 0;
      for (int py = 0; py < 4; ++py) {
        const uint8_t* p = rows[py] + xoff;
        for (int px = 0; px < 4; ++px, p += 4, ++idx) {
          uint8_t r = 0, g = 0, b = 0;
          ReadPixelRgb(p, dxgi_format, r, g, b);
          br[idx] = r;
          bg[idx] = g;
          bb[idx] = b;
          if (r < min_r) min_r = r;
          if (g < min_g) min_g = g;
          if (b < min_b) min_b = b;
          if (r > max_r) max_r = r;
          if (g > max_g) max_g = g;
          if (b > max_b) max_b = b;
        }
      }

      // Fast path for uniform blocks (e.g. sky, shadow, letterbox).
      if (min_r == max_r && min_g == max_g && min_b == max_b) {
        const uint16_t solid = Pack565(min_r, min_g, min_b);
        dst[0] = static_cast<uint8_t>(solid & 0xFFu);
        dst[1] = static_cast<uint8_t>(solid >> 8);
        dst[2] = static_cast<uint8_t>(solid & 0xFFu);
        dst[3] = static_cast<uint8_t>(solid >> 8);
        dst[4] = dst[5] = dst[6] = dst[7] = 0;
        dst += 8;
        continue;
      }

      // Fast integer covariance + 2-step power iteration for principal color axis (handles
      // anti-correlated hues such as orange fireballs against blue sky cleanly at 250+ FPS).
      int sum_r = 0, sum_g = 0, sum_b = 0;
      for (int i = 0; i < 16; ++i) {
        sum_r += br[i];
        sum_g += bg[i];
        sum_b += bb[i];
      }
      int64_t icxx = 0, icyy = 0, iczz = 0, icxy = 0, icxz = 0, icyz = 0;
      for (int i = 0; i < 16; ++i) {
        const int dr = (static_cast<int>(br[i]) << 4) - sum_r;
        const int dg = (static_cast<int>(bg[i]) << 4) - sum_g;
        const int db = (static_cast<int>(bb[i]) << 4) - sum_b;
        icxx += dr * dr;
        icyy += dg * dg;
        iczz += db * db;
        icxy += dr * dg;
        icxz += dr * db;
        icyz += dg * db;
      }
      const float cxx = static_cast<float>(icxx), cyy = static_cast<float>(icyy), czz = static_cast<float>(iczz);
      const float cxy = static_cast<float>(icxy), cxz = static_cast<float>(icxz), cyz = static_cast<float>(icyz);
      float ax = static_cast<float>(max_r - min_r);
      float ay = static_cast<float>(max_g - min_g);
      float az = static_cast<float>(max_b - min_b);
      for (int iter = 0; iter < 2; ++iter) {
        const float nx = cxx * ax + cxy * ay + cxz * az;
        const float ny = cxy * ax + cyy * ay + cyz * az;
        const float nz = cxz * ax + cyz * ay + czz * az;
        const float peak = std::max(std::fabs(nx), std::max(std::fabs(ny), std::fabs(nz)));
        if (peak < 1e-4f) break;
        const float inv = 1.0f / peak;
        ax = nx * inv;
        ay = ny * inv;
        az = nz * inv;
      }

      // Project block pixels onto the principal axis to find initial extremal endpoints.
      int lo_i = 0, hi_i = 0;
      float lo_p = std::numeric_limits<float>::max();
      float hi_p = -std::numeric_limits<float>::max();
      for (int i = 0; i < 16; ++i) {
        const float p = static_cast<float>(br[i]) * ax + static_cast<float>(bg[i]) * ay + static_cast<float>(bb[i]) * az;
        if (p < lo_p) {
          lo_p = p;
          lo_i = i;
        }
        if (p > hi_p) {
          hi_p = p;
          hi_i = i;
        }
      }

      uint16_t c0 = Pack565(br[hi_i], bg[hi_i], bb[hi_i]);
      uint16_t c1 = Pack565(br[lo_i], bg[lo_i], bb[lo_i]);
      if (c0 < c1) std::swap(c0, c1);

      // Fast 1D dot-product quantization along the (e0 - e1) color line (perceptual 2:4:1 weighted).
      auto assign_mask = [&](uint16_t e0, uint16_t e1) -> uint32_t {
        if (e0 == e1) return 0u;
        int r0, g0, b0, r1, g1, b1;
        Unpack565(e0, r0, g0, b0);
        Unpack565(e1, r1, g1, b1);
        const int dr = (r0 - r1) * 2;
        const int dg = (g0 - g1) * 4;
        const int db = (b0 - b1);
        const int d0 = r0 * dr + g0 * dg + b0 * db;
        const int d1 = r1 * dr + g1 * dg + b1 * db;
        // Midpoints in 6x space to stay exact in integer arithmetic without division.
        const int s0 = 5 * d0 + d1;      // boundary between 0 (c0) and 2 (2/3 c0 + 1/3 c1)
        const int s1 = 3 * (d0 + d1);    // boundary between 2 and 3
        const int s2 = d0 + 5 * d1;      // boundary between 3 and 1 (c1)
        uint32_t m = 0;
        for (int i = 0; i < 16; ++i) {
          const int dot6 = 6 * (br[i] * dr + bg[i] * dg + bb[i] * db);
          uint32_t k;
          if (dot6 >= s1) {
            k = (dot6 >= s0) ? 0u : 2u;
          } else {
            k = (dot6 >= s2) ? 3u : 1u;
          }
          m |= k << (i * 2);
        }
        return m;
      };

      uint32_t mask = assign_mask(c0, c1);

      // Single least-squares endpoint refinement pass (cuts RMS/MAE sharply on gradients & edges).
      if (c0 != c1) {
        static constexpr int kAlpha[4] = {3, 0, 2, 1};
        static constexpr int kBeta[4] = {0, 3, 1, 2};
        int aa = 0, bb_w = 0, ab = 0;
        int ar = 0, ag = 0, ab_c = 0;
        int br_c = 0, bg_c = 0, bb_c = 0;
        for (int i = 0; i < 16; ++i) {
          const int k = static_cast<int>((mask >> (i * 2)) & 3u);
          const int a = kAlpha[k];
          const int b = kBeta[k];
          aa += a * a;
          bb_w += b * b;
          ab += a * b;
          ar += a * br[i];
          ag += a * bg[i];
          ab_c += a * bb[i];
          br_c += b * br[i];
          bg_c += b * bg[i];
          bb_c += b * bb[i];
        }
        const int det = aa * bb_w - ab * ab;
        if (det > 0) {
          const float scale = 3.0f / static_cast<float>(det);
          auto clamp_u8 = [](float v) -> uint8_t {
            if (v <= 0.0f) return 0u;
            if (v >= 255.0f) return 255u;
            return static_cast<uint8_t>(static_cast<int>(v + 0.5f));
          };
          uint16_t r0 = Pack565(clamp_u8((bb_w * ar - ab * br_c) * scale),
                                clamp_u8((bb_w * ag - ab * bg_c) * scale),
                                clamp_u8((bb_w * ab_c - ab * bb_c) * scale));
          uint16_t r1 = Pack565(clamp_u8((aa * br_c - ab * ar) * scale),
                                clamp_u8((aa * bg_c - ab * ag) * scale),
                                clamp_u8((aa * bb_c - ab * ab_c) * scale));
          if (r0 < r1) std::swap(r0, r1);
          if (r0 != c0 || r1 != c1) {
            c0 = r0;
            c1 = r1;
            mask = assign_mask(c0, c1);
          }
        }
      }

      dst[0] = static_cast<uint8_t>(c0 & 0xFFu);
      dst[1] = static_cast<uint8_t>(c0 >> 8);
      dst[2] = static_cast<uint8_t>(c1 & 0xFFu);
      dst[3] = static_cast<uint8_t>(c1 >> 8);
      dst[4] = static_cast<uint8_t>(mask & 0xFFu);
      dst[5] = static_cast<uint8_t>((mask >> 8) & 0xFFu);
      dst[6] = static_cast<uint8_t>((mask >> 16) & 0xFFu);
      dst[7] = static_cast<uint8_t>((mask >> 24) & 0xFFu);
      dst += 8;
    }
  }
  return true;
}

bool DecodeBc1ToRgba(const uint8_t* bc1, size_t bc1_bytes, uint32_t width, uint32_t height,
                     std::vector<uint8_t>* out_rgba) {
  const size_t need = Bc1ByteSize(width, height);
  if (!bc1 || !out_rgba || need == 0 || bc1_bytes < need) return false;
  out_rgba->resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
  uint8_t* dst = out_rgba->data();
  const uint32_t blocks_x = width / 4u;
  const uint32_t blocks_y = height / 4u;
  const uint8_t* p = bc1;

  for (uint32_t by = 0; by < blocks_y; ++by) {
    for (uint32_t bx = 0; bx < blocks_x; ++bx, p += 8) {
      const uint16_t c0 = static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
      const uint16_t c1 = static_cast<uint16_t>(p[2] | (static_cast<uint16_t>(p[3]) << 8));
      const uint32_t mask = static_cast<uint32_t>(p[4]) |
                            (static_cast<uint32_t>(p[5]) << 8) |
                            (static_cast<uint32_t>(p[6]) << 16) |
                            (static_cast<uint32_t>(p[7]) << 24);
      int pr[4], pg[4], pb[4];
      Unpack565(c0, pr[0], pg[0], pb[0]);
      Unpack565(c1, pr[1], pg[1], pb[1]);
      if (c0 > c1) {
        pr[2] = (2 * pr[0] + pr[1] + 1) / 3;
        pg[2] = (2 * pg[0] + pg[1] + 1) / 3;
        pb[2] = (2 * pb[0] + pb[1] + 1) / 3;
        pr[3] = (pr[0] + 2 * pr[1] + 1) / 3;
        pg[3] = (pg[0] + 2 * pg[1] + 1) / 3;
        pb[3] = (pb[0] + 2 * pb[1] + 1) / 3;
      } else {
        pr[2] = (pr[0] + pr[1]) / 2;
        pg[2] = (pg[0] + pg[1]) / 2;
        pb[2] = (pb[0] + pb[1]) / 2;
        pr[3] = pg[3] = pb[3] = 0;
      }
      int idx = 0;
      for (uint32_t py = 0; py < 4u; ++py) {
        uint8_t* out = dst + (static_cast<size_t>(by * 4u + py) * width + bx * 4u) * 4u;
        for (uint32_t px = 0; px < 4u; ++px, out += 4, ++idx) {
          const int k = static_cast<int>((mask >> (idx * 2)) & 3u);
          out[0] = static_cast<uint8_t>(pr[k]);
          out[1] = static_cast<uint8_t>(pg[k]);
          out[2] = static_cast<uint8_t>(pb[k]);
          out[3] = 255;
        }
      }
    }
  }
  return true;
}

void RamPreviewStore::SetBudget(size_t budget_bytes) {
  std::lock_guard<std::mutex> lock(mutex_);
  budget_bytes_ = std::max<size_t>(budget_bytes, 16ull * 1024ull * 1024ull);
  while (bytes_used_ > budget_bytes_ && !frames_.empty()) {
    auto it = std::prev(frames_.end());
    bytes_used_ -= it->second.bc1 ? it->second.bc1->size() : 0;
    frames_.erase(it);
  }
}

void RamPreviewStore::ResetLocked(uint64_t doc_serial, uint64_t doc_revision, int camera_id,
                                  uint32_t width, uint32_t height) {
  frames_.clear();
  bytes_used_ = 0;
  doc_serial_ = doc_serial;
  doc_revision_ = doc_revision;
  camera_id_ = camera_id;
  width_ = width;
  height_ = height;
  last_pass_id_ = 0;
  last_pass_frame_ = -1;
  ++generation_;
}

bool RamPreviewStore::StorePassive(int frame, uint64_t doc_serial, uint64_t doc_revision, int camera_id,
                                   uint32_t width, uint32_t height, uint64_t pass_id, int sweep_from,
                                   std::shared_ptr<const std::vector<uint8_t>> bc1) {
  if (frame < 0 || !bc1) return false;
  const size_t need = Bc1ByteSize(width, height);
  if (need == 0 || bc1->size() < need) return false;

  std::lock_guard<std::mutex> lock(mutex_);
  if (doc_serial != doc_serial_ || doc_revision != doc_revision_ || camera_id != camera_id_ ||
      width != width_ || height != height_) {
    ResetLocked(doc_serial, doc_revision, camera_id, width, height);
  }
  const size_t add = bc1->size();
  if (add > budget_bytes_) return false;

  // Coherent playback-pass sweep: erase any older-pass frames inside the swept interval so a new
  // playback take never interleaves alternating frames with a previous explosion/physics pass —
  // even if intermediate raw jobs were dropped from the background encoder queue.
  if (pass_id != 0) {
    int lo = -1;
    if (pass_id == last_pass_id_ && last_pass_frame_ >= 0 && last_pass_frame_ < frame) {
      lo = last_pass_frame_ + 1;
    } else if (sweep_from >= 0 && sweep_from <= frame) {
      lo = sweep_from;
    }
    if (lo >= 0) {
      for (auto it = frames_.lower_bound(lo); it != frames_.end() && it->first <= frame;) {
        if (it->second.pass_id != pass_id) {
          bytes_used_ -= it->second.bc1 ? it->second.bc1->size() : 0;
          it = frames_.erase(it);
        } else {
          ++it;
        }
      }
    }
    last_pass_id_ = pass_id;
    last_pass_frame_ = frame;
  }

  const auto existing = frames_.find(frame);
  if (existing != frames_.end()) {
    // A settled paused capture (pass_id == 0) never overwrites a frame from a coherent playback pass.
    if (pass_id == 0 && existing->second.pass_id != 0) return false;
    bytes_used_ -= existing->second.bc1 ? existing->second.bc1->size() : 0;
    existing->second = Entry{std::move(bc1), pass_id};
    bytes_used_ += add;
    return true;
  }

  // Evict the cached frame furthest from the active playhead so the working range always stays hot.
  while (bytes_used_ + add > budget_bytes_ && !frames_.empty()) {
    const auto first = frames_.begin();
    const auto last = std::prev(frames_.end());
    const int d_first = std::abs(first->first - frame);
    const int d_last = std::abs(last->first - frame);
    const auto victim = d_first >= d_last ? first : last;
    bytes_used_ -= victim->second.bc1 ? victim->second.bc1->size() : 0;
    frames_.erase(victim);
  }

  frames_.emplace(frame, Entry{std::move(bc1), pass_id});
  bytes_used_ += add;
  return true;
}

void RamPreviewStore::Clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  frames_.clear();
  bytes_used_ = 0;
  doc_serial_ = 0;
  doc_revision_ = 0;
  camera_id_ = 0;
  width_ = 0;
  height_ = 0;
  last_pass_id_ = 0;
  last_pass_frame_ = -1;
  ++generation_;
}

bool RamPreviewStore::HasFrame(int frame, uint64_t doc_serial, uint64_t doc_revision, int camera_id) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (frames_.empty()) return false;
  if (doc_serial != doc_serial_ || doc_revision != doc_revision_ || camera_id != camera_id_) return false;
  return frames_.find(frame) != frames_.end();
}

bool RamPreviewStore::HasFrameFromPass(int frame, uint64_t doc_serial, uint64_t doc_revision, int camera_id,
                                       uint64_t pass_id) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (frames_.empty()) return false;
  if (doc_serial != doc_serial_ || doc_revision != doc_revision_ || camera_id != camera_id_) return false;
  const auto it = frames_.find(frame);
  return it != frames_.end() && it->second.pass_id == pass_id;
}

bool RamPreviewStore::LookupNearest(int frame, uint64_t doc_serial, uint64_t doc_revision, int camera_id,
                                    int max_distance, int min_frame, int max_frame, CachedFrame* out) const {
  if (!out || frame < 0) return false;
  std::lock_guard<std::mutex> lock(mutex_);
  if (frames_.empty()) return false;
  if (doc_serial != doc_serial_ || doc_revision != doc_revision_ || camera_id != camera_id_) return false;

  const int tol = std::max(0, max_distance);
  auto it = frames_.lower_bound(frame);
  auto best = frames_.end();
  int best_dist = tol + 1;

  if (it != frames_.end() && it->first >= min_frame && it->first <= max_frame) {
    const int d = std::abs(it->first - frame);
    if (d < best_dist) {
      best_dist = d;
      best = it;
    }
  }
  if (it != frames_.begin()) {
    const auto prev = std::prev(it);
    if (prev->first >= min_frame && prev->first <= max_frame) {
      const int d = std::abs(prev->first - frame);
      if (d < best_dist) {
        best_dist = d;
        best = prev;
      }
    }
  }
  if (best == frames_.end() || !best->second.bc1) return false;

  out->bc1 = best->second.bc1;
  out->frame = best->first;
  out->width = width_;
  out->height = height_;
  const uint64_t tag = ((generation_ * 0x9E3779B97F4A7C15ull) ^ (best->second.pass_id * 0xBF58476D1CE4E5B9ull)) ^
                       (static_cast<uint64_t>(best->first) + 1ull);
  out->tag = tag != 0 ? tag : 1ull;
  return true;
}

std::vector<FrameRange> RamPreviewStore::RangesLocked() const {
  std::vector<FrameRange> out;
  if (frames_.empty()) return out;
  // Coalesce cached frames up to 3 frames apart into continuous hairline spans (smooth at 1x and 2x).
  constexpr int kGap = 3;
  int start = -1, last = -1;
  for (const auto& kv : frames_) {
    if (start < 0) {
      start = last = kv.first;
    } else if (kv.first - last <= kGap) {
      last = kv.first;
    } else {
      out.push_back(FrameRange{start, last});
      start = last = kv.first;
    }
  }
  if (start >= 0) out.push_back(FrameRange{start, last});
  return out;
}

RamPreviewSnapshot RamPreviewStore::Snapshot(uint64_t current_doc_serial, uint64_t current_doc_revision,
                                             int current_camera_id) const {
  std::lock_guard<std::mutex> lock(mutex_);
  RamPreviewSnapshot snap;
  snap.doc_serial = current_doc_serial;
  snap.doc_revision = current_doc_revision;
  snap.camera_id = current_camera_id;
  snap.budget_bytes = budget_bytes_;
  snap.generation = generation_;
  if (frames_.empty() || doc_serial_ != current_doc_serial || doc_revision_ != current_doc_revision ||
      camera_id_ != current_camera_id) {
    return snap;
  }
  snap.cached_frames = static_cast<int>(frames_.size());
  snap.width = width_;
  snap.height = height_;
  snap.bytes_used = bytes_used_;
  snap.ranges = RangesLocked();
  return snap;
}

}  // namespace bf6d
