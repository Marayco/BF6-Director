#include "core/map_load.h"

#include <cctype>

namespace bf6d {

const std::vector<Mission>& Missions() {
  // SinglePlayerLevels.Levels, read live 2026-12-14: Game/GlacierSP/Levels/DSUB_SP_<name>.
  static const std::vector<Mission> missions = {
      {0, "prologue", "Prologue"},
      {1, "infiltration", "Infiltration"},
      {2, "invasion", "Invasion"},
      {3, "nightraid", "Night Raid"},
      {4, "brooklynattack", "Brooklyn Attack"},
      {5, "brooklynprotect", "Brooklyn Protect"},
      {6, "tankassault", "Tank Assault"},
      {7, "drone", "Drone"},
      {8, "assault", "Assault"},
  };
  return missions;
}

bool MissionOf(const std::string& word, int* index) {
  if (word.empty()) return false;
  bool digits = true;
  for (const char c : word) digits = digits && c >= '0' && c <= '9';
  if (digits) {
    if (word.size() > 1) return false;
    const int n = word[0] - '0';
    if (n >= static_cast<int>(Missions().size())) return false;
    *index = n;
    return true;
  }
  std::string letters;
  for (const char c : word) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (std::isalpha(u)) {
      letters.push_back(static_cast<char>(std::tolower(u)));
    } else if (c != ' ' && c != '-' && c != '_') {
      return false;
    }
  }
  if (letters.empty()) return false;
  int found = -1;
  for (const Mission& m : Missions()) {
    const std::string key = m.key;
    if (key == letters) {
      *index = m.index;
      return true;
    }
    if (key.compare(0, letters.size(), letters) == 0) {
      if (found >= 0) found = -2;
      if (found == -1) found = m.index;
    }
  }
  if (found < 0) return false;
  *index = found;
  return true;
}

int MissionOfLevelPath(std::string_view path) {
  const size_t slash = path.find_last_of('/');
  std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
  for (const std::string_view prefix : {std::string_view("DSUB_"), std::string_view("SP_")}) {
    if (name.substr(0, prefix.size()) == prefix) name.remove_prefix(prefix.size());
  }
  if (name.empty()) return -1;
  std::string key;
  for (const char c : name) key.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  for (const Mission& m : Missions()) {
    if (key == m.key) return m.index;
  }
  return -1;
}

std::string MapFileSuffix(int mission) {
  if (mission <= 0 || mission >= static_cast<int>(Missions().size())) return std::string();
  return std::string("-") + Missions()[static_cast<size_t>(mission)].key;
}

LoadPhase LoadWatch::Late(double seconds) {
  if (phase_ == LoadPhase::Asked && seconds > kTaken) {
    phase_ = LoadPhase::Failed;
    why_ = "the game did not take the request: the level was still up after 10 s";
  } else if ((phase_ == LoadPhase::Loading || phase_ == LoadPhase::Settling) && seconds > kLongest) {
    phase_ = LoadPhase::Failed;
    why_ = "the map did not come up in 180 s";
  }
  return phase_;
}

LoadPhase LoadWatch::Missed(double seconds) {
  if (phase_ == LoadPhase::Done || phase_ == LoadPhase::Failed) return phase_;
  return Late(seconds);
}

LoadPhase LoadWatch::Feed(const LoadSample& s) {
  if (phase_ == LoadPhase::Done || phase_ == LoadPhase::Failed) return phase_;
  const bool gone = s.level == 0 || s.loading != 0;
  const bool back = s.level != 0 && s.loading == 0 && s.mission == mission_;
  switch (phase_) {
    case LoadPhase::Asked:
      if (gone) phase_ = LoadPhase::Loading;
      break;
    case LoadPhase::Loading:
      if (back) {
        phase_ = LoadPhase::Settling;
        back_since_ = s.seconds;
      }
      break;
    case LoadPhase::Settling:
      if (!back) {
        phase_ = LoadPhase::Loading;
      } else if (s.seconds - back_since_ >= kSettle) {
        phase_ = LoadPhase::Done;
        return phase_;
      }
      break;
    default:
      break;
  }
  return Late(s.seconds);
}

bool WordOfReply(const std::string& reply, int bytes, uint64_t* value) {
  if (bytes != 4 && bytes != 8) return false;
  if (reply.rfind("{\"ok\":true", 0) != 0) return false;
  const std::string key = "\"hex\":\"";
  const size_t at = reply.find(key);
  if (at == std::string::npos) return false;
  const size_t start = at + key.size();
  const size_t end = reply.find('"', start);
  if (end == std::string::npos || end - start < static_cast<size_t>(bytes) * 2) return false;
  uint64_t out = 0;
  for (int i = 0; i < bytes; ++i) {
    uint64_t byte = 0;
    for (int n = 0; n < 2; ++n) {
      const char c = reply[start + static_cast<size_t>(i) * 2 + n];
      int digit = 0;
      if (c >= '0' && c <= '9') digit = c - '0';
      else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
      else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
      else return false;
      byte = byte * 16 + static_cast<uint64_t>(digit);
    }
    out |= byte << (8 * i);
  }
  *value = out;
  return true;
}

}  // namespace bf6d
