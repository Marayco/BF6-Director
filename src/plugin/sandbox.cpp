#include "plugin/sandbox.h"

#include <atomic>
#include <chrono>
#include <mutex>

#include "core/sandbox.h"
#include "plugin/log.h"
#include "plugin/mission_area.h"
#include "plugin/stage.h"
#include "kinhook/core/memory.hpp"

namespace bf6d::sandbox {
namespace {

// Campaign build 1.0.387.51411.
constexpr uintptr_t kHealthComponentAt = 0x100;        // of the server soldier
constexpr uintptr_t kHealthTable = 0x148613EF8;        // the server's health component
constexpr uintptr_t kHealthAt = 0x40;                  // float
constexpr uintptr_t kWholeAt = 0x44;                   // float: its full measure

std::atomic<bool> g_supported{false};
std::atomic<bool> g_health_net{true};
std::mutex g_mutex;
State g_state;
double g_asked = -1;         // when a reading for the fences was last asked for
int g_in_vain = 0;           // such readings since a fence was last known
uint64_t g_readings = 0;     // the stage's count of finished readings when one was asked for
double g_own_asked = -1;     // when a reading for the person's soldier was last asked for
uintptr_t g_component = 0;   // the health component the reserve was last written to

double Now() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

template <typename T>
bool Read(uintptr_t address, T* out) {
  return address > 0x10000 && kinhook::memory::ReadValue(address, out);
}

// The health and its full measure, when `component` still reads as a server soldier's.
bool ReadHealth(uintptr_t component, float* health, float* whole) {
  uintptr_t table = 0;
  return Read(component, &table) && table == kHealthTable && Read(component + kHealthAt, health) &&
         Read(component + kWholeAt, whole);
}

bool AskReading(const char* why) {
  std::string error;
  if (!stage::Refresh(&error)) return false;
  ++g_state.scans;
  log::Line("sandbox: %s: the stage reads the level (reading %llu)", why,
            static_cast<unsigned long long>(g_state.scans));
  return true;
}

// With g_mutex held.
void LeaveLocked() {
  float health = 0;
  float whole = 0;
  if (!g_component || !ReadHealth(g_component, &health, &whole)) return;
  const float leave = HealthToLeave(health, whole);
  if (leave > 0 && kinhook::memory::WriteSafe(g_component + kHealthAt, &leave, sizeof(leave))) {
    log::Line("sandbox: the person's soldier has his own health again (%.0f)", leave);
    g_state.health = leave;
  }
  g_component = 0;
}

}  // namespace

void Init(bool supported_build) { g_supported.store(supported_build); }

void SetHealthNet(bool on) {
  g_health_net.store(on);
  if (on) return;
  std::lock_guard<std::mutex> lock(g_mutex);
  LeaveLocked();
}

void Release() {
  std::lock_guard<std::mutex> lock(g_mutex);
  LeaveLocked();
}

void Tick() {
  if (!g_supported.load()) return;
  // The fence the person stands in is wide while the director works (plugin/mission_area.h): here
  // too, since a take in first person draws no editor to ask for it.
  mission_area::Hold();
  const double now = Now();
  const mission_area::State area = mission_area::Get();
  const stage::Status stage_now = stage::Get();
  std::lock_guard<std::mutex> lock(g_mutex);
  g_state.areas = area.areas;
  if (area.areas > 0) {
    g_in_vain = 0;
  } else if (!stage_now.scanning && FenceScanDue(area.areas, g_asked < 0 ? -1.0 : now - g_asked, g_in_vain)) {
    // A reading asked for before and finished since found no fence: the next one waits longer.
    if (g_asked >= 0 && stage_now.readings > g_readings) ++g_in_vain;
    if (AskReading("no fence of the level is known")) g_readings = stage_now.readings;
    g_asked = now;
  }
  if (!g_health_net.load()) return;
  const uintptr_t soldier = stage::OwnServerSoldier();
  g_state.soldier = soldier;
  if (!soldier) {
    g_state.note = "the person's soldier has no server half the stage knows";
    // A death or a checkpoint gave him a new one: the stage reads the level again, now and then.
    if (stage_now.ready && !stage_now.scanning && area.areas > 0 &&
        OwnSoldierScanDue(g_own_asked < 0 ? -1.0 : now - g_own_asked)) {
      AskReading("the person's soldier is not known");
      g_own_asked = now;
    }
    return;
  }
  uintptr_t component = 0;
  float health = 0;
  float whole = 0;
  if (!Read(soldier + kHealthComponentAt, &component) || !ReadHealth(component, &health, &whole)) {
    g_state.note = "the person's soldier has no health component that reads as one";
    return;
  }
  g_state.note.clear();
  g_state.health = health;
  g_state.whole = whole;
  const float give = HealthToGive(health, whole);
  if (give < 0) return;
  if (!kinhook::memory::WriteSafe(component + kHealthAt, &give, sizeof(give))) return;
  if (component == g_component && health > whole) {
    // He held the reserve: this was a hit.
    ++g_state.hits;
    g_state.taken += give - health;
    log::Line("sandbox: a hit took %.0f of the person's soldier's health: made good", give - health);
  } else {
    log::Line("sandbox: the person's soldier (%.0f of %.0f) is kept from dying while the director works", health, whole);
  }
  g_component = component;
  g_state.health = give;
  ++g_state.given;
}

State Get() {
  std::lock_guard<std::mutex> lock(g_mutex);
  State state = g_state;
  state.supported = g_supported.load();
  state.health_net = g_health_net.load();
  return state;
}

}  // namespace bf6d::sandbox