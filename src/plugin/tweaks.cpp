#include "plugin/tweaks.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <utility>

#include "plugin/log.h"
#include "plugin/settings.h"
#include "kinhook/core/memory.hpp"

namespace bf6d::tweaks {
namespace {

// The largest settings group in the dump ends below 0x900; anything far past that is not a
// field of the group.
constexpr uint32_t kLargestOffset = 0x1000;

struct Saved {
  Type type = Type::Float;
  uintptr_t address = 0;
  uint8_t bytes[4] = {};
};

std::mutex g_mutex;
bool g_supported = false;
std::map<std::pair<std::string, uint32_t>, Saved> g_saved;

size_t Size(Type type) { return type == Type::Bool || type == Type::U8 ? 1 : 4; }

double Decode(Type type, const uint8_t* bytes) {
  switch (type) {
    case Type::Bool:
      return bytes[0] ? 1.0 : 0.0;
    case Type::U8:
      return bytes[0];
    case Type::I32: {
      int32_t v = 0;
      std::memcpy(&v, bytes, 4);
      return v;
    }
    case Type::U32: {
      uint32_t v = 0;
      std::memcpy(&v, bytes, 4);
      return v;
    }
    case Type::Float: {
      float v = 0;
      std::memcpy(&v, bytes, 4);
      return v;
    }
  }
  return 0;
}

bool Encode(Type type, double value, uint8_t* bytes) {
  if (!std::isfinite(value)) return false;
  switch (type) {
    case Type::Bool:
      bytes[0] = value != 0 ? 1 : 0;
      return true;
    case Type::U8:
      if (value < 0 || value > 255) return false;
      bytes[0] = static_cast<uint8_t>(value);
      return true;
    case Type::I32: {
      if (value < -2147483648.0 || value > 2147483647.0) return false;
      const int32_t v = static_cast<int32_t>(value);
      std::memcpy(bytes, &v, 4);
      return true;
    }
    case Type::U32: {
      if (value < 0 || value > 4294967295.0) return false;
      const uint32_t v = static_cast<uint32_t>(value);
      std::memcpy(bytes, &v, 4);
      return true;
    }
    case Type::Float: {
      const float v = static_cast<float>(value);
      std::memcpy(bytes, &v, 4);
      return true;
    }
  }
  return false;
}

bool Address(const std::string& group, uint32_t offset, Type type, uintptr_t* out, std::string* error) {
  if (!g_supported) {
    *error = "settings are only reached in the supported build";
    return false;
  }
  if (offset + Size(type) > kLargestOffset) {
    *error = "that offset is past the end of any settings group";
    return false;
  }
  const uintptr_t instance = settings::Find(group.c_str());
  if (!instance) {
    *error = "no settings group named " + group;
    return false;
  }
  *out = instance + offset;
  return true;
}

}  // namespace

bool ParseType(const std::string& text, Type* out) {
  if (text == "bool") *out = Type::Bool;
  else if (text == "u8") *out = Type::U8;
  else if (text == "int" || text == "i32") *out = Type::I32;
  else if (text == "uint" || text == "u32") *out = Type::U32;
  else if (text == "float") *out = Type::Float;
  else return false;
  return true;
}

const char* TypeName(Type type) {
  switch (type) {
    case Type::Bool: return "bool";
    case Type::U8: return "u8";
    case Type::I32: return "int";
    case Type::U32: return "uint";
    case Type::Float: return "float";
  }
  return "?";
}

void Init(bool supported_build) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_supported = supported_build;
}

bool Get(const std::string& group, uint32_t offset, Type type, double* value, uintptr_t* address,
         std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!Address(group, offset, type, address, error)) return false;
  uint8_t bytes[4] = {};
  if (!kinhook::memory::ReadSafe(*address, bytes, Size(type))) {
    *error = "cannot read there";
    return false;
  }
  *value = Decode(type, bytes);
  return true;
}

bool Set(const std::string& group, uint32_t offset, Type type, double value, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  uintptr_t address = 0;
  if (!Address(group, offset, type, &address, error)) return false;
  uint8_t bytes[4] = {};
  if (!Encode(type, value, bytes)) {
    *error = "that value does not fit the type";
    return false;
  }
  const auto key = std::make_pair(group, offset);
  auto found = g_saved.find(key);
  if (found != g_saved.end() && (found->second.address != address || found->second.type != type)) {
    // Another level's instance, or the same place read as another type: start from what is there now.
    g_saved.erase(found);
    found = g_saved.end();
  }
  if (found == g_saved.end()) {
    Saved saved;
    saved.type = type;
    saved.address = address;
    if (!kinhook::memory::ReadSafe(address, saved.bytes, Size(type))) {
      *error = "cannot read there";
      return false;
    }
    g_saved.emplace(key, saved);
  }
  if (!kinhook::memory::WriteSafe(address, bytes, Size(type))) {
    *error = "cannot write there";
    return false;
  }
  log::Line("setting: %s +0x%X (%s) = %g", group.c_str(), offset, TypeName(type), value);
  return true;
}

bool Restore(const std::string& group, uint32_t offset, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  const auto found = g_saved.find(std::make_pair(group, offset));
  if (found == g_saved.end()) {
    *error = "the plugin has not changed that field";
    return false;
  }
  const Saved saved = found->second;
  g_saved.erase(found);
  const uintptr_t instance = g_supported ? settings::Find(group.c_str()) : 0;
  if (instance && instance + offset == saved.address) {
    kinhook::memory::WriteSafe(saved.address, saved.bytes, Size(saved.type));
  }
  return true;
}

size_t RestoreAll() {
  std::lock_guard<std::mutex> lock(g_mutex);
  size_t count = 0;
  for (const auto& [key, saved] : g_saved) {
    const uintptr_t instance = g_supported ? settings::Find(key.first.c_str()) : 0;
    if (instance && instance + key.second == saved.address) {
      kinhook::memory::WriteSafe(saved.address, saved.bytes, Size(saved.type));
      ++count;
    }
  }
  g_saved.clear();
  if (count) log::Line("setting: %zu fields put back as the game had them", count);
  return count;
}

std::vector<Entry> List() {
  std::lock_guard<std::mutex> lock(g_mutex);
  std::vector<Entry> list;
  for (const auto& [key, saved] : g_saved) {
    Entry entry;
    entry.group = key.first;
    entry.offset = key.second;
    entry.type = saved.type;
    entry.original = Decode(saved.type, saved.bytes);
    uint8_t now[4] = {};
    entry.now = kinhook::memory::ReadSafe(saved.address, now, Size(saved.type))
                    ? Decode(saved.type, now)
                    : std::numeric_limits<double>::quiet_NaN();
    list.push_back(entry);
  }
  return list;
}

}  // namespace bf6d::tweaks
