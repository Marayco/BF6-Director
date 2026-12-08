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

void TestAClipOfAnotherRigIsOtherRig() {
  CHECK(FitOf(Clip(kArmsRig, kFullBody), Soldier()) == ClipFit::OtherRig);
  CHECK(FitOf(Clip(0, kFullBody), Soldier()) == ClipFit::OtherRig);   // no rig at all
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
  TestAClipNotLoadedIsNotLoaded();
  TestWithoutAnActorTheFitIsNotKnown();
  TestAnActorMayPlayClipsOfMoreThanOneRig();
  TestTheBrowserShowsByTheSwitches();
  TestEachFitHasAName();
  return test::Finish("clip_fit_tests");
}
