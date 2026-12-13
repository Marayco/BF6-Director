#pragma once

// The film's vehicles: a tank, a helicopter, a jet... of any kind the campaign has loaded, made by
// the game's own vehicle spawner at the director's place and held there, as a prop. Measured live
// 2026-12-09 in the Prologue:
//   - The game's catalog of vehicle customizations ([0x149FDED30]: buckets [+0x10], count +0x18; a
//     node {u32 key, flags +8, value +0x10, next +0x28}; the record [value], or [[value]] when the
//     flags' low byte is set; its path at [record+0x18]) holds 106 records, every vehicle of the
//     campaign, whichever mission is loaded (core/vehicle_kinds.h sorts them).
//   - A ServerBFVehicleSpawnEntity (table 0x148610108) makes the vehicle whose key is at +0x15C,
//     at the place at +0xF0 (a 64-byte transform, used while +0x16A is 1), when Spawn (0x14126EF80)
//     runs on the server's thread; it keeps a handle to it at +0x130 ([[it]] - 8 is the server
//     vehicle, table 0x1485D32B8) and refuses while that leads to a vehicle; Unspawn (0x14126F610)
//     takes that one away. Any key will do: an Abrams, no part of the mission, was made and drawn.
//   - So one spawner makes many: its handle, key, place and +0x138 are kept aside, ours written,
//     Spawn run, and the level's put back, all in one call on the server's thread; to take ours
//     away, its handle goes in for an Unspawn and the level's comes back the same way.
//   - The level's beat answers the spawn: it sends a crew in (soldiers of its own spawners: a seat's
//     occupant is a player P whose soldier is [P+0xE0], made by the spawner [soldier+0x130]) and
//     starts a spline follower (table 0x1486237F8, state +0x130: 1 jumping, 2 running, 3 paused),
//     which flies the vehicle away. A follower paused (its handler 0x1411FDD10, PauseSplineFollow)
//     before the spawn does not take it; the crew's spawners take them away again (stage.h).
//   - Placed or turned, a vehicle stays only through its motion machine's own transform
//     (stage::MachineSlot), written from a thread of the plugin's; the game's teleports and the
//     follower's pull do not. Its origin rests 0.07 to 0.1 m above the ground under it.
//
// The keeper: the director hands it the film's vehicles many times a second (Keep); its own thread
// makes each one that has none, takes away those the film no longer has, and puts back any that is
// not where and as the film says. Every call into the game waits on the stage's call point.

#include <cstdint>
#include <string>
#include <vector>

#include "core/vehicle_kinds.h"

namespace bf6d::vehicles {

void Init(bool supported_build);

// The kinds of vehicle the game has (core/vehicle_kinds.h), read from its catalog once it can be.
std::vector<VehicleKind> Kinds();
// The id of the kind whose path is `path` (Item::kit); 0 when the game has none such, or its catalog
// cannot be read yet. Cheap: the director asks for each vehicle of the film at every step.
uint32_t KindOf(const std::string& path);

// A vehicle of the film's (core/vehicle_kinds.h).
using Wish = VehicleWish;
// The film's wishes (cheap; the keeper's thread acts on them). Returns a serial for WaitKept.
uint64_t Keep(std::vector<Wish> wishes, double frame = -1, double rate = 0, bool editor = false);
// Temporary simulation speed while the stopped editor catches up, zero when idle.
float SeekScale();
bool ClearingEffects();
bool SeekingExplosion();
// Waits up to `ms` for the keeper to have acted on the wishes of `serial`.
bool WaitKept(uint64_t serial, int ms);
// Every vehicle made taken away, the spawners and followers as the level had them, waiting up to
// `ms` for it.
bool GiveBackAll(int ms);
// Clean-slate reset: removes all vehicles/wrecks and pulses explosion emitters cleanly.
bool ResetStage(int ms);
// Invalidates cached records and blast state when a level/checkpoint reloads.
void OnLevelChanged();
// True once any vehicle detonation has occurred in the current level session (walls/terrain stay
// damaged in Frostbite until checkpoint reload).
bool LevelBlasted();
uint64_t BlastCount();

// What the keeper holds, by the film's items.
struct Held {
  int item = 0;
  uint32_t kind = 0;
  uintptr_t vehicle = 0;        // the server vehicle; 0 while none is made
  uintptr_t handle = 0;
  uintptr_t spawner = 0;        // the spawner that made it
  float position[3] = {0, 0, 0};   // where it stands now (the server's)
  float heading = 0;            // and the way the film turns it
  bool placed = false;          // it stands where the film says
  uint32_t puts = 0;            // times it was put back
  uint32_t crew = 0;            // soldiers of the level's taken out of it
  bool failed = false;          // the last try to make it failed; `note` says why
  bool stuck = false;           // taken away, the level in its way (core VehicleStuck), until the film moves it
  bool moving = false;          // it goes along its drives now (core/vehicle_keeper.h HoldWay::Moving)
  bool wrecked = false;         // the game's Destroy was sent to it (an Explode cue): a wreck, no longer held
  bool rotors = false;          // it has rotors to turn (core/vehicle_engine.h TurnsRotors)
  bool engine = true;           // its engine is switched on (Wish::engine)
  float rpm = 0;                // its rotors' speed now (motion machine "RPM")
  float lag_ms = 0;             // how far behind its track it was when last read back while the film played
  std::string note;
};
struct State {
  bool supported = false;
  bool running = false;         // the keeper's thread
  uint64_t serial = 0;
  uint64_t kept = 0;
  uint64_t made = 0;            // vehicles made since the plugin came
  uint64_t removed = 0;
  uint64_t waits = 0;           // passes on which a removal waited for a vehicle too young (VehicleMayGo)
  uint64_t remove_thread = 0;   // the last Unspawn: the game's thread it ran on
  uint64_t remove_from = 0;     // and the time stamp counter before and after it
  uint64_t remove_to = 0;
  uint64_t puts = 0;            // slot writes
  uint64_t paused = 0;          // followers paused for the film
  uint64_t resumed = 0;
  size_t spawners = 0;          // the level's vehicle spawners the stage's last scan found
  size_t followers = 0;
  size_t kinds = 0;
  bool quiet = true;            // vehicles are made without the level hearing of them (SetQuiet)
  uint64_t quiet_makes = 0;     // made so
  uint32_t last_cut = 0;        // what the last quiet make kept from the level (core/vehicle_spawner.h kCut*)
  std::string error;            // the last thing that went wrong
  std::vector<Held> held;
};
State Get();
// What the keeper holds of the film's `item`, as of its last pass; false when it has nothing of it.
// Cheap, for the editor's every frame (Get reads the level too).
bool HeldOf(int item, Held* out);
// All held vehicles as of the keeper's last pass, copied under a single lock for frame snapshots.
std::vector<Held> SnapshotHeld();

// The level's spline followers (for `vehicle followers`): the state the game keeps (1 jumping onto
// its spline, 2 running, 3 paused), the body of the vehicle it moves, and the film's item that is.
struct Follower {
  uintptr_t address = 0;
  uint32_t state = 0;
  uintptr_t body = 0;
  int item = 0;          // the film's vehicle it moves; 0 for none of the film's
  bool held = false;     // the keeper holds it (paused or stopped) for the film
};
std::vector<Follower> Followers();
// Sends a follower one of its events: "pause", "resume", "stop" or "start" (StartSplineFollow /
// StopSplineFollow). For testing by hand; the keeper does its own.
bool TellFollower(uintptr_t follower, const std::string& what, std::string* error);
// Sends the film's vehicle of `item` one of the server vehicle's events, on the server's thread: "destroy"
// (a million points of damage: it blows up), "selfdestruct", "enable", "disable", or an event's hash
// (0x...). For research by hand (the Explode cue); refused when the keeper holds no vehicle of it, or its
// handle no longer leads to that vehicle. `sent` is the event's hash.
bool TellVehicle(int item, const std::string& what, uint32_t* sent, std::string* error);

// --- vehicles on a drive (core/drive_plan.h) ---
//
// A wish with a track (VehicleWish::track) is held at its track's pose at the film's clock: the director
// anchors the clock at each of its ticks (SetClock), and the keeper's thread reads it between them
// (core/vehicle_keeper.h ClockFrame). While the clock runs, or the pose it is held at changed in the last
// 300 ms (a scrub), the vehicle is Moving: its motion machine's slot is written with the pose every 4 ms
// (the glide), and none of the rules of a vehicle at rest applies. Else it is held as one on its mark is,
// at its track's pose. A vehicle on a drive is made at its pose at the clock; one in the air on the ground
// under it, lifted once it settled, and glided only from then on.
//
// The film's clock: at `frame`, going on at `rate` frames a second (0 while the film stands). A jump (a
// scrub) or a new rate wakes the keeper at once.
void SetClock(double frame, double rate);
// A frame set by hand, the film standing (a video export's): returns a new epoch, for WaitPosed.
// With `exporting` true, movers stay in glide and roll their wheels/tracks at the track's simulation speed
// across slow supersampled frames (export parity).
uint64_t SetClockFrame(double frame, bool exporting = false);
// Waits up to `ms` for every vehicle on a drive that the keeper can hold to have been read back where its
// track has it at the epoch's frame (core/vehicle_keeper.h VehiclePosedWithin: 5 cm, half a degree).
// True at once when there is none. One the keeper cannot make (failed) or gave up (stuck) is not waited for.
bool WaitPosed(uint64_t epoch, int ms);
// The kill switch of the glide (not saved): off, the keeper's passes alone put a moving vehicle at its
// pose, every 50 ms.
void SetGlide(bool on);

// How each vehicle on a drive is held, for `vehicle drive state`.
struct Mover {
  int item = 0;
  bool made = false;
  bool moving = false;           // HoldWay::Moving now
  bool lifting = false;          // made on the ground under its place in the air, lifted in a moment
  uint64_t writes = 0;           // slot writes of the glide (and of the passes, with the glide off)
  uint64_t stalls = 0;           // glides more than 20 ms apart while it was moving (a make holds the thread)
  float lag_ms = 0;              // how far behind its track it was last read back, while the film played
  double clock_frame = 0;        // the film's frame it was last held for
  uint64_t posed_epoch = 0;      // the last epoch it was read back at its pose for
  bool posed = false;            // read back at its pose, the last time it was looked at
  bool waited = true;            // WaitPosed waits for it: not given up (stuck), its last make did not fail
  float wanted[3] = {0, 0, 0};   // the track's pose: its origin
  float wanted_turn[4] = {0, 0, 0, 1};
  float at[3] = {0, 0, 0};       // where the game has it (the server's)
  float turn[4] = {0, 0, 0, 1};  // and its motion machine's turn
  std::string error;             // why the last write did not happen
};
struct DriveState {
  bool supported = false;
  bool glide = true;
  double clock_frame = 0;        // the clock as the director anchored it last
  double clock_rate = 0;
  uint64_t epoch = 0;
  uint64_t glides = 0;           // rounds of the glide since the plugin came
  uint64_t writes = 0;           // slot writes for vehicles on a drive
  std::vector<Mover> movers;
};
DriveState GetDrives();

// A quiet make (the default) cuts the spawner's links to the level for the call to Spawn: its list
// of vehicles, the values it pushes, the AI activity it links to the vehicle (core/vehicle_spawner.h, QuietSpawner).
// Off is the game's own way, which hands the vehicle to the level's crew and spline follower.
void SetQuiet(bool on);
// Names of what a quiet make's `cut` kept from the level, for `vehicle state`.
std::string CutNames(uint32_t cut);

bool Shutdown();

}  // namespace bf6d::vehicles
