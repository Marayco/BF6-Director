#pragma once

// How an actor's walks (core/walk.h) go: how long each lasts, where he is along it at any moment,
// and what to ask of the game while the film plays. Nothing here knows the game.
//
// The game walks him itself while the film plays (plugin/walker.h: its own path follower, sent the
// path and the gait, with its own walk and run, starts, turns and stops). A walk's length on the
// timeline is planned from the path and the gait as the game's walk was measured to go (GaitTable),
// and while the film's time stands (stopped, scrubbed, a frozen world, a pace the game's walk does
// not keep) he stands where that plan has him (StandAt): the timeline shows a walk where it is.
// While he is glided so, his legs take a cycle of the game's for the gait (WithStrides): posed at the
// playhead, played while the film plays.

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/film.h"
#include "core/walk.h"

namespace bf6d {

// The game's path follower takes the gait as its DesiredMoveSpeed (3 Walk, 4 Run).
int GaitMoveSpeed(Gait gait);

// How a gait goes on the ground: he stands `delay` seconds after being sent off, gathers speed
// evenly over `speed_up` seconds, goes on at `speed` metres a second, and comes to a stand evenly
// over `slow_down` seconds.
struct GaitTiming {
  float speed = 1.5f;
  float delay = 0;
  float speed_up = 0;
  float slow_down = 0;
};
struct GaitTable {
  GaitTiming walk;
  GaitTiming run;
  GaitTiming crouch;
  const GaitTiming& operator[](Gait gait) const { return gait == Gait::Run ? run : gait == Gait::Crouch ? crouch : walk; }
};
// The game's own, as measured on its soldiers.
GaitTable MeasuredGaits();

// A walk's pace (core/walk.h Walk::pace) is a share of the gait's own speed, from a slow walk to
// the gait as the game goes it. The game takes it as the speed scale of his move order (speed =
// scale x the gait's share x his top speed).
inline constexpr float kSlowestPace = 0.4f;
inline constexpr float kFastestPace = 1.0f;
float ClampedPace(float pace);
// The gait's timing at a pace: its speed scaled; he still sets off, gathers and loses speed in the
// same time.
GaitTiming PacedTiming(const GaitTiming& timing, float pace);

// The path he walks for a walk's points from `from`, each corner (every point but the last) rounded by
// `curve` (0 to 1, Walk::curve): the corner is cut that share of the way along the shorter of its two
// legs' halves and the cut is filled with a curve through it in short pieces, none turning more than a
// few tens of degrees. 0 (or a path of one leg) gives the points as they are. It ends on the last point.
std::vector<WalkPoint> RoundedPath(const WalkPoint& from, const std::vector<WalkPoint>& points, float curve);

// Metres along the ground (heights left out: the speeds are measured so) from `from` through the
// points.
double PathLength(const WalkPoint& from, const std::vector<WalkPoint>& points);
// The seconds a walk of `metres` takes: delay + speed_up / 2 + metres / speed + slow_down / 2 for
// one long enough to reach full speed (the plan T(L) = a + L / v + c); a shorter one never does,
// and takes delay + the time to gather and lose the speed it reaches. 0 for no length.
double WalkSeconds(double metres, const GaitTiming& timing);
// How far he has gone `seconds` after being sent off on a walk of `metres`: never back, all of it
// at WalkSeconds and after.
double DistanceAt(double seconds, double metres, const GaitTiming& timing);

// The gait he goes in `seconds` into a walk (Walk::gait_keys: the last key at or before it, else the
// walk's own).
Gait GaitAtSeconds(const Walk& walk, double seconds, int fps);
// Puts a walk's gait keys right: in the order of their frames, none before the first frame after its start,
// one to a frame (the later of two says it).
void SettleGaitKeys(std::vector<GaitKey>* keys);
// WalkSeconds and DistanceAt of a walk with its keys. Without any, they are those of its gait and pace as
// they were; with them, he goes at each gait's speed from its key on, gathering speed over that gait's
// speed_up and losing it over its slow_down (a faster gait is gathered, a slower one lost), and stops
// at the path's end over the last gait's slow_down. Pure: the same walk gives the same answer.
double WalkSecondsOf(const Walk& walk, double metres, const GaitTable& gaits, int fps);
double DistanceAtOf(const Walk& walk, double seconds, double metres, const GaitTable& gaits, int fps);

// A place `metres` along the path and the way he faces there: along the path (a soldier at heading
// h looks along (-sin h, 0, -cos h), core/cast.h), turning round each corner over kCornerTurn
// metres rather than on it. The height follows the points. Before the start, the start; past the
// end, the end, facing the last way. A path of no points: `from`, heading 0.
struct OnPath {
  WalkPoint position{};
  float heading = 0;
};
inline constexpr double kCornerTurn = 0.8;
OnPath AlongPath(const WalkPoint& from, const std::vector<WalkPoint>& points, double metres);
// The points not yet reached `metres` along the path (a point less than a centimetre ahead counts
// as reached): what is sent to the game to go on from there.
std::vector<WalkPoint> PointsAhead(const WalkPoint& from, const std::vector<WalkPoint>& points, double metres);

// A walk as the timeline shows it: from its start for `frames` (at least one), `metres` long.
struct WalkBlock {
  int start = 0;
  int frames = 1;
  double metres = 0;
  double seconds = 0;
  WalkPoint from{};        // where he sets off
  float from_heading = 0;  // and the way he faces then
};
// Each of an actor's walks (in the order of their starts), each setting off where the one before
// left him; the first from his mark, `heading` the way he faces there (radians).
std::vector<WalkBlock> WalkBlocks(const std::vector<Walk>& walks, const WalkPoint& mark, float heading, int fps,
                                  const GaitTable& gaits);
// The walk the time (frames) is in, from its start up to, not including, its end; -1 when none.
int WalkAt(const std::vector<WalkBlock>& blocks, double time);

// Where an actor stands at the film's `time` (frames): on his mark until his first walk, along it
// while it lasts, at its last point facing the way he went until the next, and so on.
struct Stand {
  WalkPoint position{};
  float heading = 0;
  int walk = -1;        // the walk he is on, -1 for none
  double seconds = 0;   // seconds into it
  double metres = 0;    // along it
};
Stand StandAt(const std::vector<Walk>& walks, const WalkPoint& mark, float heading, double time, int fps,
              const GaitTable& gaits);

// --- takes (core/walk.h Walk::take) ---

// What a take is recorded from: where the person's soldier was and the way he faced, at a moment on any
// clock that goes forward.
struct BodySample {
  double seconds = 0;
  WalkPoint place{};
  float heading = 0;
};
// A take keeps the keys a straight line between them (the heading turning the short way) would miss by
// more than these, and one at least every kTakeMostSeconds.
inline constexpr float kTakeMetres = 0.01f;
inline constexpr float kTakeRadians = 0.0087f;   // half a degree
inline constexpr float kTakeMostSeconds = 0.5f;
// The keys of a recording, their seconds from its first sample. A sample that does not come after the
// one before is left out; fewer than two samples are no take (empty).
std::vector<BodyKey> KeysOfBody(const std::vector<BodySample>& samples);
// An actor's take is played by the person from his body (plugin/director.cpp StepIntoTheActor): the
// samples from the first within `reach` of `at` (where his body stood), those before being the person
// on the way there. None that near: all of them.
inline constexpr float kArrivedWithin = 0.5f;
std::vector<BodySample> FromArrival(const std::vector<BodySample>& samples, const WalkPoint& at, float reach);
// Whether a walk is a take.
bool IsTake(const Walk& walk);
// How long a take (its keys, core/walk.h Walk::take; a vehicle's drive keeps one the same way) lasts: its
// last key's seconds.
double TakeSeconds(const std::vector<BodyKey>& take);
// Metres along the ground it has gone `seconds` into the take.
double TakeMetres(const std::vector<BodyKey>& take, double seconds);
// Where it is and the way it faces `seconds` into the take, played from `from` facing `facing` (radians):
// its places moved so that its first is `from` and turned about it by the turn from its first heading to
// `facing`.
OnPath TakeAt(const std::vector<BodyKey>& take, const WalkPoint& from, float facing, double seconds);
// The places a walk takes him through after where it sets off (`block`, WalkBlocks): a walk's rounded
// points; a take's places, moved and turned as he plays it (from where he stands when it begins, turned
// as he faces then).
std::vector<WalkPoint> PathOfWalk(const Walk& walk, const WalkBlock& block);

// Keeps an actor's walks in the order of their starts and apart: one that would set off before the
// one before it has ended sets off where that ends. A walk that grows pushes those after it along;
// one that shrinks leaves them where they are.
void SettleWalks(std::vector<Walk>* walks, const WalkPoint& mark, float heading, int fps, const GaitTable& gaits);
// Puts a walk among them by its start, settled. Returns its index afterwards, -1 for no list.
int PlaceWalk(std::vector<Walk>* walks, Walk walk, const WalkPoint& mark, float heading, int fps, const GaitTable& gaits);

// An actor's (core/film.h Item) mark and facing, where his first walk sets off: his position, and
// his heading in radians (the film keeps degrees).
WalkPoint MarkOf(const Item& item);
float MarkHeading(const Item& item);
// WalkBlocks and StandAt of an actor's own walks, from his mark.
std::vector<WalkBlock> WalkBlocksOf(const Item& item, int fps, const GaitTable& gaits);
Stand StandOf(const Item& item, double time, int fps, const GaitTable& gaits);
// The frame after the last walk ends (the shot must be at least that long); 0 for none.
int WalksEnd(const std::vector<WalkBlock>& blocks);

// The point of the walks nearest (u, v) in the picture seen through `view` (core/cast.h PictureOf),
// within `reach` of the picture's height; -1 and -1 for none.
struct WalkPick {
  int walk = -1;
  int point = -1;
};
WalkPick WalkPointAt(const std::vector<Walk>& walks, const CameraView& view, float aspect, float u, float v, float reach);

// --- his legs along a walk he is glided along ---

// The cycles of the game's (clip paths, core/anim_names ClipLoops: a C_ clip starts over) his legs
// take along a walk the game does not walk him on: scrubbed, through a frozen or slowed world, or
// off the navmesh. Empty: that gait has none.
struct StanceTransition {
  std::string path;
  bool lowers = true;
};
struct Strides {
  std::string walk;
  std::string run;
  std::string crouch;
  // Each cycle's own length in 60ths, 0 when not known: a gait key carries his step from one cycle into the
  // next by it (WithStrides).
  int walk_length = 0;
  int run_length = 0;
  int crouch_length = 0;
  StanceTransition stance;
  int stance_length = 0;
  std::string fast_walk;
  int fast_walk_length = 0;
  const std::string& operator[](Gait gait) const { return gait == Gait::Run ? run : gait == Gait::Crouch ? crouch : walk; }
  int LengthOf(Gait gait) const { return gait == Gait::Run ? run_length : gait == Gait::Crouch ? crouch_length : walk_length; }
};
// The game's cycles a gait may take, best first: the rifle's, which every kind of the director's
// carries, then the sniper's and the unarmed body's, forward, then a little aside. Which are in memory
// changes as the game streams (2026-12-08, one level: the rifle's run there in one reading, gone in the
// next, the sniper's in both).
struct StrideCycles {
  std::vector<std::string> walk;
  std::vector<std::string> run;
  std::vector<std::string> crouch;   // the crouched sneak (C_3P_<body>_Crouch_Sneak_...)
  std::vector<StanceTransition> stance;
  std::vector<std::string> fast_walk;
};
StrideCycles GameStrideCycles();
// For each gait the first of its cycles `loaded` says can be played; empty where none can. The one
// chosen `before` is kept while it can still be played, though one ahead of it in the list comes in
// later (2026-12-08: the game streams them, and a new cycle mid-walk was a blend mid-step).
Strides ChooseStrides(const StrideCycles& cycles, const std::function<bool(const std::string& path)>& loaded,
                      const Strides& before = Strides());
// Whether an actor's (item) walk (its index) is glided rather than walked by the game.
using GlidedWalk = std::function<bool(int item, int walk)>;
// The shot as the clip follower (core/performance.h) is to see it at the film's `time` (frames): each
// actor's walk that `glided` names gets a clip of its gait's cycle, from the walk's start for its
// length on the timeline, after his own clips, so that one of his own over the walk comes first
// (ClipAt takes the first it finds). Its moment (Clip::moment) is locked to the ground he has covered
// by `time`: the metres he has gone, over the gait's own speed, in 60ths of the cycle (regression,
// 2026-12-08: timed by the film's clock, his feet slid as he gathered and lost speed).
Shot WithStrides(const Shot& shot, int fps, const GaitTable& gaits, const Strides& strides, const GlidedWalk& glided,
                 double time = 0.0);

// --- the game walking him while the film plays ---

// Something the film asks of an actor's soldier about walking.
struct WalkOrder {
  enum class What {
    Go,    // the game walks him: `points` with `gait`, from where he is (he should be at `from`)
    Halt,  // the game stops walking him; he is the keeper's again (stage.h Keep)
  };
  int item = 0;
  uint64_t soldier = 0;
  What what = What::Go;
  int walk = -1;
  Gait gait = Gait::Walk;
  float pace = 1.0f;               // Go: the walk's pace (the order's speed scale)
  std::vector<WalkPoint> points;   // Go: the points still ahead, of the rounded path
  WalkPoint from{};                // Go: where the plan has him at that moment
  float heading = 0;               //     and the way he faces
};

// Follows the actors' walks from tick to tick and says what to ask of their soldiers, each thing
// once. While the game can walk him (`game_walks`: the film plays, the world runs at a pace the
// game's walk keeps), an actor whose time is inside a walk is sent off on it, from its start or
// from where the plan has him when the time comes into it part-way, and again when the time is
// moved by hand; he is the game's until a moment after the walk ends (he may still be arriving),
// or until the time leaves it otherwise, and is then halted. While the game cannot walk him,
// nothing is asked: he stands where StandAt has him, which is the keeper's to see to.
class WalkFollower {
 public:
  using SoldierOf = std::function<uint64_t(int item)>;
  std::vector<WalkOrder> Tick(const Shot& shot, double time, int fps, bool game_walks, const SoldierOf& soldier_of,
                              const GaitTable& gaits);
  // The film lets its actors go: everyone the game walks is halted.
  std::vector<WalkOrder> Leave();
  // Whether the game walks him now: the keeper leaves him alone meanwhile.
  bool Walking(int item) const;
  // The game gave up the walk it was sent (no path for him there: no navmesh under the actors'
  // marks, measured 2026-12-08). He is the plan's for the rest of it, glided along it by the
  // keeper, and it is not asked of the game again unless the time is moved by hand or the next
  // walk comes.
  void Refuse(int item);
  // The walk the game gave up for him (Refuse), -1 for none: the one he is glided along while the
  // film plays.
  int GaveUp(int item) const;

  static constexpr double kArriving = 0.5;   // seconds past a walk's end he is still the game's
  static constexpr double kJump = 0.5;       // seconds the time may move in a tick before it was moved by hand

 private:
  struct Going {
    uint64_t soldier = 0;
    int walk = -1;
    int end = 0;       // the walk's last frame + 1
    bool refused = false;
  };
  std::map<int, Going> going_;
  double time_ = 0;
  bool ticked_ = false;
};

}  // namespace bf6d
