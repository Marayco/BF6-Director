#include "core/actor_copy.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/performance.h"

namespace bf6d {

WalkPoint BesideOffset(const Item& actor) {
  // He looks along (-sin h, 0, -cos h); his right, with y up, is (cos h, 0, -sin h). One who was
  // never turned has no facing of the film's: x is as good a side as any.
  const float h = actor.faced ? actor.heading * 3.14159265f / 180.0f : 0.0f;
  return {std::cos(h) * kCopyApart, 0.0f, -std::sin(h) * kCopyApart};
}

Item CopyOfActor(const Item& actor, const WalkPoint& offset) {
  Item copy = actor;
  copy.id = 0;
  copy.name.clear();
  copy.tape = 0;
  copy.hidden = false;
  copy.locked = false;
  for (int i = 0; i < 3; ++i) copy.position[i] = actor.position[i] + offset[static_cast<size_t>(i)];
  for (Walk& walk : copy.walks) {
    for (WalkPoint& point : walk.points) {
      for (size_t i = 0; i < 3; ++i) point[i] += offset[i];
    }
  }
  return copy;
}

std::string FreeActorName(const Shot& shot) {
  for (int n = 1;; ++n) {
    const std::string name = "Actor " + std::to_string(n);
    const bool used = std::any_of(shot.items.begin(), shot.items.end(),
                                  [&](const Item& item) { return item.kind == ItemKind::Actor && item.name == name; });
    if (!used) return name;
  }
}

int ClipsEnd(const std::vector<Clip>& clips) {
  int end = 0;
  for (const Clip& clip : clips) end = std::max(end, clip.start + clip.length);
  return end;
}

int FirstStart(const Item& actor) {
  int first = -1;
  const auto take = [&first](int start) { first = first < 0 ? start : std::min(first, start); };
  for (const Clip& clip : actor.clips) take(clip.start);
  for (const Walk& walk : actor.walks) take(walk.start);
  return first;
}

int ShiftPerformances(Item* actor, int delta) {
  const int first = FirstStart(*actor);
  if (first < 0) return 0;
  // Never before the film's start: the first of them stops there, and the rest keep their places
  // from it, so what he does keeps its own timing.
  const int moved = std::max(delta, -first);
  if (moved == 0) return 0;
  for (Clip& clip : actor->clips) clip.start += moved;
  for (Walk& walk : actor->walks) walk.start += moved;
  return moved;
}

std::vector<Clip> CopyClips(const std::vector<Clip>& clips, int first, int last) {
  const int count = static_cast<int>(clips.size());
  if (first > last) std::swap(first, last);
  if (first < 0 || last >= count) return {};
  std::vector<Clip> copied(clips.begin() + first, clips.begin() + last + 1);
  const int from = copied.front().start;
  for (Clip& clip : copied) {
    clip.start -= from;
    // Where a stride was locked to the ground is the track's own, not the performance's.
    clip.rate = 1.0f;
    clip.moment = -1.0;
  }
  return copied;
}

int CopiedSpan(const std::vector<Clip>& copied) {
  if (copied.empty()) return 0;
  int first = copied.front().start;
  for (const Clip& clip : copied) first = std::min(first, clip.start);
  return ClipsEnd(copied) - first;
}

int PasteClips(std::vector<Clip>* clips, const std::vector<Clip>& copied, int at, int shot_length, std::vector<int>* placed) {
  int count = 0;
  std::vector<int> starts;   // where each one went, -1 for none: indices shift as later ones go in
  for (const Clip& one : copied) {
    Clip clip = one;
    clip.start = at + one.start;
    const int index = PlaceClip(clips, clip, shot_length);
    starts.push_back(index >= 0 ? (*clips)[static_cast<size_t>(index)].start : -1);
    count += index >= 0 ? 1 : 0;
  }
  if (placed) {
    placed->clear();
    for (const int start : starts) {
      int index = -1;
      for (size_t i = 0; start >= 0 && i < clips->size(); ++i) {
        if ((*clips)[i].start == start) index = static_cast<int>(i);
      }
      placed->push_back(index);
    }
  }
  return count;
}

}  // namespace bf6d
