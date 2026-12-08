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

// How far into a clip the film's time (frames) is, in 60ths of a second, the unit the game counts
// a cue's clips in: 0 at the clip's start and before it.
int SixtiethsInto(const Clip& clip, double time, int fps);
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
// The clock under which a cue held at `point` runs on from there: its own length and loop, begun
// at the point. `late`: the 60ths that went by between the asking and the game's taking the
// request, which the cue is set ahead by (it stays with the film).
CueClock RunningFrom(const CueClock& own, int point, int late);

// A level may hold a cue several times over (one copy for each place it is used), and each copy
// has a clock of its own. Which copy a soldier is given: the one he has (`mine`, -1 for none),
// else the first no other soldier of the film's is at (`others[i]`: how many are at copy i), else
// the one with the fewest. -1 when there is none.
int ChooseCopy(const std::vector<int>& others, int mine);

// --- following the clips ---

// How the film's time goes at a tick.
enum class FilmPace {
  Standing,       // it does not advance: the film is stopped, or a playing one waits for the frozen world
  Running,        // it advances, and the world runs
  ThroughFrozen,  // it advances through a frozen world: a move through a still scene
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
  int sixtieths = 0;   // how far into the clip the film is (Pose, Play)
};

// Follows the actors' clips from tick to tick and says what to ask of their soldiers, each thing
// once. While the film's time stands, an actor inside a clip is posed where the playhead is, and
// posed anew when the playhead or the clip moves. While it runs, he plays the clip's cue: from its
// start when the time reaches the clip, from the moment the time is at when the film starts inside
// it or the time is moved. Through a frozen world nothing is asked: every actor stays as he is.
// An actor outside his clips ends what the film had him at; one without clips is never asked
// anything (what he was told by hand is his).
class ClipFollower {
 public:
  // The soldier an actor's item has, 0 for none.
  using SoldierOf = std::function<uint64_t(int item)>;
  std::vector<ClipOrder> Tick(const Shot& shot, double time, int fps, FilmPace pace, const SoldierOf& soldier_of);
  // The film lets its actors go: everyone it had at something ends it.
  std::vector<ClipOrder> Leave();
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

}  // namespace bf6d
