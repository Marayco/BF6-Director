#include "core/weapon_names.h"

#include <algorithm>
#include <cctype>

namespace bf6d {
namespace {

std::string Lower(const std::string& text) {
  std::string out = text;
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::vector<std::string> Split(const std::string& text, const char* at) {
  std::vector<std::string> parts;
  std::string part;
  for (char c : text) {
    if (std::string(at).find(c) != std::string::npos) {
      if (!part.empty()) parts.push_back(part);
      part.clear();
    } else {
      part.push_back(c);
    }
  }
  if (!part.empty()) parts.push_back(part);
  return parts;
}

bool EndsWith(const std::string& text, const std::string& tail) {
  return text.size() >= tail.size() && text.compare(text.size() - tail.size(), tail.size(), tail) == 0;
}

bool GroupOfFolder(const std::string& folder, WeaponGroup* out) {
  static const struct {
    const char* folder;
    WeaponGroup group;
  } kFolders[] = {
      {"assaultrifle", WeaponGroup::AssaultRifles}, {"carbine", WeaponGroup::Carbines}, {"smg", WeaponGroup::Smgs},
      {"mg", WeaponGroup::MachineGuns},             {"dmr", WeaponGroup::Marksman},     {"boltaction", WeaponGroup::Snipers},
      {"shotgun", WeaponGroup::Shotguns},           {"secondary", WeaponGroup::Pistols}, {"melee", WeaponGroup::Melee},
  };
  const std::string lower = Lower(folder);
  for (const auto& one : kFolders) {
    if (lower == one.folder) {
      *out = one.group;
      return true;
    }
  }
  return false;
}

}  // namespace

const char* WeaponGroupTitle(WeaponGroup group) {
  switch (group) {
    case WeaponGroup::AssaultRifles: return "Assault rifles";
    case WeaponGroup::Carbines: return "Carbines";
    case WeaponGroup::Smgs: return "Submachine guns";
    case WeaponGroup::MachineGuns: return "Machine guns";
    case WeaponGroup::Marksman: return "Marksman rifles";
    case WeaponGroup::Snipers: return "Sniper rifles";
    case WeaponGroup::Shotguns: return "Shotguns";
    case WeaponGroup::Pistols: return "Pistols";
    case WeaponGroup::Melee: return "Melee";
    case WeaponGroup::Other: return "Other";
  }
  return "Other";
}

const char* WeaponGroupTab(WeaponGroup group) {
  switch (group) {
    case WeaponGroup::AssaultRifles: return "Rifles";
    case WeaponGroup::Carbines: return "Carbines";
    case WeaponGroup::Smgs: return "SMGs";
    case WeaponGroup::MachineGuns: return "MGs";
    case WeaponGroup::Marksman: return "DMRs";
    case WeaponGroup::Snipers: return "Snipers";
    case WeaponGroup::Shotguns: return "Shotguns";
    case WeaponGroup::Pistols: return "Pistols";
    case WeaponGroup::Melee: return "Melee";
    case WeaponGroup::Other: return "Other";
  }
  return "Other";
}

bool ParseWeapon(const std::string& path, WeaponName* out) {
  const std::vector<std::string> parts = Split(path, "/");
  size_t weapons = parts.size();
  for (size_t i = 0; i < parts.size(); ++i) {
    if (Lower(parts[i]) == "weapons") {
      weapons = i;
      break;
    }
  }
  // "Weapons/<kind>/<model>/<record>"
  if (weapons + 3 >= parts.size()) return false;
  WeaponName name;
  if (!GroupOfFolder(parts[weapons + 1], &name.group)) return false;
  std::string record = parts.back();
  for (const char* tail : {"_Ability_SP", "_Ability"}) {
    if (EndsWith(record, tail)) {
      record.resize(record.size() - std::string(tail).size());
      break;
    }
  }
  const std::string melee = "Ability_Melee_";
  if (record.compare(0, melee.size(), melee) == 0) record.erase(0, melee.size());
  if (record.empty()) return false;
  // "HK433_UBL_M320HE": what is fitted under the barrel follows the weapon; "MP7A2_Suppressor": another build.
  const std::string underbarrel = "_UBL_";
  const size_t fitted = record.find(underbarrel);
  if (fitted != std::string::npos && fitted > 0) {
    name.title = record.substr(0, fitted);
    name.variant = record.substr(fitted + underbarrel.size());
  } else if (const size_t build = record.find('_'); build != std::string::npos && build > 0 && name.group != WeaponGroup::Melee) {
    name.title = record.substr(0, build);
    name.variant = record.substr(build + 1);
  } else {
    name.title = record;
  }
  std::replace(name.variant.begin(), name.variant.end(), '_', ' ');
  *out = name;
  return true;
}

std::string WeaponLabel(const std::string& path) {
  WeaponName name;
  if (!ParseWeapon(path, &name)) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
  }
  return name.variant.empty() ? name.title : name.title + " + " + name.variant;
}

bool SameWeapon(const std::string& a, const std::string& b) { return Lower(a) == Lower(b); }

std::vector<std::string> WeaponsOf(const std::vector<std::string>& paths, WeaponGroup group, bool variants) {
  struct Row {
    std::string title;
    std::string variant;
    std::string path;
  };
  std::vector<Row> rows;
  for (const std::string& path : paths) {
    WeaponName name;
    if (!ParseWeapon(path, &name) || name.group != group) continue;
    if (!variants && !name.variant.empty()) continue;
    const bool listed = std::any_of(rows.begin(), rows.end(), [&](const Row& row) { return SameWeapon(row.path, path); });
    if (!listed) rows.push_back({Lower(name.title), Lower(name.variant), path});
  }
  std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
    if (a.title != b.title) return a.title < b.title;
    return a.variant < b.variant;   // the plain one (no variant) first
  });
  std::vector<std::string> out;
  for (const Row& row : rows) out.push_back(row.path);
  return out;
}

int FindWeapon(const std::vector<std::string>& paths, const std::string& words) {
  if (words.empty()) return -1;
  for (size_t i = 0; i < paths.size(); ++i) {
    WeaponName name;
    if (SameWeapon(paths[i], words) && ParseWeapon(paths[i], &name)) return static_cast<int>(i);
  }
  const std::vector<std::string> wanted = Split(Lower(words), " :");
  if (wanted.empty()) return -1;
  int best = -1;
  int best_rank = 0;
  size_t best_length = 0;
  for (size_t i = 0; i < paths.size(); ++i) {
    WeaponName name;
    if (!ParseWeapon(paths[i], &name)) continue;
    const std::string label = Lower(name.title + " " + name.variant);
    bool all = true;
    for (const std::string& word : wanted) all = all && label.find(word) != std::string::npos;
    if (!all) continue;
    // Its title said exactly counts most, then the plain weapon, then the shortest label.
    int rank = 0;
    if (Lower(name.title) == wanted.front()) rank += 2;
    if (name.variant.empty()) rank += 1;
    if (best < 0 || rank > best_rank || (rank == best_rank && label.size() < best_length)) {
      best = static_cast<int>(i);
      best_rank = rank;
      best_length = label.size();
    }
  }
  return best;
}

bool StepNow(WeaponWant* want, const std::string& wish, bool settled, double now) {
  if (!SameWeapon(want->wish, wish)) {
    want->wish = wish;
    want->tries = 0;
    want->asked_at = -1;
  }
  if (wish.empty()) return false;
  if (settled) {
    want->tries = 0;
    want->asked_at = -1;
    return false;
  }
  if (want->tries >= kWeaponTries) return false;
  if (want->asked_at >= 0 && now - want->asked_at < kWeaponRetrySeconds) return false;
  ++want->tries;
  want->asked_at = now;
  return true;
}

bool GiveNow(WeaponWant* want, const std::string& wish, const std::string& held, double now) {
  return StepNow(want, wish, SameWeapon(wish, held), now);
}

bool IsWeaponChoice(const std::string& choice) {
  WeaponName name;
  return choice.empty() || choice == kUnarmed || ParseWeapon(choice, &name);
}

std::string WeaponChoiceLabel(const std::string& choice) {
  if (choice.empty()) return "Kit's own";
  if (choice == kUnarmed) return "Unarmed";
  return WeaponLabel(choice);
}

WeaponSlot SlotOfWeapon(const std::string& path) {
  WeaponName name;
  if (!ParseWeapon(path, &name)) return WeaponSlot::Primary;
  if (name.group == WeaponGroup::Pistols) return WeaponSlot::Secondary;
  if (name.group == WeaponGroup::Melee) return WeaponSlot::Melee;
  return WeaponSlot::Primary;
}

namespace {

bool Carries(const std::vector<std::string>& carried, const std::string& path) {
  return std::any_of(carried.begin(), carried.end(), [&](const std::string& one) { return SameWeapon(one, path); });
}

}  // namespace

WeaponStep NextWeaponStep(const std::string& wish, const std::vector<std::string>& carried) {
  WeaponStep step;
  if (wish.empty()) return step;
  if (wish == kUnarmed) {
    if (!carried.empty()) {
      step.what = WeaponStep::What::Take;
      step.path = carried.front();
    }
    return step;
  }
  if (!Carries(carried, wish)) {
    step.what = WeaponStep::What::Give;
    step.path = wish;
    return step;
  }
  const WeaponSlot slot = SlotOfWeapon(wish);
  for (const std::string& one : carried) {
    if (static_cast<int>(SlotOfWeapon(one)) < static_cast<int>(slot)) {
      step.what = WeaponStep::What::Take;
      step.path = one;
      return step;
    }
  }
  return step;
}

WeaponStep NextKitStep(const std::vector<std::string>& own, const std::vector<std::string>& carried) {
  WeaponStep step;
  for (const std::string& one : own) {
    if (!Carries(carried, one)) {
      step.what = WeaponStep::What::Give;
      step.path = one;
      return step;
    }
  }
  for (const std::string& one : carried) {
    if (!Carries(own, one)) {
      step.what = WeaponStep::What::Take;
      step.path = one;
      return step;
    }
  }
  return step;
}
std::vector<uint64_t> ChangedAndUnwished(const std::vector<uint64_t>& changed, const std::vector<uint64_t>& wished) {
  std::vector<uint64_t> out;
  for (uint64_t one : changed) {
    if (one != 0 && std::find(wished.begin(), wished.end(), one) == wished.end()) out.push_back(one);
  }
  return out;
}

}  // namespace bf6d
