#include "plugin/current_map.h"

#include <atomic>
#include <cstdint>

#include "core/map_load.h"
#include "kinhook/core/memory.hpp"

namespace bf6d::current_map {
namespace {

// Campaign build 1.0.387.51411 (no ASLR: static addresses hold).
constexpr uintptr_t kSubLevelManager = 0x149875CA0;   // a pointer to the manager
constexpr uintptr_t kCurrentAt = 0x88;                // char*: the current mission's path
constexpr size_t kLongest = 200;

std::atomic<bool> g_supported{false};

template <typename T>
bool Read(uintptr_t address, T* out) {
  return address > 0x10000 && kinhook::memory::ReadValue(address, out);
}

}  // namespace

void Init(bool supported_build) { g_supported.store(supported_build); }

std::string Path() {
  std::string path;
  if (!g_supported.load()) return path;
  uintptr_t manager = 0, text = 0;
  if (!Read(kSubLevelManager, &manager) || !Read(manager + kCurrentAt, &text)) return path;
  for (size_t i = 0; i < kLongest; ++i) {
    char c = 0;
    if (!Read(text + i, &c)) return std::string();
    if (c == 0) return path;
    if (c < 0x20 || c > 0x7E) return std::string();   // not a path: say nothing rather than guess
    path.push_back(c);
  }
  return std::string();
}

int Mission() { return MissionOfLevelPath(Path()); }

}  // namespace bf6d::current_map
