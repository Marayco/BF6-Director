#include "core/map_load.h"

#include "check.h"

using namespace bf6d;

namespace {

void TheCampaignHasNineMissions() {
  CHECK(Missions().size() == 9);
  CHECK(std::string(Missions()[0].title) == "Prologue");
  CHECK(std::string(Missions()[6].title) == "Tank Assault");
  for (size_t i = 0; i < Missions().size(); ++i) CHECK(Missions()[i].index == static_cast<int>(i));
}

void AMissionIsNamedByItsNumberOrItsName() {
  int index = -1;
  CHECK(MissionOf("6", &index) && index == 6);
  CHECK(MissionOf("0", &index) && index == 0);
  CHECK(MissionOf("tankassault", &index) && index == 6);
  CHECK(MissionOf("Tank Assault", &index) && index == 6);
  CHECK(MissionOf("tank-assault", &index) && index == 6);
  CHECK(MissionOf("PROLOGUE", &index) && index == 0);
  CHECK(MissionOf("brooklyn_protect", &index) && index == 5);
  // The start of a name will do when only one mission starts so.
  CHECK(MissionOf("night", &index) && index == 3);
  CHECK(MissionOf("tank", &index) && index == 6);
}

void WhatNamesNoMissionIsRefused() {
  int index = 77;
  CHECK(!MissionOf("", &index));
  CHECK(!MissionOf("9", &index));       // past the table: the game would read beyond its nine
  CHECK(!MissionOf("-1", &index));
  CHECK(!MissionOf("255", &index));     // what the game holds with no mission
  CHECK(!MissionOf("6x", &index));
  CHECK(!MissionOf("moon", &index));
  CHECK(!MissionOf("brooklyn", &index));  // two missions start so
  CHECK(!MissionOf("in", &index));        // Infiltration and Invasion
  CHECK(index == 77);
}

// The order measured live 2026-12-14: the level goes within a second, the loading count rises, the
// level is back after about 15 s and the game is in play about 3 s later.
LoadSample At(double seconds, uint64_t level, uint32_t loading, uint32_t mission) {
  return {seconds, level, loading, mission};
}

void ALoadIsDoneWhenTheLevelIsBackAndHasStayed() {
  LoadWatch watch(6);
  CHECK(watch.Feed(At(0.0, 0xC56769B40, 0, 6)) == LoadPhase::Asked);
  CHECK(watch.Feed(At(0.9, 0, 0, 6)) == LoadPhase::Loading);
  CHECK(watch.Feed(At(3.8, 0, 1, 6)) == LoadPhase::Loading);
  CHECK(watch.Feed(At(15.5, 0xC56769B40, 1, 6)) == LoadPhase::Loading);   // back, still counted as loading
  CHECK(watch.Feed(At(15.9, 0xC56769B40, 0, 6)) == LoadPhase::Settling);
  CHECK(watch.Feed(At(17.0, 0xC56769B40, 0, 6)) == LoadPhase::Settling);
  CHECK(watch.Feed(At(19.0, 0xC56769B40, 0, 6)) == LoadPhase::Done);
  CHECK(watch.Feed(At(30.0, 0, 0, 6)) == LoadPhase::Done);                // done stays done
}

void TheSameAddressForTheNewLevelIsNoObstacle() {
  // The new level's object had the old one's address twice: only its absence in between counts.
  LoadWatch watch(0);
  watch.Feed(At(0.0, 0x1000, 0, 0));
  CHECK(watch.Feed(At(1.0, 0, 1, 0)) == LoadPhase::Loading);
  CHECK(watch.Feed(At(16.0, 0x1000, 0, 0)) == LoadPhase::Settling);
}

void ALevelThatGoesAgainIsNotSettled() {
  LoadWatch watch(6);
  watch.Feed(At(0.0, 0x1000, 0, 6));
  watch.Feed(At(1.0, 0, 1, 6));
  CHECK(watch.Feed(At(15.0, 0x2000, 0, 6)) == LoadPhase::Settling);
  CHECK(watch.Feed(At(16.0, 0, 1, 6)) == LoadPhase::Loading);
  CHECK(watch.Feed(At(30.0, 0x2000, 0, 6)) == LoadPhase::Settling);
  CHECK(watch.Feed(At(32.0, 0x2000, 0, 6)) == LoadPhase::Settling);       // 3 s count from the second return
  CHECK(watch.Feed(At(33.1, 0x2000, 0, 6)) == LoadPhase::Done);
}

void ARequestTheGameNeverTookFails() {
  LoadWatch watch(6);
  CHECK(watch.Feed(At(0.0, 0x1000, 0, 6)) == LoadPhase::Asked);
  CHECK(watch.Feed(At(9.0, 0x1000, 0, 6)) == LoadPhase::Asked);
  CHECK(watch.Feed(At(10.5, 0x1000, 0, 6)) == LoadPhase::Failed);
  CHECK(watch.why().find("did not take") != std::string::npos);
  CHECK(watch.Feed(At(11.0, 0, 1, 6)) == LoadPhase::Failed);              // failed stays failed
}

void ALoadThatNeverEndsFails() {
  LoadWatch watch(6);
  watch.Feed(At(0.0, 0x1000, 0, 6));
  watch.Feed(At(1.0, 0, 1, 6));
  CHECK(watch.Feed(At(179.0, 0, 1, 6)) == LoadPhase::Loading);
  CHECK(watch.Feed(At(181.0, 0, 1, 6)) == LoadPhase::Failed);
  CHECK(watch.why().find("did not come up") != std::string::npos);
}

void AnotherMissionThanTheOneAskedIsNotDone() {
  LoadWatch watch(6);
  watch.Feed(At(0.0, 0x1000, 0, 6));
  watch.Feed(At(1.0, 0, 1, 6));
  // The level is back, but the game holds no mission (the empty root level reads 0xFFFFFFFF).
  CHECK(watch.Feed(At(16.0, 0x2000, 0, 0xFFFFFFFF)) == LoadPhase::Loading);
  CHECK(watch.Feed(At(40.0, 0x2000, 0, 0xFFFFFFFF)) == LoadPhase::Loading);
}

void AReadThatFailedChangesNothing() {
  LoadWatch watch(6);
  watch.Feed(At(0.0, 0x1000, 0, 6));
  watch.Feed(At(1.0, 0, 1, 6));
  watch.Feed(At(15.0, 0x2000, 0, 6));
  CHECK(watch.Missed(16.0) == LoadPhase::Settling);
  CHECK(watch.Feed(At(18.5, 0x2000, 0, 6)) == LoadPhase::Done);
}

void TheRootsAreReadFromTheRepliesHex() {
  uint64_t value = 0;
  CHECK(WordOfReply("{\"ok\":true,\"addr\":\"0x149875B30\",\"hex\":\"402fe71200000000\"}", 8, &value) && value == 0x12E72F40);
  CHECK(WordOfReply("{\"ok\":true,\"addr\":\"0x36B03380\",\"hex\":\"06000000\"}", 4, &value) && value == 6);
  CHECK(WordOfReply("{\"ok\":true,\"addr\":\"0x1\",\"hex\":\"ffffffff\"}", 4, &value) && value == 0xFFFFFFFF);
  value = 5;
  CHECK(!WordOfReply("{\"ok\":false,\"error\":\"unreadable\"}", 8, &value));
  CHECK(!WordOfReply("{\"ok\":true,\"addr\":\"0x1\",\"hex\":\"0600\"}", 4, &value));       // too short
  CHECK(!WordOfReply("{\"ok\":true,\"addr\":\"0x1\",\"hex\":\"0600zz00\"}", 4, &value));
  CHECK(!WordOfReply("{\"ok\":true,\"addr\":\"0x1\",\"hex\":\"06000000\"}", 3, &value));   // 4 or 8 only
  CHECK(value == 5);
}

void TheMissionIsReadOffTheLevelsPath() {
  // As the game's sub-level manager names its current mission (read live 2026-12-14).
  CHECK(MissionOfLevelPath("Game/GlacierSP/Levels/DSUB_SP_TankAssault/DSUB_SP_TankAssault") == 6);
  CHECK(MissionOfLevelPath("Game/GlacierSP/Levels/DSUB_SP_Prologue/DSUB_SP_Prologue") == 0);
  CHECK(MissionOfLevelPath("Game/GlacierSP/Levels/SP_Invasion/DSUB_SP_Invasion") == 2);
  CHECK(MissionOfLevelPath("Game/GlacierSP/Levels/DSUB_SP_Assault/DSUB_SP_Assault") == 8);
  CHECK(MissionOfLevelPath("DSUB_SP_Drone") == 7);
  // No mission (the campaign's root level alone), or anything that is not one: none, never a guess.
  CHECK(MissionOfLevelPath("") == -1);
  CHECK(MissionOfLevelPath("Game/GlacierSP/Levels/GLA_SP_Campaign/Main") == -1);
  CHECK(MissionOfLevelPath("Game/GlacierSP/Levels/DSUB_SP_Tank/DSUB_SP_Tank") == -1);   // a name in full only
  CHECK(MissionOfLevelPath("Game/GlacierSP/Levels/DSUB_SP_TankAssault/") == -1);
}

void EachMapsFilesHaveTheirOwnNames() {
  // The Prologue's keep the names they always had, and so does a map that could not be told.
  CHECK(MapFileSuffix(0).empty());
  CHECK(MapFileSuffix(-1).empty());
  CHECK(MapFileSuffix(99).empty());
  CHECK(MapFileSuffix(6) == "-tankassault");
  CHECK(MapFileSuffix(3) == "-nightraid");
  for (const Mission& a : Missions()) {
    for (const Mission& b : Missions()) CHECK(a.index == b.index || MapFileSuffix(a.index) != MapFileSuffix(b.index));
  }
}

}  // namespace

int main() {
  TheMissionIsReadOffTheLevelsPath();
  EachMapsFilesHaveTheirOwnNames();
  TheCampaignHasNineMissions();
  AMissionIsNamedByItsNumberOrItsName();
  WhatNamesNoMissionIsRefused();
  ALoadIsDoneWhenTheLevelIsBackAndHasStayed();
  TheSameAddressForTheNewLevelIsNoObstacle();
  ALevelThatGoesAgainIsNotSettled();
  ARequestTheGameNeverTookFails();
  ALoadThatNeverEndsFails();
  AnotherMissionThanTheOneAskedIsNotDone();
  AReadThatFailedChangesNothing();
  TheRootsAreReadFromTheRepliesHex();
  return test::Finish("map_load_tests");
}
