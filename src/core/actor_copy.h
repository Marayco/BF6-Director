#pragma once

// An actor copied, and an actor's performances copied, moved in time and put on another: a second
// soldier who does what the first does a metre beside him, a run of performances made once and
// given to three actors, the whole of a part played a second later. Nothing here knows the game or
// the editor: the editor makes each of these one undo step (core/film.h Document).

#include <string>
#include <vector>

#include "core/film.h"
#include "core/walk.h"

namespace bf6d {

// How far from an actor his copy is set down: far enough that the two soldiers do not stand in
// each other, near enough that the copy is in the same picture.
inline constexpr float kCopyApart = 1.0f;   // metres

// Where his copy stands from him: kCopyApart to his right, square to the way he faces (he looks
// along (-sin h, 0, -cos h), core/walk.h), so a row of copies stands abreast as a squad does.
WalkPoint BesideOffset(const Item& actor);

// A copy of an actor: the same kind of soldier (Item::kit), the same facing, his performances and
// his walks, with his mark and the points of his walks moved by `offset`; a take's keys are where
// he went from where he stood, so they go with him as they are. Not hidden even when he is, so the
// copy is seen where it is put. The id, the name and the tape colour are the caller's to give
// (Document::AddCopy).
Item CopyOfActor(const Item& actor, const WalkPoint& offset);
// "Actor N": the first such name no actor of the shot has, as + names a new one and a copy is named.
std::string FreeActorName(const Shot& shot);

// The frame after an actor's last performance ends; 0 when he has none.
int ClipsEnd(const std::vector<Clip>& clips);

// Moves all of an actor's performances and walks `delta` frames later (earlier for less than 0),
// together, so what he does keeps its own timing. None goes before the film's start: a delta that
// would take the first of them there is cut to it. Returns the frames they moved by.
int ShiftPerformances(Item* actor, int delta);
// The frame his first performance or walk begins at; -1 when he has none.
int FirstStart(const Item& actor);

// A run of an actor's performances, copied to be put on him or another elsewhere: clips `first` to
// `last` (both kept, in either order), each start counted from the first one's. None for a run
// that is not his.
std::vector<Clip> CopyClips(const std::vector<Clip>& clips, int first, int last);
// The frames a copied run lasts, from its first start to its last end.
int CopiedSpan(const std::vector<Clip>& copied);
// Puts a copied run on `clips` from frame `at`, each where it was from the first, by the rules of
// PlaceClip (core/performance.h): one that would begin inside another begins where that one ends,
// and one is cut short where the next begins or the shot ends. Returns how many found room; the
// index each one went to, in the copied order, goes to *placed (-1 for one that found none).
int PasteClips(std::vector<Clip>* clips, const std::vector<Clip>& copied, int at, int shot_length,
               std::vector<int>* placed = nullptr);

}  // namespace bf6d
