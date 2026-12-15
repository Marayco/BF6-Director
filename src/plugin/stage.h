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
//     objects (table 0x1488B2298; data [+0x38], state [data+0xA8], params data+0x20) and from
//     that data by itself (table 0x1488BAA98), which stays loaded when the entities go with the
//     level's soldiers. A squad mate played an explosion flinch on cue. The state must belong to
//     the soldier's motion machine: state +0x78 equals the player's +0x210.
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

#include "core/cast.h"
#include "core/clip_fit.h"
#include "core/performance.h"
#include "core/root_motion.h"

namespace bf6d::stage {

struct Cue {
  uintptr_t state = 0;
  uintptr_t params = 0;
  std::string name;   // the state's sequence, e.g. AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_01
  float seconds = 0;  // how long it plays once through; 0 when that could not be read
  bool loops = true;  // it starts over until it is stopped (also said of one whose length is not known)
};

struct Status {
  bool scanning = false;
  bool ready = false;        // a scan has finished
  uint64_t readings = 0;     // scans finished: the film asks again what was refused before one (core AskAgain)
  size_t soldiers = 0;       // server soldiers found
  size_t spawners = 0;       // the level's spawners of AI soldiers
  size_t cues = 0;
  size_t warping = 0;        // cues left out: they warp the soldier away (core/cast CueStaysInPlace)
  size_t host_pool = 0;      // unique ClipPlayer parts usable as custom clip hosts (g_cues + single-part overflow)
  double seconds = 0;        // the last scan took
  double age = -1;           // seconds since the last scan finished; -1 before the first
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
// Moves the person's own soldier (a ServerSoldierEntity, with no brain of its own) to `position`
// with the transform turned to `heading`, on the update of the brain of `via`, an AI soldier of the
// level: his update is a point of the server's where its soldiers may be moved.
bool MoveOwn(uintptr_t via_client_soldier, const float position[3], float heading, std::string* error);
// Whether MoveOwn can find the person's soldier now; asked before anything else is moved for it. Starts
// a reading of the level when the stage has none yet (right after a swap).
bool CanMoveOwn(std::string* error);
// The person's own server soldier as the stage knows him now, 0 when it does not. Starts nothing.
uintptr_t OwnServerSoldier();
// Turns him to heading (radians, actors::Actor::heading's sense). His facing has two masters. While
// he plays an external state it is his body's: the rotation of his motion machine's own transform
// (core/cast HeadingRotation), from which the game's other copies are recomputed every tick. With
// nothing to play it is his AI's: where he aims (core/cast AimYaw), and his body is turned to that.
// Both are written, from the stage's own thread.
bool Face(uintptr_t client_soldier, float heading, std::string* error);
// For research: his server soldier, brain and motion machine player, 0 where not found.
struct Parts {
  uintptr_t soldier = 0;
  uintptr_t brain = 0;
  uintptr_t player = 0;
};
Parts PartsOf(uintptr_t client_soldier);
// For the walker (walker.h): runs function(args) on his brain's own update, on the server's AI
// thread, one call into the game at a time with the stage's own, and gives what it returned (rax).
bool CallOnBrain(uintptr_t client_soldier, uintptr_t function, const uint64_t args[4], uint64_t* result, std::string* error);
// For the vehicles (vehicles.h), which the stage's scan finds too: the level's vehicle spawners
// (ServerBFVehicleSpawnEntity, table 0x148610108) and spline followers (table 0x1486237F8) as the
// scans left them (Refresh first): the last scan's, then those known before that it missed and that
// still read as one (a scan misses an idle one, as it does a character spawner). Each is to be
// checked with IsVehicleSpawner or IsSplineFollower whenever it is used: an entity taken away with
// its sub-level may keep its table.
std::vector<uintptr_t> VehicleSpawners();
std::vector<uintptr_t> SplineFollowers();
// Whether the object reads as one of those (core/vehicle_spawner.h LooksLikeVehicleSpawner,
// LooksLikeSplineFollower): its table, its bus (an object of the game's: a spawner's at +0x38, a
// follower's at +0x30) and its data (a reflected data object: a spawner's at +0x40, a follower's at
// +0x38), the follower's part table at +0x40, and the spawner's handle and list, or the follower's state,
// as such an entity keeps them. Its table alone says nothing: a scan's hit is any word that holds the
// table's address, a copy on a thread's stack among them. Safe on any thread, the server's inside a call
// included.
bool IsVehicleSpawner(uintptr_t object);
bool IsSplineFollower(uintptr_t object);
// A vehicle spawner by its identity alone (LooksLikeVehicleSpawnerEntity: table, bus, data), whatever its
// handle and list read: for putting the level's own back after a call that faulted, which may have torn
// those very words. A new make or removal asks IsVehicleSpawner.
bool IsVehicleSpawnerEntity(uintptr_t object);
// Runs function(args) on the server's thread (a spawner's update, as the stage's own spawns are), one
// call into the game at a time with the stage's own, and gives what it returned. Needs a scan.
bool CallOnServer(uintptr_t function, const uint64_t args[4], uint64_t* result, std::string* error);
// The transform slot of a server entity's motion machine (body [entity+0x208], see Face): 16 bytes of
// place, then the turn (x y z w). A vehicle's too: writing it moves and turns the vehicle at once and
// for good, a spline follower's pull included. With `writing` the slot may stand further from the
// entity (core/cast SlotNearEnough). 0, with why, when it is not found.
uintptr_t MachineSlot(uintptr_t server_entity, bool writing, std::string* error);
// For research: his motion machine's own transform (position, then rotation; see Face) and where it
// is; with `write`, its position is set to that first.
bool MachinePlace(uintptr_t client_soldier, float out[8], uintptr_t* where, const float* write, std::string* error);
// Plays cue `index` (of Cues()) on him.
bool Play(uintptr_t client_soldier, size_t index, std::string* error);
// Ends what he is playing, a cue that loops included: the motion machine player's slot 11
// (0x143CCBD40(player, layer)) with the layer it plays on (the byte at player+0x3B8), on his
// brain's update. Measured live 2026-12-07 on the kneeling gear-up idle: the layer's state
// (player+0x220+layer*0x20) was empty 0.3 s later and he stood up within a second. The player's
// Stop (slot 9) and Interrupt (slot 10) alone left him kneeling.
bool Stop(uintptr_t client_soldier, std::string* error);
// Plays the first cue of that name that his motion machine takes (a level has a cue once for
// each kind of motion machine).
bool PlayNamed(uintptr_t client_soldier, const std::string& name, std::string* error);
// Whether he plays a cue the director gave him: one that loops until it is stopped, one that
// plays once for as long as it is (Cue::seconds of the world's own time: a frozen world holds it).
// The keeper of the marks leaves a performing soldier's facing alone and does not release him.
bool Performing(uintptr_t client_soldier);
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
void StopLater(uintptr_t client_soldier, const std::string& name);
Outcome LastOutcome();

// For the film's clips (core/performance.h, ClipFollower), by the cue's name. Carried out on a
// thread of the stage's own, the latest thing asked of a soldier in place of one still waiting;
// these never wait.
//   - Perform: he plays the cue on from `sixtieths` into it (60ths of a second; 0 its start), until
//     the film ends it: a clip longer than its cue holds the cue's last moment.
//   - Pose: he stands at that moment of the cue. Moving him to another moment of it is a write to
//     the cue's clock and shows at once; taking the cue up, or leaving it, blends over about 0.3 s
//     of the world's own time, which a frozen world is let pass for it.
//   - EndPerformance: he ends what the film has him at. One the film has at nothing is left alone.
// How a cue is held and started part-way in: stage.cpp, at g_roles. A cue without a clip of its own
// cannot be held (he stands as he is) and plays from its start. Each soldier of the film's is given
// a copy of the cue of his own while the level has one; two at one copy show the same moment.
void Perform(uintptr_t client_soldier, const std::string& cue, int sixtieths = 0);
// `units` into the cue in parts of a 60th, `substeps` parts to a 60th (core/performance
// PoseSubsteps; 1: `units` are 60ths). Parts are shown by cutting the clip's own time scale
// (stage.cpp CutClipLocked), put back when nobody of the film's is at it any more.
void Pose(uintptr_t client_soldier, const std::string& cue, int units, int substeps = 1, bool stride = false,
          const StrideFade& fade = {});
void EndPerformance(uintptr_t client_soldier);
// Whether the film has him standing at a moment of a cue (Pose).
bool HeldByTheFilm(uintptr_t client_soldier);
// A clip path's original un-cut length in 60ths (using the scale the level gave it before CutClipLocked
// cut clip+0x50 for substeps), or 0 when not loaded.
int ClipSixtiethsOf(const std::string& path);
// Where a cue takes him (core/root_motion.h): the trajectory of its clip, read from the level's
// copy of the cue, with the cue's own clock. A state's clip player part (table 0x1488B9EE0) plays a
// ClipControllerAsset (table 0x14854C688, at the part's +0x28 or +0x48) whose animation (+0x40) is
// a DctAnimationAsset (table 0x14854EBE0) and whose rate is the float at +0x54; the animation's
// data: holder [+0x58] (its low two bits cleared), [holder+0x20] a record of the key table (+4),
// the data's size (u32, +0xC) and the data (+0x10); the decoder's table of terms is at 0x1491E0480.
// Read once a cue and kept. False, with why, for a cue without such a clip, one whose data does not
// read, and one whose root leaves the ground (core/root_motion.h Grounded).
bool TravelOf(const std::string& cue, CueTravel* out, std::string* why);
// What the film last could not have of him ("<cue>: <why>"); empty when it had all it asked.
std::string FilmNote(uintptr_t client_soldier);

// Any animation clip of the level's (the browser's, plugin/anim_library.h) on the film: a clip whose
// label is the clip's path (core/anim_names IsClipPath) is asked for by Perform and Pose as a cue is.
// He plays it through a cue of the level's, its host (core/clip_swap ChooseHost): the clip is written
// into the host's clip player part (+0x28) in place of the cue's own, around a parked clock, and
// played, held and scrubbed as the cue would be, under the clip's own length (round(animation+0x34 /
// clip+0x50), core/clip_table ClipSixtieths); an idle or a loop starts over (core/anim_names
// ClipLoops). The level's clip and clock go back, in the reverse order, when nobody of the film's is
// at the part any more: End, Stop, a soldier gone, `stage clear` (ClearLevelLater), unload; and at
// once when the clip's key no longer gives it in the engine's table of assets (its partition went).
// TravelOf reads a path's root motion from the clip itself.
struct ClipSwap {
  uintptr_t part = 0;
  std::string host;                  // the cue that carries it
  uintptr_t own_clip = 0;            // the level's, put back
  uintptr_t clip = 0;                // the one in it now
  uint64_t key = 0;                  // its key in the engine's table of assets
  std::string clip_name;
  CueClock own_clock;                // the level's
  CueClock clock;                    // standing there now
  std::vector<uintptr_t> soldiers;   // client soldiers of the film's at it
};
std::vector<ClipSwap> ClipSwaps();
// What a clip must have to fit him (core/clip_fit.h): the rigs and DOF lists of the clips his own
// cues play. Empty while the level's cues are not known (Refresh) or he cannot be resolved.
ActorRig RigOf(uintptr_t client_soldier);

struct FilmHold {
  size_t posed = 0;     // soldiers the film has standing at a moment of a cue
  size_t playing = 0;   // soldiers playing a clip's cue
  size_t clocks = 0;    // cues' clocks that are the film's now, the level's own kept to put back
};
FilmHold FilmHolds();

// The director's marks (core/film.h, Item::marked): every soldier listed is kept standing on his
// mark from now on, and one no longer listed is let go where he stands. A soldier is moved at
// once when his mark moves (a drag in the picture), and again when he has strayed more than
// 0.4 m from it. A scan (Refresh) is started when one is needed. The moves run on a thread of the
// stage's own, one at a time, each on the soldier's brain update as Mark does.
struct Keep {
  uintptr_t client_soldier = 0;
  float position[3] = {0, 0, 0};   // his feet; he is put `lift` above it and falls onto the ground
  // 0.3 m while the mark's height is a guess; a few centimetres once the game's ground was asked
  // (plugin/ground.h), so that he does not drop each time he is moved.
  float lift = 0.3f;
  // With a facing, he is turned to it when it changes, after a move, and when he has turned
  // more than 3 degrees away from it.
  bool faced = false;
  float heading = 0;               // radians
  // His mark goes on with a cue that takes him somewhere (core/root_motion.h): he glides with it,
  // his place and turn written into his motion machine's own transform as soon as it has gone a
  // millimetre or turned a tenth of a degree, and is teleported only when it jumps (core/cast
  // CarryTravel).
  bool travels = false;
  // The game walks him along a walk of his film's (walker.h): his mark is where the walk ends, and
  // until it does he is the game's. He is not put back, turned or released meanwhile (each would end
  // the walk: a soldier of the director's own who strayed is settled, which stops what his AI is at).
  bool walking = false;
  bool grounded_reaction = false;
  float reaction_floor = 0;
  // Dynamic look-at / aim target tracking: updates facing via non-blocking FaceNow at travel cadence.
  bool aiming = false;
};
uint64_t KeepMarks(const std::vector<Keep>& marks);
// Waits up to `ms` for the keeper thread to apply the marks from `KeepMarks` revision `revision`
// (used by frame-by-frame video export so travelling actors move deterministically before capture).
bool WaitMarks(uint64_t revision, int ms);
// Waits up to `ms` for `revision` to be applied AND verifies every marked non-walking soldier has
// arrived on its authored pose via live client readback (core/cast.h ActorPosedWithin), retrying
// dropped glides once before timing out. Matches vehicles::WaitPosed for WYSIWYG export parity.
bool WaitMarksPosed(uint64_t revision, int ms);
// Every kept soldier is put on his mark once more, strayed or not (others may have pushed him).
void PutBackAll();

// A soldier of the director's own: a new one, made by the game's own spawn code, not one of the
// level's taken over. Measured in the running campaign on 2026-12-07 (Prologue, pid 4820):
//   - Each AI soldier of the level was made by a pair of spawners: a ServerDiceAISpawnerEntity
//     (table 0x14862CCA8), which makes an AI player, and the ServerSPAICharacterSpawnEntity (table
//     0x148643230, 0xA80 after it), which builds the soldier for that player from the blueprint
//     DiceAI/SP/Soldier/Glacier_SPAISoldier. A server soldier keeps its character spawner at
//     +0x130; that one keeps a handle to its AI spawner at +0x240 ([[+0x240]] - 8).
//   - The Spawn event (0x0DC320DE) given to the AI spawner's handler 0x141423760 while its state
//     byte (+0xC0) is 0 runs the level's own chain once more: a job of the game's makes one more
//     AI player (0x142365F60; the AI manager [0x14A02BF08] went from 31 players to 32) and hands
//     it to the character spawner, which takes the request (+0x2BF pending, +0x170 the player).
//   - The character spawner then waits while its first soldier lives: its limit of soldiers alive
//     is 1 (the int its +0x190 points at, its data + 0x124). With +0x190 on the data's own -1
//     (data + 0x120: no limit) its next update built the soldier within 0.3 s: its list
//     (+0x250/+0x258) went from one soldier to two, its count (+0x16C) from 1 to 2, and the
//     client had 33 soldiers where it had 32. The pointer is put back at once.
//   - The new soldier has a brain and a motion machine as the level's have, and stood where he
//     was made for as long as he was watched; he is moved, turned and cued as they are.
// More of the same day (pid 82644):
//   - A spawner makes a soldier of any kit the game has loaded, not only its own: the kit is
//     written where the spawner reads it for as long as the request takes. That is a record of
//     the level's for a spawner placed by a prefab (stage.cpp KitRecordOf: 23 of the Prologue's
//     ambient spawners share one), else the AI spawner's data ([ai+0x38]+0x20).
//   - The request needs no soldier: it is made from a spawner's own update (slot 11, 30 a second,
//     in a frozen world too). Not every spawner is updated; any that is carries the request for
//     any other (stage.cpp OnSpawner).
//   - A spawner that holds no soldier makes one within its own limit, and he is then the only
//     one it has: he can be taken away again (Unspawn takes all a spawner's soldiers, never one).
//   - Whether a soldier comes with his weapon in his hands goes by the spawner (core/cast Arms):
//     the squad's Support, Recon and Assault spawners gave every kit with empty hands, the
//     Engineer's and the ambient ones armed. It is read on the client soldier ([+0x1700]+0x81 is
//     1 while the weapon is put away) and learned; a soldier who came with empty hands is made
//     again elsewhere when that promises better (core/cast WorthMakingAgain).
//   - A new soldier's AI is paused (Hold): he stands where he is put and does nothing by himself.
// Spawner updates run while the world stands still; what a request sets off does not: a frozen
// world takes a breath for it (world_time.h), as for every other thing the stage asks of the game.
// Spawn puts him at `position` (his feet), turned to `heading` (radians). A soldier made before
// that no actor has any more (`taken` are the soldiers in use) is given again rather than
// another made. Only a request: it takes up to some seconds on a thread of the stage's own, one
// at a time, and LastSpawn says how the last one went.
struct Spawned {
  bool busy = false;          // the stage's thread is at work (a soldier made or taken away)
  uint64_t serial = 0;        // counts finished requests for a soldier
  bool failed = false;
  std::string note;           // why, as a sentence
  uintptr_t client_soldier = 0;
  bool made = false;          // a new one was made (false: one made before was given again)
};
// `kind` is one of Kinds(), or 0 for the level's ordinary soldier; `lift` as Keep's. With `park`,
// that soldier is first moved to `park_at`, out of the way (the catalog's booth: the one who stood
// there makes room for the next). False when the stage is at work: nothing was asked.
bool SpawnLater(const float position[3], float heading, const std::vector<uintptr_t>& taken, uint64_t kind = 0,
                float lift = 0.3f, uintptr_t park = 0, const float* park_at = nullptr);
Spawned LastSpawn();
// The kinds of soldier this level can make: every kit the game has loaded that names a character
// and that the campaign can draw (core/cast KitOffered), read from the game's table of assets
// (stage.cpp LoadedKits). Read live 2026-12-07 in the Prologue: 27 kits loaded, 22 offered (enemy
// Assault, Engineer and Recon, friendly Assault, Engineer and Recon, the squad's named members,
// pilots and others), where the level's own spawners give five. Empty until a scan (Refresh) has
// finished.
struct Kind {
  uint64_t id = 0;        // the kit
  std::string name;       // core/cast KitLabel of its path
  std::string kit;        // the path
  size_t spawners = 0;    // the level's spawners that give it as they stand
  size_t ready = 0;       // spawners that can make one now (any spawner makes any kind)
  size_t made = 0;        // soldiers of this kind the stage made
};
std::vector<Kind> Kinds();
// The soldiers the stage made, with what was read when each was: the proof that he is new.
struct Made {
  uintptr_t client_soldier = 0;  // 0 while he is being made, or when his client half never showed
  uintptr_t server_soldier = 0;
  uintptr_t spawner = 0;         // the character spawner that built him
  uint64_t kind = 0;             // Kinds(): the kit he was asked for
  std::string kit;               // its path
  bool right = false;            // he was not seen to be of another kit (one who was is never given to an actor)
  bool armed = false;            // his weapon was seen in his hands
  size_t spawner_before = 0;    // soldiers in its list before and after
  size_t spawner_after = 0;
  size_t players_before = 0;     // AI players of the game before and after
  size_t players_after = 0;
  size_t clients_before = 0;     // soldiers on the client before and after
  size_t clients_after = 0;
  double seconds = 0;            // from the request to the soldier
};
std::vector<Made> MadeSoldiers();
bool IsMade(uintptr_t client_soldier);
// A soldier the plugin before made, handed on with the film (core/film_carry.h CarriedLease): his
// record is this stage's from now on. False when his server half or his spawner does not hold, or he
// is known already.
bool Adopt(uintptr_t client_soldier, uintptr_t server_soldier, uintptr_t spawner, uint64_t kind, const std::string& kit);
// The soldiers the director hands on to the next plugin: when the stage leaves, they and their spawners
// stay, where every other soldier it made goes (regression, 2026-12-08: a swap took the actors' away).
void LeaveStanding(const std::vector<uintptr_t>& client_soldiers);
// A soldier of the director's own does nothing by himself: his AI is held from the moment he is
// made, and nothing is left lying in his motion machine's mailbox (core/cast ShouldClearMailbox).
// The level plays a state of its own on what some of its spawners make, each time one is made there
// and about a second after (measured live 2026-12-07, the Prologue emptied: of 22 ordinary spawners
// 12 gave their new soldier the vignette of the soldier they made for the level, where he stood or
// at a post up to 22 m away); and a cue that plays once stays in the mailbox when it is over, which
// sent five of 22 walking off, one of them 66 m (2026-12-08). The stage takes both out: when it
// places him, and from its keeper for every soldier it made, on a mark or not.
//
// And some kinds set off the moment they are made, before their AI is held (2026-12-08: three or
// four of the Prologue's 22, the squad's at a run); a walk begun goes on, held or not. A state in
// his mailbox ends it for good, so the stage plays a flinch and takes it out 0.2 s later, of which
// nothing shows. A new soldier is settled in that order (core/cast NextToSettle): mailbox emptied,
// walk ended, put on his place, turned. The level's state reaches him up to a second and a half
// after he is made, which may be after that: the keeper looks at a new soldier on every pass, takes
// it out and puts him back where he was put (measured: all 22 on their places, turned, and still
// there a minute later, on the server and in the picture).

// The level's spawners that give a kit, as core/cast takes them: how many soldiers each has, how
// many of those the stage made, and what it is known to give.
std::vector<SpawnerSlot> Spawners();
// Asks these spawners to take all their soldiers away (the game's Unspawn): the level's own and
// the director's alike. On the stage's thread; false when it is at work.
bool UnspawnLater(const std::vector<uint64_t>& spawners);
// Every AI soldier of the level goes: each spawner that has soldiers takes them away. Measured
// live 2026-12-07 in the Prologue: its 67 AI soldiers were gone, their client halves with them,
// and none came back; the spawners made soldiers again afterwards. The person's own soldier stays.
// So do the soldiers in `keep` (the film's actors'): their spawners are passed over, and with them
// any soldier of the level's that shares one (a spawner takes all its soldiers away or none).
struct Cleared {
  bool busy = false;
  uint64_t serial = 0;   // counts finished requests
  bool failed = false;   // soldiers are left
  std::string note;      // how many, and the exact cause, as a sentence (commands, the log)
  std::string why;       // only why, in the words the editor shows
  size_t spawners = 0;   // spawners that took their soldiers away
  size_t soldiers = 0;   // soldiers that went
  size_t left = 0;       // soldiers on the client afterwards; the person's own and the kept not counted
};
bool ClearLevelLater(const std::vector<uintptr_t>& keep = {});
Cleared LastClear();

struct Kept {
  size_t marks = 0;      // soldiers being kept
  uint64_t moves = 0;    // moves made since the plugin came (teleports)
  uint64_t glides = 0;   // steps of a travelling mark written into the motion machine (stage.cpp Glide)
  uint64_t turns = 0;    // turns made since the plugin came
  uint64_t releases = 0; // soldiers let go of by the level's own looping state (stage.cpp Release)
  uint64_t quieted = 0;  // times something was taken out of the mailbox of a soldier of the director's own
  uint64_t paths = 0;    // times the following of a waypoint path was paused for one (stage.cpp HoldPaths)
  size_t pinned = 0;     // of the director's own, those the game holds off their marks now (core/cast Pin)
  uint64_t failures = 0;
  std::string error;     // the last move's that failed
};
Kept KeptState();

bool Shutdown();

}  // namespace bf6d::stage
