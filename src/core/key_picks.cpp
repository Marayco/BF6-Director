#include "core/key_picks.h"

#include <algorithm>

namespace bf6d {
namespace {

bool Has(const std::vector<int>& sorted, int frame) { return std::binary_search(sorted.begin(), sorted.end(), frame); }

void PickOnly(KeyPicks* picks, int item, int frame) {
  picks->item = item;
  picks->frames.assign(1, frame);
  picks->anchor = frame;
}

}  // namespace

bool Picked(const KeyPicks& picks, int item, int frame) {
  return item != 0 && picks.item == item && Has(picks.frames, frame);
}

void ClearPicks(KeyPicks* picks) {
  picks->item = 0;
  picks->frames.clear();
  picks->anchor = -1;
}

void ClickKey(KeyPicks* picks, int item, const std::vector<int>& keys, int frame, bool toggle, bool extend) {
  if (!Has(keys, frame)) {
    if (!toggle) ClearPicks(picks);
    return;
  }
  if (item != picks->item || picks->frames.empty()) {
    PickOnly(picks, item, frame);
    return;
  }
  if (toggle) {
    const auto at = std::lower_bound(picks->frames.begin(), picks->frames.end(), frame);
    if (at != picks->frames.end() && *at == frame) {
      picks->frames.erase(at);
      if (picks->frames.empty()) {
        ClearPicks(picks);
      } else if (picks->anchor == frame) {
        picks->anchor = picks->frames.front();
      }
    } else {
      picks->frames.insert(at, frame);
      picks->anchor = frame;
    }
    return;
  }
  if (extend && Has(keys, picks->anchor)) {
    const int low = std::min(picks->anchor, frame);
    const int high = std::max(picks->anchor, frame);
    picks->frames.clear();
    for (const int key : keys) {
      if (key >= low && key <= high) picks->frames.push_back(key);
    }
    return;
  }
  PickOnly(picks, item, frame);
}

void SweepKeys(KeyPicks* picks, int item, const std::vector<int>& keys, int from, int to,
               const std::vector<int>& beside) {
  const int low = std::min(from, to);
  const int high = std::max(from, to);
  std::vector<int> frames;
  for (const int key : keys) {
    const bool passed = key >= low && key <= high;
    if (passed || std::find(beside.begin(), beside.end(), key) != beside.end()) frames.push_back(key);
  }
  if (frames.empty()) {
    ClearPicks(picks);
    return;
  }
  picks->item = item;
  picks->anchor = Has(frames, from) ? from : frames.front();
  picks->frames = std::move(frames);
}

void KeepPicks(KeyPicks* picks, const std::vector<int>& keys) {
  std::vector<int> frames;
  for (const int frame : picks->frames) {
    if (Has(keys, frame)) frames.push_back(frame);
  }
  if (frames.empty()) {
    ClearPicks(picks);
    return;
  }
  if (!Has(frames, picks->anchor)) picks->anchor = frames.front();
  picks->frames = std::move(frames);
}

void ShiftPicks(KeyPicks* picks, int delta) {
  for (int& frame : picks->frames) frame += delta;
  if (picks->anchor >= 0) picks->anchor += delta;
}

}  // namespace bf6d
