#pragma once

// Silent passive BC1 (DXT1) Scrub Cache (core layer: zero game, D3D12, or ImGui dependencies).
//
// As the user watches their scene play in Camera view, clean rendered frames are captured passively
// on the GPU (zero stalls) and BC1-compressed in the background (~250-275 KB per 540p frame, 8x
// smaller than RGBA8 with zero CPU decode on upload). Scrubbing across any watched frame renders
// at 120+ FPS with 0-frame latency while staying safely under a 384 MiB RAM budget (~1,500 frames).

#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

namespace bf6d {

inline constexpr size_t kDefaultRamPreviewBudgetBytes = 384ull * 1024ull * 1024ull;  // 384 MiB (~1,475 BC1 frames at 540p)
inline constexpr uint32_t kDefaultRamPreviewHeight = 540;
inline constexpr uint32_t kMinRamPreviewHeight = 360;
inline constexpr uint32_t kMaxRamPreviewHeight = 720;

// DXGI_FORMAT values supported by EncodeBc1FromSurface without pulling <dxgiformat.h> into core/.
inline constexpr uint32_t kDxgiFormatR10G10B10A2Unorm = 24;
inline constexpr uint32_t kDxgiFormatR8G8B8A8Unorm = 28;
inline constexpr uint32_t kDxgiFormatR8G8B8A8UnormSrgb = 29;
inline constexpr uint32_t kDxgiFormatB8G8R8A8Unorm = 87;
inline constexpr uint32_t kDxgiFormatB8G8R8A8UnormSrgb = 91;

struct FrameRange {
  int first = 0;
  int last = 0;
  bool operator==(const FrameRange& o) const { return first == o.first && last == o.last; }
};

struct CachedFrame {
  std::shared_ptr<const std::vector<uint8_t>> bc1;
  int frame = -1;
  uint32_t width = 0;
  uint32_t height = 0;
  uint64_t tag = 0;
};

struct RamPreviewSnapshot {
  uint64_t doc_serial = 0;
  uint64_t doc_revision = 0;
  int camera_id = 0;
  int cached_frames = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  size_t bytes_used = 0;
  size_t budget_bytes = kDefaultRamPreviewBudgetBytes;
  uint64_t generation = 0;
  std::vector<FrameRange> ranges;

  bool has_frames() const { return cached_frames > 0; }
};

// Computes multiple-of-4 target dimensions for BC1 scrub capture preserving source aspect ratio.
bool ScrubTargetDimensions(uint32_t src_width, uint32_t src_height, uint32_t target_height,
                           uint32_t* out_width, uint32_t* out_height);

// Exact BC1 (DXT1) byte size for a width x height image (both must be non-zero multiples of 4).
size_t Bc1ByteSize(uint32_t width, uint32_t height);

// Fast real-time inset bounding-box BC1 (DXT1) encoder from a 32-bpp surface (R8G8B8A8, B8G8R8A8,
// or R10G10B10A2). Output is laid out tightly in DXGI_FORMAT_BC1_UNORM row-major block order.
bool EncodeBc1FromSurface(const uint8_t* src, size_t src_row_pitch, uint32_t width, uint32_t height,
                          uint32_t dxgi_format, std::vector<uint8_t>* out_bc1);

// Decodes a DXGI_FORMAT_BC1_UNORM buffer to tightly packed RGBA8 (used by unit tests and diagnostics).
bool DecodeBc1ToRgba(const uint8_t* bc1, size_t bc1_bytes, uint32_t width, uint32_t height,
                     std::vector<uint8_t>* out_rgba);

// Thread-safe passive BC1 scrub frame store owned by director and queried on the present thread.
class RamPreviewStore {
 public:
  explicit RamPreviewStore(size_t budget_bytes = kDefaultRamPreviewBudgetBytes) : budget_bytes_(budget_bytes) {}

  void SetBudget(size_t budget_bytes);

  // Inserts a passively captured BC1 frame. If (doc_serial, doc_revision, camera_id, width, height)
  // changed, clears prior stale frames automatically. When `pass_id != 0` and `sweep_from >= 0`,
  // removes any frames from older playback passes inside [sweep_from, frame] so scrubbing never
  // interleaves frames from two different non-deterministic playback takes. Evicts the frame
  // furthest from `frame` if needed to stay within budget_bytes_.
  bool StorePassive(int frame, uint64_t doc_serial, uint64_t doc_revision, int camera_id,
                    uint32_t width, uint32_t height, uint64_t pass_id, int sweep_from,
                    std::shared_ptr<const std::vector<uint8_t>> bc1);

  void Clear();

  // Fast exact check used before scheduling a GPU readback so we never recapture an already-cached frame.
  bool HasFrame(int frame, uint64_t doc_serial, uint64_t doc_revision, int camera_id) const;
  // Exact check scoped to a specific playback pass so a new pass replaces old-pass frames coherently.
  bool HasFrameFromPass(int frame, uint64_t doc_serial, uint64_t doc_revision, int camera_id, uint64_t pass_id) const;

  // Looks up the closest cached frame within `max_distance` and bounded by [min_frame, max_frame]
  // (e.g. bounded by explosion cue boundaries so drag snapping never crosses a detonation).
  bool LookupNearest(int frame, uint64_t doc_serial, uint64_t doc_revision, int camera_id,
                     int max_distance, int min_frame, int max_frame, CachedFrame* out) const;

  RamPreviewSnapshot Snapshot(uint64_t current_doc_serial, uint64_t current_doc_revision, int current_camera_id) const;

 private:
  std::vector<FrameRange> RangesLocked() const;
  void ResetLocked(uint64_t doc_serial, uint64_t doc_revision, int camera_id, uint32_t width, uint32_t height);

  mutable std::mutex mutex_;
  size_t budget_bytes_ = kDefaultRamPreviewBudgetBytes;
  uint64_t doc_serial_ = 0;
  uint64_t doc_revision_ = 0;
  int camera_id_ = 0;
  uint32_t width_ = 0;
  uint32_t height_ = 0;
  uint64_t generation_ = 0;
  uint64_t last_pass_id_ = 0;
  int last_pass_frame_ = -1;
  size_t bytes_used_ = 0;
  struct Entry {
    std::shared_ptr<const std::vector<uint8_t>> bc1;
    uint64_t pass_id = 0;
  };
  std::map<int, Entry> frames_;
};

}  // namespace bf6d
