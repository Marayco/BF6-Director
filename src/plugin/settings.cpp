#include "plugin/settings.h"

#include <cstring>

#include "core/game_settings.h"
#include "xhook/core/memory.hpp"

namespace bf6d::settings {
namespace {

// Campaign build 1.0.387.51411: the settings manager and its map of groups by name. See the
// notes on settings in docs/2026-12-06-feasibility.md.
constexpr uintptr_t kSettingsManager = 0x149856950;   // -> the manager
constexpr uintptr_t kBucketsOffset = 0xA8;            // -> array of first nodes
constexpr uintptr_t kBucketCountOffset = 0xB0;        // u32
constexpr uintptr_t kNodeName = 0x00;                 // -> text
constexpr uintptr_t kNodeInstance = 0x08;
constexpr uintptr_t kNodeNext = 0x40;

char Lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

// True when the text at `address` is `name`, whatever its case.
bool IsName(uintptr_t address, const char* name) {
  char text[64] = {};
  const size_t length = std::strlen(name);
  if (length + 1 > sizeof(text) || !xhook::memory::ReadSafe(address, text, length + 1)) return false;
  for (size_t i = 0; i <= length; ++i) {
    if (Lower(text[i]) != Lower(name[i])) return false;
  }
  return true;
}

}  // namespace

uintptr_t Find(const char* name) {
  uintptr_t manager = 0;
  uintptr_t buckets = 0;
  uint32_t count = 0;
  if (!xhook::memory::ReadValue(kSettingsManager, &manager) || !manager ||
      !xhook::memory::ReadValue(manager + kBucketsOffset, &buckets) || !buckets ||
      !xhook::memory::ReadValue(manager + kBucketCountOffset, &count) || count == 0 || count > 65536) {
    return 0;
  }
  uintptr_t node = 0;
  if (!xhook::memory::ReadValue(buckets + 8ull * (SettingsNameHash(name) % count), &node)) return 0;
  for (int guard = 0; node && guard < 256; ++guard) {
    uintptr_t text = 0;
    if (!xhook::memory::ReadValue(node + kNodeName, &text)) return 0;
    if (text && IsName(text, name)) {
      uintptr_t instance = 0;
      return xhook::memory::ReadValue(node + kNodeInstance, &instance) ? instance : 0;
    }
    if (!xhook::memory::ReadValue(node + kNodeNext, &node)) return 0;
  }
  return 0;
}

}  // namespace bf6d::settings
