#pragma once

// Any field of the game's settings groups, read and written by group name and offset, for
// finding out live what a setting does (`setting` commands). The game's own value is kept at
// the first write and put back on request and when the plugin unloads. Offsets are into the
// group's instance in the supported build (build/live/settings-level-full.txt); a write is
// refused beyond the end of what the group can hold.

#include <cstdint>
#include <string>
#include <vector>

namespace bf6d::tweaks {

enum class Type { Bool, U8, I32, U32, Float };

bool ParseType(const std::string& text, Type* out);
const char* TypeName(Type type);

struct Entry {
  std::string group;
  uint32_t offset = 0;
  Type type = Type::Float;
  double original = 0;   // the game's own value, as read before the first write
  double now = 0;        // as read now (NaN when it cannot be read)
};

void Init(bool supported_build);
bool Get(const std::string& group, uint32_t offset, Type type, double* value, uintptr_t* address,
         std::string* error);
bool Set(const std::string& group, uint32_t offset, Type type, double value, std::string* error);
// Puts one field back as the game had it.
bool Restore(const std::string& group, uint32_t offset, std::string* error);
// Puts every field back; returns how many.
size_t RestoreAll();
std::vector<Entry> List();

}  // namespace bf6d::tweaks
