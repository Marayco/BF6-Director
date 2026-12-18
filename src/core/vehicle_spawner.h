#pragma once

// A vehicle spawner of the level's (ServerBFVehicleSpawnEntity), lent to the film for one call on
// the game's server thread (plugin/vehicles.cpp RunMake, RunRemove): the level's handle, key,
// living id, own-place flag and place are kept aside and the film's written, and for a quiet call
// the links through which the spawner tells the level of a vehicle are cut, all put back after.
// Here, apart from the game, so that what is kept and put back (after a call that faulted too) can
// be tried on a spawner made of plain memory. And how an object a scan found is told to be such a
// spawner, or one of the level's spline followers. Layout, decompiled 2026-12-09 (Spawn
// 0x14126EF80, its follow-up 0x14126F660, Unspawn's follow-up 0x141271850) and measured live.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace bf6d {

// Their tables (section 3.1).
inline constexpr uint64_t kVehicleSpawnerTable = 0x148610108;   // ServerBFVehicleSpawnEntity
inline constexpr uint64_t kSplineFollowerTable = 0x1486237F8;   // ServerVehicleExoticSplineFollowerEntity
// A spline follower's state (section 8): u32, core/vehicle_kinds.h kFollower*.
inline constexpr uintptr_t kSplineFollowerState = 0x130;

// A vehicle spawner's own fields.
inline constexpr uintptr_t kSpawnerPlace = 0xF0;       // 64 bytes: left, up, forward, position
inline constexpr uintptr_t kSpawnerHandle = 0x130;     // its vehicle: [[it]] - 8; 0 for none
inline constexpr uintptr_t kSpawnerLiving = 0x138;     // u32: the key its living vehicle was made from
inline constexpr uintptr_t kSpawnerKey = 0x15C;        // u32: the customization it makes
inline constexpr uintptr_t kSpawnerOwnPlace = 0x16A;   // u8: 1 while the place above is used

// What a spawner tells the level of the vehicle it made. Besides its OnSpawned event and a message of
// the spawn, the follow-up
//   - empties its list at +0x190 (a vector: begin, end, capacity; refs with a count at +8; the state
//     at +0x1B4) and puts the new vehicle's ref in: the level reads "the spawner's vehicle" from it;
//   - pushes two of its values to whatever the level connected to them (+0x1D0, +0x1D8: skipped while 0);
//   - links the AI activity at +0x1E0 to the vehicle's activity entry (skipped while 0), keeps that
//     entry's object at +0x1F0 (a count at +0x10, flags at +0x14: 0x2000 not counted) and hands that
//     object's +0x18 to the object at +0x1E8 (0x14126FAB0, skipped while 0);
//   - keeps the vehicle's id for the client at +0x250, and the spawn's team, flag and timer at +0x13C,
//     +0x140, +0x154.
// Unspawn's follow-up tells the level its vehicle is gone through the same links. A quiet call cuts
// them for the call and puts the level's own back after (QuietSpawner, UnquietSpawner).
inline constexpr uintptr_t kSpawnerList = 0x190;
inline constexpr uintptr_t kSpawnerListState = 0x1B4;
inline constexpr uintptr_t kSpawnerPushIds = 0x1D0;
inline constexpr uintptr_t kSpawnerPushValue = 0x1D8;
inline constexpr uintptr_t kSpawnerActivity = 0x1E0;
inline constexpr uintptr_t kSpawnerActivityTaker = 0x1E8;
inline constexpr uintptr_t kSpawnerActivityRef = 0x1F0;
inline constexpr uintptr_t kSpawnerClientId = 0x250;
inline constexpr uintptr_t kSpawnerTeam = 0x13C;
inline constexpr uintptr_t kSpawnerFlag = 0x140;
inline constexpr uintptr_t kSpawnerTimer = 0x154;
inline constexpr size_t kSpawnerListMost = 64;   // the follow-up never fills it past 64

// What a quiet call kept from the level (UnquietSpawner's answer, `vehicle state` last_cut).
inline constexpr uint32_t kCutPushIds = 1, kCutPushValue = 2, kCutActivity = 4, kCutActivityRef = 8, kCutList = 16,
                          kCutClientId = 32, kCutActivityTaker = 64, kListUntouched = 128;

// The level's handle, key, living id, own-place flag and place.
struct SpawnerFields {
  uintptr_t handle;
  uint32_t key;
  uint32_t living;
  uint8_t own;
  float place[16];
};

// The level's links, as QuietSpawner found them, and how far it came: it takes every ref first and cuts the
// links last, so a fault in the game's memory part-way (a list ref's block or the entry object freed under
// the spawner) leaves the links as they were and a record of the refs it holds.
struct QuietFields {
  uintptr_t push_ids, push_value, activity, activity_taker, activity_ref;
  uintptr_t list[kSpawnerListMost];
  size_t list_count;
  bool list_kept;      // false: the list was too long or broken, and was left to the game (one never made is kept: empty)
  uint32_t list_state;
  uint64_t client_id;
  uint32_t team;
  uint8_t flag;
  uint64_t timer;
  size_t list_held;    // of `list`, the first this many have their ref held
  bool entry_held;     // a ref on the entry object (`activity_ref`) is held
  bool links_cut;      // the four plain links are cut: the quiet is whole
};

// The game's own functions a put back lets go of refs with (the plugin's: 0x1405109D0 and 0x140C496D0);
// a test's own.
struct SpawnerReleases {
  void (*release_ref)(uintptr_t object);   // an entry object: its count at +0x10 down, destroyed at 0
  void (*free_block)(uintptr_t block);     // a ref block at its last ref
};

// Plain data only, and every one of these runs on the game's server thread inside a guarded call: a
// fault in the game's code stops the call there, and no destructor runs.
void ReadSpawnerFields(uintptr_t spawner, SpawnerFields* out);
// The fields are written only through the loan (LendFields, ReturnSpawner, GiveBackPlainly, below).
// Keeps the level's links in `level`, holds a ref on each of its list's refs and then on its entry object
// (the follow-up lets go of each as it takes the new vehicle's), and last cuts the four plain links.
void QuietSpawner(uintptr_t spawner, QuietFields* level);
// Puts back what QuietSpawner kept, letting go of what the call took for the new vehicle. Returns the
// kCut* bits of what the level would have been told. After a quiet that stopped part-way (not
// `links_cut`) nothing of the game's ran: only the refs it held are let go, and 0 returned.
uint32_t UnquietSpawner(uintptr_t spawner, const QuietFields& level, const SpawnerReleases& releases);

// A spawner lent to the film for one call: the level's fields and links, and how far the call came.
struct SpawnerLoan {
  SpawnerFields level;
  QuietFields quiet;
  bool quieted;       // a quiet call: QuietSpawner began, and the links go back as far as it came
  bool lent;          // the level's are kept and the spawner may hold the film's: a call that faults now
                      // leaves it so, and the level's must be put back (ReturnSpawner)
  bool fields_lent;   // the film's fields went in (LendFields): the level's go back over them. Until then
                      // the spawner's fields are the level's, or what the game wrote since (its own vehicle
                      // made again): never written over with the reading kept, nor taken for the film's
};
// Keeps the level's fields (and, quiet, its links) in `loan`, marked lent before the first write to the
// spawner, so that a fault anywhere after (in the quiet too) leaves a loan ReturnSpawner gives back. Then
// the film's go in (LendFields).
void LendSpawner(uintptr_t spawner, bool quiet, SpawnerLoan* loan);
// Writes the film's fields over the level's, the loan marked `fields_lent` before the first of them.
void LendFields(uintptr_t spawner, const SpawnerFields& ours, SpawnerLoan* loan);
// Puts back what LendSpawner kept: the fields (only when the film's went in), then the links. Nothing when
// not lent. The kCut* bits (0 when not quiet).
uint32_t ReturnSpawner(uintptr_t spawner, SpawnerLoan* loan, const SpawnerReleases& releases);

// Writes `size` bytes at `address`: false when they do not write (the plugin's kinhook::memory::WriteSafe; a
// test's own).
using WriteMemory = bool (*)(uintptr_t address, const void* in, size_t size);
// What the keeper writes back from its own thread when the level's could not be given back on the server's
// (plugin/vehicles.cpp PutBackAfterFault): the level's fields when the film's went in, the four plain links
// when the quiet cut them; never the list or the entry object (letting go of their refs is the game's code).
// The loan is given back (no longer lent) first.
struct PlainGiveBack {
  bool fields;    // the level's fields were to be written back
  bool links;     // and the four plain links
  bool written;   // every write asked went through
};
PlainGiveBack GiveBackPlainly(uintptr_t spawner, SpawnerLoan* loan, WriteMemory write);

// The vehicle a make that faulted had made, read off the spawner before it is put back: `taken`, the
// handle the call took after Spawn returned (0 when it did not get so far); `handle_now`, the spawner's
// handle read after the fault, which is the film's only while the film's fields are in. 0 for none.
uintptr_t MadeBeforeFault(const SpawnerLoan& loan, uintptr_t taken, uintptr_t handle_now);

// How a call into the game on a lent spawner ended.
enum class SpawnerCallEnd {
  kRan,       // it ran through, and gave the level's own back itself
  kRefused,   // it ran, but the spawner was no longer one: nothing was lent
  kNotRun,    // it could not run (no call point, the plugin leaving): nothing was lent
  kFaulted,   // the game's code faulted part-way: the spawner may still be lent
};
// From stage::CallOnServer's answer: whether the call ran (`called`), what it returned (`ran`, 0 when it
// refused), and its error ("the game's code faulted ..." after a fault).
SpawnerCallEnd SpawnerCallEndOf(bool called, uint64_t ran, const std::string& error);

// The game as the keeper's make and removal reach it (plugin/vehicles.cpp Make, Remove); a test's own.
struct SpawnerPort {
  // Runs the call (RunMake, RunRemove) on the game's server thread; it fills the loan as it goes.
  std::function<SpawnerCallEnd(std::string* error)> call;
  // The spawner's handle as it reads now; 0 when it does not.
  std::function<uintptr_t()> handle_now;
  // The level's own back after a fault, everything the loan kept (PutBackAfterFault: ReturnSpawner on the
  // server's thread).
  std::function<void(SpawnerLoan* loan)> give_back;
};
// A make. `loan` and `taken` are the call's own record (MakeOrder::loan and ::handle), filled by the call.
// After a fault, the vehicle Spawn had made is read off the spawner (MadeBeforeFault) BEFORE the level's
// handle goes back over it, and kept; then the loan is given back. `*made`: the handle of the vehicle the
// make made (after a fault, the one made before it); 0 for none.
SpawnerCallEnd MakeOnLentSpawner(const SpawnerPort& port, SpawnerLoan* loan, const uintptr_t* taken, uintptr_t* made,
                                 std::string* error);
// A removal: after a fault the loan is given back, everything the call kept of the level's with it.
SpawnerCallEnd RemoveOnLentSpawner(const SpawnerPort& port, SpawnerLoan* loan, std::string* error);

// How an object a scan found is told to be one of these (plugin/stage.cpp IsVehicleSpawner,
// IsSplineFollower). A hit is any word that holds the table's address (a copy on a thread's stack, an
// entity's memory left behind with its sub-level), and almost any stack frame has readable pointers after
// it, so the words that follow must be the entity's own: its bus, an object of the game's (its table in
// the image), and its data, a reflected data object (its table in the image, with the reflected-data class
// getter `mov rax,[rcx+8]; ret` in slot 0, and its ClassInfo at +8 in the image). Measured live 2026-12-09
// (pid 24152, the barracks, read only): a vehicle spawner keeps its bus at +0x38 and its data at +0x40; a
// spline follower its bus at +0x30, its data at +0x38, and at +0x40 the table of a part embedded in it.
// Both buses had the table 0x148831740; the spawner's data class 0x1492F9C80, the follower's 0x1492C7600.
// Those exact values are not asked: another mission may use other ones.
inline constexpr uint64_t kImageBegin = 0x140000000;            // the executable (no ASLR) ...
inline constexpr uint64_t kImageEnd = 0x14B277000;              // ... SizeOfImage 0xB277000
inline constexpr uint64_t kReflectedDataGetter = 0x140506DE0;   // slot 0 of a reflected data object's table
inline constexpr uintptr_t kSpawnerBus = 0x38;
inline constexpr uintptr_t kSpawnerData = 0x40;
inline constexpr uintptr_t kFollowerBus = 0x30;
inline constexpr uintptr_t kFollowerData = 0x38;
inline constexpr uintptr_t kFollowerPart = 0x40;
inline constexpr uint64_t kFollowerPartTable = 0x1486237B0;

// What is read of such an object. A word read through a pointer is 0 when it does not read.
struct LevelEntityWords {
  uint64_t table = 0;         // +0x00
  uint64_t bus = 0;
  uint64_t bus_table = 0;     // [bus]
  uint64_t data = 0;
  uint64_t data_table = 0;    // [data]
  uint64_t data_getter = 0;   // [[data]]: slot 0 of the data's table
  uint64_t data_class = 0;    // [data+8]: its ClassInfo
};
struct VehicleSpawnerWords {
  LevelEntityWords entity;
  uint64_t handle = 0;               // +0x130: 0, or a pointer
  uint64_t list[3] = {0, 0, 0};      // +0x190: begin, end, capacity
  bool own_read = false;             // the handle and the list read (else both are 0)
};
struct SplineFollowerWords {
  LevelEntityWords entity;
  uint64_t part_table = 0;           // +0x40
  uint32_t state = 0;                // +0x130: 0 idle .. 4 stopped (core/vehicle_kinds.h kFollower*)
  bool own_read = false;             // the state read
};

// Reads `size` bytes at `address`: false when they do not read (the plugin's kinhook::memory::ReadSafe; a
// test's own).
using ReadMemory = bool (*)(uintptr_t address, void* out, size_t size);
// The words of the object at `object` as a spawner's (a follower's): false when its first 0x48 bytes do not
// read, or it does not hold that table.
bool ReadVehicleSpawnerWords(uintptr_t object, ReadMemory read, VehicleSpawnerWords* out);
bool ReadSplineFollowerWords(uintptr_t object, ReadMemory read, SplineFollowerWords* out);
// A vehicle spawner by its identity alone (table, bus, data), whatever its handle and list read: enough to
// put the level's own back after a call that faulted, which may have torn those very words (the list is
// UnquietSpawner's to check). A new make or removal wants the whole spawner (LooksLikeVehicleSpawner).
bool LooksLikeVehicleSpawnerEntity(const VehicleSpawnerWords& words);
// Its identity, and a handle (0 or a pointer) and a list (a vector) as a spawner keeps them.
bool LooksLikeVehicleSpawner(const VehicleSpawnerWords& words);
// Its identity, the table of its part at +0x40, and a state the follower has.
bool LooksLikeSplineFollower(const SplineFollowerWords& words);

// The level's vehicle spawners (or spline followers) after a scan: those it `found`, then those known
// before that it missed and that still look like one (`kept`, checked by the caller). A scan reads only
// memory the game has in use, and misses idle ones. Each once; the scan's own first, so that one found
// now is used before one found only before.
std::vector<uintptr_t> MergeScanned(std::vector<uintptr_t> found, const std::vector<uintptr_t>& kept);

}  // namespace bf6d
