#include "core/vehicle_cue.h"
#include "core/explosion_reconstruction.h"

#include <cmath>
#include <string>

#include "check.h"

using namespace bf6d;

namespace {

// Cues are kept in the order of their frames, none before frame 0, one at a frame.
void CuesAreSettled() {
  std::vector<VehicleCue> cues = {{300, VehicleCueKind::Explode}, {-5, VehicleCueKind::Explode},
                                  {100, VehicleCueKind::Explode}, {300, VehicleCueKind::Explode}};
  SettleVehicleCues(&cues);
  CHECK(cues.size() == 3);
  CHECK(cues[0].frame == 0 && cues[1].frame == 100 && cues[2].frame == 300);
}

void NamesRoundTrip() {
  VehicleCueKind kind;
  CHECK(std::string(VehicleCueName(VehicleCueKind::Explode)) == "explode");
  CHECK(VehicleCueFromName("explode", &kind) && kind == VehicleCueKind::Explode);
  CHECK(!VehicleCueFromName("sink", &kind));
  CHECK(!VehicleCueFromName(nullptr, &kind));
}

// A vehicle is a wreck from its Explode cue's frame on, and whole before it. Fails if the frame is
// excluded, or a cue is read the other way round.
void AWreckFromTheCuesFrameOn() {
  const std::vector<VehicleCue> cues = {{100, VehicleCueKind::Explode}};
  CHECK(!WreckedAt(cues, 0));
  CHECK(!WreckedAt(cues, 99.9));
  CHECK(WreckedAt(cues, 100));
  CHECK(WreckedAt(cues, 5000));
  CHECK(!WreckedAt({}, 5000));
  const std::vector<VehicleCue> two = {{100, VehicleCueKind::Explode}, {400, VehicleCueKind::Explode}};
  CHECK(!WreckedAt(two, 50) && WreckedAt(two, 250) && WreckedAt(two, 450));   // one explosion, the first
}

// A film that plays wrecks it at the cue's frame at once and makes it whole again at once; one that
// stands changes it only after the playhead rested kCueRestNs there. Fails if a dragged playhead is acted
// on at every pixel, or a playing film waits.
void APlayingFilmActsAtOnceAStandingOneAfterARest() {
  const std::vector<VehicleCue> cues = {{100, VehicleCueKind::Explode}};
  CHECK(!WreckWanted(cues, 99, true, false, 0));
  CHECK(WreckWanted(cues, 100, true, false, 0));        // playing: at the frame
  CHECK(!WreckWanted(cues, 50, true, true, 0));          // played back to before it: whole
  CHECK(!WreckWanted(cues, 150, false, false, 0));       // scrubbed past it: not yet
  CHECK(!WreckWanted(cues, 150, false, false, kCueRestNs - 1));
  CHECK(WreckWanted(cues, 150, false, false, kCueRestNs));   // rested: wrecked
  CHECK(WreckWanted(cues, 50, false, true, kCueRestNs - 1));   // crossing back briefly keeps the frozen wreck
  CHECK(WreckWanted(cues, 99.9, false, true, 0));
  // Back to before it costs seconds (the wreck is taken away and the vehicle made again): only after
  // the longer rest, so a row of steps backwards is one of them.
  CHECK(WreckWanted(cues, 50, false, true, kCueRestNs));
  CHECK(WreckWanted(cues, 50, false, true, kCueRewindRestNs - 1));
  CHECK(!WreckWanted(cues, 50, false, true, kCueRewindRestNs));
  CHECK(WreckWanted(cues, 150, false, true, 0));         // nothing changes: it stays a wreck
  CHECK(!WreckWanted(cues, 50, false, false, 0));        // and whole stays whole
  // Under a drag of the ruler the blast follows the playhead forwards, at once (the person scrubs
  // slowly to see it happen), and is never taken back before the drag ends.
  CHECK(WreckWanted(cues, 150, false, false, 0, true));
  CHECK(WreckWanted(cues, 100, false, false, 0, true));
  CHECK(!WreckWanted(cues, 99, false, false, kCueRestNs * 20, true));
  CHECK(WreckWanted(cues, 50, false, true, kCueRewindRestNs * 20, true));
  CHECK(WreckWanted(cues, 150, true, false, 0, true));
  CHECK(!WreckWanted(cues, 50, true, true, 0, true));
}

// The moment of its blast a wreck is held at follows the playhead forwards (at once under a drag,
// after the short rest otherwise) and goes back only when the playhead has rested the longer time
// with no drag: going back means blowing the vehicle up anew. Fails if a slow drag through a blast
// shows nothing of it until the mouse is let go, or if every step backwards starts a rebuild.
void ABlastFollowsTheScrubForwardsAndGoesBackOnlyAtRest() {
  // Playing: where the film is.
  CHECK(SettledBlastAge(0.5, 0.7, true, false, 0) == 0.7);
  CHECK(SettledBlastAge(0.5, 0.2, true, false, 0) == 0.2);
  // Just wrecked (none settled yet): the playhead's moment once it rested, at once under a drag.
  CHECK(SettledBlastAge(-1.0, 0.3, false, false, 0) == -1.0);
  CHECK(SettledBlastAge(-1.0, 0.3, false, false, kCueRestNs) == 0.3);
  CHECK(SettledBlastAge(-1.0, 0.3, false, true, 0) == 0.3);
  // Forwards under a drag: every move.
  CHECK(SettledBlastAge(0.30, 0.32, false, true, 0) == 0.32);
  // Forwards by steps (no drag): after the short rest.
  CHECK(SettledBlastAge(0.30, 0.32, false, false, kCueRestNs - 1) == 0.30);
  CHECK(SettledBlastAge(0.30, 0.32, false, false, kCueRestNs) == 0.32);
  // Backwards: never under a drag, and without one only after the long rest.
  CHECK(SettledBlastAge(0.50, 0.40, false, true, kCueRewindRestNs * 10) == 0.50);
  CHECK(SettledBlastAge(0.50, 0.40, false, false, kCueRestNs) == 0.50);
  CHECK(SettledBlastAge(0.50, 0.40, false, false, kCueRewindRestNs - 1) == 0.50);
  CHECK(SettledBlastAge(0.50, 0.40, false, false, kCueRewindRestNs) == 0.40);
  // The same moment stays.
  CHECK(SettledBlastAge(0.50, 0.50, false, true, 0) == 0.50);
}

// Jet at 557, Marauder at 589. A seek to 591 used to fire the
// Marauder first and age it for the entire jet explosion.
void OverlappingBurstsSeekInFilmOrder() {
  for (int frame = 0; frame < 1453; ++frame) {
    const double jet = (frame - 557) / 60.0, car = (frame - 589) / 60.0;
    for (bool reverse : {false, true}) {
      ExplosionPreroll schedule;
      schedule.Include(reverse ? car : jet, 0);
      schedule.Include(reverse ? jet : car, 0);
      CHECK(schedule.Due(jet));
      if (frame >= 589 && frame <= 1036) CHECK(!schedule.Due(car));
      if (frame >= 589) {
        ExplosionPreroll caught_up;
        caught_up.Include(car, 0);
        caught_up.Include(jet, 32.0 / 60);
        CHECK(caught_up.Due(car));
      }
    }
  }
}

void ReconstructionHonorsEachIgnition() {
  // The jet can already be burning at frame 612 when the ground vehicle
  // first starts. Running the second ignition at 2x froze an intact car.
  ExplosionPreroll at_612;
  at_612.Include(55.0 / 60, 32.0 / 60);
  at_612.Include(23.0 / 60, 0);
  CHECK(at_612.Due(23.0 / 60));
  CHECK(at_612.SeekScale() == 1);
  ExplosionPreroll opening;
  opening.Include(1.5, 0.12);
  CHECK(opening.SeekScale() == 1);
  ExplosionPreroll mature;
  mature.Include(1.5, 0.71);
  CHECK(mature.SeekScale() == 2);
  ExplosionPreroll gap;
  gap.Include(55.0 / 60, 0.31);
  gap.Include(23.0 / 60, 0);
  CHECK(!gap.Due(23.0 / 60));
  CHECK(gap.SeekScale() == 1);
}

void StallsCannotAgeAnUnrenderedBurst() {
  ExplosionProgress clock{1, 100};
  CHECK(clock.Step(1.01, 100, true) == 0);
  CHECK(clock.Step(1.35, 100, true) == 0);
  const double one = clock.Step(1.36, 101, true);
  CHECK(one > 0 && one < 0.07);
  CHECK(clock.Step(1.37, 101, true) == 0);
  CHECK(std::abs(clock.Step(1.38, 102, true) - 0.02) < 1e-6);
  CHECK(std::abs(clock.Step(1.48, 110, true) - 0.10) < 1e-6);
  // Playback, export and a session without an overlay still use their own clock.
  CHECK(std::abs(clock.Step(1.58, 110, false) - 0.10) < 1e-6);
  CHECK(std::abs(clock.Step(1.68, 0, true) - 0.10) < 1e-6);
}

void CancelledRebuildRemembersDetachedFire() {
  ExplosionCleanup cleanup;
  cleanup.Removed(589, false);
  cleanup.Removed(557, true);
  CHECK(!cleanup.Follow(612, 0, 1));
  // No new wreck exists when the user changes their mind mid-rebuild.
  CHECK(cleanup.Follow(558, 0.5, 1));
  CHECK(cleanup.tail.remaining == 30);
  CHECK(!cleanup.Follow(612, 0.6, 1));
  CHECK(cleanup.Follow(588, 0.8, 1));
  CHECK(cleanup.tail.remaining == 30);
  CHECK(!cleanup.Follow(588, 6, 0));
  CHECK(!cleanup.Follow(539, 7, 1));
  cleanup.Removed(700, true);
  cleanup.Removed(589, false);
  CHECK(cleanup.Follow(612, 8, 1));
  CHECK(cleanup.tail.remaining == 4);
  CHECK(cleanup.tail.SeekScale() == 4);
  CHECK(cleanup.Follow(588, 8.1, 1));
  CHECK(cleanup.tail.remaining == 30);
  CHECK(cleanup.tail.SeekScale() == 16);
  CHECK(cleanup.Follow(588, 8.3, 4));
  CHECK(cleanup.tail.remaining < 30);
  CHECK(!cleanup.Follow(700, 8.5, 1));

  // A client that drew only 103 frames during the fast pass still showed
  // the radial stain. Allow it to catch up without penalizing faster runs.
  for (bool airborne : {false, true}) {
    ExplosionCleanup hidden;
    hidden.Removed(589, airborne, true);
    CHECK(hidden.Follow(612, 0, 1, 1000));
    CHECK(hidden.Follow(700, 0.01, 1, 1001));
    CHECK(!hidden.Follow(700, 6, 16, 1300));
    CHECK(!hidden.BeforeCue(0));
  }
  ExplosionCleanup slow;
  slow.Removed(589, false);
  CHECK(slow.Follow(251, 0, 1, 1000));
  for (int i = 1; i <= 8; ++i) CHECK(slow.Follow(251, i * 0.25, 16, 1000 + i * 13));
  CHECK(slow.tail.SeekScale() == 16);
  CHECK(slow.Follow(251, 2.2, 16, 1163));
  CHECK(slow.tail.SeekScale() == 1);
  CHECK(!slow.Follow(251, 5.1, 0, 1163));
  slow.Removed(589, false);
  CHECK(slow.Follow(251, 6, 1, 2000));
  CHECK(!slow.Follow(251, 11.1, 16, 2010));  // stalled renderer still times out
}

void PlayDuringReconstruction() {
  ExplosionResume resume;
  CHECK(!resume.Hold(false, true, true, 0.0));
  CHECK(resume.NeedsCheck(false));
  CHECK(resume.Hold(true, false, true, 0.36));
  CHECK(resume.Hold(true, false, true, 3.2));
  CHECK(!resume.Hold(true, false, false, 3.7));
  CHECK(!resume.NeedsCheck(false));
  // A normal rolling cue must not stall the film.
  CHECK(!resume.Hold(true, false, true, 3.8));
  CHECK(resume.NeedsCheck(true));
  CHECK(resume.Hold(true, true, true, 4.0));
  CHECK(!resume.Hold(false, false, true, 4.2));
  CHECK(resume.Hold(true, false, true, 5.0));
  CHECK(!resume.Hold(true, false, true, 14.1));
  CHECK(!resume.Hold(true, false, true, 14.2));
  CHECK(!resume.Hold(true, true, false, 15.0));
}

void ExplosionAgeAndSeekPlan() {
  ExplosionTail tail;
  CHECK(!tail.Advance(10, 1));
  tail.Begin(10, false);
  tail.Begin(10, true);
  // A second removal cannot downgrade a running ground drain. Even a
  // long final fast tick must leave time for client flight interpolation.
  CHECK(tail.SeekScale() == 16);
  CHECK(!tail.ReadyToRestore(1));
  for (int i = 1; i <= 8; ++i) CHECK(tail.Advance(10 + i / 4.0, tail.SeekScale()));
  CHECK(tail.SeekScale() == 1);
  CHECK(!tail.ReadyToRestore(16));
  CHECK(tail.ReadyToRestore(1));
  CHECK(tail.Advance(12.2, 16));  // the renderer has not applied 1x yet
  CHECK(tail.Advance(12.45, 1));
  CHECK(tail.Advance(12.70, 1));
  CHECK(!tail.Advance(12.82, 1));
  tail.Begin(14, true);
  CHECK(tail.Advance(14.1, 0));
  CHECK(!tail.Advance(19, 0));
  ExplosionPreroll preview;
  preview.Include(1.0, 0.90);
  CHECK(preview.SeekScale() == 1.0f);
  preview.Include(1.5, 0.3);
  CHECK(preview.SeekScale() == 2.0f);
  const std::vector<VehicleCue> cues = {{120, VehicleCueKind::Explode}, {240, VehicleCueKind::Explode}};
  CHECK(FirstExplodeFrame({}) == -1);
  CHECK(FirstExplodeFrame(cues) == 120);
  CHECK(!ExplosionPlaybackWindow({}, 120, 30, 2));
  CHECK(!ExplosionPlaybackWindow(cues, 120, 0, 2));
  CHECK(!ExplosionPlaybackWindow(cues, 120, 30, 1));
  CHECK(ExplosionPlaybackWindow(cues, 120, 30, 2));
  CHECK(ExplosionPlaybackWindow(cues, 159, 30, 2));
  CHECK(!ExplosionPlaybackWindow(cues, 160, 30, 2));
  CHECK(!ExplosionPlaybackWindow(cues, 240, 30, 2));
  const std::vector<VehicleCue> jet = {{557, VehicleCueKind::Explode}};
  CHECK(!ExplosionPlaybackWindow(jet, 256, 60, 2));
  CHECK(ExplosionPlaybackWindow(jet, 257, 60, 2));
  CHECK(ExplosionAgeSeconds(cues, 119.0, 30) < 0.0);
  CHECK(ExplosionAgeSeconds(cues, 120.0, 30) == 0.0);
  CHECK(ExplosionAgeSeconds(cues, 150.0, 30) == 1.0);
  // Playing never freezes or seeks.
  CHECK(PlanExplosionSeek(true, 1.0, 0.0, true) == ExplosionSeek::None);
  // Not wrecked or negative age: none.
  CHECK(PlanExplosionSeek(false, 1.0, 0.0, false) == ExplosionSeek::None);
  CHECK(PlanExplosionSeek(true, -1.0, 0.0, false) == ExplosionSeek::None);
  // Paused right at detonation (target_age=0): advances past kMinExplosionFreezeSeconds so fireball spawns, then holds.
  CHECK(PlanExplosionSeek(true, 0.0, 0.0, false) == ExplosionSeek::Forward);
  CHECK(PlanExplosionSeek(true, 0.0, kMinExplosionFreezeSeconds, false) == ExplosionSeek::Hold);
  // Paused at +1.0 s from fresh blast: advances forward, then holds once reached.
  CHECK(PlanExplosionSeek(true, 1.0, 0.2, false) == ExplosionSeek::Forward);
  CHECK(PlanExplosionSeek(true, 1.0, 1.0 - 1.0/60, false) == ExplosionSeek::Forward);
  CHECK(PlanExplosionSeek(true, 1.0, 0.99, false) == ExplosionSeek::Hold);
  CHECK(PlanExplosionSeek(true, 1.0, 1.03, false) == ExplosionSeek::Hold);
  // Scrubbed backward from +1.5 s to +0.4 s: resets and re-seeks.
  CHECK(PlanExplosionSeek(true, 0.4, 1.5, false) == ExplosionSeek::ResetAndSeek);
  // Past kMaxExplosionSeekSeconds: clamps and holds once reached.
  ExplosionCursor early, late;
  CHECK(early.Follow(1.5, 1.65, true) == ExplosionSeek::None);
  CHECK(early.Follow(1.5, 1.65, false) == ExplosionSeek::Hold);
  CHECK(late.Follow(0.95, 0.4, false) == ExplosionSeek::Forward);
  CHECK(early.Follow(1.5, 2.2, false) == ExplosionSeek::Hold);
  CHECK(late.Follow(0.95, 0.95, false) == ExplosionSeek::Hold);
  CHECK(early.Follow(1.6, 2.2, false) == ExplosionSeek::Hold);
  CHECK(early.Follow(0.5, 2.2, false) == ExplosionSeek::ResetAndSeek);
  CHECK(early.Follow(0.5, 2.3, false) == ExplosionSeek::ResetAndSeek);
  early = {};
  CHECK(early.Follow(0.5, 0, false) == ExplosionSeek::Forward);
  CHECK(early.Follow(0.5, 0.5, false) == ExplosionSeek::Hold);
  CHECK(PlanExplosionSeek(true, 30.0, kMaxExplosionSeekSeconds, false) == ExplosionSeek::Hold);
}

// During fast playback the film can be at +1.30 s while the particle
// simulation has only run for 0.62 s. Pause must hold what was visible.
void PausingIsNotASeek() {
  ExplosionCursor cursor;
  CHECK(cursor.Follow(1.24, 0.59, true) == ExplosionSeek::None);
  CHECK(cursor.Follow(1.30, 0.62, false, true) == ExplosionSeek::Hold);
  CHECK(cursor.Follow(1.30, 0.62, false, true) == ExplosionSeek::Hold);
  CHECK(cursor.Follow(1.30 + 1.0 / 60, 0.62, false) == ExplosionSeek::Forward);
  CHECK(cursor.Follow(1.30 + 1.0 / 60, 0.64, false) == ExplosionSeek::Hold);
  CHECK(cursor.Follow(1.0, 0.64, false) == ExplosionSeek::ResetAndSeek);
  ExplosionCursor fresh;
  CHECK(fresh.Follow(1.30, 0, false, true) == ExplosionSeek::Forward);
  CHECK(fresh.Follow(1.30, 0.70, true) == ExplosionSeek::None);
  CHECK(fresh.Follow(2.30, 0.74, false) == ExplosionSeek::Forward);
}

}  // namespace

int main() {
  CuesAreSettled();
  NamesRoundTrip();
  AWreckFromTheCuesFrameOn();
  APlayingFilmActsAtOnceAStandingOneAfterARest();
  ABlastFollowsTheScrubForwardsAndGoesBackOnlyAtRest();
  OverlappingBurstsSeekInFilmOrder();
  ReconstructionHonorsEachIgnition();
  StallsCannotAgeAnUnrenderedBurst();
  PlayDuringReconstruction();
  CancelledRebuildRemembersDetachedFire();
  ExplosionAgeAndSeekPlan();
  PausingIsNotASeek();
  return test::Finish("vehicle_cue_tests");
}
