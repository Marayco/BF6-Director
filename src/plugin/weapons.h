#pragma once

// An actor's weapon. Found with the decompiler and then live the same day; the whole of it is.
// Campaign build 1.0.387.51411 only.
//
// In this game what a soldier carries are his "player abilities": a component of the server soldier,
// the ability set (tables 0x148772BA0, 0x1486033D8 for an AI soldier, 0x148602EE0), keeps up to 29 of
// them at [set+0x18F8, set+0x1900). An ability: +0 table, +8 its record (the asset). A record: +0x18
// its path ("Common/Hardware/Weapons/MG/M250/M250_Ability"), +0xC0 its category (a name at +0x18:
// "PrimaryWeapon", "Secondary", "Melee Weapon", ...), +0x118 its id. Every record the game has loaded is
// in a map at [0x14A02CF68] (buckets +0x10, their count +0x18; a node: id +0, a flag +8, the record
// +0x10, the next node +0x28).
//
// Handing one over is the game's own call for a weapon picked up, 0x1411DEDB0(entity, record, set):
// a weapon of a category he has already takes that one's place. It reads of `entity` only the two
// words an entity fires its outputs through, so it is handed a block of the director's own with the
// soldier's bus and data in them. It runs where his brain is updated (stage::CallOnBrain), on the
// server's own thread. Live 2026-12-14: a squad soldier's XM7 became an M250 in his hands, in the
// picture too.

#include <cstdint>
#include <string>
#include <vector>

namespace bf6d::weapons {

// Called once at start-up: nothing is read or called in another build.
void Init(bool supported_build);
// Ends the keeper. False when its thread would not end.
bool Shutdown();

// A weapon the game has loaded.
struct Loaded {
  uint32_t id = 0;
  uintptr_t record = 0;
  std::string path;
  std::string category;   // "PrimaryWeapon"
};
// Every weapon a soldier can hold that the game has loaded now (core/weapon_names.h ParseWeapon
// names it). Read anew each time: a few thousand guarded reads.
std::vector<Loaded> List(std::string* error);
// Their paths, for the editor: read at most every few seconds.
std::vector<std::string> Paths();

// One of a soldier's abilities.
struct Held {
  int index = 0;
  uintptr_t ability = 0;
  uintptr_t record = 0;
  uint32_t id = 0;
  std::string path;
  std::string category;
  bool weapon = false;    // ParseWeapon names it
};
// What his soldier carries, weapons and all else. Empty with `error` when he cannot be read.
std::vector<Held> Of(uintptr_t client_soldier, std::string* error);
// The path of what he carries in the place `path` would take (the same category); empty for none.
std::string HeldLike(uintptr_t client_soldier, const std::string& path);
// The weapon he holds: his primary weapon, without one his pistol, without that his knife (core/
// weapon_names.h SlotOfWeapon); empty for none.
std::string FirstOf(uintptr_t client_soldier);
// A world that stands lets enough of its own time go by for a weapon handed over or taken to show:
// he puts one away and draws the other only as the world's clock moves. Waits for it (under 2 s);
// nothing in a world that runs.
void Show();

// Hands him the weapon of `path` (one of List): it takes the place of what he had of its category.
// Waits for his brain's next update (a frozen world takes a breath for it).
bool Give(uintptr_t client_soldier, const std::string& path, std::string* error);
// Takes the weapon of `path` from him.
bool Take(uintptr_t client_soldier, const std::string& path, std::string* error);

// What the film wants its actors to hold, carried out a step at a time on the keeper's own thread
// (core/weapon_names.h NextWeaponStep): a weapon's path (handed over; for a pistol his primary weapon
// is taken from him so that he draws it, for a knife the pistol too), kUnarmed (all of them taken), or
// empty for his kit's own (what he carried before the director changed anything is handed back).
// keeping says that the director keeps its actors now (the free camera flies, no take runs): then a
// soldier it changed that is in no wish any more (his actor was removed, undone or recast) gets his
// kit's own back too. Without it nobody is touched: in a take the actors keep what they hold.
struct Wish {
  uintptr_t client_soldier = 0;
  std::string path;
};
void Keep(const std::vector<Wish>& wishes, bool keeping);

struct State {
  bool supported = false;
  size_t loaded = 0;      // weapons the game has loaded (the last reading)
  size_t wishes = 0;
  size_t given = 0;       // handed over so far
  size_t taken = 0;       // taken from a soldier so far
  size_t failed = 0;      // that could not be
  std::string note;       // the last thing that went wrong, or empty
};
State Get();

}  // namespace bf6d::weapons
