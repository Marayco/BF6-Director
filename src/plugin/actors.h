#pragma once

// The soldiers in the level, as the game lists them, and whether each one is drawn.
//
// The game keeps a list of the live instances of each class that can be iterated: the
// ClassInfo's word at +0x78 points at a link inside the first instance, and each link's
// first word at the next (entities keep the link at +0x98). Soldiers are in three such
// lists, one for each exact class: ClientSoldierEntity (the person's own), ClientBFSoldier-
// Entity and ClientSPAICharacterEntity (the others). Read in the running campaign,
// 2026-12-06: 32 soldiers in one level, the person's and 31 others.
//
// Whether a soldier is drawn is one byte of the soldier, +0x13C (a field of Controllable-
// Entity): the switch the engine's own cinematics use to hide an entity (its visibility
// broker, 0x1453DE580, writes only this byte). Written 0 in the running game for the 31
// other soldiers (2026-12-06): each one went from the picture with its shadow and the dot
// over its head, the person's own stayed, nothing in the game wrote the bytes back, and
// writing 1 brought back exactly the frame from before.

#include <cstdint>
#include <vector>

namespace bf6d::actors {

struct Actor {
  uintptr_t entity = 0;
  int number = 0;              // 0 for the person's own soldier; the others count up as first seen
  bool player = false;
  bool visible = true;         // drawn
  bool hid = false;            // not drawn because the plugin hid it (SetVisible)
  float position[3] = {};      // the soldier's world position (its feet)
  float heading = 0;           // radians about the vertical axis, as the free camera counts it
};

// Called once at start-up: nothing is read or written in another build.
void Init(bool supported_build);
// The soldiers in the level now. Read through guarded reads: a soldier that goes while the
// lists are walked is left out, never followed.
std::vector<Actor> List();
// The soldier at `entity`, if it is still in one of the lists.
bool Find(uintptr_t entity, Actor* out);
// The person's own soldier, or 0.
uintptr_t Mine();
// Where a soldier stands and the way he faces (Actor::position, heading), read at once without
// looking him up in the lists: for a soldier known to be one, many times a second. False when the
// numbers read are not those of a place in a level.
bool Place(uintptr_t entity, float position[3], float* heading);

// Draws a soldier or stops drawing it. Only a soldier that is in the lists now is written;
// false for any other address. The plugin remembers whom it hid.
bool SetVisible(uintptr_t entity, bool visible);
// Every soldier the plugin hid and that is still in the level is drawn again.
void ShowAll();
// The same, but for these: they stay hidden, and the plugin goes on remembering that it hid them.
void ShowAllBut(const std::vector<uintptr_t>& stay_hidden);
// How many soldiers the plugin keeps hidden now.
size_t HiddenCount();

}  // namespace bf6d::actors
