#include "core/timeline_snap.h"

#include <algorithm>
#include <cmath>

#include "core/drive_plan.h"
#include "core/walk_plan.h"

namespace bf6d {

std::vector<int> SnapEdges(const Shot& shot, int playhead, int fps, int skip_item, int skip_clip, int skip_walk,
                          int skip_drive) {
  std::vector<int> edges = {0, std::max(0, shot.length), std::max(0, playhead)};
  const GaitTable gaits = MeasuredGaits();
  for (const Item& item : shot.items) {
    for (size_t i = 0; i < item.clips.size(); ++i) {
      if (item.id == skip_item && static_cast<int>(i) == skip_clip) continue;
      edges.push_back(item.clips[i].start);
      edges.push_back(item.clips[i].start + item.clips[i].length);
    }
    if (item.kind == ItemKind::Actor && !item.walks.empty()) {
      const std::vector<WalkBlock> blocks = WalkBlocksOf(item, std::max(1, fps), gaits);
      for (size_t w = 0; w < blocks.size(); ++w) {
        if (item.id == skip_item && static_cast<int>(w) == skip_walk) continue;
        edges.push_back(blocks[w].start);
        edges.push_back(blocks[w].start + blocks[w].frames);
      }
    }
    if (item.kind == ItemKind::Vehicle && !item.drives.empty()) {
      const std::vector<DriveBlock> blocks = DriveBlocks(item, std::max(1, fps));
      for (size_t d = 0; d < blocks.size(); ++d) {
        if (item.id == skip_item && static_cast<int>(d) == skip_drive) continue;
        edges.push_back(blocks[d].start);
        edges.push_back(blocks[d].start + blocks[d].frames);
      }
    }
    if (item.kind == ItemKind::Camera) {
      for (const int key : item.keys) edges.push_back(key);
    }
  }
  std::sort(edges.begin(), edges.end());
  edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
  return edges;
}

namespace {

// The edge nearest `frame` within `reach`, and how far; false for none.
bool Nearest(double frame, const std::vector<int>& edges, double reach, int* edge, double* apart) {
  bool found = false;
  for (const int e : edges) {
    const double d = std::fabs(static_cast<double>(e) - frame);
    if (d > reach || (found && d >= *apart)) continue;
    *edge = e;
    *apart = d;
    found = true;
  }
  return found;
}

}  // namespace

int SnapBlock(int start, int length, const std::vector<int>& edges, double reach, int* edge) {
  if (edge) *edge = -1;
  if (!(reach > 0) || !std::isfinite(reach)) return start;
  int at_start = 0, at_end = 0;
  double start_apart = 0, end_apart = 0;
  const bool by_start = Nearest(start, edges, reach, &at_start, &start_apart);
  const bool by_end = Nearest(static_cast<double>(start) + length, edges, reach, &at_end, &end_apart);
  if (by_start && (!by_end || start_apart <= end_apart)) {
    if (edge) *edge = at_start;
    return at_start;
  }
  if (by_end) {
    if (edge) *edge = at_end;
    return at_end - length;
  }
  return start;
}

int SnapFrame(int frame, const std::vector<int>& edges, double reach, int* edge) {
  if (edge) *edge = -1;
  if (!(reach > 0) || !std::isfinite(reach)) return frame;
  int at = 0;
  double apart = 0;
  if (!Nearest(frame, edges, reach, &at, &apart)) return frame;
  if (edge) *edge = at;
  return at;
}

}  // namespace bf6d
