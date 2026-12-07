#pragma once

// An actor's performances on the timeline: the clips of its Item (core/film.h). A clip is a cue
// the actor plays from its `start` for `length` frames; its label is the cue's name. The cue is
// the game's own animation, played by the game in the game's time: it starts when the film's
// time reaches the clip while the film plays, and is ended where the clip ends. It cannot be
// scrubbed: the playhead moved by hand poses no one.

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

}  // namespace bf6d
