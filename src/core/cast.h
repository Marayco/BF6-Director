#pragma once

// Which soldiers the director draws, and which one + takes for an actor.
//
// The director's actors are soldiers of the level that the director took into the film (the
// outliner lists only them). The level's other soldiers are the pool + takes from; the person's
// own soldier is never an actor.

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "core/film.h"

namespace bf6d {

// The director's switches over the soldiers.
struct Cast {
  bool level_hidden = true;    // the level's soldiers that are not actors are not drawn: the director's default
  bool own_hidden = true;      // the person's own soldier is not drawn: the director's default
};

enum class Role { Own, Level, Actor };

// Whether a soldier is drawn. An actor is drawn unless it was hidden on its row
// (`actor_hidden`); the person's own soldier follows own_hidden, and the level's other soldiers
// follow level_hidden.
bool WantDrawn(const Cast& cast, Role role, bool actor_hidden);

// What the director writes for one soldier that it wants drawn or not (`want`) and that is
// drawn now or not (`drawn`): nothing, draw it, or stop drawing it. It draws again only a soldier
// it hid itself (`hid`): one the game keeps out of the picture for its own reasons stays so.
enum class CastWrite { None, Draw, Hide };
CastWrite CastFor(bool want, bool drawn, bool hid);

// The soldiers the director hid (`hidden`), after it draws all of them again but `stay`
// (actors::ShowAllBut). `listed`: those a look at the game's lists found; `whole`: the look went
// through every list to its end. A look cut short (the game changed a list under it) says nothing of
// those it did not reach: they stay the director's hidden, to be drawn at the next look, since only a
// soldier the director hid is ever drawn again (CastFor). One is forgotten only when a whole look
// missed him: he left the level. Regression, 2026-12-09: one cut-short look lost a hidden soldier.
struct ShowingAgain {
  std::vector<uint64_t> draw;   // listed, hidden and not to stay: draw them now
  std::vector<uint64_t> kept;   // still the director's hidden afterwards
};
ShowingAgain ShowAgain(const std::vector<uint64_t>& hidden, const std::vector<uint64_t>& listed, bool whole,
                       const std::vector<uint64_t>& stay);
// The same for one soldier (actors::SetVisible): forget him only if a whole look did not find him.
bool ForgetHidden(bool found, bool whole);

// The soldiers a clear of the level (the calm stage, Clear level) keeps: those the film's actors were
// given (`leased`), those still carried over a swap, the one the catalog shows (0: none) and any actor
// a look found (`looked`), once each. Not from a look alone: a wave spawning is when a look is cut
// short, and an actor it missed went with the level's soldiers (regression, 2026-12-09).
std::vector<uint64_t> KeptFromAClear(const std::vector<uint64_t>& leased, const std::vector<uint64_t>& carried,
                                     uint64_t booth, const std::vector<uint64_t>& looked);

// A soldier + may take: one of the level's, not the person's own and not an actor already.
struct Candidate {
  uint64_t id = 0;
  float position[3] = {0, 0, 0};   // its feet
};

// The soldier + takes: the one nearest the middle of the picture seen through `view` (by the
// angle between the view's axis and the soldier's chest, 1.2 m above its feet), among those in
// front of the camera and inside its field of view (`view.fov` up and down, `aspect` times as
// wide); of two within a degree of each other, the nearer. 0 when none is in the picture.
uint64_t SoldierInTheMiddle(const CameraView& view, float aspect, const std::vector<Candidate>& soldiers);

// The picture seen through `view` (`view.fov` up and down, `aspect` times as wide, its roll
// included) as the editor's monitor shows it: (u, v) from its top left corner, 0 to 1 across and
// down. Where a point of the world shows in it; false when the point is not in front of the camera.
// Clip a whole segment before perspective division. Both endpoints may be outside the picture.
bool PictureSegment(const CameraView& view, float aspect, const float a[3], const float b[3], float uv[4]);
bool PictureOf(const CameraView& view, float aspect, const float world[3], float* u, float* v);

// The point of the level plane `height` metres up that shows at (u, v) in the picture: where a
// click there puts an actor's feet. False when the line from the camera through (u, v) does not
// meet the plane in front of it, or meets it farther than `farthest` metres away (near the
// horizon a pixel spans kilometres).
bool GroundAt(const CameraView& view, float aspect, float u, float v, float height, float farthest, float out[3]);

// The floor an actor stands on is the first thing met going straight down from this far over his
// mark: high enough to find the floor when the mark lies a little under it or a step rises, low
// enough not to take a table or a truck bed over a crouching soldier for it (measured live
// 2026-12-07: of the Prologue's 35 soldiers, 32 stood within 4 mm of the floor the game's ray cast
// gave; one sat 1.3 m under something).
constexpr float kFloorReach = 0.6f;
constexpr float kFloorDepth = 60.0f;   // and this far under it

// The line of sight through (u, v) of the picture: from the camera's place (`origin`) along
// `direction`, a unit vector. The game's ray cast follows it to what the pointer is on.
void RayThrough(const CameraView& view, float aspect, float u, float v, float origin[3], float direction[3]);

// A circle lying level around `centre`, `radius` metres, as `count` points of the picture ((u, v)
// pairs in `uv`, 2 * count floats): the ring under an actor, as the camera sees it, roll and all.
// False when a point of it is not in front of the camera.
bool RingInPicture(const CameraView& view, float aspect, const float centre[3], float radius, int count, float* uv);

// The outline of a soldier standing at `feet`, flat towards the camera: where a new actor will be.
struct Figure {
  std::vector<float> body;      // (u, v) pairs, a closed outline from his feet to his shoulders
  float head[2] = {0, 0};       // the middle of his head
  float head_radius = 0;        // in picture heights
};
bool FigureInPicture(const CameraView& view, float aspect, const float feet[3], Figure* out);

// The soldier a click at (u, v) is on: of those whose figure (a soldier's width, from the feet to
// his height) covers the point in the picture, or comes within `reach` of it (a share of the
// picture's height), the nearest to the camera. 0 when the click is on none.
uint64_t SoldierAt(const CameraView& view, float aspect, float u, float v, const std::vector<Candidate>& soldiers,
                   float reach);

// Whether a cue of the level (a motion machine state, by its name) keeps its soldier where he
// stands. Those that warp him to a post of their own, or to the map's origin, do not.
bool CueStaysInPlace(std::string_view name);

// An actor's facing. A heading is in radians about the vertical axis, as actors::Actor::heading and
// the free camera count it: a soldier at heading h looks along (-sin h, 0, -cos h).
// The game keeps a soldier's facing as a turn about the vertical axis in his motion machine's
// stored transform (x, y, z, w); HeadingRotation gives that turn for a heading, and
// HeadingOfRotation reads one back (q and -q alike).
void HeadingRotation(float heading, float q[4]);
float HeadingOfRotation(const float q[4]);
// The heading that faces `to` from `from` (the heights are ignored).
float FacingToward(const float from[3], const float to[3]);
// How far apart two headings are, the short way round: 0 to pi.
float HeadingApart(float a, float b);
// Where a soldier aims, as the game keeps it for a heading: pi minus the heading, from 0 up to a
// whole turn. A soldier with nothing to play is turned to it by his own AI and kept there (measured
// live 2026-12-08: with only his body turned he was turned back within 0.4 s every time; with this
// written he turned to it and stayed), so a turn is written to both.
float AimYaw(float heading);

// A kept soldier the level keeps taking back: some levels hold a soldier in a looping state of
// their own that snaps him to a post and undoes his turns (measured live 2026-12-07, Soldier 21
// of the Prologue: back to his post 4.7 m away every 1.3 s). One in-place cue replaces that state.
struct Tug {
  std::vector<double> put_backs;   // seconds when the keeper put him back after he strayed
  int failed_turns = 0;            // turns the game undid, in a row
  double released_at = -1e9;       // seconds of the last release
};
// Three put-backs within 8 s, or two undone turns in a row; never twice within 20 s. And never a
// soldier of the director's own (`made`): nothing of the level's holds him once its state is
// stopped (ShouldClearMailbox), so one who is pushed off his mark is put back and no more.
bool ShouldRelease(const Tug& tug, double now, bool made);

// A soldier of the director's own the game holds off his mark: each settle (plugin/stage.cpp
// SettlePlaced) ends with him still off it. Regression, 2026-12-09 (pid 24152): Actor 1 was held 88
// m away from 14:40, and the keeper settled him every 2.2 s for 3.5 hours (707 settles, two
// teleports each), none of which held; what held him is not known. After kPinTries such settles in
// a row, one release (an in-place cue, as for the level's own looping states) is tried and settled
// after; then he is settled again only after kPinRest seconds, twice that the next time, up to
// kPinRestMost. A settle that holds, or a mark moved, starts it over.
struct Pin {
  int failed = 0;           // settles in a row that left him off his mark
  bool released = false;    // the release was tried since the last settle that held
  double rest = 0;          // seconds left between settles now
  double next = 0;          // seconds: no settle before this
};
enum class PinStep { Settle, Release, Wait };
inline constexpr int kPinTries = 3;
inline constexpr double kPinRest = 30.0;
inline constexpr double kPinRestMost = 600.0;
PinStep NextForPinned(const Pin& pin, double now);
void NoteSettle(Pin* pin, bool held, double now);
void NoteRelease(Pin* pin);
bool PinnedNow(const Pin& pin);
// The cues to try for a release, best first: flinches from the front, then other flinches, then
// the rest (a cue plays only on the kind of motion machine it was made for).
std::vector<size_t> ReleaseCues(const std::vector<std::string>& names);

// A soldier of the director's own does nothing by himself. The level plays a state of its own on
// what some of its spawners make (measured live 2026-12-07 in the Prologue, emptied: a new soldier
// of 12 of 22 ordinary spawners was given the vignette, or taken to the post, of the soldier that
// spawner made for the level, about a second after he was made and again for each one made there;
// he looped it until it was stopped, and stopped it stayed away). `in_mailbox` is the state in the
// layer his motion machine plays external states on (0 for none), `played` the state the director
// last played on him (0 for none): what is there and is not the director's is the level's.
bool PlayedByTheLevel(uint64_t in_mailbox, uint64_t played);
// Whether what lies in the mailbox of a soldier of the director's own is to be taken out: the
// level's state, and the director's own cue once it is over (`performing` false). A cue that plays
// once stays there when it has ended, and the game then takes the soldier for busy with it: his AI
// lets go of him, and he may walk off (measured live 2026-12-08 on 22 made soldiers: the five who
// left their marks, one of them 66 m, all had a finished cue lying there; none of the fifteen with
// an empty mailbox moved in an hour; with it taken out the five stood still). With nothing there
// his AI, which the stage holds, keeps him where he stands and facing where he aims (AimYaw).
bool ShouldClearMailbox(uint64_t in_mailbox, uint64_t played, bool performing);

// Whether a soldier seen at `before` and, `seconds` later, at `after` walks: he moves along the
// ground at more than a stroll's start. A fall is no walk, and neither is the game's own unrest.
// Some kinds of soldier set off the moment they are made, before the stage has their AI held, and
// a walk begun goes on to its end, held or not (measured live 2026-12-08: a squad soldier ran on at
// 4.7 m/s for as long as he was watched, another had gone 9.9 m before he stood).
bool Walks(const float before[3], const float after[3], float seconds);
// How long on the clock to wait between the two looks, for the speed the world runs at (1 as the
// game has it): two ticks of the world's own time, 0.4 s at most. 0 when even that is too little of
// the world's time to tell a walk by (a world that stands, or a frozen one taking a breath).
float WalkLookSeconds(float time_scale);

// Whether to ask (again) for what lies in a soldier's mailbox to be taken out. `in_mailbox`: the
// state there; `asked`: the state last asked out of it (0 for none), `since` seconds ago. What was
// asked goes when his motion machine next runs: within a tick or two in a world that runs, and in a
// frozen one not until it moves, however often it is asked (measured live 2026-12-08). So it is
// asked once, and again only in a world that runs and has had its time.
bool AskOut(uint64_t in_mailbox, uint64_t asked, double since, bool frozen);

// A soldier of the director's own just put in his place, as he is found.
struct Standing {
  bool mailbox = false;   // something lies in his mailbox that is to be taken out (ShouldClearMailbox)
  bool fresh = false;     // he was made just now: his AI may have begun something before it was held
  bool walking = false;   // he moves along the ground by himself (Walks)
  float off = 0;          // metres from where he was put, along the ground
  bool turned = false;    // he was turned as asked, and it held
  bool refused = false;   // the last turn did not hold
};
// What has been tried on him so far, each counted.
struct Tried {
  int cleared = 0;
  int stilled = 0;
  int put_back = 0;
  int turned = 0;
};
enum class Settle { Done, ClearMailbox, Still, PutBack, Turn };
constexpr float kOffMark = 0.1f;   // metres off his place before he is put back on it
constexpr int kSettleTries = 2;    // times each thing is tried on one soldier
// What he needs next, one thing at a time and in the order that works (measured live 2026-12-08 on
// 22 new soldiers): what the level plays on him is taken out first (it takes him to a post of its
// own, one 23 m away, and holds his facing); then a walk is ended, or whatever keeps a turn from
// holding (put back walking, he walks on from his mark; the stage ends it with a state in his
// mailbox, taken out again at once), and for one just made that is done once whether he is seen to
// walk or not (in a frozen world a walk begun does not show until the world runs: one placed frozen
// ran 7 m when it did, and stayed when what his AI was at had been ended while it stood); then he
// is put back on his place; then turned. Each thing is tried kSettleTries times: what does not work
// is left and the rest still done.
Settle NextToSettle(const Standing& standing, const Tried& tried);

// How often the mailbox of a soldier of the director's own that no mark keeps is looked at: on
// every pass while he is new, since the level's state reaches a new soldier up to a second and a
// half after he is made (measured live 2026-12-08) and takes him away at once; once a second after.
// `age`: seconds since he was put in his place; `since`: seconds since everyone was last looked at.
constexpr double kFreshSeconds = 4.0;
bool SweepDue(double age, double since);

// A soldier of the director's own does not walk the level's waypoint paths (patrol routes). For
// each AI agent the game keeps the path he follows (`path`, -1 for none) and a word of `flags`, of
// which its own Pause sets kPathPaused; while it is set no move is asked of him, whatever holds
// his AI (which does not stop a path: plugin/stage.cpp HoldPaths has the measurements). True when
// he follows a path and its following is not paused: the stage then sets the bit. The game clears
// it whenever it sets him off anew, so the stage looks again and again.
inline constexpr uint32_t kPathPaused = 0x200;
bool ShouldPausePath(int32_t path, uint32_t flags);

// The person's own soldier among `all` the soldiers of the level: the one the game's pointer to
// the person's player names (`named`, 0 when it led nowhere) while he is one of them; else the only
// one `of_own_class`, the class the game builds the person's soldier from (the AI's are of
// another). 0 when neither tells. The pointer went stale when a checkpoint was loaded again
// (measured live 2026-12-08): the person's own soldier was then taken for one of the level's.
uint64_t OwnSoldier(uint64_t named, const std::vector<uint64_t>& all, const std::vector<uint64_t>& of_own_class);

// A soldier of the director's own is made by one of the level's spawners, run once more
// (plugin/stage.h Spawn). `kind` is what the spawner makes (the kit it gives its soldier);
// `ready` says it can take a request now.
struct SpawnerChoice {
  uint64_t id = 0;
  uint64_t kind = 0;
  bool ready = false;
};
// The spawner a new soldier comes from: `preferred` (the one used before) while it is ready; else
// the first ready one of the kind most of the level's spawners are (the ordinary soldier, not a
// squad mate with a part of his own); else any ready one. 0 when none is ready.
uint64_t DefaultSpawner(const std::vector<SpawnerChoice>& spawners, uint64_t preferred);
// The spawner a soldier of one `kind` comes from: `preferred` while it is ready and of that kind,
// else the first ready one of the kind. 0 when none is.
uint64_t SpawnerOfKind(const std::vector<SpawnerChoice>& spawners, uint64_t kind, uint64_t preferred);

// What a kind of soldier is called: the name of the kit its spawner gives him, without the
// engine's marks ("Game/.../PDAISC_Enemy_Assault_SP_Build_Random" is "Enemy Assault"). "Soldier"
// when the path names nothing.
std::string KitLabel(std::string_view path);

// Whether the catalog offers a kit the level carries (by its path): one of the campaign's. A
// multiplayer kit's soldier is made and nothing of him is drawn (its meshes are not loaded in the
// campaign: measured live 2026-12-07).
bool KitOffered(std::string_view path);

// Whether a spawner's soldiers come with their weapon in their hands or put away. It goes by the
// spawner, not by the kit (measured live 2026-12-07, the same note: three kits on five of the
// Prologue's spawners; the squad's Support, Recon and Assault spawners gave every kit with empty
// hands, the Engineer's and an ambient soldier's gave every kit armed, paused or not), and nothing
// read of a spawner says which: it is learned by looking at its soldiers. A soldier is looked at
// once his weapon has settled: one of the squad's three had it in his hands as he appeared and put
// it away within two seconds (the stage waits, plugin/stage.cpp MakeAt).
enum class Arms { Unknown, Armed, Unarmed };
// What a spawner is known to give after one of its soldiers was looked at. One the director made
// (`ours`) settles it. One of the level's own is a first guess, taken only while nothing is known:
// he may have put his weapon away for what he is doing (10 of the Prologue's 28 ambient soldiers
// had, and their spawners arm what they make).
Arms ArmsSeen(Arms known, bool armed, bool ours);

// What one look at a new soldier's weapon says of the spawner that made him. He may put it away
// for a state the level plays on him the moment he is made, which says nothing of the spawner
// (measured live in the Prologue: one who had it in his hands as he appeared put it away 0.35 s
// later, as the level's `Player` state arrived, 2026-12-08; another came with it put away under a
// forklift vignette and had it in his hands 60 ms after the state was taken out). `as_it_is_ms`:
// how long his weapon has been as it is; `quiet_ms`: how long his mailbox has held nothing of the
// level's (0 while it does). In his hands it counts after kWeaponSteadyMs, whatever plays; put
// away, once it has been away, and his mailbox quiet, for kWeaponWatchMs.
enum class WeaponLook { Wait, InHands, PutAway };
inline constexpr int kWeaponSteadyMs = 400;
inline constexpr int kWeaponWatchMs = 1500;
WeaponLook WeaponSeen(bool in_hands, int as_it_is_ms, int quiet_ms);

// Whether a spawner gives the kit it is asked for (the kit is written where the spawner reads it
// for the request: a record of the level's for a spawner a prefab placed, else its AI spawner's
// data; plugin/stage.h), or a soldier of its own whatever is asked. That goes by the spawner too
// (measured live 2026-12-07 in the Prologue: the 26 spawners that read a record and the squad's
// four gave each kit asked; four whose data names the enemies' assault kit gave another soldier),
// and is learned by looking: a soldier's character (the model the game built him from) is one of
// his kit's, or it is not. One the director made settles it; of the level's own only one who is of
// his spawner's kit says something (another may be a soldier made there for another kit).
enum class Kits { Unknown, Given, Ignored };
Kits KitsSeen(Kits known, bool given, bool ours);

// One of the level's spawners, as the stage reads it (plugin/stage.h).
struct SpawnerSlot {
  uint64_t id = 0;
  std::string kit;     // the kit it gives its soldiers; empty when it has none
  int alive = 0;       // its soldiers that live
  int ours = 0;        // of them, those the director made
  bool ready = false;  // it can take a request now
  Arms arms = Arms::Unknown;
  Kits kits = Kits::Unknown;
  bool walks = false;  // its soldiers follow one of the level's waypoint paths (ShouldPausePath)
};
// How a soldier of one kit is made.
struct SlotChoice {
  uint64_t spawner = 0;
  bool swap_kit = false;    // the spawner gives another kit: his is written in for the request
  bool lift_limit = false;  // it has a living soldier: its limit of one alive is lifted for the request
  bool alone = false;       // he will be its only soldier
  bool ordinary = false;    // it is one of the level's ordinary soldiers' (CommonestKit)
  bool walks = false;       // its soldiers follow a path of the level's: his following is paused
  Arms arms = Arms::Unknown;   // what the spawner is known to give
  Kits kits = Kits::Unknown;
};
// The spawner a soldier of `kit` comes from, of those that can take a request: one not known to
// make its own soldier whatever is asked before one that is; then one of the level's ordinary
// soldiers' (of the kit most of its spawners give) before any other, because what a new soldier
// does by himself goes by his spawner, not by his kit: the level plays its states on what a
// spawner makes and gives him his orders. Measured live in the Prologue: its ambient soldiers'
// spawners gave every kit, armed, and their soldiers stood where they were put (2026-12-07 and
// -08, 22 kinds); the squad's had every turn undone, and the ones the level keeps for its battle
// fought, until the person's own soldier was killed (2026-12-08; with the order before this one,
// which put a weapon and being alone first, one soldier misread with empty hands sent the next
// twenty to those). Then one whose soldiers do not walk a path of the level's: such a soldier sets
// off along it the moment he is made, held or not, and each one made there sets the others off
// again (3 of the Prologue's 23 ordinary spawners, the first of them among them, 2026-12-08; the
// stage pauses the following, ShouldPausePath, which shows as a start and a stop). Then one not
// known to give empty hands; then one he will be alone in (it can
// take him away again without taking anybody else: each new soldier gets a spawner of his own
// while there is one); then one proven (seen to give the kit asked, armed); then one seen to arm;
// then one seen to give the kit asked; then one that holds only the director's own; then one that
// gives his kit as it is; the earlier of two as good. What an untried spawner gives is seen as
// the soldier is made, and he is made again elsewhere when it is wrong (WorthMakingAgain). False
// when none can take a request, or without a kit. The choice says what its spawner is known for:
// the stage refuses one known to ignore the kit, and says so when it is not an ordinary one.
// Per-spawner live soldier ceiling observed in Frostbite's ServerDiceAISpawnerEntity (measured live
// 2026-12-10: a spawner with 4 living soldiers silently ignores Spawn events with pending=0).
inline constexpr int kSpawnerMaxAlive = 4;
bool ChooseSlot(const std::vector<SpawnerSlot>& slots, std::string_view kit, SlotChoice* out);
// Same as ChooseSlot, skipping any spawners in `skip` (e.g. ones that just refused to build a soldier).
bool ChooseSlot(const std::vector<SpawnerSlot>& slots, std::string_view kit, const std::vector<uint64_t>& skip,
                SlotChoice* out);
// A soldier who came out wrong (of another kind than asked, or with empty hands) is made again
// elsewhere, this many times at most for one soldier.
inline constexpr int kArmedTries = 4;
// Whether to: `spawner`, where he was made, holds him alone (it can take him away without taking
// anybody else), and of the others the one a soldier of `kit` would come from promises better
// than `spawner` is now known to give: the kit asked where his was ignored; or, the kit being
// given, an ordinary spawner where his is another kind's; or, both the same, a weapon in his hands
// where his were empty. So never for his weapon from an ordinary spawner to another kind's.
bool WorthMakingAgain(const std::vector<SpawnerSlot>& slots, uint64_t spawner, std::string_view kit);
// The level's ordinary soldier: the kit most of its spawners give, the earlier of two as common.
// Empty when none has a kit.
std::string CommonestKit(const std::vector<SpawnerSlot>& slots);
// A spawner takes all its soldiers away at once (the game's Unspawn): it may be asked to when it
// has soldiers and every one of them is the director's own.
bool MayUnspawn(const SpawnerSlot& slot);
// When the campaign's 99-player AI pool is full, picks an ambient level-only spawner (alive > 0,
// ours == 0, not in `skip`) to unspawn so a new film actor can be created without touching any
// film actor. Prefers ordinary ambient spawners over special/story spawners. 0 when none exists.
uint64_t ChooseReclaimSpawner(const std::vector<SpawnerSlot>& slots, const std::vector<uint64_t>& skip = {});

// The film's actors are made to match the film: an actor of a kind (Item::kit) that has no
// soldier gets one, and a soldier the director made that no actor has is taken away again.
struct CastActor {
  int item = 0;
  std::string kit;        // empty: one of the level's taken into the film, never made
  uint64_t soldier = 0;   // the soldier he has; 0 for none
};
struct CastSoldier {      // a soldier the director made
  uint64_t soldier = 0;
  std::string kit;
  uint64_t spawner = 0;
  bool removable = false; // his spawner holds only the director's own (MayUnspawn)
  bool fresh = false;     // nobody has had him for less than kSpareGrace (Fresh): he stays for now
  bool unseen = false;    // the look did not find him: given to nobody, and his spawner takes nobody away
};
struct CastPlan {
  int give_item = 0;              // this actor is given give_soldier, a spare one of his kind
  uint64_t give_soldier = 0;
  int make_item = 0;              // else a soldier is made for this actor
  std::vector<uint64_t> unspawn;  // spawners to ask to take their soldiers away
};
// One step at a time: the first actor of a kind without a soldier is given a spare soldier of his
// kind (one no actor has) or, with none, has one made. Only when every actor has his soldier are
// spawners asked to take theirs away: those whose soldiers are all spare, removable and not
// fresh. `keep` is a spare soldier that stays whatever happens (the one the catalog shows), or 0.
// A soldier the look did not find (`unseen`) is given to nobody, and while a spawner has one it
// takes nobody away: he may be an actor's, whom the look missed.
CastPlan PlanCast(const std::vector<CastActor>& actors, const std::vector<CastSoldier>& made, uint64_t keep);

// A spare soldier is not taken away at once: the editor adds an actor a moment after its soldier
// is there, and the stage is still settling one it has just made. He is fresh until he has been
// seen spare for kSpareGrace seconds running, by the clock of whoever looks.
inline constexpr double kSpareGrace = 4.0;
struct SpareWatch {
  std::vector<uint64_t> soldiers;   // the spare ones at the last look
  std::vector<double> since;        // and when each was first seen spare
};
// One look: the soldiers that are spare at `now`. One who was not spare at the look before starts
// his time; one who is not spare any more is forgotten.
void LookAtSpares(SpareWatch* watch, const std::vector<uint64_t>& spare, double now);
// Whether he has been spare for less than kSpareGrace. One never looked at is fresh.
bool Fresh(const SpareWatch& watch, uint64_t soldier, double now);

// Whether the director keeps its actors on their marks (and where the film has them): while the free
// camera flies, and while a take is recorded, so that a take beside an actor has him beside it
// (regression, 2026-12-08: let go in a take, the level's Player state took them to the person).
bool KeepsActors(bool flying, bool recording);

// Whether an actor lets go of his soldier because he is to be of another kind now: `actor_kit` is
// his kind (Item::kit), `made` whether the director made his soldier, `made_kit` the kind it was
// made as (empty when not known). Only a soldier known to be of another kind is let go: the keeper
// then gives him a spare of his kind or makes one (PlanCast), and an undo of the recast does the
// same the other way. An actor of no kind, or one played by a soldier of the level's, keeps whoever
// he has.
bool LetGoOfSoldier(std::string_view actor_kit, bool made, std::string_view made_kit);

// Who is drawn in a take, where the person plays in first person: their own soldier, the level's,
// and the film's actors unless their row hides them (`actor_hidden`). A soldier the director made
// that no actor has (`spare`) is not: he is no part of the level nor of the film.
bool DrawnInTake(Role role, bool actor_hidden, bool spare);

// The cast is kept by itself, so a request is not repeated without end: a soldier that cannot be
// made, or one that keeps going from the level, is asked for one actor at most kCastAsksMost
// times within kCastWindow seconds, and after a request that failed not again for kCastRetry
// seconds. The same holds for a spawner asked to take its soldiers away.
inline constexpr double kCastRetry = 20.0;
inline constexpr int kCastAsksMost = 3;
inline constexpr double kCastWindow = 120.0;
struct CastAsks {
  int asks = 0;       // requests within the window that began at `first`
  double first = 0;
  double again = 0;   // none before this
};
bool MayAsk(const CastAsks& asks, double now);
void Asked(CastAsks* asks, double now);       // one more request was made
void AskFailed(CastAsks* asks, double now);   // the last one failed

// Nothing is asked of a level that has only just come. It stands when the person's own soldier
// (`own`; 0 when none was found) has been the same one for kLevelSettle seconds, with no look in
// between that found none. `*again`: he is another than at the look before, so the level came
// anew (a death, a checkpoint loaded again) and what was read of it earlier is stale.
inline constexpr double kLevelSettle = 5.0;
struct LevelWatch {
  uint64_t own = 0;   // the person's own soldier at the last look; 0: none was found
  double since = 0;   // when he was first seen
};
bool LevelStands(LevelWatch* watch, uint64_t own, double now, bool* again);

// A look at the level's soldiers can be cut short (the game's list changed while it was read), so
// one look that does not find an actor's soldier proves nothing: he is taken for gone when
// kGoneLooks looks running did not find him.
inline constexpr int kGoneLooks = 2;
struct GoneWatch {
  std::vector<int> items;   // the actors whose soldier the last look did not find
  std::vector<int> looks;   // and how many looks running each was not found
};
// One look: `missing` are the actors whose soldier it did not find.
void LookForGone(GoneWatch* watch, const std::vector<int>& missing);
bool Gone(const GoneWatch& watch, int item);

// Which server soldier a client soldier is. The game keeps each soldier twice, a server half that
// is moved and cued and a client half that is drawn, with nothing that links them, so the stage
// pairs them. A soldier the stage made is paired when he is made (MadePair) and that is final: he
// is his own server's or nobody's, and his server is no other's. Any other client keeps the pair
// he had (`pairs`, client -> server) while that server is there, or takes the nearest server
// within `reach` that no other client has. 0 when none.
struct MadePair {
  uint64_t client = 0;
  uint64_t server = 0;
};
struct ServerAt {
  uint64_t id = 0;
  float position[3] = {0, 0, 0};
};
uint64_t PairServer(uint64_t client, const float client_position[3], const std::vector<MadePair>& made,
                    const std::map<uint64_t, uint64_t>& pairs, const std::vector<ServerAt>& servers, float reach);

// How a soldier whose mark a cue takes along (stage::Keep::travels) is carried after it. A teleport
// comes on his brain's update, 30 times a second at best, and his client half, which guesses ahead
// between updates, went back and forth (measured live 2026-12-08 at a film speed of 0.25: his client
// walked 1.73 m for a travel of 1.35 m, 51 steps of it backwards). Written into his motion machine's
// own transform, the place the game takes up again each tick, he goes as the game moves anyone (the
// same travel: 1.35 m walked, no step backwards). So he glides, and is teleported only for a jump.
enum class Carry { Nothing, Glide, Jump };
inline constexpr float kGlideReach = 0.5f;      // metres: a step longer than this is a jump
inline constexpr float kGlideMoved = 0.001f;    // metres his mark goes before he is moved with it
inline constexpr float kGlideTurned = 0.002f;   // radians it turns before he is turned with it
inline constexpr float kTravelOff = 0.05f;      // metres off a mark that stands, once a move has shown
inline constexpr float kTravelTurnedOff = 0.02f;   // radians off its heading, the same
struct TravelStep {
  float moved = 0;        // metres from where he was last sent to his mark now
  float turned = 0;       // radians from the heading he was last turned to (0 without a facing)
  float off = 0;          // metres he is seen off his mark once a move has had time to show (0: not looked)
  float turned_off = 0;   // radians he is seen turned away from it, the same
  float height_off = 0;   // deviation from an explicitly posed height
  float below_floor = 0;  // penetration of the floor beneath a grounded reaction, excluding its arc
};
Carry CarryTravel(const TravelStep& step);

// Whether the place in his motion machine's own transform (stage.cpp RotationSlot) is taken for his.
// Read only, it must stand within kSlotNear of him, a check that the parameter found is his. To be
// written where he is to go (a glide, the place set with a teleport), it may stand as far as
// kSlotReachWriting (regression, 2026-12-08: a jump of more than 2 m, a walk scrubbed along or a
// play begun inside one, left the place behind; it was then refused for good, every glide after was
// a teleport, and the game took him back to the old place on each tick: "broken animation").
inline constexpr float kSlotNear = 2.0f;
inline constexpr float kSlotReachWriting = 50.0f;
bool SlotNearEnough(const float slot[3], const float he[3], bool writing);

// Whether a live soldier read back at `actual` / `actual_heading` matches the actor mark exported
// for this frame (`wanted` / `wanted_heading` when `faced`): checked horizontally within `metres`
// and yaw within `radians` (wrapping across +-pi). Used by ExportVideo's actor pose barrier.
inline constexpr float kActorPosedMetres = 0.15f;
inline constexpr float kActorPosedRadians = 0.15f;
bool ActorPosedWithin(const float wanted[3], float wanted_heading, bool faced, const float actual[3],
                      float actual_heading, float metres = kActorPosedMetres, float radians = kActorPosedRadians);

}  // namespace bf6d
