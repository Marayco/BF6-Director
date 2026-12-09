#include "core/vehicle_spawner.h"

#include <windows.h>

#include <cstddef>
#include <cstring>
#include <functional>
#include <map>
#include <string>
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

// The film's: written over the level's for the call, as RunMake does (LendFields).
void WriteOurs(Spawner& s, SpawnerLoan* loan) {
  SpawnerFields ours = loan->level;
  ours.handle = 0;
  ours.key = 0x339363EC;   // an Abrams
  ours.own = 1;
  for (float& one : ours.place) one = -1.0f;
  LendFields(s.address(), ours, loan);
}

// Ours in for the Unspawn, as RunRemove does (LendFields).
void PutOursIn(Spawner& s, SpawnerLoan* loan) {
  SpawnerFields ours = loan->level;
  ours.handle = kFilmsHandle;
  LendFields(s.address(), ours, loan);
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
  WriteOurs(s, &loan);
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
  PutOursIn(s, &loan);   // ours in for the Unspawn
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
  PutOursIn(s, &loan);
  CHECK(loan.lent && !loan.quieted && loan.fields_lent);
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
  WriteOurs(s, &loan);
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
  WriteOurs(s, &loan);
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
  // Lent, but the call faulted before the film's fields went in (in the quiet): Spawn never ran, and a new
  // handle there is the game's own (its vehicle made again), never the film's.
  CHECK(MadeBeforeFault(loan, 0, kFilmsHandle) == 0);
  loan.fields_lent = true;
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
  WriteOurs(s, &loan);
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
  WriteOurs(t, &second);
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

// The level's own vehicle made again by the game: a new handle, key, living id, own-place flag and place.
constexpr uintptr_t kRespawnedHandle = 0xB000;
void TheGameMakesItsOwnAgain(Spawner& s) {
  s.at<uintptr_t>(kSpawnerHandle) = kRespawnedHandle;
  s.at<uint32_t>(kSpawnerKey) = 0x1234ABCD;
  s.at<uint32_t>(kSpawnerLiving) = 0x1234ABCD;
  s.at<uint8_t>(kSpawnerOwnPlace) = 0;
  for (int i = 0; i < 16; ++i) s.at<float>(kSpawnerPlace + 4 * i) = 100.0f + static_cast<float>(i);
}

// Found in review (2026-12-09), not seen live: the loan is lent before the quiet (so that a fault in it is
// given back), but nothing told whether the film's fields had gone in yet. The level's vehicle destroyed and
// its entry object at +0x1F0 gone, a quiet make faults inside the quiet, Spawn never having run, and is tried
// again every minute until the game makes its own vehicle again. Had that landed between the call and the
// keeper's read, the keeper would have taken the level's new vehicle for the one Spawn made (dragged it to the
// film's place, later taken it away); had it landed before the give-back, the reading kept of the level's
// handle, key, living id, own-place flag and place would have been written over it, and the level would have
// lost it. Only fields the film's went over go back, and only a handle there while they were in is the film's.
void AFaultInTheQuietLeavesTheGamesNewVehicleAlone() {
  Level level;
  Spawner& s = level.spawner;
  s.at<uintptr_t>(kSpawnerActivityRef) = Unreadable();
  SpawnerLoan loan{};
  CHECK(!LendUnderGuard(s.address(), true, &loan));
  CHECK(loan.lent && !loan.fields_lent);
  TheGameMakesItsOwnAgain(s);
  level.KeepAsBefore();
  CHECK(MadeBeforeFault(loan, 0, s.at<uintptr_t>(kSpawnerHandle)) == 0);
  CHECK(ReturnSpawner(s.address(), &loan, kReleases) == 0);
  CHECK(level.AsBefore());   // the game's new vehicle and its fields as the game wrote them
  CHECK(s.at<uintptr_t>(kSpawnerHandle) == kRespawnedHandle);
  CHECK(s.at<uint32_t>(kSpawnerLiving) == 0x1234ABCD);
  CHECK(g_freed.empty() && g_released.empty());
  CHECK(!loan.lent && !loan.fields_lent);
  // The same at a list ref's block: the refs taken before it let go, the game's fields left alone.
  Level other;
  Spawner& t = other.spawner;
  other.list[1] = Unreadable();
  SpawnerLoan second{};
  CHECK(!LendUnderGuard(t.address(), true, &second));
  TheGameMakesItsOwnAgain(t);
  other.KeepAsBefore();
  CHECK(MadeBeforeFault(second, 0, kRespawnedHandle) == 0);
  ReturnSpawner(t.address(), &second, kReleases);
  CHECK(other.AsBefore());
  CHECK(other.refs[0].count == 1);
}

// What a live vehicle spawner reads as: its table, its bus (an object of the game's) and data (a reflected
// data object), no handle or a pointer, and a list that is a vector.
VehicleSpawnerWords ASpawnersWords() {
  VehicleSpawnerWords words;
  words.entity.table = kVehicleSpawnerTable;
  words.entity.bus = 0xD8C23C000;
  words.entity.bus_table = 0x148831740;
  words.entity.data = 0x4A1B2C3D0;
  words.entity.data_table = 0x148670D38;
  words.entity.data_getter = kReflectedDataGetter;
  words.entity.data_class = 0x1492F9C80;
  words.own_read = true;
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
  words.entity.data_table = words.entity.data_getter = words.entity.data_class = 0;   // its data gone with its sub-level
  CHECK(!LooksLikeVehicleSpawner(words));
  words = ASpawnersWords();
  words.entity.bus_table = 0;   // its bus does not read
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
  words.entity.bus_table = 0x148831740;
  words.entity.data = 0x4A1B2C3D0;
  words.entity.data_table = 0x14863D6B8;
  words.entity.data_getter = kReflectedDataGetter;
  words.entity.data_class = 0x1492C7600;
  words.part_table = kFollowerPartTable;
  words.own_read = true;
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
  words.entity.bus_table = 0;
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

// The game's memory as a test has it: 8-byte words at 8-aligned addresses. Anything else does not read.
std::map<uintptr_t, uint64_t> g_memory;
bool ReadFake(uintptr_t address, void* out, size_t size) {
  auto* bytes = static_cast<uint8_t*>(out);
  for (size_t i = 0; i < size; ++i) {
    const auto word = g_memory.find((address + i) & ~uintptr_t{7});
    if (word == g_memory.end()) return false;
    bytes[i] = static_cast<uint8_t>(word->second >> (8 * ((address + i) & 7)));
  }
  return true;
}

// A vehicle spawner and a spline follower as read live on 2026-12-09 (pid 24152, the barracks; read-only):
// the objects' addresses, their tables and the words after them, the buses' table, the data objects' tables
// and ClassInfos are the game's. Where the bus and data objects stood was not written down: those four
// addresses are stand-ins.
constexpr uintptr_t kLiveSpawner = 0xDB0D9CA30;
constexpr uintptr_t kLiveFollower = 0xDB0D72510;
constexpr uintptr_t kSpawnersBus = 0xDB0D9B240, kSpawnersData = 0xDA7F21C80;     // stand-ins
constexpr uintptr_t kFollowersBus = 0xDB0D71E10, kFollowersData = 0xDA7F20A40;   // stand-ins
constexpr uint64_t kBusTable = 0x148831740;   // both buses' (slot 0 0x1434333C0)
constexpr uint64_t kSpawnersDataTable = 0x148670D38, kSpawnersDataClass = 0x1492F9C80;
constexpr uint64_t kFollowersDataTable = 0x14863D6B8, kFollowersDataClass = 0x1492C7600;

// A reflected data object: its table (slot 0 the reflected-data class getter), its ClassInfo at +8 (whose
// first word points into the image's typeinfo).
void PutData(uintptr_t data, uint64_t table, uint64_t class_info, uint64_t type_record) {
  g_memory[data] = table;
  g_memory[data + 8] = class_info;
  g_memory[table] = kReflectedDataGetter;
  g_memory[class_info] = type_record;
}

void PutLiveSpawner() {
  const uintptr_t at = kLiveSpawner;
  g_memory[at] = kVehicleSpawnerTable;
  g_memory[at + 0x08] = 0;
  g_memory[at + 0x10] = 0xDB0D9C100;
  g_memory[at + 0x18] = 0xDB0D9C180;
  g_memory[at + 0x20] = 0x37649510;
  g_memory[at + 0x28] = 0x120F;
  g_memory[at + 0x30] = 0;
  g_memory[at + 0x38] = kSpawnersBus;
  g_memory[at + 0x40] = kSpawnersData;
  g_memory[at + kSpawnerHandle] = 0;
  g_memory[at + kSpawnerList] = 0xDB0E10000;
  g_memory[at + kSpawnerList + 8] = 0xDB0E10008;
  g_memory[at + kSpawnerList + 16] = 0xDB0E10040;
  g_memory[kSpawnersBus] = kBusTable;
  g_memory[kBusTable] = 0x1434333C0;
  PutData(kSpawnersData, kSpawnersDataTable, kSpawnersDataClass, 0x14ACDAF40);
}

void PutLiveFollower() {
  const uintptr_t at = kLiveFollower;
  g_memory[at] = kSplineFollowerTable;
  g_memory[at + 0x08] = 0;
  g_memory[at + 0x10] = 0xDB0D72600;
  g_memory[at + 0x18] = 0xDB0D72680;
  g_memory[at + 0x20] = 0x37649510;
  g_memory[at + 0x28] = 0x920F;
  g_memory[at + 0x30] = kFollowersBus;
  g_memory[at + 0x38] = kFollowersData;
  g_memory[at + 0x40] = kFollowerPartTable;   // the table of a part embedded in it: a word of the image
  g_memory[at + kSplineFollowerState] = 2;    // running
  g_memory[kFollowerPartTable] = 0x1411FD000;
  g_memory[kFollowersBus] = kBusTable;
  g_memory[kBusTable] = 0x1434333C0;
  PutData(kFollowersData, kFollowersDataTable, kFollowersDataClass, 0x14ACFE9E0);
}

// Found in review (2026-12-09): a scan hit counted as a vehicle spawner or a spline follower when the two
// words after it at +0x38 and +0x40 were readable pointers, which almost any stack frame has: a copy of the
// table on a thread's stack could have been handed to Spawn or sent an event. And the follower's words were
// named wrong (bus +0x38, data +0x40). Measured live: a spawner's bus is at +0x38 and its data at +0x40; a
// follower's bus at +0x30, its data at +0x38, and +0x40 is the table of a part of its own (0x1486237B0).
// Each bus is an object of the game's (its table in the image); each data a reflected data object (its
// table in the image, slot 0 the reflected-data class getter 0x140506DE0, its ClassInfo at +8 in the image).
void ALiveSpawnerAndFollowerReadAsSuch() {
  g_memory.clear();
  PutLiveSpawner();
  PutLiveFollower();
  VehicleSpawnerWords spawner;
  CHECK(ReadVehicleSpawnerWords(kLiveSpawner, &ReadFake, &spawner));
  CHECK(spawner.entity.bus == kSpawnersBus && spawner.entity.data == kSpawnersData);
  CHECK(spawner.entity.bus_table == kBusTable);
  CHECK(spawner.entity.data_table == kSpawnersDataTable && spawner.entity.data_class == kSpawnersDataClass);
  CHECK(spawner.entity.data_getter == kReflectedDataGetter);
  CHECK(LooksLikeVehicleSpawner(spawner));
  CHECK(LooksLikeVehicleSpawnerEntity(spawner));
  SplineFollowerWords follower;
  CHECK(ReadSplineFollowerWords(kLiveFollower, &ReadFake, &follower));
  CHECK(follower.entity.bus == kFollowersBus && follower.entity.data == kFollowersData);
  CHECK(follower.part_table == kFollowerPartTable);
  CHECK(follower.entity.data_table == kFollowersDataTable && follower.entity.data_class == kFollowersDataClass);
  CHECK(follower.state == 2);
  CHECK(LooksLikeSplineFollower(follower));
  // Each table only where it is: the one read as the other is refused at once.
  VehicleSpawnerWords crossed;
  CHECK(!ReadVehicleSpawnerWords(kLiveFollower, &ReadFake, &crossed));
  SplineFollowerWords crossed_too;
  CHECK(!ReadSplineFollowerWords(kLiveSpawner, &ReadFake, &crossed_too));
}

// A copy of the table on a thread's stack: the table's word, then words that point at readable heap memory
// holding more of the same.
void ACopyOfATableOnAStackIsNeither() {
  g_memory.clear();
  constexpr uintptr_t kStack = 0x5F2E8FF6A0;
  const uint64_t heap[] = {0x23A9C4E1F30, 0x23A9C4E2000, 0x23A9C4E2D48, 0x23A9C4E3A10, 0x23A9C4E4100,
                           0x23A9C4E4F88, 0x23A9C4E5230, 0x23A9C4E6008};
  for (uint64_t one : heap) {
    for (uintptr_t k = 0; k < 0x20; k += 8) g_memory[one + k] = heap[(one / 8 + k) % 8];   // pointers to more of the same
  }
  for (const uint64_t table : {kVehicleSpawnerTable, kSplineFollowerTable}) {
    g_memory[kStack] = table;
    for (uintptr_t k = 8; k <= 0x40; k += 8) g_memory[kStack + k] = heap[k / 8 - 1];
    g_memory[kStack + kSpawnerHandle] = 0;   // the spawner's own words as a spawner's
    g_memory[kStack + kSpawnerList] = g_memory[kStack + kSpawnerList + 8] = g_memory[kStack + kSpawnerList + 16] = 0;
    VehicleSpawnerWords spawner;
    if (ReadVehicleSpawnerWords(kStack, &ReadFake, &spawner)) {
      CHECK(spawner.entity.table == kVehicleSpawnerTable);
      CHECK(!LooksLikeVehicleSpawner(spawner));
      CHECK(!LooksLikeVehicleSpawnerEntity(spawner));
    }
    SplineFollowerWords follower;
    if (ReadSplineFollowerWords(kStack, &ReadFake, &follower)) {
      CHECK(follower.entity.table == kSplineFollowerTable);
      CHECK(!LooksLikeSplineFollower(follower));
    }
  }
}

// What each part of the identity rules out, on the live words.
void EachPartOfTheIdentityCounts() {
  g_memory.clear();
  PutLiveSpawner();
  PutLiveFollower();
  VehicleSpawnerWords live;
  ReadVehicleSpawnerWords(kLiveSpawner, &ReadFake, &live);
  VehicleSpawnerWords words = live;
  words.entity.bus_table = 0;   // its bus does not read
  CHECK(!LooksLikeVehicleSpawnerEntity(words));
  words = live;
  words.entity.bus_table = 0x23A9C4E2000;   // a bus whose table is not the game's
  CHECK(!LooksLikeVehicleSpawnerEntity(words));
  words = live;
  words.entity.data_table = 0x23A9C4E2000;   // data whose table is not the game's
  CHECK(!LooksLikeVehicleSpawnerEntity(words));
  words = live;
  words.entity.data_getter = 0x1434333C0;   // an entity there, not reflected data
  CHECK(!LooksLikeVehicleSpawnerEntity(words));
  words = live;
  words.entity.data_class = 0x23A9C4E2000;   // a ClassInfo outside the image
  CHECK(!LooksLikeVehicleSpawnerEntity(words));
  words = live;
  words.entity.data_class = 0x14B277000;   // just past the image's end
  CHECK(!LooksLikeVehicleSpawnerEntity(words));
  words = live;
  words.entity.data = 0;
  CHECK(!LooksLikeVehicleSpawnerEntity(words));
  // Another mission's data class and bus table do: only where they lie is asked.
  words = live;
  words.entity.data_class = 0x1492C7600;
  words.entity.bus_table = 0x148831800;
  CHECK(LooksLikeVehicleSpawnerEntity(words));
  CHECK(LooksLikeVehicleSpawner(words));

  SplineFollowerWords follower;
  ReadSplineFollowerWords(kLiveFollower, &ReadFake, &follower);
  SplineFollowerWords other = follower;
  other.part_table = 0x23A9C4E2000;
  CHECK(!LooksLikeSplineFollower(other));
  other = follower;
  other.entity.data_getter = 0;
  CHECK(!LooksLikeSplineFollower(other));
  other = follower;
  other.own_read = false;   // its state does not read
  CHECK(!LooksLikeSplineFollower(other));
}

// Found in review (2026-12-09), not seen live: the put-back after a faulted call was gated on the whole
// spawner check, which wants a sane list at +0x190 and a 0 or plausible handle at +0x130: the very words a
// faulted follow-up was changing. Torn there, nothing of the level's would have been put back (handle, key,
// living id, place, links). The put-back asks only the entity's identity, and leaves the list to
// UnquietSpawner, which checks its shape itself; a new make or removal still wants the whole spawner.
void ATornSpawnerIsStillGivenBack() {
  g_memory.clear();
  PutLiveSpawner();
  g_memory[kLiveSpawner + kSpawnerList + 16] = 0xDB0E10000 - 8;   // capacity before its end
  VehicleSpawnerWords words;
  CHECK(ReadVehicleSpawnerWords(kLiveSpawner, &ReadFake, &words));
  CHECK(!LooksLikeVehicleSpawner(words));
  CHECK(LooksLikeVehicleSpawnerEntity(words));
  PutLiveSpawner();
  g_memory[kLiveSpawner + kSpawnerHandle] = 0xD8C250004;   // half a handle
  CHECK(ReadVehicleSpawnerWords(kLiveSpawner, &ReadFake, &words));
  CHECK(!LooksLikeVehicleSpawner(words));
  CHECK(LooksLikeVehicleSpawnerEntity(words));
  PutLiveSpawner();
  g_memory.erase(kLiveSpawner + kSpawnerList + 8);   // its list does not read
  CHECK(ReadVehicleSpawnerWords(kLiveSpawner, &ReadFake, &words));
  CHECK(!words.own_read);
  CHECK(!LooksLikeVehicleSpawner(words));
  CHECK(LooksLikeVehicleSpawnerEntity(words));
}

// And what the put-back then does with a torn list: the level's handle, fields and links go back, its list
// is left as it is (it cannot be told how much room it has) and the refs held for it are let go.
void ATornListIsLeftToTheGameAndTheRestGivenBack() {
  Level level;
  Spawner& s = level.spawner;
  SpawnerLoan loan{};
  LendSpawner(s.address(), true, &loan);
  PutOursIn(s, &loan);
  EmptyTheList(s);   // the follow-up began, then the call faulted with its capacity torn
  uintptr_t* const begin = s.at<uintptr_t*>(kSpawnerList);
  s.at<uintptr_t*>(kSpawnerList + 16) = begin - 1;
  const uint32_t cut = ReturnSpawner(s.address(), &loan, kReleases);
  CHECK((cut & kListUntouched) != 0);
  CHECK(s.at<uintptr_t>(kSpawnerHandle) == kLevelsHandle);
  CHECK(s.at<uintptr_t>(kSpawnerPushIds) == 0x1110 && s.at<uintptr_t>(kSpawnerActivityTaker) == 0x4440);
  CHECK(s.at<uintptr_t*>(kSpawnerList + 8) == begin);   // still empty: the level's refs not written in
  CHECK(level.refs[0].count == 0 && level.refs[1].count == 0);   // the list let go of them, and so did we
  CHECK(Freed(&level.refs[0]) && Freed(&level.refs[1]));
}

// What stage::CallOnServer's answer says of a call on a spawner (its error after a fault is stage.cpp's).
void HowACallOnASpawnerEnded() {
  CHECK(SpawnerCallEndOf(true, 1, "") == SpawnerCallEnd::kRan);
  CHECK(SpawnerCallEndOf(true, 0, "") == SpawnerCallEnd::kRefused);   // the spawner was no longer one
  CHECK(SpawnerCallEndOf(false, 0, "the game's code faulted (0xC0000005) and was stopped") == SpawnerCallEnd::kFaulted);
  CHECK(SpawnerCallEndOf(false, 0, "no call point") == SpawnerCallEnd::kNotRun);
  CHECK(SpawnerCallEndOf(false, 0, "the plugin is leaving") == SpawnerCallEnd::kNotRun);
}

// The game as the keeper's make and removal reach it, on a spawner of plain memory: the call runs as far as
// `fault_at` says (as RunMake and RunRemove would before the game's code faulted), and each step is told.
struct Port {
  Level level;
  SpawnerLoan loan{};
  uintptr_t taken = 0;   // the call's own record of the handle Spawn left (MakeOrder::handle)
  std::vector<std::string> steps;
  SpawnerPort port;
  explicit Port(std::function<SpawnerCallEnd(Port&, std::string*)> run) {
    port.call = [this, run](std::string* error) {
      steps.push_back("call");
      return run(*this, error);
    };
    port.handle_now = [this] {
      steps.push_back("handle");
      return level.spawner.at<uintptr_t>(kSpawnerHandle);
    };
    port.give_back = [this](SpawnerLoan* given) {
      steps.push_back("give back");
      ReturnSpawner(level.spawner.address(), given, kReleases);
    };
  }
};

const char* const kFaultText = "the game's code faulted (0xC0000005) and was stopped";

// Found in review (2026-12-09): the first round's tests pinned the core helpers but not the keeper's use of
// them. Its removal's fault branch could have gone back to writing the four plain links alone, or its make
// put the level's back before reading what Spawn had made, with every test still green. The flow is core's
// now (RemoveOnLentSpawner, MakeOnLentSpawner), the game reached through a port: after a faulted removal
// everything is given back.
void AFaultedRemovalIsGivenBackWhole() {
  Port game([](Port& p, std::string* error) {
    Spawner& s = p.level.spawner;
    LendSpawner(s.address(), true, &p.loan);
    PutOursIn(s, &p.loan);                            // ours in for the Unspawn
    EmptyTheList(s);                                  // its follow-up begins...
    s.at<uintptr_t>(kSpawnerHandle) = 0;
    s.at<uint64_t>(kSpawnerClientId) = 0;
    *error = kFaultText;                              // ... and faults
    return SpawnerCallEnd::kFaulted;
  });
  std::string error;
  CHECK(RemoveOnLentSpawner(game.port, &game.loan, &error) == SpawnerCallEnd::kFaulted);
  CHECK(game.level.AsBefore());
  CHECK(game.level.spawner.at<uintptr_t>(kSpawnerHandle) == kLevelsHandle);
  CHECK(game.level.RefsAsBefore());
  CHECK(!game.loan.lent);
  CHECK(error == kFaultText);
  CHECK((game.steps == std::vector<std::string>{"call", "give back"}));

  // One that ran, or did not run at all, has nothing to give back (RunRemove gives its own back).
  for (SpawnerCallEnd end : {SpawnerCallEnd::kRan, SpawnerCallEnd::kNotRun, SpawnerCallEnd::kRefused}) {
    Port other([end](Port&, std::string*) { return end; });
    CHECK(RemoveOnLentSpawner(other.port, &other.loan, &error) == end);
    CHECK((other.steps == std::vector<std::string>{"call"}));
  }
}

// After a faulted make the handle is read BEFORE the level's goes back over it, and the vehicle Spawn had
// made is kept.
void AFaultedMakeKeepsWhatItMadeThroughThePort() {
  Port game([](Port& p, std::string* error) {
    Spawner& s = p.level.spawner;
    LendSpawner(s.address(), true, &p.loan);
    WriteOurs(s, &p.loan);
    s.at<uintptr_t>(kSpawnerHandle) = kFilmsHandle;   // Spawn made it, then its follow-up faulted
    EmptyTheList(s);
    *error = kFaultText;
    return SpawnerCallEnd::kFaulted;
  });
  uintptr_t made = 0;
  std::string error;
  CHECK(MakeOnLentSpawner(game.port, &game.loan, &game.taken, &made, &error) == SpawnerCallEnd::kFaulted);
  CHECK(made == kFilmsHandle);
  CHECK((game.steps == std::vector<std::string>{"call", "handle", "give back"}));
  CHECK(game.level.AsBefore());
  CHECK(game.level.RefsAsBefore());

  // One that ran gives the handle it took; one that refused or did not run, none; neither gives back.
  Port ran([](Port& p, std::string*) {
    p.taken = kFilmsHandle;
    return SpawnerCallEnd::kRan;
  });
  CHECK(MakeOnLentSpawner(ran.port, &ran.loan, &ran.taken, &made, &error) == SpawnerCallEnd::kRan);
  CHECK(made == kFilmsHandle);
  CHECK((ran.steps == std::vector<std::string>{"call"}));
  for (SpawnerCallEnd end : {SpawnerCallEnd::kNotRun, SpawnerCallEnd::kRefused}) {
    Port other([end](Port&, std::string*) { return end; });
    CHECK(MakeOnLentSpawner(other.port, &other.loan, &other.taken, &made, &error) == end);
    CHECK(made == 0);
    CHECK((other.steps == std::vector<std::string>{"call"}));
  }
  // One that faulted before Spawn made anything keeps nothing, and still gives the level's back.
  Port early([](Port& p, std::string* error) {
    LendSpawner(p.level.spawner.address(), true, &p.loan);
    WriteOurs(p.level.spawner, &p.loan);
    *error = kFaultText;
    return SpawnerCallEnd::kFaulted;
  });
  CHECK(MakeOnLentSpawner(early.port, &early.loan, &early.taken, &made, &error) == SpawnerCallEnd::kFaulted);
  CHECK(made == 0);
  CHECK(early.level.AsBefore());
}

// The keeper's make as the review found it could go wrong (AFaultInTheQuietLeavesTheGamesNewVehicleAlone): it
// faults in the quiet at the entry object of a vehicle the level lost, and the game makes its own again before
// the keeper reads the spawner. Nothing is the film's, and the game's new vehicle stays the level's.
void AMakeThatFaultedInTheQuietAdoptsNothing() {
  Port game([](Port& p, std::string* error) {
    Spawner& s = p.level.spawner;
    s.at<uintptr_t>(kSpawnerActivityRef) = Unreadable();
    if (LendUnderGuard(s.address(), true, &p.loan)) return SpawnerCallEnd::kRan;   // never: it faults
    *error = kFaultText;
    TheGameMakesItsOwnAgain(s);
    p.level.KeepAsBefore();
    return SpawnerCallEnd::kFaulted;
  });
  uintptr_t made = 0;
  std::string error;
  CHECK(MakeOnLentSpawner(game.port, &game.loan, &game.taken, &made, &error) == SpawnerCallEnd::kFaulted);
  CHECK(made == 0);
  CHECK((game.steps == std::vector<std::string>{"call", "handle", "give back"}));
  CHECK(game.level.AsBefore());
  CHECK(game.level.spawner.at<uintptr_t>(kSpawnerHandle) == kRespawnedHandle);
  CHECK(!game.loan.lent);
}

// What the keeper writes from its own thread when the give-back could not run on the server's
// (PutBackAfterFault): a test's memory, every write told.
std::vector<std::pair<uintptr_t, size_t>> g_writes;
bool g_writes_fail = false;
bool WriteFake(uintptr_t address, const void* in, size_t size) {
  g_writes.push_back({address, size});
  if (g_writes_fail) return false;
  std::memcpy(reinterpret_cast<void*>(address), in, size);
  return true;
}

// Found in review (2026-12-09), not seen live, the keeper's own put-back: as ReturnSpawner, it wrote the reading
// kept of the level's fields whether or not the film's had gone in, over a vehicle the game had made again
// since. Only fields the film's went over are written back, and the links only when the quiet cut them.
void APlainGiveBackWritesOnlyWhatTheFilmChanged() {
  // A fault in the quiet: nothing of the film's went in, the game made its own again. Nothing is written.
  Level level;
  Spawner& s = level.spawner;
  s.at<uintptr_t>(kSpawnerActivityRef) = Unreadable();
  SpawnerLoan loan{};
  CHECK(!LendUnderGuard(s.address(), true, &loan));
  TheGameMakesItsOwnAgain(s);
  level.KeepAsBefore();
  g_writes.clear();
  PlainGiveBack back = GiveBackPlainly(s.address(), &loan, &WriteFake);
  CHECK(!back.fields && !back.links && back.written);
  CHECK(g_writes.empty());
  CHECK(level.AsBefore());
  CHECK(!loan.lent && !loan.fields_lent);

  // A make that faulted with the film's in and the links cut: the level's fields and links back, nothing else
  // (the list and the entry object are the game's code to put right).
  Level made;
  Spawner& m = made.spawner;
  SpawnerLoan second{};
  LendSpawner(m.address(), true, &second);
  WriteOurs(m, &second);
  m.at<uintptr_t>(kSpawnerHandle) = kFilmsHandle;
  g_writes.clear();
  back = GiveBackPlainly(m.address(), &second, &WriteFake);
  CHECK(back.fields && back.links && back.written);
  CHECK(m.at<uintptr_t>(kSpawnerHandle) == kLevelsHandle && m.at<uint32_t>(kSpawnerKey) == 0xC309770C);
  CHECK(m.at<float>(kSpawnerPlace) == 1.0f && m.at<float>(kSpawnerPlace + 60) == 16.0f);
  CHECK(m.at<uintptr_t>(kSpawnerPushIds) == 0x1110 && m.at<uintptr_t>(kSpawnerActivityTaker) == 0x4440);
  CHECK(g_writes.size() == 6);
  CHECK(!second.lent && !second.fields_lent);

  // A loud removal that faulted: its fields back, no links (none were cut).
  Level loud;
  Spawner& l = loud.spawner;
  SpawnerLoan third{};
  LendSpawner(l.address(), false, &third);
  PutOursIn(l, &third);
  g_writes.clear();
  back = GiveBackPlainly(l.address(), &third, &WriteFake);
  CHECK(back.fields && !back.links && back.written);
  CHECK(g_writes.size() == 5);
  CHECK(loud.AsBefore());

  // A write that does not go through is told.
  Level torn;
  SpawnerLoan fourth{};
  LendSpawner(torn.spawner.address(), false, &fourth);
  PutOursIn(torn.spawner, &fourth);
  g_writes_fail = true;
  back = GiveBackPlainly(torn.spawner.address(), &fourth, &WriteFake);
  g_writes_fail = false;
  CHECK(back.fields && !back.written);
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
  AFaultInTheQuietLeavesTheGamesNewVehicleAlone();
  AScanHitIsASpawnerOnlyWhenWhatFollowsReadsAsOne();
  AScanHitIsAFollowerOnlyWhenWhatFollowsReadsAsOne();
  ASpawnerTheScanMissedStaysKnown();
  ALiveSpawnerAndFollowerReadAsSuch();
  ACopyOfATableOnAStackIsNeither();
  EachPartOfTheIdentityCounts();
  ATornSpawnerIsStillGivenBack();
  ATornListIsLeftToTheGameAndTheRestGivenBack();
  HowACallOnASpawnerEnded();
  AFaultedRemovalIsGivenBackWhole();
  AFaultedMakeKeepsWhatItMadeThroughThePort();
  AMakeThatFaultedInTheQuietAdoptsNothing();
  APlainGiveBackWritesOnlyWhatTheFilmChanged();
  return test::Finish("vehicle_spawner_tests");
}
