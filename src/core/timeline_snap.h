#pragma once

// Snapping on the timeline: a clip or a walk dragged near another's edge, a camera key, the
// playhead or either end of the film lands on it. Nothing here knows the editor.

#include <vector>

#include "core/film.h"

namespace bf6d {

// The frames a dragged block may snap to: the starts and ends of every actor's clips and walks
// (`fps` and the measured gaits give a walk's length) and of every vehicle's drives (core/drive_plan.h
// DriveBlocks), every camera key, the playhead, and the film's first frame and its end. The block being
// dragged is left out: clip `skip_clip` of item `skip_item`, or its walk `skip_walk` or its drive
// `skip_drive` (-1: none). Sorted, no frame twice.
std::vector<int> SnapEdges(const Shot& shot, int playhead, int fps, int skip_item, int skip_clip, int skip_walk,
                          int skip_drive = -1);

// Where a block `length` frames long, put at `start` by the pointer, goes: moved so that its start
// or its end lies on the nearest edge within `reach` frames (the nearer of the two wins), else as
// it was. `edge` (may be null): the frame it snapped to, -1 for none.
int SnapBlock(int start, int length, const std::vector<int>& edges, double reach, int* edge);

// The same for one frame (the end of a clip made longer or shorter).
int SnapFrame(int frame, const std::vector<int>& edges, double reach, int* edge);

}  // namespace bf6d
