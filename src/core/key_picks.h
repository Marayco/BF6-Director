#pragma once

// The keys of a camera the person has picked, to move, ease or take away together. The keys of one
// camera at a time, by frame.

#include <vector>

namespace bf6d {

struct KeyPicks {
  int item = 0;              // the camera whose keys they are; 0 while none is picked
  std::vector<int> frames;   // ascending
  int anchor = -1;           // the key a Shift+click runs from: the last one clicked by itself
};

bool Picked(const KeyPicks& picks, int item, int frame);

// A click on the key at `frame` of camera `item`, whose keys are `keys`. By itself it picks that
// key and no other. With `toggle` (Ctrl) the key joins the picked ones, or leaves them. With
// `extend` (Shift) every key from the anchor to it is picked. A key of another camera starts
// over, whatever is held; a frame without a key picks nothing (with Ctrl it changes nothing).
void ClickKey(KeyPicks* picks, int item, const std::vector<int>& keys, int frame, bool toggle, bool extend);

// A sweep from frame `from` to frame `to`, either way round: the keys it passes, both ends
// included, are picked in place of what was, with those of `beside` that are keys still.
void SweepKeys(KeyPicks* picks, int item, const std::vector<int>& keys, int from, int to,
               const std::vector<int>& beside = {});

// After the film changed: the picked frames that are keys of the camera still (`keys`: its keys
// now, none when it is gone).
void KeepPicks(KeyPicks* picks, const std::vector<int>& keys);

// The picked keys were moved by `delta` frames.
void ShiftPicks(KeyPicks* picks, int delta);

void ClearPicks(KeyPicks* picks);

}  // namespace bf6d
