#include "core/performance.h"

#include <algorithm>
#include <cmath>
#include <limits>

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

bool DeathClip(const Clip& clip) {
  return clip.label.find("/Deaths/") != std::string::npos || clip.label.find("_Death_") != std::string::npos ||
         clip.label.find("_death_") != std::string::npos;
}

const Clip* DeathAt(const Item& actor, double frame) {
  const Clip* last = nullptr;
  for (const Clip& clip : actor.clips) {
    if (clip.moment < 0 && clip.start <= frame && (!last || last->start <= clip.start)) last = &clip;
  }
  if (!last || !DeathClip(*last) || last->reverse || last->hold) return nullptr;
  for (const Walk& walk : actor.walks) if (walk.start > last->start && walk.start <= frame) return nullptr;
  return last;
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

namespace {

// A clip's rate as it is used: 1 for one that is no rate.
double RateOf(const Clip& clip) {
  return std::isfinite(clip.rate) && clip.rate > 0.01f && clip.rate < 16.0f ? static_cast<double>(clip.rate) : 1.0;
}

// A stride locked to the ground he covers (Clip::moment).
bool Locked(const Clip& clip) { return clip.moment >= 0.0 && std::isfinite(clip.moment); }

}  // namespace

double ClipMoment(const Clip& clip, double time, int fps) {
  if (Locked(clip)) return clip.moment;
  const double in = static_cast<double>(std::max(0, clip.in));
  if (clip.hold) return in;
  const double per_frame =
      60.0 / static_cast<double>(std::max(1, fps)) * RateOf(clip) * static_cast<double>(ClipSpeed(clip.speed));
  const double length = static_cast<double>(std::max(0, clip.length));
  const double frames = std::clamp(time - static_cast<double>(clip.start), 0.0, length);
  return in + (clip.reverse ? length - frames : frames) * per_frame;
}

int SixtiethsInto(const Clip& clip, double time, int fps) {
  // A hair let through, as UnitsOf: a moment computed as 0.9999 of a 60th is that 60th.
  return static_cast<int>(std::floor(ClipMoment(clip, time, fps) + 1e-9));
}

bool GamePlaysClip(const Clip& clip) {
  return RateOf(clip) == 1.0 && ClipSpeed(clip.speed) == 1.0f && !clip.reverse && !clip.hold && !Locked(clip);
}

float SnapClipSpeed(float speed) {
  if (!std::isfinite(speed)) return 1.0f;
  static constexpr float kRound[] = {0.1f, 0.25f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f};
  for (const float round : kRound) {
    if (std::fabs(speed / round - 1.0f) <= 0.04f) return ClipSpeed(round);
  }
  return ClipSpeed(std::round(speed * 100.0f) / 100.0f);
}

int ClipFramesToPlay(const Clip& clip, int cue, int fps) {
  if (cue <= 0 || clip.hold) return clip.length;
  const double left = static_cast<double>(std::max(0, cue - std::max(0, clip.in)));
  const double per_frame =
      60.0 / static_cast<double>(std::max(1, fps)) * RateOf(clip) * static_cast<double>(ClipSpeed(clip.speed));
  return std::max(1, static_cast<int>(std::lround(left / per_frame)));
}

int CuePoint(int sixtieths, int length, bool loops) {
  if (length <= 0) return 0;
  const int into = std::max(0, sixtieths);
  return std::max(1, loops ? into % length : std::min(into, length));
}

CueClock HeldAt(int point) { return CueClock{point, point, false}; }

int FadingStridePoint(const CueClock& own, double phase, int substeps) {
  if (!own.loops || !(phase >= 0 && phase < 1) || substeps < 1 || substeps > kMostPoseSubsteps ||
      own.length <= 0 || own.length > std::numeric_limits<int>::max() / substeps) return 0;
  const int length = own.length * substeps;
  return CuePoint(static_cast<int>(std::floor(phase * length + 1e-6)), length, true);
}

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

int PoseSubsteps(float world_scale) {
  if (!(world_scale > 0) || !std::isfinite(world_scale) || GamePlaysCuesTrue(world_scale)) return 1;
  // 2 x scale 60ths go by at each tick: cut into parts of half that, two new ones come at each.
  const double parts = std::ceil(1.0 / static_cast<double>(world_scale) - 1e-4);
  return static_cast<int>(std::clamp(parts, 1.0, static_cast<double>(kMostPoseSubsteps)));
}

int FrozenPoseSubsteps(float film_speed) {
  if (!(film_speed > 0) || !std::isfinite(film_speed) || film_speed >= 1.0f) return 1;
  const double parts = std::ceil(1.0 / static_cast<double>(film_speed) - 1e-4);
  return static_cast<int>(std::clamp(parts, 1.0, static_cast<double>(kMostPoseSubsteps)));
}

namespace {

// `moment` 60ths in parts of `parts`: floor, a hair let through (a moment computed as 0.9999 of a
// part is that part).
int UnitsOf(double moment, int parts) {
  return static_cast<int>(std::floor(std::max(0.0, moment) * static_cast<double>(parts) + 1e-6));
}

}  // namespace

HandCueDriver::HandCueDriver(bool game_plays) : mode_(game_plays ? Mode::Game : Mode::Posed) {}

HandStep HandCueDriver::Tick(double seconds, bool true_pace, int substeps) {
  HandStep step;
  const double moment = std::max(0.0, seconds) * 60.0;
  const int at = UnitsOf(moment, 1);
  if (true_pace) {
    // Posed: played on from the moment. One the game plays, or plays on, goes by itself.
    if (mode_ != Mode::Posed) return step;
    mode_ = Mode::Played;
    clocks_ = true;
    step.what = HandStep::What::Play;
    step.sixtieths = step.units = at;
    return step;
  }
  const int parts = std::max(1, substeps);
  const int units = UnitsOf(moment, parts);
  if (mode_ == Mode::Posed && units == last_ && parts == last_parts_) return step;
  mode_ = Mode::Posed;
  last_ = units;
  last_parts_ = parts;
  clocks_ = true;
  step.what = HandStep::What::Pose;
  step.sixtieths = units / parts;
  step.units = units;
  step.substeps = parts;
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
                                          const SoldierOf& soldier_of, int substeps, int stride_parts) {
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
  // What each actor in a clip wants this tick, before it is weighed against what he was asked: the
  // actors in one clip are first given one cut (below).
  struct Want {
    ClipOrder order;
    int clip_start = 0;
    double moment = 0;   // in 60ths of the clip, for a pose
  };
  std::vector<Want> wants;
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
    const Clip* death = DeathAt(item, time);
    const int index = death ? static_cast<int>(death - item.clips.data()) : ClipAt(item.clips, time);
    if (index < 0) {
      if (had == given_.end()) continue;
      // While the film stands, one posed in a clip that is still there holds its nearer edge: an end
      // and a new start would each take a blend (ScrubbingOverAClipsEdge in the tests).
      const Given& given = had->second;
      const auto kept = std::find_if(item.clips.begin(), item.clips.end(), [&](const Clip& clip) {
        return clip.start == given.clip_start && clip.label == given.order.cue;
      });
      if (pace == FilmPace::Standing && given.order.what == ClipOrder::What::Pose && kept != item.clips.end()) {
        const double edge = time < static_cast<double>(kept->start) ? static_cast<double>(kept->start)
                                                                     : static_cast<double>(End(*kept)) - 1e-3;
        // A stride locked to the ground (Clip::moment) is where the walk has him: its moment is it. A
        // reversed clip begins at the moment it would end at.
        Want want;
        want.order = given.order;
        want.order.fade = {};
        want.order.soldier = soldier;
        want.order.sixtieths = want.order.units = SixtiethsInto(*kept, edge, fps);
        want.order.substeps = 1;
        want.clip_start = given.clip_start;
        want.moment = ClipMoment(*kept, edge, fps);
        wants.push_back(want);
        continue;
      }
      end(item.id, soldier);
      given_.erase(had);
      continue;
    }
    const Clip& clip = item.clips[static_cast<size_t>(index)];
    ClipOrder order;
    order.item = item.id;
    order.soldier = soldier;
    order.cue = clip.label;
    order.stride = clip.moment >= 0;
    order.fade = clip.fade;
    // Keep the final sampled pose after the fall, also when seeking directly beyond it.
    const double sample = death ? std::min(time, static_cast<double>(End(clip) - 1)) : time;
    order.sixtieths = order.units = SixtiethsInto(clip, sample, fps);
    order.what = pace == FilmPace::Running ? ClipOrder::What::Play : ClipOrder::What::Pose;
    const double moment = ClipMoment(clip, sample, fps);
    // A slowed film, or one through a frozen world, is posed in parts of a 60th (PoseSubsteps,
    // FrozenPoseSubsteps), so that the body moves at every tick.
    if (death || !GamePlaysClip(clip)) {
      // A clip the game cannot play on its own clock (another rate or speed than the game's, reversed,
      // frozen, or a stride locked to the ground he covers) is posed, even while the film runs, at its
      // own moment, in as many parts of a 60th as move it at every 60th of the film (and finer as the
      // pace asks). A freeze frame stands at one moment: in whole 60ths.
      const double rate = RateOf(clip) * static_cast<double>(ClipSpeed(clip.speed));
      const int pace_parts = (pace == FilmPace::Slow || pace == FilmPace::ThroughFrozen) ? std::max(1, substeps) : 1;
      const double parts = clip.hold ? 1.0 : std::ceil(static_cast<double>(pace_parts) / std::min(1.0, rate) - 1e-4);
      // Keep strides and falls on one timebase across speed and play/pause
      // boundaries. Rescaling a shared outgoing cycle mid-fade skips poses.
      const int cut = (order.stride || death) && stride_parts > 0 ? std::clamp(stride_parts, 1, kMostPoseSubsteps)
          : static_cast<int>(std::clamp(parts, 1.0, static_cast<double>(kMostPoseSubsteps)));
      order.what = ClipOrder::What::Pose;
      order.substeps = cut;
      order.units = UnitsOf(moment, cut);
      order.sixtieths = order.units / cut;
    } else if ((pace == FilmPace::Slow || pace == FilmPace::ThroughFrozen) && substeps > 1) {
      order.substeps = substeps;
      order.units = UnitsOf(moment, substeps);
      order.sixtieths = order.units / substeps;
    }
    Want want;
    want.order = order;
    want.clip_start = clip.start;
    want.moment = moment;
    wants.push_back(want);
  }
  // One cut for each clip. The clip's time scale (ClipControllerAsset +0x50, stage.cpp CutClipLocked)
  // is the clip's own, shared by every actor posed in it: each actor's pose wrote the cut he wanted, and
  // the others' held clocks were read at that scale (regression, 2026-12-09: two walkers of one gait at
  // paces 1 and 0.7 showed the wrong leg). The largest cut asked is everyone's; while one of them plays
  // the clip on the game's clock (scale 1) the others are posed in whole 60ths.
  std::map<std::string, int> cut_of;
  for (const Want& want : wants) {
    int& cut = cut_of.try_emplace(want.order.cue, 1).first->second;
    if (want.order.what == ClipOrder::What::Play) cut = -1;   // played: whole 60ths for all
    if (cut > 0) cut = std::max(cut, want.order.substeps);
  }
  for (Want& want : wants) {
    const int cut = std::max(1, cut_of[want.order.cue]);
    if (want.order.what != ClipOrder::What::Pose || want.order.substeps == cut) continue;
    want.order.substeps = cut;
    want.order.units = UnitsOf(want.moment, cut);
    want.order.sixtieths = want.order.units / cut;
  }
  for (const Want& want : wants) {
    const ClipOrder& order = want.order;
    const auto had = given_.find(order.item);
    if (had != given_.end()) {
      const Given& given = had->second;
      const bool same_clip = given.order.what == order.what && given.order.cue == order.cue && given.clip_start == want.clip_start;
      // A cue that plays goes on by itself; a pose stands until the playhead says another moment.
      const bool same_moment = given.order.units == order.units && given.order.substeps == order.substeps &&
                               given.order.fade.cue == order.fade.cue && given.order.fade.phase == order.fade.phase;
      if (same_clip && (order.what == ClipOrder::What::Play ? in_step : same_moment)) continue;
    }
    given_[order.item] = Given{order, want.clip_start};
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

std::vector<int> AskAgain::Due(uint64_t readings, const std::vector<int>& actors, const std::function<bool(int)>& refused) {
  std::vector<int> due;
  if (readings == seen_) return due;
  seen_ = readings;
  for (const int item : actors) {
    if (refused && refused(item)) due.push_back(item);
  }
  return due;
}

}  // namespace bf6d
