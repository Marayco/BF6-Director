#include "core/light_track.h"

#include <algorithm>

namespace bf6d {

int LightAt(const Item& item, int frame) {
  if (item.kind != ItemKind::Light || item.keys.empty()) return kLightAsTheLevelHasIt;
  const auto after = std::upper_bound(item.keys.begin(), item.keys.end(), frame);
  if (after == item.keys.begin()) return kLightAsTheLevelHasIt;
  const size_t index = static_cast<size_t>(after - item.keys.begin()) - 1;
  if (index >= item.switches.size()) return 1;
  return item.switches[index] != 0 ? 1 : 0;
}

namespace {

struct KindNames {
  LightKind kind;
  const char* name;
  const char* title;
};

constexpr KindNames kKinds[] = {
    {LightKind::Lamp, "lamp", "Lamp"},
    {LightKind::Spot, "spot", "Spot light"},
    {LightKind::Sphere, "sphere", "Sphere light"},
    {LightKind::Panel, "panel", "Panel light"},
    {LightKind::Tube, "tube", "Tube light"},
};

const KindNames& NamesOf(LightKind kind) {
  for (const KindNames& names : kKinds) {
    if (names.kind == kind) return names;
  }
  return kKinds[0];
}

}  // namespace

const char* LightKindName(LightKind kind) { return NamesOf(kind).name; }

const char* LightKindTitle(LightKind kind) { return NamesOf(kind).title; }

bool LightKindFromName(std::string_view name, LightKind* kind) {
  for (const KindNames& names : kKinds) {
    if (name == names.name) {
      if (kind) *kind = names.kind;
      return true;
    }
  }
  return false;
}

LightStep StepLight(int wanted, bool on_now, bool playing, double now_s, LightHeld* held) {
  LightStep step;
  if (!held) return step;
  if (wanted == kLightAsTheLevelHasIt) {
    if (!held->held) return step;
    if (on_now != held->own) {
      step.act = LightAct::GiveBack;
      step.on = held->own;
      step.instant = true;
    }
    const int fights = held->fights;
    *held = LightHeld{};
    held->fights = fights;
    return step;
  }
  const bool want_on = wanted != 0;
  if (!held->held) {
    held->held = true;
    held->own = on_now;
    held->wanted = kLightAsTheLevelHasIt;
    held->sent_at = -1e9;
  }
  if (on_now == want_on) {
    held->wanted = wanted;   // as asked: a later switch back by the level is a fight
    return step;
  }
  // Not as asked. Asked anew: switch now. Asked as before and switched not long ago: the game may not
  // show the switch yet, or the level switched it back; wait, then win, and count it.
  if (held->wanted == wanted) {
    if (now_s - held->sent_at < kLightFightSeconds) return step;
    ++held->fights;
  }
  step.act = LightAct::Switch;
  step.on = want_on;
  step.instant = !playing;
  held->wanted = wanted;
  held->sent_at = now_s;
  return step;
}

std::vector<LightWish> LightWishes(const Shot& shot, int frame) {
  std::vector<LightWish> wishes;
  for (const Item& item : shot.items) {
    if (item.kind != ItemKind::Light) continue;
    LightWish wish;
    wish.item = item.id;
    wish.kind = item.light;
    for (int i = 0; i < 3; ++i) wish.position[i] = item.position[i];
    wish.wanted = item.hidden ? kLightAsTheLevelHasIt : LightAt(item, frame);
    wishes.push_back(wish);
  }
  return wishes;
}

}  // namespace bf6d
