#include "core/key_ease.h"

namespace bf6d {
namespace {

constexpr const char* kNames[kKeyEaseCount] = {"smooth", "ease", "ease-in", "ease-out", "linear", "hold"};

}  // namespace

const char* KeyEaseName(KeyEase ease) {
  const int index = static_cast<int>(ease);
  return index >= 0 && index < kKeyEaseCount ? kNames[index] : kNames[0];
}

bool KeyEaseFromName(std::string_view name, KeyEase* ease) {
  for (int i = 0; i < kKeyEaseCount; ++i) {
    if (name != kNames[i]) continue;
    *ease = static_cast<KeyEase>(i);
    return true;
  }
  return false;
}

}  // namespace bf6d
