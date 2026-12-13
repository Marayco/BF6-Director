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

// A clip's title says what the body does and how, in plain words, from the words of its name.
void TestAClipsTitleSaysWhatTheBodyDoes() {
  CHECK(ClipTitle("AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_01") == "Stumble from front");
  CHECK(ClipTitle("Animations/Glacier/Assets/3P/Weapons/Shotguns/KSG/A_3P_KSG_Stand_ReloadEmpty_01") == "Reload empty");
  CHECK(ClipTitle("A_3P_SVDM_Prone_Reload_Tactical_01") == "Prone reload tactical");
  CHECK(ClipTitle("Adtv_3P_Rifle_Prone_HitReact_FullBody_Left_01") == "Prone damaged from left layer");
  CHECK(ClipTitle("A_3P_Rifle_Stand_Run_Fwd_Death_Front_03") == "Running death from front");
  CHECK(ClipTitle("A_3P_Crouch_Death_Front_08") == "Crouched death from front");
  CHECK(ClipTitle("Animations/Glacier/Assets/3P/Common/LMG/Loco/C_3P_LMG_Stand_Walk_FwdLeft_01") == "Walk forward-left");
  CHECK(ClipTitle("T_3P_LMG_Stand_Start_Walk_Bwd_01") == "Start walk back");
  CHECK(ClipTitle("T_3P_Rifle_Stand_DrasticTurn_Bwd_To_Fwd_Run_RF_01") == "Sharp turn back to forward running right foot");
  CHECK(ClipTitle("C_3P_Rifle_Crouch_Sneak_FwdLeft_01") == "Crouched sneak forward-left");
  CHECK(ClipTitle("AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_R090_02") == "Stumble from 90\xC2\xB0 right");
  CHECK(ClipTitle("A_3P_GrenadeSmoke_Stand_Throw_01") == "Throw");
  CHECK(ClipTitle("A_OMa_Rifle_Prone_Emote_CoverMe_01") == "Prone gesture cover me");
}

// A name with none of those words keeps its own, cleaned: no prefixes, no model names, spaces.
void TestAClipWithNoKnownWordKeepsItsOwnWords() {
  CHECK(ClipTitle("AS_Stand_Patrol_CheckWatch_01") == "Patrol check watch");
  const std::string cue = ClipTitle("MM.ActionStationIdleSitting.WarpClip");
  CHECK(!cue.empty());
  CHECK(cue.find('_') == std::string::npos && cue.find('.') == std::string::npos);
  CHECK(ClipTitle("") == "Clip");
}

// In a list, a clip keeps the game's own number, so that it reads the same in the browser and on the
// timeline. Where two clips of one folder would read the same, every clip of that title in the folder
// is numbered 1, 2, 3 in the order of their names instead.
void TestClipsOfOneTitleAreNumberedInTheirFolder() {
  const std::vector<std::string> names = {
      "A/Cues/AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_02",
      "A/Cues/AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Back_01",
      "A/Cues/AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_01",
      "A/Other/AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_05",
      "A/Loco/C_3P_LMG_Stand_Walk_Left2_01",
      "A/Loco/C_3P_LMG_Stand_Walk_Left1_01",
      "A/Loco/C_3P_LMG_Stand_Walk_Left1_03",
      "A/Poses/HPoses_Rifle_AngledGrip",
      "A/Poses/HPoses_Rifle",
      "A/Poses/A_3P_Rifle_Stand_SingleShot_02",
  };
  const std::vector<std::string> titles = ClipTitles(names);
  CHECK(titles.size() == names.size());
  if (titles.size() != names.size()) return;
  CHECK(titles[0] == "Stumble from front 2");
  CHECK(titles[1] == "Stumble from back 1");
  CHECK(titles[2] == "Stumble from front 1");
  CHECK(titles[3] == "Stumble from front 5");
  // Left1_01 and Left2_01 both read "Walk left 1": the three walks left are counted out.
  CHECK(titles[5] == "Walk left 1");
  CHECK(titles[6] == "Walk left 2");
  CHECK(titles[4] == "Walk left 3");
  CHECK(titles[8] == "Pose 1");
  CHECK(titles[7] == "Pose 2");
  CHECK(titles[9] == "Fire 2");
}

// A clip shown on its own, without the list (a cue of the level, before the clips are read): its
// title and the game's own number.
void TestAClipAloneHasTheGamesNumber() {
  CHECK(ClipTitleAlone("AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_02") == "Stumble from front 2");
  CHECK(ClipTitleAlone("A_3P_KSG_Stand_ReloadEmpty_01") == "Reload empty 1");
  CHECK(ClipTitleAlone("HPoses_Rifle") == "Pose");
}

void TestCuratedBrowserHidesSlopAndKeepsFullPerformances() {
  // Good full-body performances, actions, loops, and cinematics stay.
  CHECK(ClipCurated("Animations/Glacier/Assets/3P/Traversal/Vault/A_3P_Vault_High_01", 124));
  CHECK(ClipCurated("Animations/Glacier/Assets/3P/Campaign/AI/AI_3P_SP_Patrol_Rifle_Stand_IdleBreaker_01", 210));
  CHECK(ClipCurated("Animations/Glacier/Assets/3P/Locomotion/Stand/L_3P_Rifle_Stand_Idle_01", 180));
  CHECK(ClipCurated("Animations/Glacier/Assets/3P/Weapons/Rifles/HK433/A_3P_HK433_Stand_ReloadEmpty_01", 150));
  CHECK(ClipCurated("Animations/Glacier/Assets/Campaign/Cinematics/m01/AS_Stand_Civilian_Vignette_M01_GivingOrders_C", 0));
  // Micro-transitions, static poses, additives, deprecated/placeholder, 1P, face, vehicle seats, and < 0.4 s clips are hidden.
  CHECK(!ClipCurated("Animations/Glacier/Assets/3P/Loco/T_3P_Stand_To_Crouch_01", 30));
  CHECK(!ClipCurated("Animations/Glacier/Assets/3P/Poses/P_3P_Stand_Rifle_01", 60));
  CHECK(!ClipCurated("Animations/Glacier/Assets/3P/Poses/HPoses_Rifle", 60));
  CHECK(!ClipCurated("Animations/Glacier/Assets/3P/Loco/Adtv_3P_Hit_Chest_01", 40));
  CHECK(!ClipCurated("Animations/Glacier/Assets/3P/Loco/CAdtv_3P_Lean_01", 40));
  CHECK(!ClipCurated("Animations/Glacier/Assets/1P/Common/Loco/A_1P_Run_Fwd", 60));
  CHECK(!ClipCurated("Animations/Glacier/Assets/3P/Loco/A_3P_Stand_Short_01", 12));
  CHECK(!ClipCurated("Animations/Glacier/Assets/Campaign/Cinematics/m01/C_m01_Soldier_Face", 120));
  CHECK(!ClipCurated("Animations/Glacier/Assets/Campaign/Cinematics/m01/C_m01_Condor_Landing", 120));
  CHECK(!ClipCurated("Animations/Glacier/Assets/3P/Seats/A_3P_OpenSeat_Idle", 120));
  CHECK(!ClipCurated("Animations/Glacier/Assets/3P/Loco/A_3P_TinySteps_Left", 60));
  CHECK(!ClipCurated("Animations/Glacier/Assets/3P/Old/A_3P_Move_Deprecated", 90));
}

}  // namespace

int main() {
  TestAClipsTitleSaysWhatTheBodyDoes();
  TestAClipWithNoKnownWordKeepsItsOwnWords();
  TestClipsOfOneTitleAreNumberedInTheirFolder();
  TestAClipAloneHasTheGamesNumber();
  TestCuratedBrowserHidesSlopAndKeepsFullPerformances();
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
