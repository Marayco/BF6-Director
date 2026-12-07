#pragma once

// The stage: a level soldier made to stand where the director says and play what the director
// cues, through the game's own server-side code.
//
// Each soldier the person sees (a client entity, see actors.h) has a twin on the game's server
// side that the game itself moves and animates. Measured in the running campaign on 2026-12-07
// (Prologue, plugin 0.16.1):
//   - A server soldier (ServerSPAICharacterEntity, table 0x148643910; the person's own is a
//     ServerSoldierEntity, 0x1489A7080) keeps its position at +0x240 (a quaternion follows at
//     +0x250) and its components in a list at [+0x68]: a count byte at +8 and 32-byte entries
//     from +0x10, the component at +0x10 of each. Its AI brain (table 0x148648008) and its
//     server MotionMachine component (table 0x1488B3218) are among them; both point back at the
//     soldier + 0x17B0 from their +0x18. The MotionMachine player (table 0x1488B3AC0) is the
//     component + 0x6230.
//   - The brain's slot 39 is called 30 times a second on the server's AI thread: every call the
//     stage makes runs there (a table probe on the brain, see vtable_probe.h). A probe must copy
//     the whole table (618 entries): one cut at 48 crashed the game at slot 62.
//   - Mark: the server soldier's slot 128, 0x14502C0D0(soldier, &LinearTransform, 0), moves him.
//     Server and client agreed within 2 mm; dropped 1.4 m above the floor he fell to it. The
//     rotation in the transform is ignored: he keeps his heading.
//   - Face: his facing is a transform his motion machine keeps and turns by the animation every
//     tick. Its rotation, written once, turned a soldier 90 degrees, and he kept it (see Face).
//   - Cue: the player's slot 7, 0x143CCBB30(player, state, params, 0), plays a MotionMachine
//     external state; the states come from the level's PlayMotionMachineExternalStateEntity
//     objects (table 0x1488B2298; data [+0x38], state [data+0xA8], params data+0x20). A squad
//     mate played an explosion flinch on cue. The state must belong to the soldier's motion
//     machine: state +0x78 equals the player's +0x210.
//   - Hold: the brain's event handler 0x1437AA230 takes Pause 0x0DD8DDF7 and Unpause
//     0xCE2E462C as a 16-byte EntityEvent {0x148588E40, id, 0}; it acts while brain +0x80 is set.
//     It ran without trouble; its effect on an idle squad mate could not be seen (he stood still
//     either way, and stayed where he was put either way).
//
// Server soldiers are listed nowhere the plugin can reach, so Refresh finds them with a scan
// (seek.h, a few seconds) and pairs each with the client soldier standing in the same place.
// Every call checks the objects' tables first, so a soldier gone with a level is refused.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bf6d::stage {

struct Cue {
  uintptr_t state = 0;
  uintptr_t params = 0;
  std::string name;   // the state's sequence, e.g. AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_01
};

struct Status {
  bool scanning = false;
  bool ready = false;        // a scan has finished
  size_t soldiers = 0;       // server soldiers found
  size_t cues = 0;
  size_t warping = 0;        // cues left out: they warp the soldier away (core/cast CueStaysInPlace)
  double seconds = 0;        // the last scan took
  std::string error;
};

void Init(bool supported_build);
// Starts a scan for the server soldiers and the level's cues; false while one runs or the seek
// is busy with another scan.
bool Refresh(std::string* error);
Status Get();
std::vector<Cue> Cues();

// The client soldier's server twin, 0 when none stands within half a metre of him.
uintptr_t ServerOf(uintptr_t client_soldier);

// Moves the soldier's server twin to `position` (feet). He falls to the ground from above it.
bool Mark(uintptr_t client_soldier, const float position[3], std::string* error);
// As Mark, turned to heading (radians, as actors::Actor::heading counts it).
bool MarkFacing(uintptr_t client_soldier, const float position[3], float heading, std::string* error);
// Turns him to heading (radians, actors::Actor::heading's sense): writes the rotation of his motion
// machine's own transform (core/cast HeadingRotation) on his brain's update. Writing the game's
// other copies of his facing, or calling its facing setter (0x14502F090), does not hold: they are
// all recomputed from this one every tick.
bool Face(uintptr_t client_soldier, float heading, std::string* error);
// For research: his server soldier, brain and motion machine player, 0 where not found.
struct Parts {
  uintptr_t soldier = 0;
  uintptr_t brain = 0;
  uintptr_t player = 0;
};
Parts PartsOf(uintptr_t client_soldier);
// Plays cue `index` (of Cues()) on him.
bool Play(uintptr_t client_soldier, size_t index, std::string* error);
// Pauses or resumes his AI brain.
bool Hold(uintptr_t client_soldier, bool hold, std::string* error);

// For the editor: one request at a time on the stage's own thread, since a call waits up to
// 3 s for the game's AI thread and the editor draws on the game's presenting thread. A request
// made while one runs is dropped.
struct Outcome {
  bool busy = false;
  uint64_t serial = 0;   // counts finished requests
  bool failed = false;
  std::string note;      // a sentence for the person
};
void MarkLater(uintptr_t client_soldier, const float position[3], const std::string& name);
void PlayLater(uintptr_t client_soldier, size_t cue, const std::string& name);
Outcome LastOutcome();

// The director's marks (core/film.h, Item::marked): every soldier listed is kept standing on his
// mark from now on, and one no longer listed is let go where he stands. A soldier is moved at
// once when his mark moves (a drag in the picture), and again when he has strayed more than
// 0.4 m from it. A scan (Refresh) is started when one is needed. The moves run on a thread of the
// stage's own, one at a time, each on the soldier's brain update as Mark does.
struct Keep {
  uintptr_t client_soldier = 0;
  float position[3] = {0, 0, 0};   // his feet; he is put a little above it and falls onto the ground
  // With a facing, he is turned to it when it changes, after a move, and when he has turned
  // more than 3 degrees away from it.
  bool faced = false;
  float heading = 0;               // radians
};
void KeepMarks(const std::vector<Keep>& marks);
struct Kept {
  size_t marks = 0;      // soldiers being kept
  uint64_t moves = 0;    // moves made since the plugin came
  uint64_t turns = 0;    // turns made since the plugin came
  uint64_t releases = 0; // soldiers let go of by the level's own looping state (stage.cpp Release)
  uint64_t failures = 0;
  std::string error;     // the last move's that failed
};
Kept KeptState();

void Shutdown();

}  // namespace bf6d::stage
