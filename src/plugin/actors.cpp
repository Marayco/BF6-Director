#include "plugin/actors.h"

#include <cmath>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <vector>

#include "core/cast.h"
#include "kinhook/core/memory.hpp"

namespace bf6d::actors {
namespace {

// ClassInfo objects in the supported build (no ASLR: static addresses are run-time ones).
constexpr uintptr_t kSoldierClasses[] = {
    0x149AE3B00,   // ClientSoldierEntity: the person's own soldier
    0x149964310,   // ClientBFSoldierEntity
    0x149974080,   // ClientSPAICharacterEntity: the others
};
constexpr uintptr_t kListHead = 0x78;          // in the ClassInfo: the first instance's link
constexpr uintptr_t kLink = 0x98;              // in the entity: its link in that list
constexpr uintptr_t kTransform = 0x13F0;       // in the entity: rows right, up, forward, then the position
constexpr uintptr_t kDrawn = 0x13C;            // in the entity: 1 drawn, 0 hidden
constexpr uintptr_t kLocalPlayerRoot = 0x1498760E0;   // [it]+0x358: the person's player
constexpr uintptr_t kPlayerSoldier = 0xC0;     // in a player: its soldier
constexpr size_t kMostInAList = 1024;          // a list longer than this is not read as one

std::mutex g_mutex;
bool g_supported = false;
std::map<uintptr_t, int> g_numbers;           // entity -> the number it was first given
int g_next = 1;
std::set<uintptr_t> g_hidden;                 // soldiers the plugin stopped drawing

bool ReadWord(uintptr_t address, uintptr_t* out) { return kinhook::memory::ReadValue(address, out); }

bool Plausible(uintptr_t pointer) { return pointer >= 0x10000 && pointer < 0x7FFFFFFF0000ull && (pointer & 7) == 0; }

// The soldier the game's pointer to the person's player names; 0 when it leads nowhere (it did
// after a checkpoint was loaded again, 2026-12-08: core/cast OwnSoldier).
uintptr_t NamedSoldier() {
  uintptr_t root = 0;
  uintptr_t player = 0;
  uintptr_t soldier = 0;
  if (!ReadWord(kLocalPlayerRoot, &root) || !Plausible(root)) return 0;
  if (!ReadWord(root + 0x358, &player) || !Plausible(player)) return 0;
  if (!ReadWord(player + kPlayerSoldier, &soldier) || !Plausible(soldier)) return 0;
  return soldier;
}

// Reads a soldier's place. False when the numbers are not those of a place in a level.
bool ReadPlace(uintptr_t entity, Actor* actor) {
  float m[16] = {};
  if (!kinhook::memory::ReadSafe(entity + kTransform, m, sizeof(m))) return false;
  for (const float v : m) {
    if (!std::isfinite(v)) return false;
  }
  for (int i = 0; i < 3; ++i) {
    if (std::fabs(m[12 + i]) > 1.0e6f) return false;
    actor->position[i] = m[12 + i];
  }
  // The free camera looks along its negative third row and counts its heading so that it
  // faces (-sin h, -cos h): a camera with this heading faces the way the soldier does.
  actor->heading = std::atan2(-m[8], -m[10]);
  return true;
}

// Every entity in one class's list. The walk stops at anything that does not link back. True when it
// went to the list's end; false when it stopped short, and then it says nothing of those it did not
// reach (core/cast ShowAgain).
template <typename Visit>
bool Walk(uintptr_t class_info, Visit visit) {
  uintptr_t back = class_info + kListHead;
  uintptr_t link = 0;
  if (!ReadWord(back, &link)) return false;
  for (size_t n = 0; link && n < kMostInAList; ++n) {
    uintptr_t pair[2] = {};
    if (!Plausible(link) || !kinhook::memory::ReadSafe(link, pair, sizeof(pair))) return false;
    if (pair[1] != back) return false;   // not this list's link: the list changed under the walk
    visit(link - kLink);
    back = link;
    link = pair[0];
  }
  return link == 0;
}

// Every soldier in the game's lists, whether his place reads or not (under the lock). True when
// every list was read to its end.
bool SoldiersLocked(std::vector<uint64_t>* out) {
  if (!g_supported) return true;
  bool whole = true;
  for (const uintptr_t class_info : kSoldierClasses) {
    whole = Walk(class_info, [&](uintptr_t entity) { out->push_back(entity); }) && whole;
  }
  return whole;
}

// The person's own soldier (core/cast OwnSoldier): the one the game names, else the only one of
// the classes the person's soldier is built from (the first two of kSoldierClasses).
uintptr_t LocalSoldier() {
  std::vector<uint64_t> all, own_class;
  for (size_t i = 0; i < std::size(kSoldierClasses); ++i) {
    Walk(kSoldierClasses[i], [&](uintptr_t entity) {
      all.push_back(entity);
      if (i < 2) own_class.push_back(entity);
    });
  }
  return static_cast<uintptr_t>(OwnSoldier(NamedSoldier(), all, own_class));
}

// Under the lock.
std::vector<Actor> ListLocked() {
  std::vector<Actor> out;
  if (!g_supported) return out;
  const uintptr_t mine = LocalSoldier();
  if (g_numbers.size() > 4096) {   // a long session of levels: start counting again
    g_numbers.clear();
    g_next = 1;
  }
  for (const uintptr_t class_info : kSoldierClasses) {
    Walk(class_info, [&](uintptr_t entity) {
      Actor actor;
      actor.entity = entity;
      if (!ReadPlace(entity, &actor)) return;
      uint8_t drawn = 1;
      if (kinhook::memory::ReadValue(entity + kDrawn, &drawn)) actor.visible = drawn != 0;
      actor.hid = !actor.visible && g_hidden.count(entity) != 0;
      actor.player = entity == mine;
      if (actor.player) {
        actor.number = 0;
      } else {
        auto found = g_numbers.find(entity);
        if (found == g_numbers.end()) found = g_numbers.emplace(entity, g_next++).first;
        actor.number = found->second;
      }
      out.push_back(actor);
    });
  }
  return out;
}

// Whether `entity` is in the game's lists now. `whole` says whether a "no" is to be believed: false
// when a list changed under the look.
bool InListLocked(uintptr_t entity, bool* whole) {
  *whole = true;
  if (!g_supported || !Plausible(entity)) return false;
  bool found = false;
  for (const uintptr_t class_info : kSoldierClasses) {
    *whole = Walk(class_info, [&](uintptr_t candidate) { found = found || candidate == entity; }) && *whole;
    if (found) return true;
  }
  return false;
}

}  // namespace

void Init(bool supported_build) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_supported = supported_build;
}

std::vector<Actor> List() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return ListLocked();
}

bool Find(uintptr_t entity, Actor* out) {
  for (const Actor& actor : List()) {
    if (actor.entity == entity) {
      *out = actor;
      return true;
    }
  }
  return false;
}

uintptr_t Mine() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_supported ? LocalSoldier() : 0;
}

bool Place(uintptr_t entity, float position[3], float* heading) {
  if (!g_supported || !entity) return false;
  Actor actor;
  if (!ReadPlace(entity, &actor)) return false;
  for (int i = 0; i < 3; ++i) position[i] = actor.position[i];
  *heading = actor.heading;
  return true;
}

bool SetVisible(uintptr_t entity, bool visible) {
  std::lock_guard<std::mutex> lock(g_mutex);
  // A soldier that left the level may have left its memory to something else: only one in
  // the game's lists now is written. A look cut short does not prove he left: one the director hid
  // stays its own to draw again (core/cast ForgetHidden).
  bool whole = true;
  if (!InListLocked(entity, &whole)) {
    if (ForgetHidden(false, whole)) g_hidden.erase(entity);
    return false;
  }
  const uint8_t drawn = visible ? 1 : 0;
  if (!kinhook::memory::WriteSafe(entity + kDrawn, &drawn, sizeof(drawn))) return false;
  if (visible) {
    g_hidden.erase(entity);
  } else {
    g_hidden.insert(entity);
  }
  return true;
}

void ShowAll() { ShowAllBut({}); }

void ShowAllBut(const std::vector<uintptr_t>& stay_hidden) {
  std::lock_guard<std::mutex> lock(g_mutex);
  const uint8_t drawn = 1;
  const std::vector<uint64_t> stay(stay_hidden.begin(), stay_hidden.end());
  // A look the game cut short (it changed a list under the walk) is tried again; those it still does
  // not reach stay the director's hidden, drawn at its next look (core/cast ShowAgain). One forgotten
  // here was never drawn again (regression, 2026-12-09).
  constexpr int kLooks = 3;
  for (int look = 0; look < kLooks && !g_hidden.empty(); ++look) {
    std::vector<uint64_t> listed;
    const bool whole = SoldiersLocked(&listed);
    const ShowingAgain again = ShowAgain(std::vector<uint64_t>(g_hidden.begin(), g_hidden.end()), listed, whole, stay);
    std::set<uintptr_t> left(again.kept.begin(), again.kept.end());
    for (const uint64_t one : again.draw) {
      if (!kinhook::memory::WriteSafe(static_cast<uintptr_t>(one) + kDrawn, &drawn, sizeof(drawn))) left.insert(one);
    }
    g_hidden = std::move(left);
    if (whole) break;
  }
}

size_t HiddenCount() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_hidden.size();
}

}  // namespace bf6d::actors
