#include "core/mission_hold.h"

namespace bf6d {

FlowAct MissionHold::Feed(const FlowSample& sample) {
  if (!sample.director) {
    seen_ = 0;
    ours_ = 0;
    quiet_since_ = -1;
    return FlowAct::None;
  }
  if (sample.director != seen_) {
    // Another level's director, even at the address of the last one: nothing known of it holds.
    seen_ = sample.director;
    ours_ = 0;
    quiet_since_ = -1;
  }
  // A level on its way out is no more quiet than one that loads.
  const bool busy = sample.loading != 0 || sample.leaving;
  if (busy) {
    quiet_since_ = -1;
  } else if (quiet_since_ < 0) {
    quiet_since_ = sample.now;
  }
  // A flow that has not started is never touched: held, the level stays half set up; and a director
  // the game is taking down has its bit cleared by the game itself.
  if (!sample.started) return FlowAct::None;

  const bool held = (sample.flags & kFlowRuns) == 0;
  if (held) {
    // Held and started: by this director or by the copy of it that was here before.
    ours_ = sample.director;
    return busy || !wish_ ? FlowAct::LetRun : FlowAct::None;
  }
  if (wish_ && !busy && sample.now - quiet_since_ >= kHoldQuiet) {
    ours_ = sample.director;
    return FlowAct::Hold;
  }
  return FlowAct::None;
}

bool MissionHold::LetsRunAtLeave(const FlowSample& sample, bool for_a_map) const {
  if (for_a_map) return false;
  if (!sample.director || !sample.started || sample.director != ours_) return false;
  return (sample.flags & kFlowRuns) == 0;
}

}  // namespace bf6d
