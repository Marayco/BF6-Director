#include <vector>

#include "check.h"
#include "core/clip_swap.h"

using namespace bf6d;

namespace {

constexpr uint64_t kPart = 0x300000100;
constexpr uint64_t kOtherPart = 0x300000200;
constexpr uint64_t kHostClip = 0x310000100;   // the clip the level's cue plays
constexpr uint64_t kWalk = 0x310000200;       // clips chosen in the browser
constexpr uint64_t kWave = 0x310000300;

using Field = PartWrite::Field;

bool Is(const PartWrite& write, Field field, int64_t value) { return write.field == field && write.value == value; }

// The clock is parked first (no loop, start 0, length 0: the moment 0 of any clip), then the clip
// is swapped, then the new clock is written in the order WriteClock uses (stage.cpp). Never a
// moment that neither clip has, and never fmod(t, 0).
void TestASwapParksTheClockFirst() {
  const std::vector<PartWrite> w = SwapWrites(kHostClip, kWalk, CueClock{188, 30, false});
  CHECK(w.size() == 6);
  if (w.size() != 6) return;
  CHECK(Is(w[0], Field::Loop, 0));
  CHECK(Is(w[1], Field::Offset, 0));
  CHECK(Is(w[2], Field::Length, 0));
  CHECK(w[3].field == Field::Clip && w[3].value == static_cast<int64_t>(kWalk) && w[3].expect == kHostClip);
  CHECK(Is(w[4], Field::Length, 188));
  CHECK(Is(w[5], Field::Offset, 30));
}

void TestAClockThatLoopsPutsItsLoopOnLast() {
  const std::vector<PartWrite> w = SwapWrites(kHostClip, kWalk, CueClock{188, 0, true});
  CHECK(w.size() == 7);
  if (w.size() != 7) return;
  CHECK(Is(w[4], Field::Length, 188));
  CHECK(Is(w[5], Field::Offset, 0));
  CHECK(Is(w[6], Field::Loop, 1));
}

void TestAClockWithNoLengthIsNotWritten() {
  CHECK(SwapWrites(kHostClip, kWalk, CueClock{0, 0, true}).empty());   // fmod(t, 0): NaN
  CHECK(SwapWrites(kHostClip, kWalk, CueClock{-3, 0, false}).empty());
  CHECK(SwapWrites(0, kWalk, CueClock{100, 0, false}).empty());
  CHECK(SwapWrites(kHostClip, 0, CueClock{100, 0, false}).empty());
}

// The ledger keeps what the level gave each part, from the first swap: a second swap on the same part
// (another clip chosen) puts back the level's clip at the end, not the first clip chosen.
void TestTheLedgerKeepsTheLevelsClipThroughSwaps() {
  SwapLedger ledger;
  std::vector<PartWrite> w;
  CHECK(ledger.Plan(kPart, kHostClip, CueClock{90, 0, false}, kWalk, 0x111, CueClock{188, 0, false}, &w));
  CHECK(!w.empty() && w[3].expect == kHostClip);
  ledger.Done(kPart);
  CHECK(ledger.Plan(kPart, kWalk, CueClock{188, 0, false}, kWave, 0x222, CueClock{60, 0, false}, &w));
  CHECK(w.size() > 3 && w[3].expect == kWalk && w[3].value == static_cast<int64_t>(kWave));
  ledger.Done(kPart);
  const SwapLedger::Swap* swap = ledger.Find(kPart);
  CHECK(swap && swap->own_clip == kHostClip && swap->own_clock == (CueClock{90, 0, false}) && swap->clip == kWave &&
        swap->key == 0x222);
  CHECK(ledger.PlanPutBack(kPart, kWave, &w));
  CHECK(w.size() == 6);
  if (w.size() == 6) {
    CHECK(Is(w[0], Field::Loop, 0) && Is(w[1], Field::Offset, 0) && Is(w[2], Field::Length, 0));
    CHECK(w[3].field == Field::Clip && w[3].expect == kWave && w[3].value == static_cast<int64_t>(kHostClip));
    CHECK(Is(w[4], Field::Length, 90) && Is(w[5], Field::Offset, 0));
  }
  ledger.Forget(kPart);
  CHECK(ledger.Find(kPart) == nullptr);
  CHECK(ledger.Parts().empty());
}

// A plan not carried out leaves the ledger as it was.
void TestAPlanNotDoneIsNotRecorded() {
  SwapLedger ledger;
  std::vector<PartWrite> w;
  CHECK(ledger.Plan(kPart, kHostClip, CueClock{90, 0, false}, kWalk, 0x111, CueClock{188, 0, false}, &w));
  CHECK(ledger.Find(kPart) == nullptr);
  ledger.Done(kOtherPart);   // another part: nothing planned there
  CHECK(ledger.Find(kOtherPart) == nullptr);
  ledger.Done(kPart);
  CHECK(ledger.Find(kPart) != nullptr);
}

// A part that plays neither its own clip nor the one swapped in was made anew by a level that came
// since (or by something else): it is not touched, and what the ledger had of it is not the level's.
void TestAPartChangedBySomeoneElseIsLeftAlone() {
  SwapLedger ledger;
  std::vector<PartWrite> w;
  CHECK(ledger.Plan(kPart, kHostClip, CueClock{90, 0, false}, kWalk, 0x111, CueClock{188, 0, false}, &w));
  ledger.Done(kPart);
  CHECK(!ledger.Plan(kPart, 0x399999990, CueClock{90, 0, false}, kWave, 0x222, CueClock{60, 0, false}, &w));
  CHECK(!ledger.PlanPutBack(kPart, 0x399999990, &w));
  CHECK(w.empty());
  CHECK(!ledger.PlanPutBack(kOtherPart, kHostClip, &w));   // never swapped
}

// Swapping in the clip that is there already is no swap: only its clock is written.
void TestSwappingTheSameClipOnlySetsItsClock() {
  SwapLedger ledger;
  std::vector<PartWrite> w;
  CHECK(ledger.Plan(kPart, kHostClip, CueClock{90, 0, false}, kWalk, 0x111, CueClock{188, 0, false}, &w));
  ledger.Done(kPart);
  CHECK(ledger.Plan(kPart, kWalk, CueClock{188, 0, false}, kWalk, 0x111, CueClock{188, 40, false}, &w));
  bool swaps = false;
  for (const PartWrite& one : w) swaps = swaps || one.field == Field::Clip;
  CHECK(!swaps);
  CHECK(!w.empty());
}

// A host is chosen as copies of a cue are (core/performance ChooseCopy): the one he is at; else one no
// soldier of the film's is at and that no soldier of the level plays now; else one only the level
// plays. Never one another of the film's is at: he would play the clip too.
void TestTheHostHeIsAtIsKept() {
  std::vector<HostChoice> hosts(3);
  hosts[1].mine = true;
  CHECK(ChooseHost(hosts) == 1);
}

void TestAFreeHostComesBeforeOneTheLevelPlays() {
  std::vector<HostChoice> hosts(3);
  hosts[0].level_plays = true;
  hosts[1].others = 1;
  CHECK(ChooseHost(hosts) == 2);
  hosts[2].level_plays = true;
  CHECK(ChooseHost(hosts) == 0);
}

void TestAHostOthersAreAtIsNeverChosen() {
  std::vector<HostChoice> hosts(2);
  hosts[0].others = 1;
  hosts[1].others = 2;
  CHECK(ChooseHost(hosts) == -1);
  hosts[1].usable = false;
  hosts[0].others = 0;
  CHECK(ChooseHost(hosts) == 0);
  hosts[0].usable = false;
  CHECK(ChooseHost(hosts) == -1);
  CHECK(ChooseHost({}) == -1);
}

// The cue he is at, when another of the film's is at it too (two actors at one copy of a cue), is
// no host: the other would play the clip too. He is given another.
void TestTheHostHeSharesWithAnotherActorIsLeft() {
  std::vector<HostChoice> hosts(2);
  hosts[0].mine = true;
  hosts[0].others = 1;
  CHECK(ChooseHost(hosts) == 1);
  hosts[1].usable = false;
  CHECK(ChooseHost(hosts) == -1);
}

}  // namespace

int main() {
  TestASwapParksTheClockFirst();
  TestAClockThatLoopsPutsItsLoopOnLast();
  TestAClockWithNoLengthIsNotWritten();
  TestTheLedgerKeepsTheLevelsClipThroughSwaps();
  TestAPlanNotDoneIsNotRecorded();
  TestAPartChangedBySomeoneElseIsLeftAlone();
  TestSwappingTheSameClipOnlySetsItsClock();
  TestTheHostHeIsAtIsKept();
  TestAFreeHostComesBeforeOneTheLevelPlays();
  TestAHostOthersAreAtIsNeverChosen();
  TestTheHostHeSharesWithAnotherActorIsLeft();
  return test::Finish("clip_swap_tests");
}
