#include "core/performance.h"

#include <algorithm>

namespace bf6d {
namespace {

int End(const Clip& clip) { return clip.start + clip.length; }

struct Timed {
  double time = 0;
  ClipEvent event;
};

}  // namespace

int PlaceClip(std::vector<Clip>* clips, Clip clip, int shot_length) {
  if (!clips || clip.label.empty() || shot_length < 1) return -1;
  int start = std::max(0, std::min(clip.start, shot_length - 1));
  // Inside another clip, it begins where that one ends; that may be inside the next again.
  for (bool moved = true; moved;) {
    moved = false;
    for (const Clip& other : *clips) {
      if (other.start <= start && start < End(other)) {
        start = End(other);
        moved = true;
      }
    }
  }
  int limit = shot_length;
  for (const Clip& other : *clips) {
    if (other.start >= start) limit = std::min(limit, other.start);
  }
  const int length = std::min(std::max(1, clip.length), limit - start);
  if (length < 1) return -1;
  clip.start = start;
  clip.length = length;
  const auto at = std::upper_bound(clips->begin(), clips->end(), clip,
                                   [](const Clip& a, const Clip& b) { return a.start < b.start; });
  const int index = static_cast<int>(at - clips->begin());
  clips->insert(at, std::move(clip));
  return index;
}

int MoveClip(std::vector<Clip>* clips, int index, int start, int shot_length) {
  if (!clips || index < 0 || index >= static_cast<int>(clips->size())) return -1;
  const Clip was = (*clips)[static_cast<size_t>(index)];
  if (start == was.start) return index;
  clips->erase(clips->begin() + index);
  Clip moved = was;
  moved.start = start;
  const int placed = PlaceClip(clips, std::move(moved), shot_length);
  if (placed >= 0) return placed;
  clips->insert(clips->begin() + index, was);
  return index;
}

bool ResizeClip(std::vector<Clip>* clips, int index, int length, int shot_length) {
  if (!clips || index < 0 || index >= static_cast<int>(clips->size())) return false;
  Clip& clip = (*clips)[static_cast<size_t>(index)];
  int limit = shot_length;
  for (const Clip& other : *clips) {
    if (&other != &clip && other.start >= clip.start) limit = std::min(limit, other.start);
  }
  const int wanted = std::max(1, std::min(length, limit - clip.start));
  if (wanted == clip.length) return false;
  clip.length = wanted;
  return true;
}

int ClipAt(const std::vector<Clip>& clips, double time) {
  for (size_t i = 0; i < clips.size(); ++i) {
    if (static_cast<double>(clips[i].start) <= time && time < static_cast<double>(End(clips[i]))) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

std::vector<ClipEvent> ClipEventsBetween(const Shot& shot, double from, double to) {
  std::vector<Timed> found;
  for (const Item& item : shot.items) {
    if (item.kind != ItemKind::Actor) continue;
    for (size_t i = 0; i < item.clips.size(); ++i) {
      const Clip& clip = item.clips[i];
      const double begins = clip.start;
      const double ends = End(clip);
      if (from < begins && begins <= to) found.push_back({begins, {item.id, static_cast<int>(i), true}});
      if (from < ends && ends <= to) {
        const bool followed = std::any_of(item.clips.begin(), item.clips.end(),
                                          [&](const Clip& other) { return other.start == End(clip); });
        if (!followed) found.push_back({ends, {item.id, static_cast<int>(i), false}});
      }
    }
  }
  std::stable_sort(found.begin(), found.end(), [](const Timed& a, const Timed& b) {
    if (a.time != b.time) return a.time < b.time;
    return !a.event.begins && b.event.begins;
  });
  std::vector<ClipEvent> events;
  for (const Timed& one : found) events.push_back(one.event);
  return events;
}

std::vector<ClipEvent> ClipsUnderway(const Shot& shot, double time) {
  std::vector<ClipEvent> events;
  for (const Item& item : shot.items) {
    if (item.kind != ItemKind::Actor || item.clips.empty()) continue;
    const int clip = ClipAt(item.clips, time);
    events.push_back({item.id, clip, clip >= 0});
  }
  return events;
}

}  // namespace bf6d
