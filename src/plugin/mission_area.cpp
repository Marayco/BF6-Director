#include "plugin/mission_area.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

#include "core/mission_area.h"
#include "plugin/actors.h"
#include "plugin/log.h"
#include "kinhook/core/memory.hpp"

namespace bf6d::mission_area {
namespace {

// Campaign build 1.0.387.51411 (no ASLR: static addresses hold).
constexpr uintptr_t kAreaTable = 0x1485D8948;    // ServerCombatAreaTriggerEntity
constexpr uintptr_t kShapeTable = 0x14881F650;   // the shape at [entity+0xA0]
constexpr uintptr_t kShapeAt = 0xA0;
constexpr uintptr_t kCornersAt = 0x20;           // [shape+0x20]: the corners, their count in the u32 before them
constexpr uintptr_t kCornerSize = 16;            // x at +0, the height at +4, z at +8
constexpr float kReach = 4000.0f;                // metres about a fence's middle: past any place a film is made in
constexpr float kWideAsFound = kReach * 0.5f;    // a fence that holds this much about the person was made wide before
constexpr float kRoomToPutBack = 2.0f;           // metres inside the level's own fence the person must stand for it to go back

struct Held {
  uintptr_t entity = 0;
  uintptr_t array = 0;
  std::vector<FencePoint> own;    // as the level made it
  std::vector<FencePoint> wide;   // as the director wrote it
};

std::mutex g_mutex;
std::atomic<bool> g_supported{false};
std::vector<uintptr_t> g_entities;
std::vector<Held> g_held;
std::vector<uintptr_t> g_found_wide;   // corner arrays found wide: the work of a director before this one
size_t g_put_back = 0, g_left = 0, g_kept = 0;
std::string g_note;

template <typename T>
bool Read(uintptr_t address, T* out) {
  return address > 0x10000 && kinhook::memory::ReadValue(address, out);
}

uintptr_t Word(uintptr_t address) {
  uintptr_t value = 0;
  return Read(address, &value) ? value : 0;
}

// The corner array of an area entity, 0 when it does not read as one.
uintptr_t CornersOf(uintptr_t entity, uint32_t* count) {
  if (Word(entity) != kAreaTable) return 0;
  const uintptr_t shape = Word(entity + kShapeAt);
  if (!shape || Word(shape) != kShapeTable) return 0;
  const uintptr_t array = Word(shape + kCornersAt);
  if (!array || !Read(array - 4, count) || *count < 3 || *count > kMostFenceCorners) return 0;
  return array;
}

bool ReadFence(uintptr_t array, uint32_t count, std::vector<FencePoint>* fence) {
  fence->clear();
  for (uint32_t i = 0; i < count; ++i) {
    FencePoint p;
    if (!Read(array + i * kCornerSize, &p.x) || !Read(array + i * kCornerSize + 8, &p.z)) return false;
    fence->push_back(p);
  }
  return true;
}

bool WriteFence(uintptr_t array, const std::vector<FencePoint>& fence) {
  for (size_t i = 0; i < fence.size(); ++i) {
    if (!kinhook::memory::WriteSafe(array + i * kCornerSize, &fence[i].x, sizeof(float)) ||
        !kinhook::memory::WriteSafe(array + i * kCornerSize + 8, &fence[i].z, sizeof(float))) {
      return false;
    }
  }
  return true;
}

bool Same(const std::vector<FencePoint>& a, const std::vector<FencePoint>& b) {
  return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(FencePoint)) == 0);
}

}  // namespace

void Init(bool supported_build) { g_supported.store(supported_build); }

void Found(const std::vector<uintptr_t>& hits) {
  if (!g_supported.load()) return;
  std::vector<uintptr_t> entities;
  for (uintptr_t hit : hits) {
    uint32_t count = 0;
    if (CornersOf(hit, &count) && std::find(entities.begin(), entities.end(), hit) == entities.end()) entities.push_back(hit);
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  if (entities.size() != g_entities.size()) log::Line("mission area: the level has %zu fenced areas", entities.size());
  g_entities = std::move(entities);
}

void Hold() {
  if (!g_supported.load()) return;
  const uintptr_t mine = actors::Mine();
  float at[3] = {};
  float heading = 0;
  if (!mine || !actors::Place(mine, at, &heading)) return;
  const FencePoint person{at[0], at[2]};
  std::lock_guard<std::mutex> lock(g_mutex);
  // A fence that is no longer the level's, or no longer as it was left (a level came anew), is
  // forgotten: its memory may be another fence's by now, and that one is to be made wide too.
  for (auto it = g_held.begin(); it != g_held.end();) {
    uint32_t count = 0;
    std::vector<FencePoint> now;
    if (CornersOf(it->entity, &count) == it->array && count == it->wide.size() && ReadFence(it->array, count, &now) &&
        Same(now, it->wide)) {
      ++it;
      continue;
    }
    ++g_left;
    it = g_held.erase(it);
  }
  std::vector<uintptr_t> found_wide;
  for (uintptr_t entity : g_entities) {
    uint32_t count = 0;
    const uintptr_t array = CornersOf(entity, &count);
    if (!array) continue;
    // Two entities may share one shape: a fence is made wide once.
    if (std::any_of(g_held.begin(), g_held.end(), [&](const Held& h) { return h.array == array; })) continue;
    Held held;
    held.entity = entity;
    held.array = array;
    if (!ReadFence(array, count, &held.own) || !IsFence(held.own) || !InsideFence(held.own, person.x, person.z)) continue;
    // Wide already: a director before this one left it so (the person stood outside the level's own
    // when it went). It is left as found: the level's own corners are not known to this one.
    if (HoldsReach(held.own, person, kWideAsFound)) {
      if (std::find(found_wide.begin(), found_wide.end(), array) == found_wide.end()) found_wide.push_back(array);
      if (std::find(g_found_wide.begin(), g_found_wide.end(), array) == g_found_wide.end()) {
        log::Line("mission area: the fence of %p (%u corners) is wide as found: left so", reinterpret_cast<void*>(entity), count);
      }
      continue;
    }
    FencePoint middle;
    if (!FenceMiddle(held.own, person, &middle) || !WidenFence(held.own, middle, kReach, &held.wide)) continue;
    if (Same(held.own, held.wide)) continue;   // wide enough as the level made it
    std::vector<FencePoint> now;
    if (!WriteFence(array, held.wide) || !ReadFence(array, count, &now) || !Same(now, held.wide)) {
      // Half a fence is worse than either: what could be written is taken back.
      WriteFence(array, held.own);
      g_note = "a fence could not be written";
      log::Line("mission area: the fence of %p could not be made wide", reinterpret_cast<void*>(entity));
      continue;
    }
    // How far the level's own reached: past its farthest corner every place was outside.
    float farthest = 0;
    for (const FencePoint& p : held.own) farthest = (std::max)(farthest, std::hypot(p.x - middle.x, p.z - middle.z));
    log::Line("mission area: the fence of %p (%u corners about %.1f %.1f, the farthest %.0f m off) is wide now: %.0f m "
              "about its middle are inside",
              reinterpret_cast<void*>(entity), count, middle.x, middle.z, farthest, kReach);
    g_held.push_back(std::move(held));
  }
  g_found_wide = std::move(found_wide);
}

void Release() {
  // Where the person stands decides: the level's own fence closing around a soldier outside it fails
  // the mission six seconds later, with no director left to open it again.
  const uintptr_t mine = g_supported.load() ? actors::Mine() : 0;
  float at[3] = {};
  float heading = 0;
  const bool placed = mine && actors::Place(mine, at, &heading);
  const FencePoint person{at[0], at[2]};
  std::lock_guard<std::mutex> lock(g_mutex);
  for (const Held& held : g_held) {
    // Only a fence that is still the level's and still as the director left it: after a level came
    // anew the array is somebody else's memory.
    uint32_t count = 0;
    std::vector<FencePoint> now;
    if (CornersOf(held.entity, &count) != held.array || count != held.wide.size() || !ReadFence(held.array, count, &now) ||
        !Same(now, held.wide)) {
      ++g_left;
      continue;
    }
    if (!placed || !MayPutFenceBack(held.own, person, kRoomToPutBack)) {
      ++g_kept;
      log::Line("mission area: the fence of %p stays wide: %s", reinterpret_cast<void*>(held.entity),
                placed ? "the person stands outside the level's own" : "where the person stands cannot be read");
      continue;
    }
    if (!WriteFence(held.array, held.own)) {
      ++g_left;
      continue;
    }
    ++g_put_back;
  }
  if (!g_held.empty()) {
    log::Line("mission area: %zu fences put back, %zu kept wide, %zu left as they were found", g_put_back, g_kept, g_left);
  }
  g_held.clear();
  g_found_wide.clear();
}

State Get() {
  State out;
  out.supported = g_supported.load();
  out.reach = kReach;
  std::lock_guard<std::mutex> lock(g_mutex);
  for (uintptr_t entity : g_entities) {
    uint32_t count = 0;
    if (CornersOf(entity, &count)) ++out.areas;
  }
  for (const Held& held : g_held) {
    uint32_t count = 0;
    if (CornersOf(held.entity, &count) == held.array) ++out.wide;
  }
  out.found = g_found_wide.size();
  out.wide += out.found;
  out.put_back = g_put_back;
  out.left = g_left;
  out.kept = g_kept;
  out.note = g_note;
  return out;
}

}  // namespace bf6d::mission_area
