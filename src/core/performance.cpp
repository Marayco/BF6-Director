#include "core/performance.h"

#include <algorithm>
#include <cmath>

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

int SixtiethsInto(const Clip& clip, double time, int fps) {
  const double frames = time - static_cast<double>(clip.start);
  if (frames <= 0) return 0;
  return static_cast<int>(std::floor(frames * 60.0 / static_cast<double>(std::max(1, fps))));
}

int CuePoint(int sixtieths, int length, bool loops) {
  if (length <= 0) return 0;
  const int into = std::max(0, sixtieths);
  return std::max(1, loops ? into % length : std::min(into, length));
}

CueClock HeldAt(int point) { return CueClock{point, point, false}; }

CueClock RunningFrom(const CueClock& own, int point, int late) {
  return CueClock{own.length, point + std::max(0, late), own.loops};
}

int CueSixtiethsPerTick(float world_scale) {
  if (!(world_scale > 0) || !std::isfinite(world_scale)) return 0;
  // A hair is let through: a scale written as a float of a half may read a little under it.
  return static_cast<int>(std::floor(static_cast<double>(world_scale) * 2.0 + 1e-3));
}

bool GamePlaysCuesTrue(float world_scale) {
  const int steps = CueSixtiethsPerTick(world_scale);
  return steps > 0 && std::fabs(static_cast<double>(world_scale) * 2.0 - steps) < 1e-3;
}

HandCueDriver::HandCueDriver(bool game_plays) : mode_(game_plays ? Mode::Game : Mode::Posed) {}

HandStep HandCueDriver::Tick(double seconds, bool true_pace) {
  HandStep step;
  const int at = static_cast<int>(std::floor(std::max(0.0, seconds) * 60.0 + 1e-6));
  if (true_pace) {
    // Posed: played on from the moment. One the game plays, or plays on, goes by itself.
    if (mode_ != Mode::Posed) return step;
    mode_ = Mode::Played;
    clocks_ = true;
    step.what = HandStep::What::Play;
    step.sixtieths = at;
    return step;
  }
  if (mode_ == Mode::Posed && at == last_) return step;
  mode_ = Mode::Posed;
  last_ = at;
  clocks_ = true;
  step.what = HandStep::What::Pose;
  step.sixtieths = at;
  return step;
}

HandStep HandCueDriver::Over() {
  HandStep step;
  if (!clocks_) return step;
  clocks_ = false;
  step.what = HandStep::What::End;
  return step;
}

int ChooseCopy(const std::vector<int>& others, int mine) {
  if (mine >= 0 && mine < static_cast<int>(others.size())) return mine;
  int best = -1;
  for (size_t i = 0; i < others.size(); ++i) {
    if (best < 0 || others[i] < others[static_cast<size_t>(best)]) best = static_cast<int>(i);
  }
  return best;
}

std::vector<ClipOrder> ClipFollower::Tick(const Shot& shot, double time, int fps, FilmPace pace,
                                          const SoldierOf& soldier_of) {
  std::vector<ClipOrder> orders;
  const auto end = [&](int item, uint64_t soldier) {
    ClipOrder order;
    order.item = item;
    order.soldier = soldier;
    order.what = ClipOrder::What::End;
    orders.push_back(order);
  };
  // In step: the film ran at the last tick too, and the time went on by less than a quarter of a
  // second since. Otherwise it was moved, and a cue that plays is played from where the time now is.
  const bool in_step = ran_ && time >= time_ && time - time_ <= static_cast<double>(std::max(1, fps)) / 4.0;
  std::vector<int> actors;
  for (const Item& item : shot.items) {
    if (item.kind != ItemKind::Actor) continue;
    actors.push_back(item.id);
    const uint64_t soldier = soldier_of ? soldier_of(item.id) : 0;
    auto had = given_.find(item.id);
    // Another soldier than the one that was asked (or none any more): that one ends it.
    if (had != given_.end() && had->second.order.soldier != soldier) {
      end(item.id, had->second.order.soldier);
      given_.erase(had);
      had = given_.end();
    }
    if (!soldier) continue;
    if (pace == FilmPace::ThroughFrozen) continue;
    const int index = ClipAt(item.clips, time);
    if (index < 0) {
      if (had != given_.end()) {
        end(item.id, soldier);
        given_.erase(had);
      }
      continue;
    }
    const Clip& clip = item.clips[static_cast<size_t>(index)];
    ClipOrder order;
    order.item = item.id;
    order.soldier = soldier;
    order.cue = clip.label;
    order.sixtieths = SixtiethsInto(clip, time, fps);
    order.what = pace == FilmPace::Running ? ClipOrder::What::Play : ClipOrder::What::Pose;
    if (had != given_.end()) {
      const Given& given = had->second;
      const bool same_clip = given.order.what == order.what && given.order.cue == order.cue && given.clip_start == clip.start;
      // A cue that plays goes on by itself; a pose stands until the playhead says another moment.
      if (same_clip && (order.what == ClipOrder::What::Play ? in_step : given.order.sixtieths == order.sixtieths)) continue;
    }
    given_[item.id] = Given{order, clip.start};
    orders.push_back(order);
  }
  // An actor taken out of the film: his soldier ends what it was at.
  for (auto it = given_.begin(); it != given_.end();) {
    if (std::find(actors.begin(), actors.end(), it->first) != actors.end()) {
      ++it;
      continue;
    }
    end(it->first, it->second.order.soldier);
    it = given_.erase(it);
  }
  time_ = time;
  ran_ = pace == FilmPace::Running;
  return orders;
}

std::vector<ClipOrder> ClipFollower::Leave() {
  std::vector<ClipOrder> orders;
  for (const auto& [item, given] : given_) {
    ClipOrder order;
    order.item = item;
    order.soldier = given.order.soldier;
    order.what = ClipOrder::What::End;
    orders.push_back(order);
  }
  given_.clear();
  ran_ = false;
  return orders;
}

bool ClipFollower::Asked(int item, ClipOrder* out) const {
  const auto found = given_.find(item);
  if (found == given_.end()) return false;
  if (out) *out = found->second.order;
  return true;
}

}  // namespace bf6d
