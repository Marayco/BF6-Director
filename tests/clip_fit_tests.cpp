#include <string>

#include "check.h"
#include "core/clip_fit.h"

using namespace bf6d;

namespace {

constexpr uint64_t kSoldierRig = 0x210000100;
constexpr uint64_t kArmsRig = 0x210000200;
constexpr uint64_t kFullBody = 0x220000100;
constexpr uint64_t kUpperBody = 0x220000200;

ActorRig Soldier() {
  ActorRig rig;
  rig.rigs = {kSoldierRig};
  rig.dofs = {kFullBody};
  return rig;
}

ClipBody Clip(uint64_t rig, uint64_t dofs, bool loaded = true) {
  ClipBody clip;
  clip.rig = rig;
  clip.dofs = dofs;
  clip.loaded = loaded;
  return clip;
}

// The research's rule: the clip's rig is the rig of the clips the actor's own cues play, and its
// DofSetList the full-body one they use.
void TestAClipOfTheActorsRigAndBodyFits() { CHECK(FitOf(Clip(kSoldierRig, kFullBody), Soldier()) == ClipFit::Fits); }

void TestAClipOfTheRigForPartOfTheBodyIsPartial() {
  CHECK(FitOf(Clip(kSoldierRig, kUpperBody), Soldier()) == ClipFit::Partial);
  CHECK(FitOf(Clip(kSoldierRig, 0), Soldier()) == ClipFit::Partial);   // no list read: not the full body
}

void TestAClipOfAnotherRigIsOtherRig() { CHECK(FitOf(Clip(kArmsRig, kFullBody), Soldier()) == ClipFit::OtherRig); }

// Measured live 2026-12-08: the rig at ClipControllerAsset +0x38 is empty on the clips read, the
// level's and the browser's. A clip without one is told by the body its animation drives alone.
void TestAClipWithoutARigIsToldByItsBody() {
  CHECK(FitOf(Clip(0, kFullBody), Soldier()) == ClipFit::Fits);
  CHECK(FitOf(Clip(0, kUpperBody), Soldier()) == ClipFit::Partial);
  ActorRig rigless;   // his own cues' clips have none either: their bodies are all that is known
  rigless.dofs = {kFullBody};
  CHECK(FitOf(Clip(0, kFullBody), rigless) == ClipFit::Fits);
  CHECK(FitOf(Clip(0, kUpperBody), rigless) == ClipFit::Partial);
  CHECK(FitOf(Clip(kArmsRig, kFullBody), rigless) == ClipFit::Fits);   // no rig of his to set it against
}

// A clip whose sample data is not streamed in cannot be played, whatever its rig.
void TestAClipNotLoadedIsNotLoaded() {
  CHECK(FitOf(Clip(kSoldierRig, kFullBody, false), Soldier()) == ClipFit::NotLoaded);
  CHECK(FitOf(Clip(kArmsRig, kFullBody, false), ActorRig()) == ClipFit::NotLoaded);
}

// With no actor (or one whose cues were not read) nothing can be said of the fit.
void TestWithoutAnActorTheFitIsNotKnown() {
  CHECK(FitOf(Clip(kSoldierRig, kFullBody), ActorRig()) == ClipFit::Unknown);
}

void TestAnActorMayPlayClipsOfMoreThanOneRig() {
  ActorRig rig = Soldier();
  rig.rigs.push_back(kArmsRig);
  rig.dofs.push_back(kUpperBody);
  CHECK(FitOf(Clip(kArmsRig, kUpperBody), rig) == ClipFit::Fits);
}

// The browser offers what fits by default; the partial clips and the other rigs each behind a switch,
// and a clip not loaded never.
void TestTheBrowserShowsByTheSwitches() {
  CHECK(FitShown(ClipFit::Fits, false, false));
  CHECK(FitShown(ClipFit::Unknown, false, false));
  CHECK(!FitShown(ClipFit::Partial, false, false));
  CHECK(FitShown(ClipFit::Partial, true, false));
  CHECK(!FitShown(ClipFit::OtherRig, true, false));
  CHECK(FitShown(ClipFit::OtherRig, false, true));
  CHECK(FitShown(ClipFit::Partial, false, true));   // every rig: every clip that plays
  CHECK(!FitShown(ClipFit::NotLoaded, true, true));
}

ClipBody Named(const std::string& name) {
  ClipBody clip = Clip(0, kFullBody);
  clip.name = name;
  return clip;
}

// Regression (2026-12-08, the user, of TAdtv_1P_Rifle_SprintToCrouch_Reload_01 and an AT4 reload:
// "they are like completely morfing their bodies"): an additive clip (Adtv_, TAdtv_, CAdtv_, LAdtv_,
// PAdtv_, PAdd_: 164 of the Prologue's 1,264) holds changes to be laid over a pose, and played as the
// pose itself it bends the body out of shape. Its DofSetList is the full body's (read live: the same
// list as a 3P walk), so the name is what tells it. Shown only with Every rig, named as what it is.
void TestAnAdditiveClipIsNeverAFit() {
  for (const char* name : {"Animations/Glacier/Assets/1P/Common/Rifle/Loco/TAdtv_1P_Rifle_SprintToCrouch_Reload_01",
                           "Adtv_1P_Rifle_Stand_HitReaction_Head_Left_02", "CAdtv_1P_Pistol_Prone_Crawl_Left_01",
                           "LAdtv_1P_LMG_ProneOnBack_Idle_Right_01", "PAdtv_1P_Pistol_Swim_AimUp_01",
                           "3P/Common/Pistol/Swimming/PAdd_OMa_Pistol_Swim_Idle_Aim_Down_01",
                           "a/b/padtv_3p_rifle_aim_01"}) {
    CHECK(FitOf(Named(name), Soldier()) == ClipFit::Additive);
    CHECK(FitOf(Named(name), ActorRig()) == ClipFit::Additive);   // without an actor too
  }
  CHECK(!FitShown(ClipFit::Additive, false, false));
  CHECK(!FitShown(ClipFit::Additive, true, false));
  CHECK(FitShown(ClipFit::Additive, false, true));
  CHECK(std::string(FitLabel(ClipFit::Additive)) == "additive");
  // Not additive: a word that only begins so, a folder so named.
  CHECK(FitOf(Named("3P/Common/Rifle/Loco/C_3P_Rifle_Stand_Walk_Fwd_01"), Soldier()) == ClipFit::Fits);
  CHECK(FitOf(Named("Adtv/A_3P_Rifle_Reload_01"), Soldier()) == ClipFit::Fits);
  CHECK(FitOf(Named("A_3P_Adtvantage_01"), Soldier()) == ClipFit::Fits);
  // One not loaded is that first.
  ClipBody unloaded = Named("Adtv_1P_Rifle_Stand_Falling_01");
  unloaded.loaded = false;
  CHECK(FitOf(unloaded, Soldier()) == ClipFit::NotLoaded);
}

// A first-person clip (a 1P folder, or 1P as a word of its name) poses the arms and the gun of the
// person's own view, not a soldier seen from outside: another rig, whatever its DofSetList says.
void TestAFirstPersonClipIsAnotherRig() {
  CHECK(FitOf(Named("Animations/Glacier/Assets/1P/Common/Rifle/Vaulting/1P_Rifle_Vault_Over_Low_01"), Soldier()) ==
        ClipFit::OtherRig);
  CHECK(FitOf(Named("Animations/Glacier/Assets/Campaign/1P/Loco/Unarmed/1P_SP_Loco_Unarmed_Stand_Walk_Fwd"), ActorRig()) ==
        ClipFit::OtherRig);
  CHECK(FitOf(Named("animations/glacier/assets/1p/common/rifle/Mounted/P_1P_Rifle_Crouch_Mounted_Up_Fwd_01"), Soldier()) ==
        ClipFit::OtherRig);
  CHECK(FitOf(Named("Kingston/Common/Pistol/PAdd_OMa_Pistol_Swim_Idle_Aim_Down_1P_01"), Soldier()) == ClipFit::Additive);
  CHECK(FitOf(Named("Animations/Glacier/Assets/3P/Common/Rifle/Loco/C_3P_Rifle_Stand_Run_Fwd_01"), Soldier()) ==
        ClipFit::Fits);
  CHECK(FitOf(Named("Campaign/AI/Cover/AI_3P_SP_M136AT4_Cover_Stand_Left_Reload"), Soldier()) == ClipFit::Fits);
}

void TestEachFitHasAName() {
  CHECK(std::string(FitLabel(ClipFit::Fits)) == "fits");
  CHECK(std::string(FitLabel(ClipFit::Partial)) == "partial");
  CHECK(std::string(FitLabel(ClipFit::OtherRig)) == "other rig");
  CHECK(std::string(FitLabel(ClipFit::NotLoaded)) == "not loaded");
  CHECK(std::string(FitLabel(ClipFit::Unknown)) == "unknown");
}

}  // namespace

int main() {
  TestAClipOfTheActorsRigAndBodyFits();
  TestAClipOfTheRigForPartOfTheBodyIsPartial();
  TestAClipOfAnotherRigIsOtherRig();
  TestAClipWithoutARigIsToldByItsBody();
  TestAClipNotLoadedIsNotLoaded();
  TestWithoutAnActorTheFitIsNotKnown();
  TestAnActorMayPlayClipsOfMoreThanOneRig();
  TestTheBrowserShowsByTheSwitches();
  TestAnAdditiveClipIsNeverAFit();
  TestAFirstPersonClipIsAnotherRig();
  TestEachFitHasAName();
  return test::Finish("clip_fit_tests");
}
