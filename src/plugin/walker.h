#pragma once

// The game walks a soldier itself (route A): his AI's own path follower is sent the points of a
// walk and the gait, and his legs walk or run them with the game's own walk and run, starts, turns
// and stops. The film's walks (core/walk_plan.h) go this way while it plays.
//
// Each AI soldier has a slot in the game's AI system S = [0x14A02BF10] (the int at
// [server soldier + 0x1700] + 0x50). His path follower is [S + 0xC91E0] + slot * 0x12D0 (table
// 0x1487436A8, its slot again at +0x10), his locomotion body [follower + 0x420] (table 0x148740B30),
// his AI record [S + 0xC9150] + slot * 0x2A0, its output [S + 0xC9210] + slot * 0x180 and his
// waypoint following [S + 0xC9840] + slot * 0x170. The follower takes a request (core/move_request.h)
// through requestMove 0x14243C2F0(follower, request), which gives the request's id or 0; status
// 0x14243C560(follower, id) and cancel 0x14243C500(follower, id) go with it. None of them takes a
// lock: they are called on his brain's own update (stage::CallOnBrain), the server's AI thread, as
// the follower itself is updated there.

#include <cstdint>
#include <string>
#include <vector>

#include "core/move_request.h"
#include "core/walk.h"

namespace bf6d::walker {

// What his path follower is at, read from its memory (no call into the game).
struct State {
  bool found = false;
  std::string error;            // why not found
  uintptr_t server = 0;
  int slot = -1;
  uintptr_t follower = 0;
  uintptr_t body = 0;
  int state = 0;                // follower +0x28: 0 idle, 1 asked, 2 following
  uint32_t last_id = 0;         // +0x2C: the last request's id
  uint32_t active = 0;          // +0x30: the request it follows
  size_t queued = 0;            // requests waiting behind it
  bool enabled = false;         // +0x3BA: it takes a request (his AI is not in a state)
  bool in_state = false;        // AI record +0x279: the game has him in a state (a cue in his mailbox)
  bool following = false;       // output +9
  float top_speed = 0;          // AI record +0x294, metres a second
  float scale = 0;              // body +0x328: the speed's scale
  uint32_t move_speed = 0;      // body +0x32C: the gait as DesiredMoveSpeed
  int order_speed = -1;         // the gait his AI's order names (walker.cpp OrderSpeed); -1 for none
  // The gaits' fractions of the top speed (the tuning at [body + 0x340] +0x48..+0x5C).
  float slow_walk = 0, investigate_run = 0, run = 0, walk = 0, investigate_walk = 0, patrol = 0;
  float arrival_factor = 0;     // +0x64: the speed near the end, for gaits above Walk
  float arrival_distance = 0;   // +0x68: metres from the end
  float arrival_radius = 0;     // body +0x190
  int path = -1;                // the level's waypoint path he follows (-1: none)
  uint32_t path_flags = 0;      // its flags (0x200: paused)
  float position[3] = {0, 0, 0};   // his server soldier's feet
  float heading = 0;            // radians, as actors::Actor counts it
  // The walk the walker last sent him.
  uint32_t sent = 0;
  double sent_seconds = -1;     // how long ago
  MoveStatus status = MoveStatus::None;   // of that walk, as the follower's memory has it
};
State Read(uintptr_t client_soldier);

// He walks (or runs) through `points` from where he stands: a new walk in place of what his
// follower was at. Waits for his brain's update (at most 3 s). The request's id; 0 with why.
// Where his AI goes by an order that names a gait (a made soldier's names Patrol), the order's gait
// is set to this one meanwhile, and put back by Halt: it outranks the request's (walker.cpp).
// pace: the walk's (core/walk_plan.h ClampedPace), as the request's speed scale and his order's.
uint32_t Go(uintptr_t client_soldier, const std::vector<WalkPoint>& points, Gait gait, std::string* error, float pace = 1.0f);
// The walk the walker sent him ends where he is, if it still goes. True when nothing goes on.
bool Halt(uintptr_t client_soldier, std::string* error);
// The game gave up the walk last sent him: it was refused, or the follower found no path for him
// (MoveStatus::NoPath; there is none off the navmesh, as where the actors stood on 2026-12-08).
// Latched until his next walk; false while one asked of him is still to be sent.
bool GaveUp(uintptr_t client_soldier);

// For the film (its tick never waits): carried out on a thread of the walker's own, one at a time,
// the latest thing asked of a soldier in place of one still waiting. A soldier sent off who stands
// more than kPutFirst from `from` (where the plan has him: the film came into the walk part-way) is
// first put there, turned to `heading`.
inline constexpr float kPutFirst = 0.5f;
void GoLater(uintptr_t client_soldier, std::vector<WalkPoint> points, Gait gait, const WalkPoint& from, float heading,
             float pace = 1.0f);
void HaltLater(uintptr_t client_soldier);

struct Counts {
  uint64_t sent = 0;
  uint64_t halted = 0;
  uint64_t failed = 0;
  uint64_t no_path = 0;         // walks the game found no path for
  std::string error;            // the last failure's
};
Counts Get();

void Shutdown();

}  // namespace bf6d::walker
