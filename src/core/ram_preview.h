#pragma once

// After Effects-style RAM Preview cache (core layer: zero game, D3D12, or ImGui dependencies).
//
// Captures a deterministic forward pass of a work area (or whole scene) into a bounded RAM ring of
// RGBA8 frames so the editor can scrub and play back at locked 60 fps in Camera view with zero
// Frostbite simulation/emitter/respawn lag. Any film edit marks the cache stale via doc_revision.

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

namespace bf6d {

inline constexpr size_t kDefaultRamPreviewBudgetBytes = 1024ull * 1024ull * 1024ull;  // 1 GiB
inline constexpr uint32_t kDefaultRamPreviewHeight = 540;
inline constexpr uint32_t kMinRamPreviewHeight = 360;
inline constexpr uint32_t kMaxRamPreviewHeight = 1080;

struct RamPreviewRequest {
  int start_frame = 0;
  int end_frame = 0;
  int step = 2;  // 1 = every film frame (60 fps), 2 = every 2nd frame (30 fps draft)
  uint32_t max_height = kDefaultRamPreviewHeight;
  size_t budget_bytes = kDefaultRamPreviewBudgetBytes;
};

struct RamPreviewPlan {
  int start_frame = 0;
  int end_frame = 0;
  int step = 2;
  uint32_t width = 0;
  uint32_t height = 0;
  int total_frames = 0;
  size_t frame_bytes = 0;
  size_t estimated_bytes = 0;
  size_t budget_bytes = kDefaultRamPreviewBudgetBytes;
  bool capped_by_budget = false;
};

struct FrameRange {
  int first = 0;
  int last = 0;
  bool operator==(const FrameRange& o) const { return first == o.first && last == o.last; }
};

struct CachedFrame {
  std::shared_ptr<const std::vector<uint8_t>> pixels;
  int frame = -1;
  uint32_t width = 0;
  uint32_t height = 0;
  uint64_t tag = 0;
  bool stale = false;
};

struct RamPreviewSnapshot {
  bool caching = false;
  bool cancelled = false;
  bool stale = false;
  int start_frame = 0;
  int end_frame = 0;
  int step = 2;
  int cached_frames = 0;
  int total_frames = 0;
  int frontier_frame = -1;
  uint32_t width = 0;
  uint32_t height = 0;
  size_t bytes_used = 0;
  size_t budget_bytes = 0;
  uint64_t generation = 0;
  uint64_t doc_revision = 0;
  int camera_id = 0;
  std::vector<FrameRange> ranges;

  bool has_frames() const { return cached_frames > 0; }
  float progress() const {
    return total_frames > 0 ? static_cast<float>(cached_frames) / static_cast<float>(total_frames) : 0.0f;
  }
};

// Computes exact preview dimensions and frame count within the memory budget.
// Returns total_frames == 0 when source dimensions or frame range are invalid.
RamPreviewPlan PlanRamPreview(const RamPreviewRequest& req, uint32_t src_width, uint32_t src_height);

// Fast box/bilinear RGB8 -> RGBA8 downsample for RAM Preview capture.
bool DownsampleRgbToRgba(const uint8_t* rgb, uint32_t src_w, uint32_t src_h, uint32_t dst_w, uint32_t dst_h,
                         std::vector<uint8_t>* out_rgba);

// Thread-safe RAM frame cache owned by the director and queried on the UI/present thread.
class RamPreviewStore {
 public:
  void Begin(const RamPreviewPlan& plan, uint64_t doc_revision, int camera_id);
  bool Store(int frame, std::shared_ptr<const std::vector<uint8_t>> rgba);
  void Finish(bool cancelled);
  void Clear();

  bool Lookup(int frame, uint64_t current_doc_revision, int current_camera_id, bool allow_stale,
              CachedFrame* out) const;
  RamPreviewSnapshot Snapshot(uint64_t current_doc_revision, int current_camera_id) const;

 private:
  std::vector<FrameRange> RangesLocked() const;

  mutable std::mutex mutex_;
  RamPreviewPlan plan_;
  uint64_t doc_revision_ = 0;
  int camera_id_ = 0;
  uint64_t generation_ = 0;
  bool caching_ = false;
  bool cancelled_ = false;
  int frontier_frame_ = -1;
  size_t bytes_used_ = 0;
  std::map<int, std::shared_ptr<const std::vector<uint8_t>>> frames_;
};

}  // namespace bf6d
