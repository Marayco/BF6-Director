#include "plugin/weapon_commands.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "core/protocol.h"
#include "core/weapon_names.h"
#include "plugin/weapons.h"
#include "plugin/world_time.h"

namespace bf6d::weapon_commands {
namespace {

using protocol::Reply;
using Tokens = std::vector<std::string>;

const char* kUsage = "usage: weapon list [all] [words] | weapon state | weapon of <soldier> | "
                     "weapon give <soldier> <words> | weapon take <soldier> <words> | weapon pass <seconds>";

std::string Hex(uint64_t value) {
  char text[24];
  std::snprintf(text, sizeof(text), "0x%llX", static_cast<unsigned long long>(value));
  return text;
}

std::string Words(const Tokens& t, size_t from) {
  std::string words;
  for (size_t i = from; i < t.size(); ++i) {
    if (!words.empty()) words.push_back(' ');
    words += t[i];
  }
  return words;
}

std::string LoadedReply(const weapons::Loaded& one) {
  WeaponName name;
  ParseWeapon(one.path, &name);
  return Reply()
      .Str("label", WeaponLabel(one.path))
      .Str("group", WeaponGroupTitle(name.group))
      .Str("category", one.category)
      .Str("id", Hex(one.id))
      .Str("path", one.path)
      .Done();
}

std::string List(const Tokens& t) {
  size_t from = 2;
  bool all = false;
  if (t.size() > from && t[from] == "all") {
    all = true;
    ++from;
  }
  const std::string words = Words(t, from);
  std::string error;
  const std::vector<weapons::Loaded> loaded = weapons::List(&error);
  if (loaded.empty() && !error.empty()) return protocol::Error(error);
  std::string list = "[";
  size_t shown = 0;
  for (const weapons::Loaded& one : loaded) {
    WeaponName name;
    if (!ParseWeapon(one.path, &name)) continue;
    if (!all && !name.variant.empty()) continue;
    if (!words.empty() && FindWeapon({one.path}, words) < 0) continue;
    if (list.size() > 1) list.push_back(',');
    list += LoadedReply(one);
    ++shown;
  }
  list.push_back(']');
  return Reply().Bool("ok", true).U64("loaded", loaded.size()).U64("shown", shown).Raw("weapons", list).Done();
}

std::string State() {
  const weapons::State s = weapons::Get();
  return Reply()
      .Bool("ok", true)
      .Bool("supported", s.supported)
      .U64("loaded", s.loaded)
      .U64("wishes", s.wishes)
      .U64("given", s.given)
      .U64("taken", s.taken)
      .U64("failed", s.failed)
      .Str("note", s.note)
      .Done();
}

bool Soldier(const std::string& text, uintptr_t* out) {
  uint64_t value = 0;
  if (!protocol::ParseU64(text, &value) || value < 0x10000) return false;
  *out = static_cast<uintptr_t>(value);
  return true;
}

std::string Of(uintptr_t soldier) {
  std::string error;
  const std::vector<weapons::Held> held = weapons::Of(soldier, &error);
  if (held.empty() && !error.empty()) return protocol::Error(error);
  std::string list = "[";
  for (const weapons::Held& one : held) {
    if (list.size() > 1) list.push_back(',');
    list += Reply()
                .U64("index", static_cast<uint64_t>(one.index))
                .Bool("weapon", one.weapon)
                .Str("label", WeaponLabel(one.path))
                .Str("category", one.category)
                .Str("id", Hex(one.id))
                .Str("ability", Hex(one.ability))
                .Str("path", one.path)
                .Done();
  }
  list.push_back(']');
  return Reply().Bool("ok", true).Str("first", weapons::FirstOf(soldier)).Raw("carries", list).Done();
}

// The weapon `words` name among those the game has loaded; empty with `error`.
std::string PathOf(const std::string& words, std::string* error) {
  const std::vector<weapons::Loaded> loaded = weapons::List(error);
  std::vector<std::string> paths;
  for (const weapons::Loaded& one : loaded) paths.push_back(one.path);
  const int found = FindWeapon(paths, words);
  if (found < 0) {
    if (error->empty()) *error = "no weapon the game has loaded is named so (weapon list)";
    return {};
  }
  return paths[static_cast<size_t>(found)];
}

}  // namespace

std::string Weapon(const Tokens& t) {
  if (t.size() < 2) return protocol::Error(kUsage);
  const std::string& verb = t[1];
  if (verb == "list") return List(t);
  if (verb == "state" && t.size() == 2) return State();
  // A still world lets that much of its own time go by: a weapon handed over shows only then.
  if (verb == "pass" && t.size() == 3) {
    char* end = nullptr;
    const double seconds = std::strtod(t[2].c_str(), &end);
    if (end == t[2].c_str() || *end != 0 || !(seconds > 0) || seconds > 5) return protocol::Error(kUsage);
    return Reply().Bool("ok", true).Bool("passed", world_time::Pass(static_cast<float>(seconds), 0.5f)).Done();
  }
  uintptr_t soldier = 0;
  if (t.size() < 3 || !Soldier(t[2], &soldier)) return protocol::Error(kUsage);
  if (verb == "of" && t.size() == 3) return Of(soldier);
  if ((verb == "give" || verb == "take") && t.size() >= 4) {
    std::string error;
    const std::string path = PathOf(Words(t, 3), &error);
    if (path.empty()) return protocol::Error(error);
    const std::string before = weapons::HeldLike(soldier, path);
    const bool done = verb == "give" ? weapons::Give(soldier, path, &error) : weapons::Take(soldier, path, &error);
    if (!done) return protocol::Error(error);
    weapons::Show();   // in a world that stands he would go on holding what he held
    return Reply()
        .Bool("ok", true)
        .Str("weapon", WeaponLabel(path))
        .Str("path", path)
        .Str("had", before)
        .Str("has", weapons::HeldLike(soldier, path))
        .Done();
  }
  return protocol::Error(kUsage);
}

}  // namespace bf6d::weapon_commands