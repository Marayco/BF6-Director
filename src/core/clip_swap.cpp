#include "core/clip_swap.h"

#include <algorithm>
#include <cmath>

namespace bf6d {
namespace {

using Field = PartWrite::Field;

PartWrite Write(Field field, int64_t value, uint64_t expect = 0) {
  PartWrite write;
  write.field = field;
  write.value = value;
  write.expect = expect;
  return write;
}

// The clock in WriteClock's order (stage.cpp): a clock that holds takes its loop off first, one that
// loops puts it on last, the length before the start.
void AddClock(const CueClock& clock, std::vector<PartWrite>* writes) {
  if (!clock.loops) writes->push_back(Write(Field::Loop, 0));
  writes->push_back(Write(Field::Length, clock.length));
  writes->push_back(Write(Field::Offset, clock.offset));
  if (clock.loops) writes->push_back(Write(Field::Loop, 1));
}

void AddPark(std::vector<PartWrite>* writes) {
  writes->push_back(Write(Field::Loop, 0));
  writes->push_back(Write(Field::Offset, 0));
  writes->push_back(Write(Field::Length, 0));
}

}  // namespace

std::vector<PartWrite> SwapWrites(uint64_t from, uint64_t to, const CueClock& clock) {
  std::vector<PartWrite> writes;
  if (!from || !to || clock.length <= 0 || clock.offset < 0) return writes;
  AddPark(&writes);
  writes.push_back(Write(Field::Clip, static_cast<int64_t>(to), from));
  // Parked, the loop is off already: a clock that holds starts at its length.
  if (!clock.loops) {
    writes.push_back(Write(Field::Length, clock.length));
    writes.push_back(Write(Field::Offset, clock.offset));
  } else {
    AddClock(clock, &writes);
  }
  return writes;
}

bool SwapLedger::Plan(uint64_t part, uint64_t now_clip, const CueClock& level_clock, uint64_t clip, uint64_t key,
                      const CueClock& then, std::vector<PartWrite>* writes) {
  writes->clear();
  planned_.erase(part);
  if (!part || !now_clip || !clip || then.length <= 0) return false;
  Swap swap;
  const auto known = swaps_.find(part);
  if (known != swaps_.end()) {
    if (now_clip != known->second.clip && now_clip != known->second.own_clip) return false;
    swap = known->second;
  } else {
    if (level_clock.length <= 0) return false;
    swap.own_clip = now_clip;
    swap.own_clock = level_clock;
  }
  if (now_clip == clip) {
    AddClock(then, writes);
  } else {
    *writes = SwapWrites(now_clip, clip, then);
  }
  if (writes->empty()) return false;
  swap.clip = clip;
  swap.key = key;
  planned_[part] = swap;
  return true;
}

void SwapLedger::Done(uint64_t part) {
  const auto planned = planned_.find(part);
  if (planned == planned_.end()) return;
  // A plan back onto the level's own clip is no swap any more.
  if (planned->second.clip == planned->second.own_clip) {
    swaps_.erase(part);
  } else {
    swaps_[part] = planned->second;
  }
  planned_.erase(planned);
}

bool SwapLedger::PlanPutBack(uint64_t part, uint64_t now_clip, std::vector<PartWrite>* writes) const {
  writes->clear();
  const auto known = swaps_.find(part);
  if (known == swaps_.end() || now_clip != known->second.clip) return false;
  *writes = SwapWrites(known->second.clip, known->second.own_clip, known->second.own_clock);
  return !writes->empty();
}

void SwapLedger::Forget(uint64_t part) {
  swaps_.erase(part);
  planned_.erase(part);
}

const SwapLedger::Swap* SwapLedger::Find(uint64_t part) const {
  const auto known = swaps_.find(part);
  return known == swaps_.end() ? nullptr : &known->second;
}

std::vector<uint64_t> SwapLedger::Parts() const {
  std::vector<uint64_t> parts;
  parts.reserve(swaps_.size());
  for (const auto& [part, swap] : swaps_) parts.push_back(part);
  return parts;
}

int ChooseHost(const std::vector<HostChoice>& hosts) {
  for (size_t i = 0; i < hosts.size(); ++i) {
    if (hosts[i].usable && hosts[i].mine && hosts[i].others == 0) return static_cast<int>(i);
  }
  int free_overflow = -1;
  int level_pref = -1;
  int level_overflow = -1;
  for (size_t i = 0; i < hosts.size(); ++i) {
    const HostChoice& host = hosts[i];
    if (!host.usable || host.others > 0) continue;
    if (!host.level_plays) {
      if (host.preferred) return static_cast<int>(i);
      if (free_overflow < 0) free_overflow = static_cast<int>(i);
    } else if (host.preferred) {
      if (level_pref < 0) level_pref = static_cast<int>(i);
    } else if (level_overflow < 0) {
      level_overflow = static_cast<int>(i);
    }
  }
  if (free_overflow >= 0) return free_overflow;
  return level_pref >= 0 ? level_pref : level_overflow;
}

double LingerSeconds(float world_scale, bool frozen) {
  constexpr double kBlendWorld = 0.6;   // seconds of the world's own time a blend out is given
  constexpr double kLeast = 1.0, kMost = 6.0, kFrozen = 2.0;
  if (frozen) return kFrozen;
  if (!(world_scale > 0.0f) || !std::isfinite(world_scale)) return kMost;
  return std::clamp(kBlendWorld / static_cast<double>(world_scale), kLeast, kMost);
}

bool Lingering::Keeps(uint64_t part, double now, double seconds) {
  const auto found = until_.find(part);
  if (found == until_.end()) {
    until_[part] = now + std::max(0.0, seconds);
    return true;
  }
  return now < found->second;
}

void Lingering::Used(uint64_t part) { until_.erase(part); }

void Lingering::Forget(uint64_t part) { until_.erase(part); }

}  // namespace bf6d
