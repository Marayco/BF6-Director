#pragma once

// An actor's performances on the timeline: the clips of its Item (core/film.h). A clip is a cue
// the actor plays from its `start` for `length` frames; its label is the cue's name. The cue is
// the game's own animation, played by the game in the game's time: it starts when the film's
// time reaches the clip while the film plays, and is ended where the clip ends. While the film's
// time stands (the film stopped, the playhead moved by hand), the actor is held at the moment of
// the cue the playhead is at (ClipFollower): the timeline shows a performance where it is.

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/film.h"

namespace bf6d {

// Puts a clip among an item's clips. They stay in the order of their starts and never overlap:
// a clip that would begin inside another begins where that one ends, and it is cut short where
// the next begins or the shot ends. Returns its index, or -1 when there is no room for a frame of
// it or it has no label.
int PlaceClip(std::vector<Clip>* clips, Clip clip, int shot_length);
// Moves clip `index` to begin at `start`, by the same rules; where it finds no room it stays.
// Returns its index afterwards, -1 when there is no such clip.
int MoveClip(std::vector<Clip>* clips, int index, int start, int shot_length);
// Gives clip `index` a new length: a frame at least, and no further than the next clip or the
// end of the shot. False when there is no such clip or its length stays as it is.
bool ResizeClip(std::vector<Clip>* clips, int index, int length, int shot_length);
// The clip the time is inside of (from its start up to, not including, its end), -1 when none.
// An authored death overrides the remainder of a walk until the next authored action.
bool DeathClip(const Clip& clip);
const Clip* DeathAt(const Item& actor, double frame);
int ClipAt(const std::vector<Clip>& clips, double time);

// Something a clip asks of its actor.
struct ClipEvent {
  int item = 0;         // the actor's item
  int clip = -1;        // its clip, -1 when it is in none
  bool begins = false;  // the clip begins: the actor plays its cue. Else it has ended: he stops.
};
// What the actors' clips ask for as the film's time goes on from `from` to `to` (frames): every
// clip that begins after `from` and no later than `to`, and every one that ends then. In the
// order of time; a clip that ends where the same actor's next begins asks for nothing (the next
// cue takes the place of the last).
std::vector<ClipEvent> ClipEventsBetween(const Shot& shot, double from, double to);
// At the moment the film starts to play at `time`: for every actor that has clips, the clip it
// is in the middle of (begins) or that it is in none (clip -1).
std::vector<ClipEvent> ClipsUnderway(const Shot& shot, double time);

// --- where in its cue a clip is ---

// The moment of its cue a clip shows at the film's `time` (frames at `fps`), in 60ths of the cue's own
// time, the unit the game counts a cue's clips in: from its in point (Clip::in) on at its speed (and a
// walk stride's rate), backward from where that would end when it is reversed, its in point all
// through when it is held; a stride locked to the ground (Clip::moment) is that moment. Before the
// clip, the moment it begins at; after it, the moment it ends at.
double ClipMoment(const Clip& clip, double time, int fps);
// The same in whole 60ths.
int SixtiethsInto(const Clip& clip, double time, int fps);
// Whether the game can play a clip itself, on its own clock: forward at the pace it plays cues at,
// not held, and not locked to the ground. Any other clip is posed by the director at every moment.
bool GamePlaysClip(const Clip& clip);
// A speed given by a slider, taken to a round one within 4 % of it (a tenth, a quarter, a half,
// three quarters, 1, 1.5, 2, 3, 4), else to a hundredth; inside the slowest and fastest (ClipSpeed).
float SnapClipSpeed(float speed);
// The frames a clip takes to show its cue once from its in point at its speed (and rate), at least
// one; `cue` is the cue's own length in 60ths. A cue whose length is not known (0), or a freeze frame,
// keeps the clip's length.
int ClipFramesToPlay(const Clip& clip, int cue, int fps);
// The moment of a cue to show someone `sixtieths` into it; `length` is the cue's own, in 60ths. A
// cue that loops starts over; one that plays once stays on its last moment (a clip longer than its
// cue holds that to its end). Never less than 1: a moment of no length cannot be held. 0 when the
// cue has no length that is known: it cannot be held anywhere.
int CuePoint(int sixtieths, int length, bool loops);

// The clock of a cue's clip as the game keeps it: its length and where it starts, in 60ths of a
// second, and whether it starts over. The game shows the cue at
//   loops ? (offset + elapsed) mod length : min(length, offset + elapsed)
// where `elapsed` counts from the moment the game took the request to play it.
struct CueClock {
  int length = 0;
  int offset = 0;
  bool loops = false;
  bool operator==(const CueClock& other) const {
    return length == other.length && offset == other.offset && loops == other.loops;
  }
};
// The clock under which a cue stands at `point`, whatever `elapsed` says: its length and its
// start both there, and no starting over.
CueClock HeldAt(int point);
// Pose the outgoing cycle at the incoming foot phase, at the outgoing clip's resolution.
int FadingStridePoint(const CueClock& own, double phase, int substeps);
// The clock under which a cue held at `point` runs on from there: its own length and loop, begun
// at the point. `late`: the 60ths that went by between the asking and the game's taking the
// request, which the cue is set ahead by (it stays with the film).
CueClock RunningFrom(const CueClock& own, int point, int late);

// A level may hold a cue several times over (one copy for each place it is used), and each copy
// has a clock of its own. Which copy a soldier is given: the one he has (`mine`, -1 for none),
// else the first no other soldier of the film's is at (`others[i]`: how many are at copy i), else
// the one with the fewest. -1 when there is none.
int ChooseCopy(const std::vector<int>& others, int mine);

// --- the game's own pace ---

// The game moves a cue on at each tick of its world (30 a second) by whole 60ths of a second:
// floor(world scale * 2) of them, the rest thrown away. Measured live 2026-12-08 (pid 48268, the
// front flinch held against poses of known moments): at 1 and 0.5 the cue runs true, at 0.75 it
// runs at 0.5, at 0.25, 0.2 and 0.1 it does not move at all. 0 for a scale that is no speed.
int CueSixtiethsPerTick(float world_scale);
// True when the game plays a cue at the world's own speed: the scale is a whole number of halves.
bool GamePlaysCuesTrue(float world_scale);
// How many parts a 60th of a cue is cut into where the director poses it because the game cannot
// play it at the world's pace (GamePlaysCuesTrue false): two new parts at each of the game's ticks,
// so that the body moves at every tick. 1 at a true pace or in a world that stands. The game cuts
// them by the clip's own time scale (the float at +0x50 of its ClipControllerAsset, 1 as the level
// has it): measured live 2026-12-08 on the back flinch, at 0.5 a pose at 40 was the pose at 20 at
// 1, 80 the pose at 40, and 41 one between 20 and 21.
inline constexpr int kMostPoseSubsteps = 16;
int PoseSubsteps(float world_scale);
// The same for a film that plays through a frozen world, where the director poses every 60th himself:
// at the film's own speed (or faster) a pose each 60th, as the game plays a cue; slower, a 60th cut
// into as many parts as keep about 60 poses a second (0.25x: four). 1 for a speed that is no speed.
int FrozenPoseSubsteps(float film_speed);

// --- following the clips ---

// How the film's time goes at a tick.
enum class FilmPace {
  Standing,       // it does not advance: the film is stopped, or a playing one waits for the frozen world
  Running,        // it advances, and the world runs at a pace the game plays its cues at
  ThroughFrozen,  // it advances through a frozen world: each actor is posed at the playhead's moment,
                  // as in a slowed world (FrozenPoseSubsteps), so a performance is seen without the
                  // world running
  Slow,           // it advances, and the world runs at a pace the game cannot play its cues at
                  // (GamePlaysCuesTrue): each actor is posed at the playhead's moment, as while
                  // standing, anew at every 60th
};

// What the film asks of an actor's soldier.
struct ClipOrder {
  enum class What {
    End,    // he ends what the film had him at
    Pose,   // he stands at that moment of the cue
    Play,   // he plays the cue on from that moment
  };
  int item = 0;
  uint64_t soldier = 0;
  What what = What::End;
  std::string cue;     // the clip's label (Pose, Play)
  int sixtieths = 0;   // how far into the clip the film is, in whole 60ths (Pose, Play)
  // The same in parts of a 60th (PoseSubsteps): a pose in a slowed world stands between 60ths.
  // `substeps` 1 and `units` equal to `sixtieths` everywhere else.
  int units = 0;
  int substeps = 1;
  bool stride = false;   // a gait cycle whose moment is locked to distance along a path
  StrideFade fade;
};

// Follows the actors' clips from tick to tick and says what to ask of their soldiers, each thing
// once. While the film's time stands, an actor inside a clip is posed where the playhead is, and
// posed anew when the playhead or the clip moves. While it runs, he plays the clip's cue: from its
// start when the time reaches the clip, from the moment the time is at when the film starts inside
// it or the time is moved. Through a frozen world or a slowed one he is posed at the playhead's
// moment, anew at each part of a 60th it reaches. An actor outside his clips ends what the film had
// him at; one without clips is never asked anything (what he was told by hand is his).
class ClipFollower {
 public:
  // The soldier an actor's item has, 0 for none.
  using SoldierOf = std::function<uint64_t(int item)>;
  // `substeps`: the parts of a 60th a Slow or ThroughFrozen pace poses in (PoseSubsteps,
  // FrozenPoseSubsteps); the other paces take whole 60ths.
  std::vector<ClipOrder> Tick(const Shot& shot, double time, int fps, FilmPace pace, const SoldierOf& soldier_of,
                              int substeps = 1, int stride_parts = 0);
  // The film lets its actors go: everyone it had at something ends it.
  std::vector<ClipOrder> Leave();
  // Something else (a cue by hand) took the actor: what he was asked is forgotten without an end, and
  // the next tick asks him again where the playhead is.
  void Forget(int item) { given_.erase(item); }
  // What an actor was last asked for; false when nothing.
  bool Asked(int item, ClipOrder* out) const;

 private:
  struct Given {
    ClipOrder order;
    int clip_start = 0;   // the clip, by its start (an actor's clips never overlap)
  };
  std::map<int, Given> given_;
  double time_ = 0;
  bool ran_ = false;   // the last tick's pace was Running
};

// The follower asks each thing once, and an order the stage refused is not asked again by itself. A
// refusal before the stage has read the level (right after a swap or a level change: about 9 s) is no
// answer, so once a reading is done the film asks again each actor whose last order was refused
// (ClipFollower::Forget), from where the playhead is. Regression, 2026-12-09: the actors stood out of
// their poses after a swap until the playhead moved.
class AskAgain {
 public:
  // `readings`: how many readings of the level the stage has finished. `refused`: whether the stage
  // refused an actor's last order. The actors to forget, once for each new reading.
  std::vector<int> Due(uint64_t readings, const std::vector<int>& actors, const std::function<bool(int)>& refused);

 private:
  uint64_t seen_ = 0;
};

// --- a cue played by hand ---

// What to ask of the soldier of a cue played by hand (the Actor page's Perform) now.
struct HandStep {
  enum class What {
    Nothing,
    Pose,   // he stands at that moment of the cue (stage Pose)
    Play,   // he plays it on from that moment (stage Perform)
    End,    // what the film's clocks had him at ends (stage EndPerformance)
  };
  What what = What::Nothing;
  int sixtieths = 0;
  int units = 0;      // the same in parts of a 60th, as ClipOrder has it
  int substeps = 1;
};

// Counts a cue played by hand on with the director: the game plays it while the world runs at a
// pace it keeps (GamePlaysCuesTrue), and the director poses him at each 60th it reaches while the
// world is slower; when it is over, what the film's clocks were asked for is ended.
class HandCueDriver {
 public:
  // `game_plays`: the game was handed the cue to play from its start.
  explicit HandCueDriver(bool game_plays = true);
  // `seconds` into the cue, of the world's own time; `true_pace`: the game keeps up with it now.
  // `substeps`: the parts of a 60th it is posed in while it does not (PoseSubsteps).
  HandStep Tick(double seconds, bool true_pace, int substeps = 1);
  // It is over, or given up. End once, when the film's clocks were used.
  HandStep Over();

 private:
  enum class Mode { Game, Posed, Played };
  Mode mode_;
  int last_ = -1;        // the last pose, in parts of a 60th
  int last_parts_ = 1;   // and those parts
  bool clocks_ = false;
};

}  // namespace bf6d
