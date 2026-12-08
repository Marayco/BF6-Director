#include <cstring>
#include <string>
#include <vector>

#include "check.h"
#include "core/anim_names.h"

using namespace bf6d;

namespace {

bool Plausible(const char* text) { return PlausibleClipName(text, std::strlen(text)); }

void TestAPathOfPrintableTextIsAName() {
  CHECK(Plausible("Animations/Soldier/Idle/Stand_Idle_01"));
  CHECK(Plausible("Idle"));
}

void TestEmptyOrUnprintableTextIsNotAName() {
  CHECK(!Plausible(""));
  CHECK(!Plausible("   "));
  CHECK(!Plausible("Idle\x01Run"));
  CHECK(!Plausible("Idle\nRun"));
  CHECK(!Plausible("Caf\xC3\xA9"));   // the game's names are plain ASCII
  const std::string long_name(300, 'a');
  CHECK(!PlausibleClipName(long_name.c_str(), long_name.size()));
}

void TestTheShortNameIsWhatFollowsTheLastSlash() {
  CHECK(ClipShortName("Animations/Soldier/Idle/Stand_Idle_01") == "Stand_Idle_01");
  CHECK(ClipShortName("Stand_Idle_01") == "Stand_Idle_01");
  CHECK(ClipShortName("Animations/Soldier/") == "Animations/Soldier/");   // nothing after it: the whole name
}

void TestTheFolderLeavesTheCommonRootOut() {
  CHECK(ClipFolder("Animations/Soldier/Idle/Stand_Idle_01") == "Soldier/Idle");
  CHECK(ClipFolder("Props/Door/Open") == "Props/Door");
  CHECK(ClipFolder("Stand_Idle_01").empty());
  CHECK(ClipFolder("Animations/Stand_Idle_01").empty());
}

// The game's own paths are Animations/<project>/Assets/...: the project and "Assets" say
// nothing about the clip, and the list is narrow.
void TestTheFolderLeavesTheProjectsAssetsFolderOut() {
  CHECK(ClipFolder("Animations/Glacier/Assets/3P/Weapons/Rifles/HK433/A_3P_HK433_Stand_ReloadEmpty_01") ==
        "3P/Weapons/Rifles/HK433");
  CHECK(ClipFolder("Animations/Kingston/Assets/Cinematic/RTC/Conquest/RTC_Insertion_01") == "Cinematic/RTC/Conquest");
  CHECK(ClipFolder("Animations/Glacier/Assets/Idle_01").empty());
  CHECK(ClipFolder("Animations/Soldier/Idle/Assets/Idle_01") == "Soldier/Idle/Assets");   // only right after the project
  CHECK(ClipFolder("Animations/Assets/Idle/Idle_01") == "Assets/Idle");                   // no project before it
}

void TestEveryWordOfTheFilterMustBeInTheName() {
  const std::string name = "Animations/Soldier/Weapons/Reload_Rifle_Tactical";
  CHECK(ClipMatches(name, "reload"));
  CHECK(ClipMatches(name, "RELOAD rifle"));
  CHECK(ClipMatches(name, "  rifle   reload "));
  CHECK(ClipMatches(name, "soldier/weapons"));
  CHECK(!ClipMatches(name, "reload pistol"));
  CHECK(!ClipMatches(name, "parachute"));
}

void TestAnEmptyFilterMatchesEverything() {
  CHECK(ClipMatches("Animations/Soldier/Idle", ""));
  CHECK(ClipMatches("Animations/Soldier/Idle", "   "));
}

void TestTheLengthIsShownInSecondsWhenTheRateIsKnown() {
  CHECK(ClipLength(188.0f, 30.0f) == "6.3 s");
  CHECK(ClipLength(45.0f, 30.0f) == "1.5 s");
  CHECK(ClipLength(3600.0f, 30.0f) == "120 s");
  CHECK(ClipLength(188.0f, 0.0f) == "188 frames");
  CHECK(ClipLength(1.0f, 0.0f) == "1 frame");
}

void TestAnUnknownLengthShowsNothing() {
  CHECK(ClipLength(0.0f, 30.0f).empty());
  CHECK(ClipLength(-5.0f, 30.0f).empty());
  CHECK(ClipLength(1.0e9f, 30.0f).empty());   // not a clip's length: a misread
}

// The browser's folders: a clip shows in its own folder and in every folder above it.
void TestAClipIsInItsFolderAndInEveryFolderAboveIt() {
  const std::string name = "Animations/Glacier/Assets/3P/Weapons/Rifles/A_3P_Rifle_Reload_01";
  CHECK(ClipInFolder(name, ""));
  CHECK(ClipInFolder(name, "3P"));
  CHECK(ClipInFolder(name, "3P/Weapons"));
  CHECK(ClipInFolder(name, "3P/Weapons/Rifles"));
  CHECK(ClipInFolder("Loose_Clip_01", ""));   // every clip is in the top of the tree
}

void TestAClipIsNotInAFolderThatOnlySharesTheStartOfItsPath() {
  const std::string name = "Animations/Glacier/Assets/3P/Weapons/Rifles/A_3P_Rifle_Reload_01";
  CHECK(!ClipInFolder(name, "3P/Weapon"));
  CHECK(!ClipInFolder(name, "3P/Weapons/Rifles/A_3P_Rifle_Reload_01"));   // the clip is not a folder
  CHECK(!ClipInFolder(name, "1P"));
  CHECK(!ClipInFolder(name, "Weapons"));   // a folder is named from the top
  CHECK(!ClipInFolder("Loose_Clip_01", "3P"));
}

const std::vector<std::string> kTreeClips = {
    "Animations/Glacier/Assets/3P/Weapons/Rifles/A",  "Animations/Glacier/Assets/3P/Weapons/Rifles/B",
    "Animations/Glacier/Assets/3P/Weapons/Pistols/C", "Animations/Glacier/Assets/1P/Common/Loco/D",
    "Animations/Kingston/Assets/Cinematic/RTC/E",     "Loose_Clip_01",
};

const ClipFolderNode* NodeAt(const std::vector<ClipFolderNode>& tree, const std::string& path) {
  for (const ClipFolderNode& node : tree) {
    if (node.path == path) return &node;
  }
  return nullptr;
}

void TestTheFolderTreeListsEachFolderRightBeforeTheFoldersInIt() {
  const std::vector<ClipFolderNode> tree = ClipFolders(kTreeClips);
  const char* const paths[] = {"1P",         "1P/Common",          "1P/Common/Loco",    "3P",       "3P/Weapons",
                               "3P/Weapons/Pistols", "3P/Weapons/Rifles", "Cinematic", "Cinematic/RTC"};
  const size_t expected = sizeof(paths) / sizeof(paths[0]);
  CHECK(tree.size() == expected);
  for (size_t i = 0; i < tree.size() && i < expected; ++i) CHECK(tree[i].path == paths[i]);
}

void TestAFolderCountsTheClipsInItAndInTheFoldersInIt() {
  const std::vector<ClipFolderNode> tree = ClipFolders(kTreeClips);
  const ClipFolderNode* top = NodeAt(tree, "3P");
  const ClipFolderNode* weapons = NodeAt(tree, "3P/Weapons");
  const ClipFolderNode* rifles = NodeAt(tree, "3P/Weapons/Rifles");
  const ClipFolderNode* rtc = NodeAt(tree, "Cinematic/RTC");
  CHECK(top && top->label == "3P" && top->depth == 0 && top->clips == 3);
  CHECK(weapons && weapons->label == "Weapons" && weapons->depth == 1 && weapons->clips == 3);
  CHECK(rifles && rifles->label == "Rifles" && rifles->depth == 2 && rifles->clips == 2);
  CHECK(rtc && rtc->label == "RTC" && rtc->depth == 1 && rtc->clips == 1);
}

void TestFoldersSideBySideAreInNameOrderWhateverTheirCase() {
  const std::vector<ClipFolderNode> tree =
      ClipFolders({"Animations/zeta/Clip_A", "Animations/Beta/Clip_B", "Animations/alpha/Clip_C"});
  CHECK(tree.size() == 3);
  if (tree.size() == 3) CHECK(tree[0].path == "alpha" && tree[1].path == "Beta" && tree[2].path == "zeta");
}

void TestFoldersOfOneNameInDifferentPlacesAreDifferentFolders() {
  const std::vector<ClipFolderNode> tree =
      ClipFolders({"Animations/1P/Loco/Clip_A", "Animations/3P/Loco/Clip_B", "Animations/3P/Loco/Clip_C"});
  const ClipFolderNode* first = NodeAt(tree, "1P/Loco");
  const ClipFolderNode* third = NodeAt(tree, "3P/Loco");
  CHECK(tree.size() == 4);
  CHECK(first && first->clips == 1);
  CHECK(third && third->clips == 2);
}

void TestClipsOutsideAnyFolderMakeNoFolder() {
  CHECK(ClipFolders({}).empty());
  CHECK(ClipFolders({"Loose_Clip_01", "Animations/Loose_Clip_02"}).empty());
}

// A film's clip names a cue of the level, or a clip of the game by its path (core/film.h Clip::label).
// Every clip of the game has a path with a '/' in it; no cue's name has one (sequence names such as
// AI_3P_SP_Rifle_..., MM.ActionStationIdleSitting.WarpClip).
void TestAClipIsNamedByItsPathACueByItsName() {
  CHECK(IsClipPath("Animations/Glacier/Assets/3P/Weapons/Rifles/HK433/A_3P_HK433_Stand_ReloadEmpty_01"));
  CHECK(IsClipPath("Props/Door/Open"));
  CHECK(!IsClipPath("AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_01"));
  CHECK(!IsClipPath("MM.ActionStationIdleSitting.WarpClip"));
  CHECK(!IsClipPath(""));
}

// The length of a clip as the browser shows it, from the engine's own length in 60ths.
void TestALengthInSixtiethsIsShownInSeconds() {
  CHECK(ClipLengthText(188) == "3.1 s");
  CHECK(ClipLengthText(90) == "1.5 s");
  CHECK(ClipLengthText(1380) == "23 s");
  CHECK(ClipLengthText(0).empty());
  CHECK(ClipLengthText(-4).empty());
}

// The browser's sections, before its folders.
void TestEachClipFallsInOneSection() {
  CHECK(SectionOf("Animations/Glacier/Assets/1P/Common/Loco/A_1P_Run_Fwd") == ClipSection::FirstPerson);
  CHECK(SectionOf("Animations/Glacier/Assets/Campaign/Cinematics/m01/C_m01_0310_Soldier") == ClipSection::Cinematics);
  CHECK(SectionOf("Animations/Kingston/Assets/Cinematic/RTC/Conquest/RTC_Insertion_01") == ClipSection::Cinematics);
  CHECK(SectionOf("Animations/Glacier/Assets/3P/Campaign/AI/AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Back_01") ==
        ClipSection::AiCues);
  CHECK(SectionOf("Animations/Glacier/Assets/3P/Weapons/Rifles/HK433/A_3P_HK433_Stand_ReloadEmpty_01") == ClipSection::Weapons);
  CHECK(SectionOf("Animations/Glacier/Assets/3P/Locomotion/Stand/A_3P_Stand_Idle_01") == ClipSection::Body);
  CHECK(SectionOf("Animations/Glacier/Assets/Vehicles/Tank/Turret_Turn") == ClipSection::Other);
  CHECK(SectionOf("Loose_Clip_01") == ClipSection::Other);
}

void TestEachSectionHasAName() {
  CHECK(std::string(SectionLabel(ClipSection::Body)) == "Body");
  CHECK(std::string(SectionLabel(ClipSection::Cinematics)) == "Cinematics");
  CHECK(std::string(SectionLabel(ClipSection::AiCues)) == "AI cues");
  CHECK(std::string(SectionLabel(ClipSection::Weapons)) == "Weapons");
  CHECK(std::string(SectionLabel(ClipSection::FirstPerson)) == "First person");
  CHECK(std::string(SectionLabel(ClipSection::Other)) == "Other");
}

// Names with numbers in order (_2 before _10), whatever the case, so a clip's variants stay together.
void TestNamesAreSortedWithTheirNumbersInOrder() {
  CHECK(ClipNameLess("Idle_2", "Idle_10"));
  CHECK(!ClipNameLess("Idle_10", "Idle_2"));
  CHECK(ClipNameLess("Idle_01", "Idle_02"));
  CHECK(ClipNameLess("idle_01", "Idle_02"));
  CHECK(ClipNameLess("Idle_02", "idle_03"));
  CHECK(ClipNameLess("A/Run_9", "A/Run_10"));
  CHECK(ClipNameLess("Run", "Run_01"));
  CHECK(!ClipNameLess("Run_01", "Run_01"));
  CHECK(ClipNameLess("Run_01", "run_01") != ClipNameLess("run_01", "Run_01"));   // a strict order: case breaks ties
}

// The word chips combine with the search: each one chosen is another word every name must have.
void TestChipsAreWordsOfTheSearch() {
  const std::vector<std::string>& chips = ClipChips();
  CHECK(chips.size() >= 12);
  const auto has = [&](const char* word) {
    for (const std::string& chip : chips) {
      if (chip == word) return true;
    }
    return false;
  };
  CHECK(has("Stand") && has("Crouch") && has("Prone") && has("Idle") && has("Walk") && has("Run") && has("React") && has("Fwd"));
  CHECK(FilterWithChips("reload", {"Stand"}) == "reload Stand");
  CHECK(FilterWithChips("", {"Crouch", "Idle"}) == "Crouch Idle");
  CHECK(FilterWithChips("  ", {}) == "  ");
  CHECK(ClipMatches("A_3P_Crouch_Idle_01", FilterWithChips("", {"Crouch", "Idle"})));
  CHECK(!ClipMatches("A_3P_Stand_Idle_01", FilterWithChips("", {"Crouch", "Idle"})));
}

// A clip stretched on the film past its end starts over when it is an idle or a loop, and holds
// its last moment otherwise (a flinch, a reload).
void TestAnIdleOrALoopStartsOverAndOthersHoldTheirEnd() {
  CHECK(ClipLoops("Animations/Glacier/Assets/3P/Locomotion/Stand/A_3P_Stand_Idle_01"));
  CHECK(ClipLoops("AI_3P_SP_Rifle_Alert_Stand_Idle_01"));
  CHECK(ClipLoops("Parachute_01_Idle"));
  CHECK(ClipLoops("Gadgets/Radio_Talk_Loop"));
  CHECK(ClipLoops("A/b/crouch_idle"));
  CHECK(!ClipLoops("AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_01"));
  CHECK(!ClipLoops("A/Idle_Folder/Reload_01"));   // the folder does not count
  CHECK(!ClipLoops("A_3P_Idle2Walk_Fwd"));          // a word of its own only
  CHECK(!ClipLoops("A_3P_IdleBreak_01"));
  CHECK(!ClipLoops(""));
}

// The game names its cycles C_ (a walk, a run, a crawl: 91 of 1,264 clips read in the Prologue,
// every one a cycle), its actions A_ and its turns and starts T_. A cycle starts over, so that a walk's
// stride goes on for as long as the walk.
void TestACycleStartsOver() {
  CHECK(ClipLoops("Animations/Glacier/Assets/3P/Common/Rifle/Loco/C_3P_Rifle_Stand_Walk_Fwd_01"));
  CHECK(ClipLoops("Animations/Glacier/Assets/3P/Common/Rifle/Loco/C_3P_Rifle_Stand_Run_Fwd_01"));
  CHECK(ClipLoops("c_3p_rifle_prone_crawl_fwd_01"));
  CHECK(!ClipLoops("Animations/Glacier/Assets/3P/Common/LMG/Loco/T_3P_LMG_Stand_Start_Walk_Fwd_01"));
  CHECK(!ClipLoops("Animations/Glacier/Assets/3P/Common/LMG/Loco/A_3P_LMG_Stand_Jump_Run_Fwd_LF_01"));
  CHECK(!ClipLoops("A/C_Folder/Reload_01"));   // the folder does not count
  CHECK(!ClipLoops("Cover_Stand_Reload_01"));  // C on its own only
}

}  // namespace

int main() {
  TestAPathOfPrintableTextIsAName();
  TestEmptyOrUnprintableTextIsNotAName();
  TestTheShortNameIsWhatFollowsTheLastSlash();
  TestTheFolderLeavesTheCommonRootOut();
  TestTheFolderLeavesTheProjectsAssetsFolderOut();
  TestEveryWordOfTheFilterMustBeInTheName();
  TestAnEmptyFilterMatchesEverything();
  TestTheLengthIsShownInSecondsWhenTheRateIsKnown();
  TestAnUnknownLengthShowsNothing();
  TestAClipIsInItsFolderAndInEveryFolderAboveIt();
  TestAClipIsNotInAFolderThatOnlySharesTheStartOfItsPath();
  TestTheFolderTreeListsEachFolderRightBeforeTheFoldersInIt();
  TestAFolderCountsTheClipsInItAndInTheFoldersInIt();
  TestFoldersSideBySideAreInNameOrderWhateverTheirCase();
  TestFoldersOfOneNameInDifferentPlacesAreDifferentFolders();
  TestClipsOutsideAnyFolderMakeNoFolder();
  TestAClipIsNamedByItsPathACueByItsName();
  TestALengthInSixtiethsIsShownInSeconds();
  TestEachClipFallsInOneSection();
  TestEachSectionHasAName();
  TestNamesAreSortedWithTheirNumbersInOrder();
  TestChipsAreWordsOfTheSearch();
  TestAnIdleOrALoopStartsOverAndOthersHoldTheirEnd();
  TestACycleStartsOver();
  return test::Finish("anim_names_tests");
}
