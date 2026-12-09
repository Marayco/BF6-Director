#include "core/vehicle_spawner.h"

#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <cstring>

#include "core/vehicle_kinds.h"

namespace bf6d {
namespace {

template <typename T>
T& At(uintptr_t object, uintptr_t offset) {
  return *reinterpret_cast<T*>(object + offset);
}

bool Counted(uintptr_t object) { return object && (At<uint16_t>(object, 0x14) & 0x2000) == 0; }

void LetGoOfBlock(uintptr_t block, const SpawnerReleases& releases) {
  if (block && _InterlockedExchangeAdd(reinterpret_cast<volatile long*>(block + 8), -1) == 1) releases.free_block(block);
}

// A record of how far a call came is in memory before the next step that may fault: the compiler may not
// hold it back past it (the guard that stops the call is no C++ exception it knows of).
void Recorded() { std::atomic_signal_fence(std::memory_order_seq_cst); }

}  // namespace

void ReadSpawnerFields(uintptr_t spawner, SpawnerFields* out) {
  out->handle = At<uintptr_t>(spawner, kSpawnerHandle);
  out->key = At<uint32_t>(spawner, kSpawnerKey);
  out->living = At<uint32_t>(spawner, kSpawnerLiving);
  out->own = At<uint8_t>(spawner, kSpawnerOwnPlace);
  std::memcpy(out->place, reinterpret_cast<void*>(spawner + kSpawnerPlace), sizeof(out->place));
}

namespace {

// Only through the loan (LendFields, ReturnSpawner, GiveBackPlainly): the fields given back are the
// level's only once the film's went in, so a write of the film's anywhere else would stay on the
// level's spawner (2026-12-09 review of fields_lent).
void WriteSpawnerFields(uintptr_t spawner, const SpawnerFields& fields) {
  At<uintptr_t>(spawner, kSpawnerHandle) = fields.handle;
  At<uint32_t>(spawner, kSpawnerKey) = fields.key;
  At<uint32_t>(spawner, kSpawnerLiving) = fields.living;
  At<uint8_t>(spawner, kSpawnerOwnPlace) = fields.own;
  std::memcpy(reinterpret_cast<void*>(spawner + kSpawnerPlace), fields.place, sizeof(fields.place));
}

}  // namespace

void QuietSpawner(uintptr_t spawner, QuietFields* level) {
  level->list_held = 0;
  level->entry_held = false;
  level->links_cut = false;
  Recorded();
  // The spawner's own words first: they read (the spawner was checked before the call).
  level->push_ids = At<uintptr_t>(spawner, kSpawnerPushIds);
  level->push_value = At<uintptr_t>(spawner, kSpawnerPushValue);
  level->activity = At<uintptr_t>(spawner, kSpawnerActivity);
  level->activity_taker = At<uintptr_t>(spawner, kSpawnerActivityTaker);
  level->activity_ref = At<uintptr_t>(spawner, kSpawnerActivityRef);
  level->list_state = At<uint32_t>(spawner, kSpawnerListState);
  level->client_id = At<uint64_t>(spawner, kSpawnerClientId);
  level->team = At<uint32_t>(spawner, kSpawnerTeam);
  level->flag = At<uint8_t>(spawner, kSpawnerFlag);
  level->timer = At<uint64_t>(spawner, kSpawnerTimer);
  // The level's refs are held for the call (the follow-up lets go of each as it empties the list) and
  // put back after.
  // A list never made (begin and end null) is an empty one: the follow-up makes it and puts the new
  // vehicle's ref in, which is let go after.
  const auto* begin = At<uintptr_t*>(spawner, kSpawnerList);
  const auto* end = At<uintptr_t*>(spawner, kSpawnerList + 8);
  level->list_count = 0;
  level->list_kept = (!begin && !end) || (begin && end >= begin && static_cast<size_t>(end - begin) <= kSpawnerListMost);
  if (level->list_kept) {
    for (const uintptr_t* at = begin; at < end; ++at) level->list[level->list_count++] = *at;
  }
  // Every ref is taken before anything is cut (found in review, 2026-12-09: the links were cut first, and a
  // block or entry object freed under the spawner faulted the call with them cut and nothing lent). Each
  // is counted as held the moment it is, so that a fault at the next leaves a true record.
  for (size_t i = 0; i < level->list_count; ++i) {
    if (level->list[i]) _InterlockedIncrement(reinterpret_cast<volatile long*>(level->list[i] + 8));
    level->list_held = i + 1;
    Recorded();
  }
  // Held for the call too: the follow-up lets go of the spawner's when it takes the new one's.
  if (Counted(level->activity_ref)) {
    _InterlockedIncrement(reinterpret_cast<volatile long*>(level->activity_ref + 0x10));
    level->entry_held = true;
    Recorded();
  }
  // Last, the cut: writes to the spawner alone, which do not fault.
  At<uintptr_t>(spawner, kSpawnerPushIds) = 0;
  At<uintptr_t>(spawner, kSpawnerPushValue) = 0;
  At<uintptr_t>(spawner, kSpawnerActivity) = 0;
  At<uintptr_t>(spawner, kSpawnerActivityTaker) = 0;
  level->links_cut = true;
}

uint32_t UnquietSpawner(uintptr_t spawner, const QuietFields& level, const SpawnerReleases& releases) {
  if (!level.links_cut) {
    // The quiet stopped part-way, at a ref it could not take: nothing of the game's ran after it, so the
    // links, the list and the entry object are still the level's as they were. Only what it held is let go.
    for (size_t i = 0; i < level.list_held; ++i) LetGoOfBlock(level.list[i], releases);
    if (level.entry_held) releases.release_ref(level.activity_ref);
    return 0;
  }
  uint32_t cut = 0;
  if (level.push_ids) cut |= kCutPushIds;
  if (level.push_value) cut |= kCutPushValue;
  if (level.activity) cut |= kCutActivity;
  if (level.activity_taker) cut |= kCutActivityTaker;
  At<uintptr_t>(spawner, kSpawnerPushIds) = level.push_ids;
  At<uintptr_t>(spawner, kSpawnerPushValue) = level.push_value;
  At<uintptr_t>(spawner, kSpawnerActivity) = level.activity;
  At<uintptr_t>(spawner, kSpawnerActivityTaker) = level.activity_taker;
  // The entry object: the level's back (the ref held above is the spawner's again), the new one let go.
  const uintptr_t taken = At<uintptr_t>(spawner, kSpawnerActivityRef);
  At<uintptr_t>(spawner, kSpawnerActivityRef) = level.activity_ref;
  if (taken != level.activity_ref) {
    cut |= kCutActivityRef;
    if (Counted(taken)) releases.release_ref(taken);
  } else if (level.entry_held) {
    releases.release_ref(taken);   // the one held above
  }
  // The list: the new vehicle's refs let go as the game lets go of them (0x142564870), the level's put
  // back in the same buffer. The follow-up only grows it when it was empty, so the level's always fit;
  // one it made for a list never made stays, empty. A list a call that faulted left torn (its room ending
  // before its end, so that how much it holds cannot be told) is left to the game, the refs held let go.
  if (level.list_kept) {
    auto* begin = At<uintptr_t*>(spawner, kSpawnerList);
    auto* end = At<uintptr_t*>(spawner, kSpawnerList + 8);
    auto* capacity = At<uintptr_t*>(spawner, kSpawnerList + 16);
    if (!begin && !end && level.list_count == 0) {
      // Still never made: nothing went in, nothing to let go of.
    } else if (begin && end >= begin && capacity >= end && static_cast<size_t>(end - begin) <= kSpawnerListMost &&
               static_cast<size_t>(capacity - begin) >= level.list_count) {
      for (uintptr_t* at = begin; at < end; ++at) {
        if (*at) cut |= kCutList;
        LetGoOfBlock(*at, releases);
      }
      for (size_t i = 0; i < level.list_count; ++i) begin[i] = level.list[i];
      At<uintptr_t*>(spawner, kSpawnerList + 8) = begin + level.list_count;
    } else {
      for (size_t i = 0; i < level.list_count; ++i) LetGoOfBlock(level.list[i], releases);
      cut |= kListUntouched;
    }
  } else {
    cut |= kListUntouched;
  }
  At<uint32_t>(spawner, kSpawnerListState) = level.list_state;
  if (At<uint64_t>(spawner, kSpawnerClientId) != level.client_id) cut |= kCutClientId;
  At<uint64_t>(spawner, kSpawnerClientId) = level.client_id;
  At<uint32_t>(spawner, kSpawnerTeam) = level.team;
  At<uint8_t>(spawner, kSpawnerFlag) = level.flag;
  At<uint64_t>(spawner, kSpawnerTimer) = level.timer;
  return cut;
}

void LendSpawner(uintptr_t spawner, bool quiet, SpawnerLoan* loan) {
  ReadSpawnerFields(spawner, &loan->level);   // reads alone
  loan->quiet.list_held = 0;
  loan->quiet.entry_held = false;
  loan->quiet.links_cut = false;
  loan->quieted = quiet;
  loan->fields_lent = false;
  // Lent before the first write (found in review, 2026-12-09: only once the quiet was over, so a fault in it
  // left the links cut and a loan nobody gave back).
  loan->lent = true;
  Recorded();
  if (quiet) QuietSpawner(spawner, &loan->quiet);
}

void LendFields(uintptr_t spawner, const SpawnerFields& ours, SpawnerLoan* loan) {
  // Marked before the first write, as `lent` is: a call stopped after it gives the level's back over the
  // film's, one stopped before it (in the quiet) leaves the fields to the game.
  loan->fields_lent = true;
  Recorded();
  WriteSpawnerFields(spawner, ours);
}

PlainGiveBack GiveBackPlainly(uintptr_t spawner, SpawnerLoan* loan, WriteMemory write) {
  PlainGiveBack back{loan->fields_lent, loan->quieted && loan->quiet.links_cut, true};
  loan->lent = false;
  loan->fields_lent = false;
  // The fields only if the film's went over them: else they are the level's, or what the game wrote since,
  // and the reading kept would go over the game's own (found in review, 2026-12-09).
  if (back.fields) {
    const SpawnerFields& level = loan->level;
    back.written = write(spawner + kSpawnerHandle, &level.handle, sizeof(level.handle)) &&
                   write(spawner + kSpawnerKey, &level.key, sizeof(level.key)) &&
                   write(spawner + kSpawnerLiving, &level.living, sizeof(level.living)) &&
                   write(spawner + kSpawnerOwnPlace, &level.own, sizeof(level.own)) &&
                   write(spawner + kSpawnerPlace, level.place, sizeof(level.place));
  }
  // The four plain links side by side (+0x1D0 to +0x1E8); a quiet that stopped before it cut them left
  // them as they were.
  if (back.links) {
    const uintptr_t links[4] = {loan->quiet.push_ids, loan->quiet.push_value, loan->quiet.activity,
                                loan->quiet.activity_taker};
    back.written = write(spawner + kSpawnerPushIds, links, sizeof(links)) && back.written;
  }
  return back;
}

uint32_t ReturnSpawner(uintptr_t spawner, SpawnerLoan* loan, const SpawnerReleases& releases) {
  if (!loan->lent) return 0;
  // No longer lent from the first step: if the game's release code faults part-way, the links are not
  // put back a second time (their refs would be let go twice).
  loan->lent = false;
  const bool fields = loan->fields_lent;
  loan->fields_lent = false;
  // The level's fields go back only over the film's (found in review, 2026-12-09: written whenever lent, so
  // after a fault in the quiet, before the film's went in, the reading kept went over a vehicle the game had
  // made again since, and the level lost it).
  if (fields) WriteSpawnerFields(spawner, loan->level);
  return loan->quieted ? UnquietSpawner(spawner, loan->quiet, releases) : 0;
}

uintptr_t MadeBeforeFault(const SpawnerLoan& loan, uintptr_t taken, uintptr_t handle_now) {
  if (taken) return taken;
  // A make writes 0 for the film's handle: while the film's fields are in, anything else there but the
  // level's own is the vehicle Spawn made. Before they went in (a fault in the quiet) Spawn never ran, and a
  // new handle there is the game's own vehicle made again (found in review, 2026-12-09: it was taken for the
  // film's).
  if (!loan.lent || !loan.fields_lent || handle_now == 0 || handle_now == loan.level.handle) return 0;
  return handle_now;
}

SpawnerCallEnd SpawnerCallEndOf(bool called, uint64_t ran, const std::string& error) {
  if (called) return ran ? SpawnerCallEnd::kRan : SpawnerCallEnd::kRefused;
  return error.find("faulted") != std::string::npos ? SpawnerCallEnd::kFaulted : SpawnerCallEnd::kNotRun;
}

SpawnerCallEnd MakeOnLentSpawner(const SpawnerPort& port, SpawnerLoan* loan, const uintptr_t* taken, uintptr_t* made,
                                 std::string* error) {
  *made = 0;
  const SpawnerCallEnd end = port.call(error);
  if (end == SpawnerCallEnd::kRan) *made = *taken;
  if (end == SpawnerCallEnd::kFaulted) {
    // The call stopped where the game's code faulted, the spawner maybe still the film's. A vehicle Spawn
    // had made by then is the film's: read off the spawner before the level's handle goes back over it, and
    // kept, as nobody else would ever take it away. Then everything the call kept of the level's goes back.
    *made = MadeBeforeFault(*loan, *taken, port.handle_now());
    port.give_back(loan);
  }
  return end;
}

SpawnerCallEnd RemoveOnLentSpawner(const SpawnerPort& port, SpawnerLoan* loan, std::string* error) {
  const SpawnerCallEnd end = port.call(error);
  // The call stopped where the game's code faulted, maybe with the film's handle still in the spawner and
  // the level's links cut: everything the call kept of the level's goes back (found in review, 2026-12-09:
  // only the four plain links did, and the level's own handle would have been lost).
  if (end == SpawnerCallEnd::kFaulted) port.give_back(loan);
  return end;
}

namespace {

bool PlausiblePointer(uint64_t pointer) { return pointer >= 0x10000 && pointer < 0x7FFFFFFF0000ull && (pointer & 7) == 0; }

// In the executable and 8-byte aligned: a table or a ClassInfo of the game's.
bool InImage(uint64_t address) { return address >= kImageBegin && address < kImageEnd && (address & 7) == 0; }

// The table, then a bus that is an object of the game's and data that is a reflected data object of it.
bool LooksLikeLevelEntity(const LevelEntityWords& words, uint64_t table) {
  return words.table == table && PlausiblePointer(words.bus) && InImage(words.bus_table) && PlausiblePointer(words.data) &&
         InImage(words.data_table) && words.data_getter == kReflectedDataGetter && InImage(words.data_class);
}

// A vector of 8-byte refs: never made (all null), or begin <= end <= capacity, whole refs apart.
constexpr uint64_t kListSane = 1u << 16;
bool LooksLikeList(const uint64_t list[3]) {
  const uint64_t begin = list[0], end = list[1], capacity = list[2];
  if (!begin && !end && !capacity) return true;
  return PlausiblePointer(begin) && end >= begin && capacity >= end && (end - begin) % 8 == 0 &&
         (capacity - begin) % 8 == 0 && (capacity - begin) / 8 <= kListSane;
}

// The word at `address`; 0 when it does not read.
uint64_t WordAt(uint64_t address, ReadMemory read) {
  uint64_t value = 0;
  return address >= 0x10000 && read(address, &value, sizeof(value)) ? value : 0;
}

// The object's first nine words into `head` (its table to +0x40), and its bus and data, at the offsets
// given, followed. False when the head does not read or holds another table.
bool ReadEntity(uintptr_t object, uint64_t table, uintptr_t bus_at, uintptr_t data_at, ReadMemory read,
                uint64_t (&head)[9], LevelEntityWords* out) {
  if (object < 0x10000 || (object & 7) != 0 || !read(object, head, sizeof(head)) || head[0] != table) return false;
  out->table = head[0];
  out->bus = head[bus_at / 8];
  out->data = head[data_at / 8];
  out->bus_table = WordAt(out->bus, read);
  out->data_table = WordAt(out->data, read);
  out->data_getter = InImage(out->data_table) ? WordAt(out->data_table, read) : 0;
  out->data_class = PlausiblePointer(out->data) ? WordAt(out->data + 8, read) : 0;
  return true;
}

}  // namespace

bool ReadVehicleSpawnerWords(uintptr_t object, ReadMemory read, VehicleSpawnerWords* out) {
  *out = VehicleSpawnerWords{};
  uint64_t head[9];
  if (!ReadEntity(object, kVehicleSpawnerTable, kSpawnerBus, kSpawnerData, read, head, &out->entity)) return false;
  uint64_t handle = 0;
  uint64_t list[3] = {0, 0, 0};
  out->own_read = read(object + kSpawnerHandle, &handle, sizeof(handle)) && read(object + kSpawnerList, list, sizeof(list));
  if (out->own_read) {
    out->handle = handle;
    std::memcpy(out->list, list, sizeof(list));
  }
  return true;
}

bool ReadSplineFollowerWords(uintptr_t object, ReadMemory read, SplineFollowerWords* out) {
  *out = SplineFollowerWords{};
  uint64_t head[9];
  if (!ReadEntity(object, kSplineFollowerTable, kFollowerBus, kFollowerData, read, head, &out->entity)) return false;
  out->part_table = head[kFollowerPart / 8];
  uint32_t state = 0;
  out->own_read = read(object + kSplineFollowerState, &state, sizeof(state));
  if (out->own_read) out->state = state;
  return true;
}

bool LooksLikeVehicleSpawnerEntity(const VehicleSpawnerWords& words) {
  return LooksLikeLevelEntity(words.entity, kVehicleSpawnerTable);
}

bool LooksLikeVehicleSpawner(const VehicleSpawnerWords& words) {
  return LooksLikeVehicleSpawnerEntity(words) && words.own_read && (words.handle == 0 || PlausiblePointer(words.handle)) &&
         LooksLikeList(words.list);
}

bool LooksLikeSplineFollower(const SplineFollowerWords& words) {
  return LooksLikeLevelEntity(words.entity, kSplineFollowerTable) && words.part_table == kFollowerPartTable &&
         words.own_read && words.state <= kFollowerStopped;
}

std::vector<uintptr_t> MergeScanned(std::vector<uintptr_t> found, const std::vector<uintptr_t>& kept) {
  found.erase(std::remove(found.begin(), found.end(), uintptr_t{0}), found.end());
  std::sort(found.begin(), found.end());
  found.erase(std::unique(found.begin(), found.end()), found.end());
  std::vector<uintptr_t> before;
  for (uintptr_t one : kept) {
    if (one && !std::binary_search(found.begin(), found.end(), one)) before.push_back(one);
  }
  std::sort(before.begin(), before.end());
  before.erase(std::unique(before.begin(), before.end()), before.end());
  found.insert(found.end(), before.begin(), before.end());
  return found;
}

}  // namespace bf6d
