#include "core/vehicle_spawner.h"

#include <windows.h>

#include <cstddef>
#include <cstring>
#include <vector>

#include "check.h"

using namespace bf6d;

namespace {

// A ref block of the spawner's list: its count at +8. One ref is the list's.
struct Block {
  uint64_t head = 0;
  volatile long count = 1;
};
static_assert(offsetof(Block, count) == 8, "a block's count is at +8");

// An activity entry's object: its count at +0x10, its flags at +0x14.
struct Entry {
  uint64_t a = 0, b = 0;
  volatile long count = 1;
  uint16_t flags = 0;
};
static_assert(offsetof(Entry, count) == 0x10 && offsetof(Entry, flags) == 0x14, "an entry's count and flags");

std::vector<uintptr_t> g_freed;
std::vector<uintptr_t> g_released;
void ReleaseRef(uintptr_t object) {
  g_released.push_back(object);
  --reinterpret_cast<Entry*>(object)->count;
}
void FreeBlock(uintptr_t block) { g_freed.push_back(block); }
const SpawnerReleases kReleases{&ReleaseRef, &FreeBlock};

void Forget() {
  g_freed.clear();
  g_released.clear();
}

bool Freed(const void* block) {
  for (uintptr_t one : g_freed) {
    if (one == reinterpret_cast<uintptr_t>(block)) return true;
  }
  return false;
}

// A spawner of plain memory.
struct Spawner {
  alignas(16) uint8_t bytes[0x260] = {};
  uintptr_t address() const { return reinterpret_cast<uintptr_t>(bytes); }
  template <typename T>
  T& at(uintptr_t offset) {
    return *reinterpret_cast<T*>(bytes + offset);
  }
};

constexpr uintptr_t kLevelsHandle = 0x7000;   // never followed: the code only keeps and writes it
constexpr uintptr_t kFilmsHandle = 0x9000;

// The level's spawner as the Prologue's barracks had it: its own vehicle, two refs in its list, an
// entry object, its links connected.
struct Level {
  Spawner spawner;
  Block refs[2];
  uintptr_t list[8] = {};
  Entry entry;
  uint8_t before[sizeof(Spawner::bytes)] = {};

  explicit Level(bool with_list = true) {
    Spawner& s = spawner;
    s.at<uintptr_t>(kSpawnerHandle) = kLevelsHandle;
    s.at<uint32_t>(kSpawnerKey) = 0xC309770C;
    s.at<uint32_t>(kSpawnerLiving) = 0xC309770C;
    s.at<uint8_t>(kSpawnerOwnPlace) = 1;
    for (int i = 0; i < 16; ++i) s.at<float>(kSpawnerPlace + 4 * i) = static_cast<float>(i + 1);
    if (with_list) {
      list[0] = reinterpret_cast<uintptr_t>(&refs[0]);
      list[1] = reinterpret_cast<uintptr_t>(&refs[1]);
      s.at<uintptr_t*>(kSpawnerList) = list;
      s.at<uintptr_t*>(kSpawnerList + 8) = list + 2;
      s.at<uintptr_t*>(kSpawnerList + 16) = list + 8;
    }
    s.at<uint32_t>(kSpawnerListState) = 7;
    s.at<uintptr_t>(kSpawnerPushIds) = 0x1110;
    s.at<uintptr_t>(kSpawnerPushValue) = 0x2220;
    s.at<uintptr_t>(kSpawnerActivity) = 0x3330;
    s.at<uintptr_t>(kSpawnerActivityTaker) = 0x4440;
    s.at<uintptr_t>(kSpawnerActivityRef) = reinterpret_cast<uintptr_t>(&entry);
    s.at<uint64_t>(kSpawnerClientId) = 0x55;
    s.at<uint32_t>(kSpawnerTeam) = 2;
    s.at<uint8_t>(kSpawnerFlag) = 1;
    s.at<uint64_t>(kSpawnerTimer) = 0x66;
    KeepAsBefore();
    Forget();
  }
  // What the spawner is to be given back as.
  void KeepAsBefore() { std::memcpy(before, spawner.bytes, sizeof(before)); }
  bool AsBefore() const { return std::memcmp(before, spawner.bytes, sizeof(before)) == 0; }
  bool RefsAsBefore() const { return refs[0].count == 1 && refs[1].count == 1 && entry.count == 1 && !Freed(&refs[0]) && !Freed(&refs[1]); }
};

// The film's: written over the level's for the call, as RunMake does.
void WriteOurs(Spawner& s) {
  s.at<uintptr_t>(kSpawnerHandle) = 0;
  s.at<uint32_t>(kSpawnerKey) = 0x339363EC;   // an Abrams
  s.at<uint8_t>(kSpawnerOwnPlace) = 1;
  for (int i = 0; i < 16; ++i) s.at<float>(kSpawnerPlace + 4 * i) = -1.0f;
}

// What the game's follow-up does to the list as it starts (section 8): every ref let go, so the list
// is empty. A list never made stays so.
void EmptyTheList(Spawner& s) {
  auto* begin = s.at<uintptr_t*>(kSpawnerList);
  auto* end = s.at<uintptr_t*>(kSpawnerList + 8);
  for (uintptr_t* at = begin; at && at < end; ++at) {
    auto* block = reinterpret_cast<Block*>(*at);
    if (--block->count == 0) FreeBlock(*at);
  }
  s.at<uintptr_t*>(kSpawnerList + 8) = begin;
}

// And then: the new vehicle's ref put in (a buffer made for it when there was none), the entry object
// swapped for the new vehicle's, the client's id and the spawn's team, flag and timer set.
void FinishTheFollowUp(Spawner& s, Block* made, Entry* made_entry, uintptr_t* buffer) {
  if (!s.at<uintptr_t*>(kSpawnerList)) {
    s.at<uintptr_t*>(kSpawnerList) = buffer;
    s.at<uintptr_t*>(kSpawnerList + 8) = buffer;
    s.at<uintptr_t*>(kSpawnerList + 16) = buffer + 4;
  }
  auto*& end = s.at<uintptr_t*>(kSpawnerList + 8);
  *end++ = reinterpret_cast<uintptr_t>(made);
  s.at<uint32_t>(kSpawnerListState) = 9;
  ReleaseRef(s.at<uintptr_t>(kSpawnerActivityRef));
  s.at<uintptr_t>(kSpawnerActivityRef) = reinterpret_cast<uintptr_t>(made_entry);
  s.at<uint64_t>(kSpawnerClientId) = 0x77;
  s.at<uint32_t>(kSpawnerTeam) = 1;
  s.at<uint8_t>(kSpawnerFlag) = 0;
  s.at<uint64_t>(kSpawnerTimer) = 0;
}

// A quiet make that ran through: the level's fields and links are back byte for byte, its refs as they
// were, and what the follow-up took for the new vehicle let go.
void AQuietMakeGivesTheLevelEverythingBack() {
  Level level;
  Spawner& s = level.spawner;
  SpawnerLoan loan{};
  LendSpawner(s.address(), true, &loan);
  CHECK(loan.lent);
  WriteOurs(s);
  s.at<uintptr_t>(kSpawnerHandle) = kFilmsHandle;   // Spawn made it
  Block made;
  Entry made_entry;
  uintptr_t buffer[4] = {};
  EmptyTheList(s);
  FinishTheFollowUp(s, &made, &made_entry, buffer);
  const uint32_t cut = ReturnSpawner(s.address(), &loan, kReleases);
  CHECK(level.AsBefore());
  CHECK(level.RefsAsBefore());
  CHECK(made.count == 0 && Freed(&made));
  CHECK(made_entry.count == 0);
  CHECK((cut & kCutList) != 0);
  CHECK((cut & kCutActivityRef) != 0);
  CHECK((cut & kCutClientId) != 0);
  CHECK((cut & kListUntouched) == 0);
  CHECK(!loan.lent);
}

// Found in review (2026-12-09), not seen live: had Unspawn faulted on a quiet removal, the keeper put back
// only the four plain links: the spawner would have kept the film's vehicle's handle at +0x130 for good
// (the level's own lost), its list, state, entry object, client id, team, flag and timer as the follow-up
// left them, and the refs held for the call never let go. The call's own record of what it kept (the
// loan) puts everything back.
void AFaultedRemovalGivesTheSpawnerBack() {
  Level level;
  Spawner& s = level.spawner;
  SpawnerLoan loan{};
  LendSpawner(s.address(), true, &loan);
  s.at<uintptr_t>(kSpawnerHandle) = kFilmsHandle;   // ours in for the Unspawn
  // Unspawn's follow-up starts: the list emptied, the handle let go, the client's id cleared... and the
  // game's code faults there.
  EmptyTheList(s);
  s.at<uintptr_t>(kSpawnerHandle) = 0;
  s.at<uint64_t>(kSpawnerClientId) = 0;
  s.at<uint64_t>(kSpawnerTimer) = 0x99;
  CHECK(loan.lent);   // the keeper reads this after the fault
  ReturnSpawner(s.address(), &loan, kReleases);
  CHECK(level.AsBefore());
  CHECK(s.at<uintptr_t>(kSpawnerHandle) == kLevelsHandle);
  CHECK(level.RefsAsBefore());
  CHECK(g_freed.empty());
  CHECK(!loan.lent);
}

// The same for a removal the level hears of (quiet off): its own fields come back.
void AFaultedLoudRemovalGivesTheHandleBack() {
  Level level;
  Spawner& s = level.spawner;
  SpawnerLoan loan{};
  LendSpawner(s.address(), false, &loan);
  s.at<uintptr_t>(kSpawnerHandle) = kFilmsHandle;
  CHECK(loan.lent && !loan.quieted);
  ReturnSpawner(s.address(), &loan, kReleases);
  CHECK(level.AsBefore());
  CHECK(level.RefsAsBefore());
}

// A loan given back once is not given back again: a fault in the game's release code part-way through
// must not have refs let go twice.
void ALoanIsGivenBackOnce() {
  Level level;
  Spawner& s = level.spawner;
  SpawnerLoan loan{};
  LendSpawner(s.address(), true, &loan);
  WriteOurs(s);
  ReturnSpawner(s.address(), &loan, kReleases);
  CHECK(!loan.lent);
  const size_t released = g_released.size();
  CHECK(ReturnSpawner(s.address(), &loan, kReleases) == 0);
  CHECK(g_released.size() == released);
  CHECK(level.RefsAsBefore());
  // Nothing lent, nothing to give back.
  SpawnerLoan none{};
  CHECK(!none.lent);
}

// Found in review (2026-12-09), not seen live: a make that faulted after Spawn had made its vehicle wrote
// the level's handle back over the new one: the vehicle would have stayed in the level with nobody to
// take it away, and the keeper made another 60 s later. The vehicle is read off the spawner before it is
// put back, and kept.
void AFaultedMakeKeepsTheVehicleItMade() {
  Level level;
  Spawner& s = level.spawner;
  SpawnerLoan loan{};
  LendSpawner(s.address(), true, &loan);
  WriteOurs(s);
  // Spawn makes it and its follow-up runs part-way, then faults.
  s.at<uintptr_t>(kSpawnerHandle) = kFilmsHandle;
  Block made;
  Entry made_entry;
  uintptr_t buffer[4] = {};
  EmptyTheList(s);
  FinishTheFollowUp(s, &made, &made_entry, buffer);
  const uintptr_t handle_now = s.at<uintptr_t>(kSpawnerHandle);
  CHECK(MadeBeforeFault(loan, 0, handle_now) == kFilmsHandle);
  ReturnSpawner(s.address(), &loan, kReleases);
  CHECK(level.AsBefore());
  CHECK(level.RefsAsBefore());
  CHECK(Freed(&made) && made_entry.count == 0);
}

// What counts as made before a fault.
void WhatAFaultedMakeMade() {
  SpawnerLoan loan{};
  loan.level.handle = kLevelsHandle;
  // Not lent: the call stopped before the film's were written (or after the level's were back).
  CHECK(MadeBeforeFault(loan, 0, kFilmsHandle) == 0);
  // The call took the handle after Spawn returned: that is it, whatever the spawner holds now.
  CHECK(MadeBeforeFault(loan, kFilmsHandle, kLevelsHandle) == kFilmsHandle);
  loan.lent = true;
  CHECK(MadeBeforeFault(loan, 0, kFilmsHandle) == kFilmsHandle);
  CHECK(MadeBeforeFault(loan, 0, 0) == 0);                // Spawn had not made it: ours (0) still there
  CHECK(MadeBeforeFault(loan, 0, kLevelsHandle) == 0);    // the level's own
  loan.level.handle = 0;
  CHECK(MadeBeforeFault(loan, 0, 0) == 0);
  CHECK(MadeBeforeFault(loan, 0, kFilmsHandle) == kFilmsHandle);
}

// Found in review (2026-12-09), not seen live: a quiet make on a spawner whose list was never made (begin
// and end null) would have left the film's vehicle in the level's list for good: the list counted as
// broken and was left to the game, but the follow-up made a buffer and put the new vehicle's ref in. A
// list never made is an empty one: the ref the follow-up put in is let go, and the list is empty again.
void AListNeverMadeIsEmptyAgainAfterAQuietMake() {
  Level level(false);
  Spawner& s = level.spawner;
  SpawnerLoan loan{};
  LendSpawner(s.address(), true, &loan);
  CHECK(loan.quiet.list_kept);
  CHECK(loan.quiet.list_count == 0);
  WriteOurs(s);
  s.at<uintptr_t>(kSpawnerHandle) = kFilmsHandle;
  Block made;
  Entry made_entry;
  uintptr_t buffer[4] = {};
  EmptyTheList(s);
  FinishTheFollowUp(s, &made, &made_entry, buffer);
  const uint32_t cut = ReturnSpawner(s.address(), &loan, kReleases);
  CHECK(made.count == 0 && Freed(&made));
  CHECK(s.at<uintptr_t*>(kSpawnerList + 8) == s.at<uintptr_t*>(kSpawnerList));   // empty
  CHECK((cut & kCutList) != 0);
  CHECK((cut & kListUntouched) == 0);
  // And one that faulted before the follow-up made a buffer: nothing to let go, still never made.
  Level other(false);
  Spawner& t = other.spawner;
  SpawnerLoan second{};
  LendSpawner(t.address(), true, &second);
  WriteOurs(t);
  const uint32_t untouched = ReturnSpawner(t.address(), &second, kReleases);
  CHECK(other.AsBefore());
  CHECK(g_freed.empty());
  CHECK((untouched & kListUntouched) == 0);
}

// A list too long to keep is still left to the game, its refs let go.
void AListTooLongIsLeftToTheGame() {
  Level level;
  Spawner& s = level.spawner;
  std::vector<uintptr_t> many(kSpawnerListMost + 1, 0);
  s.at<uintptr_t*>(kSpawnerList) = many.data();
  s.at<uintptr_t*>(kSpawnerList + 8) = many.data() + many.size();
  s.at<uintptr_t*>(kSpawnerList + 16) = many.data() + many.size();
  SpawnerLoan loan{};
  LendSpawner(s.address(), true, &loan);
  CHECK(!loan.quiet.list_kept);
  CHECK((ReturnSpawner(s.address(), &loan, kReleases) & kListUntouched) != 0);
}

// Lends the spawner as RunMake and RunRemove do on the game's server thread, under a guard like that call's
// (stage::CallOnServer): false when memory faulted part-way. The guard runs no destructors, and the call
// stops where it faulted. No C++ objects here (__try).
bool LendUnderGuard(uintptr_t spawner, bool quiet, SpawnerLoan* loan) {
  __try {
    LendSpawner(spawner, quiet, loan);
    return true;
  } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
    return false;
  }
}

// Memory that neither reads nor writes: an object freed under the spawner.
uintptr_t Unreadable() {
  static void* const page = VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS);
  return reinterpret_cast<uintptr_t>(page);
}

// Found in review (2026-12-09), not seen live: the quiet cut the spawner's four links before it took a ref
// on the entry object at +0x1F0, and the loan was marked lent only once the quiet was over. An entry object
// freed under the spawner (the AI activity-entry trouble the quiet works around) would have faulted the call
// there with the links cut and nothing lent: nobody put them back, and the list's refs taken for the call
// were never let go. Every ref is taken first and the links cut last, the loan is lent before the first
// write, and a loan whose quiet stopped part-way lets go of what it held and leaves the rest as it was.
void AFaultAtTheEntryObjectLeavesTheLevelsLinks() {
  Level level;
  Spawner& s = level.spawner;
  s.at<uintptr_t>(kSpawnerActivityRef) = Unreadable();
  level.KeepAsBefore();
  SpawnerLoan loan{};
  CHECK(!LendUnderGuard(s.address(), true, &loan));
  CHECK(loan.lent);   // the keeper reads this after the fault
  ReturnSpawner(s.address(), &loan, kReleases);
  CHECK(level.AsBefore());
  CHECK(s.at<uintptr_t>(kSpawnerPushIds) == 0x1110 && s.at<uintptr_t>(kSpawnerPushValue) == 0x2220 &&
        s.at<uintptr_t>(kSpawnerActivity) == 0x3330 && s.at<uintptr_t>(kSpawnerActivityTaker) == 0x4440);
  CHECK(level.refs[0].count == 1 && level.refs[1].count == 1);
  CHECK(g_freed.empty() && g_released.empty());   // nothing of the entry object's was touched
  CHECK(!loan.lent);
}

// The same for a list ref whose block was freed under the spawner: the refs taken before it are let go,
// and nothing else.
void AFaultAtAListRefLetsGoOfThoseTaken() {
  Level level;
  Spawner& s = level.spawner;
  level.list[1] = Unreadable();
  level.KeepAsBefore();
  SpawnerLoan loan{};
  CHECK(!LendUnderGuard(s.address(), true, &loan));
  CHECK(loan.lent);
  ReturnSpawner(s.address(), &loan, kReleases);
  CHECK(level.AsBefore());
  CHECK(level.refs[0].count == 1);
  CHECK(level.entry.count == 1);
  CHECK(g_freed.empty() && g_released.empty());
}

// What a live vehicle spawner reads as: its table, its bus and data pointers to memory that reads, no
// handle or a pointer, and a list that is a vector.
VehicleSpawnerWords ASpawnersWords() {
  VehicleSpawnerWords words;
  words.entity.table = kVehicleSpawnerTable;
  words.entity.bus = 0xD8C23C000;
  words.entity.data = 0x4A1B2C3D0;
  words.entity.bus_reads = true;
  words.entity.data_reads = true;
  words.handle = 0;
  words.list[0] = 0xD8C240000;
  words.list[1] = 0xD8C240008;
  words.list[2] = 0xD8C240040;
  return words;
}

// Found in review (2026-12-09), not seen live: the scan took any 8-aligned word that held the spawner's or
// the follower's table for an entity of the level's (a hit IS a word that holds the value), and the keeper
// checked only that word: a copy on a thread's stack, or a spawner's memory with its table left and the
// rest gone, could have been handed to Spawn or sent an event. What follows the table must read as the
// entity's own.
void AScanHitIsASpawnerOnlyWhenWhatFollowsReadsAsOne() {
  CHECK(LooksLikeVehicleSpawner(ASpawnersWords()));
  VehicleSpawnerWords words = ASpawnersWords();
  words.handle = 0xD8C250010;   // with a vehicle
  CHECK(LooksLikeVehicleSpawner(words));
  words = ASpawnersWords();
  words.list[0] = words.list[1] = words.list[2] = 0;   // a list never made
  CHECK(LooksLikeVehicleSpawner(words));

  words = ASpawnersWords();
  words.entity.table = kSplineFollowerTable;
  CHECK(!LooksLikeVehicleSpawner(words));
  words = ASpawnersWords();
  words.entity.bus = 0;
  CHECK(!LooksLikeVehicleSpawner(words));
  words = ASpawnersWords();
  words.entity.data = 0x3F800000F;   // not aligned
  CHECK(!LooksLikeVehicleSpawner(words));
  words = ASpawnersWords();
  words.entity.data_reads = false;   // its data gone with its sub-level
  CHECK(!LooksLikeVehicleSpawner(words));
  words = ASpawnersWords();
  words.entity.bus_reads = false;
  CHECK(!LooksLikeVehicleSpawner(words));
  words = ASpawnersWords();
  words.handle = 0xFFFFF80000001000ull;   // not a user-mode address
  CHECK(!LooksLikeVehicleSpawner(words));
  words.handle = 0xD8C250004;   // not aligned
  CHECK(!LooksLikeVehicleSpawner(words));
  words = ASpawnersWords();
  words.list[1] = words.list[0] - 8;   // ends before it begins
  CHECK(!LooksLikeVehicleSpawner(words));
  words = ASpawnersWords();
  words.list[2] = words.list[1] - 8;   // holds more than it has room for
  CHECK(!LooksLikeVehicleSpawner(words));
  words = ASpawnersWords();
  words.list[1] = words.list[0] + 4;   // half a ref
  CHECK(!LooksLikeVehicleSpawner(words));
  words = ASpawnersWords();
  words.list[0] = 0;   // no buffer, yet an end
  CHECK(!LooksLikeVehicleSpawner(words));
  words = ASpawnersWords();
  words.list[2] = words.list[0] + 8ull * (1u << 20);   // room for a million refs
  CHECK(!LooksLikeVehicleSpawner(words));
}

void AScanHitIsAFollowerOnlyWhenWhatFollowsReadsAsOne() {
  SplineFollowerWords words;
  words.entity.table = kSplineFollowerTable;
  words.entity.bus = 0xD8C23C000;
  words.entity.data = 0x4A1B2C3D0;
  words.entity.bus_reads = words.entity.data_reads = true;
  for (uint32_t state = 0; state <= 4; ++state) {
    words.state = state;
    CHECK(LooksLikeSplineFollower(words));
  }
  words.state = 5;
  CHECK(!LooksLikeSplineFollower(words));
  words.state = 0x3F800000;
  CHECK(!LooksLikeSplineFollower(words));
  words.state = 2;
  words.entity.table = kVehicleSpawnerTable;
  CHECK(!LooksLikeSplineFollower(words));
  words.entity.table = kSplineFollowerTable;
  words.entity.data = 0;
  CHECK(!LooksLikeSplineFollower(words));
  words.entity.data = 0x4A1B2C3D0;
  words.entity.bus_reads = false;
  CHECK(!LooksLikeSplineFollower(words));
}

// Found in review (2026-12-09), not seen live: each scan replaced the vehicle spawners and followers it
// knew with those it found, and a scan reads only memory the game has in use: one that missed the level's
// only vehicle spawner would have left the keeper with none ("no vehicle spawner", 30 s), and a removal
// without it the vehicle in the level. One known before that still reads as one stays known; the scan's
// own come first.
void ASpawnerTheScanMissedStaysKnown() {
  const std::vector<uintptr_t> merged = MergeScanned({0x30, 0x10, 0x10}, {0x20, 0x10});
  CHECK((merged == std::vector<uintptr_t>{0x10, 0x30, 0x20}));
  CHECK((MergeScanned({}, {0x20, 0x20}) == std::vector<uintptr_t>{0x20}));
  CHECK((MergeScanned({0x40}, {}) == std::vector<uintptr_t>{0x40}));
  CHECK(MergeScanned({0, 0x40}, {0}).size() == 1);   // never a null
}

}  // namespace

int main() {
  AQuietMakeGivesTheLevelEverythingBack();
  AFaultedRemovalGivesTheSpawnerBack();
  AFaultedLoudRemovalGivesTheHandleBack();
  ALoanIsGivenBackOnce();
  AFaultedMakeKeepsTheVehicleItMade();
  WhatAFaultedMakeMade();
  AListNeverMadeIsEmptyAgainAfterAQuietMake();
  AListTooLongIsLeftToTheGame();
  AFaultAtTheEntryObjectLeavesTheLevelsLinks();
  AFaultAtAListRefLetsGoOfThoseTaken();
  AScanHitIsASpawnerOnlyWhenWhatFollowsReadsAsOne();
  AScanHitIsAFollowerOnlyWhenWhatFollowsReadsAsOne();
  ASpawnerTheScanMissedStaysKnown();
  return test::Finish("vehicle_spawner_tests");
}
