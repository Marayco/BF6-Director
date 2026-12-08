#pragma once

// How the camera comes to a key of its path and leaves it again. An ease changes when the camera is
// where, never the line it flies through space; only Linear and Hold change the line itself.

#include <cstdint>
#include <string_view>

namespace bf6d {

enum class KeyEase : uint8_t {
  Smooth,    // through the key at speed: the path as it is without any easing
  Ease,      // to rest on the key, and off again from rest
  EaseIn,    // to rest on the key, off at speed
  EaseOut,   // onto the key at speed, off from rest
  Linear,    // straight to the key and straight on from it, at a steady speed
  Hold,      // to rest on the key, where the view stays until the next key: then a cut to it
};

constexpr int kKeyEaseCount = 6;

// The name a film file knows an ease by: "smooth", "ease", "ease-in", "ease-out", "linear", "hold".
const char* KeyEaseName(KeyEase ease);
// The ease of that name. False, and `*ease` left as it was, for a name that is none.
bool KeyEaseFromName(std::string_view name, KeyEase* ease);

}  // namespace bf6d
