#include "core/ram_preview.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace bf6d {

namespace {

uint32_t Even(uint32_t v) { return std::max<uint32_t>(2u, v & ~1u); }

void DimensionsForHeight(uint32_t src_w, uint32_t src_h, uint32_t target_h, uint32_t* out_w, uint32_t* out_h) {
  const uint32_t h = Even(std::min(src_h, std::max(kMinRamPreviewHeight, std::min(kMaxRamPreviewHeight, target_h))));
  const double aspect = static_cast<double>(src_w) / static_cast<double>(src_h);
  const uint32_t w = Even(static_cast<uint32_t>(std::lround(static_cast<double>(h) * aspect)));
  *out_w = w;
  *out_h = h;
}

}  // namespace

RamPreviewPlan PlanRamPreview(const RamPreviewRequest& req, uint32_t src_width, uint32_t src_height) {
  RamPreviewPlan plan;
  if (src_width < 2 || src_height < 2) return plan;
  const int start = std::max(0, req.start_frame);
  const int end = std::max(start, req.end_frame);
  const int step = std::clamp(req.step, 1, 4);
  const size_t budget = std::max<size_t>(req.budget_bytes, 32ull * 1024ull * 1024ull);

  int count = (end - start) / step + 1;
  uint32_t w = 0, h = 0;
  DimensionsForHeight(src_width, src_height, req.max_height, &w, &h);
  size_t frame_bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;

  // If the full range exceeds the RAM budget at requested height, reduce height proportionally down to 360p.
  if (static_cast<size_t>(count) * frame_bytes > budget && h > kMinRamPreviewHeight) {
    const double ratio = std::sqrt(static_cast<double>(budget) / (static_cast<double>(count) * frame_bytes));
    const uint32_t scaled_h = std::max(kMinRamPreviewHeight, static_cast<uint32_t>(std::floor(h * ratio)));
    DimensionsForHeight(src_width, src_height, scaled_h, &w, &h);
    frame_bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
  }

  // If even at 360p the range exceeds budget, cap the number of frames cleanly.
  int max_frames = static_cast<int>(budget / std::max<size_t>(1u, frame_bytes));
  max_frames = std::max(1, max_frames);
  if (count > max_frames) {
    count = max_frames;
    plan.capped_by_budget = true;
  }

  plan.start_frame = start;
  plan.step = step;
  plan.total_frames = count;
  plan.end_frame = start + (count - 1) * step;
  plan.width = w;
  plan.height = h;
  plan.frame_bytes = frame_bytes;
  plan.estimated_bytes = static_cast<size_t>(count) * frame_bytes;
  plan.budget_bytes = budget;
  return plan;
}

bool DownsampleRgbToRgba(const uint8_t* rgb, uint32_t src_w, uint32_t src_h, uint32_t dst_w, uint32_t dst_h,
                         std::vector<uint8_t>* out_rgba) {
  if (!rgb || !out_rgba || src_w == 0 || src_h == 0 || dst_w == 0 || dst_h == 0) return false;
  out_rgba->resize(static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h) * 4u);
  uint8_t* dst = out_rgba->data();

  if (src_w == dst_w && src_h == dst_h) {
    const size_t pixels = static_cast<size_t>(src_w) * static_cast<size_t>(src_h);
    for (size_t i = 0; i < pixels; ++i) {
      dst[i * 4 + 0] = rgb[i * 3 + 0];
      dst[i * 4 + 1] = rgb[i * 3 + 1];
      dst[i * 4 + 2] = rgb[i * 3 + 2];
      dst[i * 4 + 3] = 255;
    }
    return true;
  }

  // Fast 2x2 area-averaged bilinear sampling in 16.16 fixed point.
  const uint64_t x_step = (static_cast<uint64_t>(src_w) << 16) / dst_w;
  const uint64_t y_step = (static_cast<uint64_t>(src_h) << 16) / dst_h;
  const uint32_t max_x = src_w - 1;
  const uint32_t max_y = src_h - 1;
  const size_t src_stride = static_cast<size_t>(src_w) * 3u;

  for (uint32_t y = 0; y < dst_h; ++y) {
    const uint64_t sy_fp = y * y_step + (y_step >> 1);
    const uint32_t sy0 = std::min(max_y, static_cast<uint32_t>(sy_fp >> 16));
    const uint32_t sy1 = std::min(max_y, sy0 + 1);
    const uint32_t fy = static_cast<uint32_t>((sy_fp >> 8) & 0xFFu);
    const uint32_t iy = 256u - fy;
    const uint8_t* row0 = rgb + static_cast<size_t>(sy0) * src_stride;
    const uint8_t* row1 = rgb + static_cast<size_t>(sy1) * src_stride;
    uint8_t* out_row = dst + static_cast<size_t>(y) * dst_w * 4u;

    for (uint32_t x = 0; x < dst_w; ++x) {
      const uint64_t sx_fp = x * x_step + (x_step >> 1);
      const uint32_t sx0 = std::min(max_x, static_cast<uint32_t>(sx_fp >> 16));
      const uint32_t sx1 = std::min(max_x, sx0 + 1);
      const uint32_t fx = static_cast<uint32_t>((sx_fp >> 8) & 0xFFu);
      const uint32_t ix = 256u - fx;

      const uint32_t w00 = ix * iy;
      const uint32_t w10 = fx * iy;
      const uint32_t w01 = ix * fy;
      const uint32_t w11 = fx * fy;

      const uint8_t* p00 = row0 + static_cast<size_t>(sx0) * 3u;
      const uint8_t* p10 = row0 + static_cast<size_t>(sx1) * 3u;
      const uint8_t* p01 = row1 + static_cast<size_t>(sx0) * 3u;
      const uint8_t* p11 = row1 + static_cast<size_t>(sx1) * 3u;

      out_row[x * 4 + 0] = static_cast<uint8_t>((p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11 + 32768u) >> 16);
      out_row[x * 4 + 1] = static_cast<uint8_t>((p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11 + 32768u) >> 16);
      out_row[x * 4 + 2] = static_cast<uint8_t>((p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11 + 32768u) >> 16);
      out_row[x * 4 + 3] = 255;
    }
  }
  return true;
}

void RamPreviewStore::Begin(const RamPreviewPlan& plan, uint64_t doc_revision, int camera_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  frames_.clear();
  plan_ = plan;
  doc_revision_ = doc_revision;
  camera_id_ = camera_id;
  ++generation_;
  caching_ = true;
  cancelled_ = false;
  frontier_frame_ = plan.start_frame;
  bytes_used_ = 0;
}

bool RamPreviewStore::Store(int frame, std::shared_ptr<const std::vector<uint8_t>> rgba) {
  if (!rgba) return false;
  std::lock_guard<std::mutex> lock(mutex_);
  if (plan_.frame_bytes == 0 || rgba->size() != plan_.frame_bytes) return false;
  auto it = frames_.find(frame);
  if (it != frames_.end()) {
    it->second = std::move(rgba);
  } else {
    frames_.emplace(frame, std::move(rgba));
    bytes_used_ += plan_.frame_bytes;
  }
  frontier_frame_ = frame;
  return true;
}

void RamPreviewStore::Finish(bool cancelled) {
  std::lock_guard<std::mutex> lock(mutex_);
  caching_ = false;
  cancelled_ = cancelled;
}

void RamPreviewStore::Clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  frames_.clear();
  plan_ = RamPreviewPlan{};
  doc_revision_ = 0;
  camera_id_ = 0;
  ++generation_;
  caching_ = false;
  cancelled_ = false;
  frontier_frame_ = -1;
  bytes_used_ = 0;
}

bool RamPreviewStore::Lookup(int frame, uint64_t current_doc_revision, int current_camera_id, bool allow_stale,
                             CachedFrame* out) const {
  if (!out) return false;
  std::lock_guard<std::mutex> lock(mutex_);
  if (frames_.empty() || current_camera_id != camera_id_) return false;
  const bool stale = current_doc_revision != doc_revision_;
  if (stale && !allow_stale) return false;

  // Find nearest cached sample within plan_.step frames (preferring <= frame on ties).
  auto it = frames_.lower_bound(frame);
  auto best = frames_.end();
  int best_dist = plan_.step + 1;
  if (it != frames_.end()) {
    const int d = std::abs(it->first - frame);
    if (d < best_dist) {
      best_dist = d;
      best = it;
    }
  }
  if (it != frames_.begin()) {
    auto prev = std::prev(it);
    const int d = std::abs(frame - prev->first);
    if (d <= best_dist) {
      best_dist = d;
      best = prev;
    }
  }
  if (best == frames_.end() || best_dist > plan_.step) return false;

  out->pixels = best->second;
  out->frame = best->first;
  out->width = plan_.width;
  out->height = plan_.height;
  out->stale = stale;
  out->tag = (generation_ << 32) | static_cast<uint32_t>(best->first & 0x7FFFFFFF);
  return true;
}

std::vector<FrameRange> RamPreviewStore::RangesLocked() const {
  std::vector<FrameRange> out;
  if (frames_.empty()) return out;
  const int step = std::max(1, plan_.step);
  auto it = frames_.begin();
  int first = it->first;
  int last = it->first;
  for (++it; it != frames_.end(); ++it) {
    if (it->first <= last + step) {
      last = it->first;
    } else {
      out.push_back(FrameRange{first, std::min(plan_.end_frame, last + step - 1)});
      first = it->first;
      last = it->first;
    }
  }
  out.push_back(FrameRange{first, std::min(plan_.end_frame, last + step - 1)});
  return out;
}

RamPreviewSnapshot RamPreviewStore::Snapshot(uint64_t current_doc_revision, int current_camera_id) const {
  std::lock_guard<std::mutex> lock(mutex_);
  RamPreviewSnapshot s;
  s.caching = caching_;
  s.cancelled = cancelled_;
  s.start_frame = plan_.start_frame;
  s.end_frame = plan_.end_frame;
  s.step = plan_.step;
  s.cached_frames = static_cast<int>(frames_.size());
  s.total_frames = plan_.total_frames;
  s.frontier_frame = frontier_frame_;
  s.width = plan_.width;
  s.height = plan_.height;
  s.bytes_used = bytes_used_;
  s.budget_bytes = plan_.budget_bytes;
  s.generation = generation_;
  s.doc_revision = doc_revision_;
  s.camera_id = camera_id_;
  s.stale = !frames_.empty() && (current_doc_revision != doc_revision_ || current_camera_id != camera_id_);
  s.ranges = RangesLocked();
  return s;
}

}  // namespace bf6d
