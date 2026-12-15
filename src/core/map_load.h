#pragma once

// Another of the campaign's maps, loaded by the game's own "start mission N". Proven live
// 2026-12-14: with the save game manager's mission index written (u32 at [0x149852BC8]+0xE0) the
// game's own function 0x141299D90, run on the server's update (slot 20 of the BFServer at
// [[0x149875B30]+0xC8]), unloads the level and loads that mission in about 18 s. Nothing of the
// director that holds a piece of the level may be in the game meanwhile, so the tool does it with a
// bare copy of the plugin (`bf6d map`).
//
// This file holds what can be checked without the game: which missions there are, and when a load
// that is being watched is over.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bf6d {

struct Mission {
  int index;          // the game's own number (SinglePlayerLevels.Levels)
  const char* key;    // small letters, as the level's folder says it without DSUB_SP_
  const char* title;  // for a person
};

// The nine missions of build 1.0.387.51411, in the game's order.
const std::vector<Mission>& Missions();

// The mission a word names: its number, its name, or the start of a name that only one mission has
// (letters only count: "Tank Assault", "tank-assault" and "tankassault" are one). False, and `index`
// untouched, for anything else: the game reads past its table for a number it does not have.
bool MissionOf(const std::string& word, int* index);

// The mission a level's path names by its last part ("Game/GlacierSP/Levels/DSUB_SP_TankAssault/
// DSUB_SP_TankAssault", as the game's sub-level manager holds its current mission): -1 for none or
// for anything that is not one of the nine.
int MissionOfLevelPath(std::string_view path);

// What a map's files carry in their names so that each map has its own film ("-tankassault"). Empty
// for the Prologue, whose files keep the names they always had, and for a map that could not be told.
std::string MapFileSuffix(int mission);

// One reading of the game while a load runs.
struct LoadSample {
  double seconds;     // since the load was asked for
  uint64_t level;     // [server+0x80]: the level the server runs, 0 while there is none
  uint32_t loading;   // [0x149FC8058]: levels being loaded now, 0 in play
  uint32_t mission;   // [manager+0xE0]
};

enum class LoadPhase { Asked, Loading, Settling, Done, Failed };

// Says where a load stands from readings of it. The level must be seen to go (an address that is the
// same afterwards says nothing: the new level had the old one's twice) and then to be back with
// nothing loading and the mission asked for, for kSettle seconds without a break.
class LoadWatch {
 public:
  static constexpr double kTaken = 10.0;    // s in which the game must have let go of the level
  static constexpr double kSettle = 3.0;    // s the level must have stayed (15.5 back, 18.2 in play)
  static constexpr double kLongest = 180.0;

  explicit LoadWatch(int mission) : mission_(static_cast<uint32_t>(mission)) {}

  LoadPhase Feed(const LoadSample& sample);
  // A reading that could not be made: time goes by, nothing else is learned.
  LoadPhase Missed(double seconds);
  LoadPhase phase() const { return phase_; }
  const std::string& why() const { return why_; }

 private:
  LoadPhase Late(double seconds);

  uint32_t mission_;
  LoadPhase phase_ = LoadPhase::Asked;
  double back_since_ = 0;
  std::string why_;
};

// The little-endian word of `bytes` (4 or 8) bytes in the "hex" of a reply to the plugin's `r`.
// False, and `value` untouched, when the reply is not ok or holds fewer bytes.
bool WordOfReply(const std::string& reply, int bytes, uint64_t* value);

}  // namespace bf6d
