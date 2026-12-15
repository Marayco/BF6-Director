// The mission held (core/mission_hold.h): when the mission's script is stopped and when it is let run.

#include "check.h"
#include "core/mission_hold.h"

using namespace bf6d;

namespace {

constexpr uint8_t kRunning = 0x0F;   // the flags of a director whose flow runs, as read live
constexpr uint8_t kHeld = 0x07;

FlowSample Look(double now, uint8_t flags, uint32_t loading = 0, bool started = true, uint64_t director = 0xC6D84B0D0) {
  return FlowSample{now, director, flags, started, loading};
}

void TheLevelMustHaveBeenQuietBeforeItsFlowIsHeld() {
  MissionHold hold;
  hold.Wish(true);
  CHECK(hold.Feed(Look(10.0, kRunning)) == FlowAct::None);
  CHECK(hold.Feed(Look(12.9, kRunning)) == FlowAct::None);
  CHECK(hold.Feed(Look(13.0, kRunning)) == FlowAct::Hold);
  CHECK(hold.ours() == 0xC6D84B0D0);
  // Held: nothing more to do.
  CHECK(hold.Feed(Look(13.1, kHeld)) == FlowAct::None);
  CHECK(hold.Feed(Look(500.0, kHeld)) == FlowAct::None);
}

// The crash of 2026-12-15: a flow held while a piece of the level still loaded.
void NothingIsHeldWhileThePiecesOfTheLevelLoad() {
  MissionHold hold;
  hold.Wish(true);
  CHECK(hold.Feed(Look(0.0, kRunning, 1)) == FlowAct::None);
  CHECK(hold.Feed(Look(20.0, kRunning, 1)) == FlowAct::None);
  // Loaded: the quiet starts now, not when the level was first seen.
  CHECK(hold.Feed(Look(20.1, kRunning, 0)) == FlowAct::None);
  CHECK(hold.Feed(Look(22.0, kRunning, 0)) == FlowAct::None);
  // A short load in between starts the wait again.
  CHECK(hold.Feed(Look(22.5, kRunning, 1)) == FlowAct::None);
  CHECK(hold.Feed(Look(23.0, kRunning, 0)) == FlowAct::None);
  CHECK(hold.Feed(Look(25.9, kRunning, 0)) == FlowAct::None);
  CHECK(hold.Feed(Look(26.0, kRunning, 0)) == FlowAct::Hold);
}

void AHeldFlowRunsTheMomentSomethingLoads() {
  MissionHold hold;
  hold.Wish(true);
  hold.Feed(Look(0.0, kRunning));
  CHECK(hold.Feed(Look(3.0, kRunning)) == FlowAct::Hold);
  CHECK(hold.Feed(Look(4.0, kHeld, 1)) == FlowAct::LetRun);
  // A write that did not land is asked for again.
  CHECK(hold.Feed(Look(4.02, kHeld, 1)) == FlowAct::LetRun);
  CHECK(hold.Feed(Look(4.04, kRunning, 1)) == FlowAct::None);
  // And it is held again once the level has been quiet.
  CHECK(hold.Feed(Look(6.0, kRunning, 0)) == FlowAct::None);
  CHECK(hold.Feed(Look(8.9, kRunning, 0)) == FlowAct::None);
  CHECK(hold.Feed(Look(9.0, kRunning, 0)) == FlowAct::Hold);
}

// Live 2026-12-15: with a flow that never started, soldiers made afterwards stood frozen.
void AFlowThatHasNotStartedIsLeftAlone() {
  MissionHold hold;
  hold.Wish(true);
  CHECK(hold.Feed(Look(0.0, kRunning, 0, false)) == FlowAct::None);
  CHECK(hold.Feed(Look(60.0, kRunning, 0, false)) == FlowAct::None);
  // The game's own takedown clears the bit of a director it has taken the flow from: not ours to set.
  CHECK(hold.Feed(Look(61.0, kHeld, 0, false)) == FlowAct::None);
  hold.Wish(false);
  CHECK(hold.Feed(Look(62.0, kHeld, 0, false)) == FlowAct::None);
  // Started at last, it is held after its own quiet, which ran from when the level stood.
  hold.Wish(true);
  CHECK(hold.Feed(Look(63.0, kRunning, 0, true)) == FlowAct::Hold);
}

void WithoutTheWishNothingIsHeld() {
  MissionHold hold;
  CHECK(!hold.wish());
  CHECK(hold.Feed(Look(0.0, kRunning)) == FlowAct::None);
  CHECK(hold.Feed(Look(100.0, kRunning)) == FlowAct::None);
  CHECK(hold.ours() == 0);
}

void TheWishTakenBackLetsItRun() {
  MissionHold hold;
  hold.Wish(true);
  hold.Feed(Look(0.0, kRunning));
  CHECK(hold.Feed(Look(3.0, kRunning)) == FlowAct::Hold);
  hold.Wish(false);
  CHECK(hold.Feed(Look(3.5, kHeld)) == FlowAct::LetRun);
  CHECK(hold.Feed(Look(3.6, kRunning)) == FlowAct::None);
  // And given again holds at once: the level has been quiet all along.
  hold.Wish(true);
  CHECK(hold.Feed(Look(3.7, kRunning)) == FlowAct::Hold);
}

// Another copy of the director (the one before a swap) left it held.
void AFlowFoundHeldIsTakenOver() {
  MissionHold wished;
  wished.Wish(true);
  CHECK(wished.Feed(Look(0.0, kHeld)) == FlowAct::None);
  CHECK(wished.ours() == 0xC6D84B0D0);
  CHECK(wished.Feed(Look(1.0, kHeld, 1)) == FlowAct::LetRun);

  MissionHold unwished;
  CHECK(unwished.Feed(Look(0.0, kHeld)) == FlowAct::LetRun);
}

void AnotherLevelStartsOver() {
  MissionHold hold;
  hold.Wish(true);
  hold.Feed(Look(0.0, kRunning));
  CHECK(hold.Feed(Look(3.0, kRunning)) == FlowAct::Hold);
  // The level goes: no director, then another one (at the same address, as the game did live).
  CHECK(hold.Feed(FlowSample{10.0, 0, 0, false, 0}) == FlowAct::None);
  CHECK(hold.ours() == 0);
  CHECK(hold.Feed(Look(30.0, kRunning, 1, false)) == FlowAct::None);
  CHECK(hold.Feed(Look(30.5, kRunning, 0, true)) == FlowAct::None);
  CHECK(hold.Feed(Look(33.4, kRunning, 0, true)) == FlowAct::None);
  CHECK(hold.Feed(Look(33.5, kRunning, 0, true)) == FlowAct::Hold);
  // A director at another address without a look at none in between is another level as well.
  CHECK(hold.Feed(Look(40.0, kRunning, 0, true, 0xC6D44B0D0)) == FlowAct::None);
  CHECK(hold.ours() == 0);
  CHECK(hold.Feed(Look(43.0, kRunning, 0, true, 0xC6D44B0D0)) == FlowAct::Hold);
}

void TheBitIsTheOnlyOneChanged() {
  CHECK(FlagsHeld(0x0F) == 0x07);
  CHECK(FlagsHeld(0x07) == 0x07);
  CHECK(FlagsRunning(0x07) == 0x0F);
  CHECK(FlagsRunning(0xF7) == 0xFF);
  CHECK(FlagsHeld(0xFF) == 0xF7);
}

// Night Raid, 2026-12-15: the director left for another map and let the mission run; within the few
// seconds until the game was asked the mission failed ("Spotted"), and the game takes no load while
// that menu is up.
void ADirectorLeavingForAnotherMapKeepsTheMissionHeld() {
  MissionHold hold;
  hold.Wish(true);
  hold.Feed(Look(0.0, kRunning));
  CHECK(hold.Feed(Look(3.0, kRunning)) == FlowAct::Hold);
  // Leaving for good: the game is left as it was found.
  CHECK(hold.LetsRunAtLeave(Look(60.0, kHeld), false));
  // Leaving for another map: the level is on its way out; its script stays stopped.
  CHECK(!hold.LetsRunAtLeave(Look(60.0, kHeld), true));
  // Nothing to let run: a flow that runs, one that is not this director's, none at all.
  CHECK(!hold.LetsRunAtLeave(Look(60.0, kRunning), false));
  CHECK(!hold.LetsRunAtLeave(Look(60.0, kHeld, 0, true, 0xC6D44B0D0), false));
  CHECK(!hold.LetsRunAtLeave(Look(60.0, kHeld, 0, false), false));
  CHECK(!hold.LetsRunAtLeave(FlowSample{}, false));
}

// The crashes of 2026-12-15 (00:40 and 01:25, the same place in the game both times): each time a
// level had been left with its flow held, and the game died as the next level started.
void ALevelOnItsWayOutHasItsFlowRunning() {
  MissionHold hold;
  hold.Wish(true);
  hold.Feed(Look(0.0, kRunning));
  CHECK(hold.Feed(Look(3.0, kRunning)) == FlowAct::Hold);
  // The game has taken a request to load (a checkpoint, another mission): the flow runs at once.
  FlowSample leaving = Look(10.0, kHeld);
  leaving.leaving = true;
  CHECK(hold.Feed(leaving) == FlowAct::LetRun);
  // And is not held again while the level goes, however long nothing loads.
  FlowSample going = Look(20.0, kRunning);
  going.leaving = true;
  CHECK(hold.Feed(going) == FlowAct::None);
  // The request came to nothing: the level stands, and is held after its quiet as any other.
  CHECK(hold.Feed(Look(20.1, kRunning)) == FlowAct::None);
  CHECK(hold.Feed(Look(23.0, kRunning)) == FlowAct::None);
  CHECK(hold.Feed(Look(23.1, kRunning)) == FlowAct::Hold);
}

}  // namespace

int main() {
  ALevelOnItsWayOutHasItsFlowRunning();
  ADirectorLeavingForAnotherMapKeepsTheMissionHeld();
  TheLevelMustHaveBeenQuietBeforeItsFlowIsHeld();
  NothingIsHeldWhileThePiecesOfTheLevelLoad();
  AHeldFlowRunsTheMomentSomethingLoads();
  AFlowThatHasNotStartedIsLeftAlone();
  WithoutTheWishNothingIsHeld();
  TheWishTakenBackLetsItRun();
  AFlowFoundHeldIsTakenOver();
  AnotherLevelStartsOver();
  TheBitIsTheOnlyOneChanged();
  return test::Finish("mission_hold_tests");
}
