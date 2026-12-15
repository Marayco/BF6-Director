#include "core/vehicle_cue.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bf6d {

const char* VehicleCueName(VehicleCueKind kind) {
  switch (kind) {
    case VehicleCueKind::Explode: return "explode";
  }
  return "explode";
}

bool VehicleCueFromName(const char* name, VehicleCueKind* out) {
  if (!name) return false;
  if (std::strcmp(name, "explode") == 0) {
    *out = VehicleCueKind::Explode;
    return true;
  }
  return false;
}

void SettleVehicleCues(std::vector<VehicleCue>* cues) {
  for (VehicleCue& cue : *cues) cue.frame = std::max(0, cue.frame);
  std::stable_sort(cues->begin(), cues->end(), [](const VehicleCue& a, const VehicleCue& b) { return a.frame < b.frame; });
  cues->erase(std::unique(cues->begin(), cues->end()), cues->end());
}

bool WreckedAt(const std::vector<VehicleCue>& cues, double frame) {
  for (const VehicleCue& cue : cues) {
    if (cue.kind == VehicleCueKind::Explode && static_cast<double>(cue.frame) <= frame) return true;
  }
  return false;
}

bool WreckWanted(const std::vector<VehicleCue>& cues, double frame, bool playing, bool was_wrecked,
                 int64_t rested_ns, bool dragging) {
  const bool at = WreckedAt(cues, frame);
  if (playing || at == was_wrecked) return at;
  // Forwards the blast only has to happen: at once under a drag of the ruler (the person scrubs
  // slowly to see it), after a short rest otherwise.
  if (at) return dragging || rested_ns >= kCueRestNs;
  // Backwards the wreck is taken away and the vehicle made again, and its whole group with it: never
  // in the middle of a drag, and only once the playhead rested the longer time.
  return dragging || rested_ns < kCueRewindRestNs;
}

double SettledBlastAge(double settled, double age, bool playing, bool dragging, int64_t rested_ns) {
  if (playing) return age;
  if (age >= settled) return dragging || rested_ns >= kCueRestNs ? age : settled;
  return !dragging && rested_ns >= kCueRewindRestNs ? age : settled;
}

int FirstExplodeFrame(const std::vector<VehicleCue>& cues) {
  int first = -1;
  for (const VehicleCue& cue : cues) {
    if (cue.kind != VehicleCueKind::Explode) continue;
    if (first < 0 || cue.frame < first) first = cue.frame;
  }
  return first;
}

bool ExplosionPlaybackWindow(const std::vector<VehicleCue>& cues, double frame, int fps, float speed) {
  if (!(speed > 1.0f) || fps <= 0 || cues.empty()) return false;
  const int burst = FirstExplodeFrame(cues);
  if (burst < 0) return false;
  // At 2x a one-second lead still produced the fireball nearly a second
  // late. Let the simulation catch up before creation and through ignition.
  const double seconds = (frame - burst) / (static_cast<double>(fps) * speed);
  return seconds >= -2.5 && seconds <= 0.65;
}

double ExplosionAgeSeconds(const std::vector<VehicleCue>& cues, double frame, int fps) {
  const int start = FirstExplodeFrame(cues);
  if (start < 0 || frame < static_cast<double>(start)) return -1.0;
  const int safe_fps = std::max(1, fps);
  return (frame - static_cast<double>(start)) / static_cast<double>(safe_fps);
}

ExplosionSeek PlanExplosionSeek(bool wrecked, double target_age, double current_age, bool playing, double tolerance) {
  if (!wrecked || playing || target_age < 0.0) return ExplosionSeek::None;
  const double wanted = std::clamp(target_age, kMinExplosionFreezeSeconds, kMaxExplosionSeekSeconds);
  const double tol = std::max(0.01, tolerance);
  // A single forward frame at 60 Hz must move the effect. Allow
  // more slack on reversal, where a reset destroys the entire group.
  if (current_age < wanted - 0.01) return ExplosionSeek::Forward;
  if (current_age > wanted + tol * 2.0) return ExplosionSeek::ResetAndSeek;
  return ExplosionSeek::Hold;
}

void ExplosionPreroll::Include(double target_age, double elapsed) {
  if (target_age < 0) return;
  const double wanted = std::clamp(target_age, kMinExplosionFreezeSeconds, kMaxExplosionSeekSeconds);
  remaining = std::max(remaining, wanted - elapsed);
  if (elapsed <= 0) next_burst = std::max(next_burst, wanted);
  else if (elapsed < 0.28) igniting = true;
}

bool ExplosionPreroll::Due(double target_age) const {
  return target_age < 0 || remaining <= std::clamp(target_age, kMinExplosionFreezeSeconds, kMaxExplosionSeekSeconds) + 0.01;
}

float ExplosionPreroll::SeekScale() const {
  // The client needs time to draw each ignition after the server accepts
  // the cue. Slow down before the next ignition as well as the final frame.
  if (igniting || remaining - next_burst < 0.30 || remaining <= 0.18) return 1.0f;
  return 2.0f;
}

double ExplosionProgress::Step(double now, uint64_t frames, bool seeking) {
  double dt = std::clamp(now - last, 0.0, 0.25);
  if (seeking && presented && frames >= presented) {
    // The keeper can run repeatedly during one stalled present. Accumulate
    // normal sub-frame intervals, but never turn a stall into a whole burst.
    if (frames == presented) return 0;
    dt = std::min(dt, static_cast<double>(frames - presented) / 15.0);
  }
  last = now;
  presented = frames;
  return dt;
}

void ExplosionTail::Begin(double now, bool airborne) {
  // The radial ground mark is a lingering particle. It can outlive the
  // fire by another 15 seconds. Air-only removals have no such residue.
  if (remaining <= 0 || !airborne) fast = airborne ? 4.0f : 16.0f;
  remaining = std::max(remaining, airborne ? 4.0 : 30.0);
  deadline = now + 5.0;
  last = now;
}

bool ExplosionTail::Advance(double now, float scale) {
  if (remaining <= 0) return false;
  if (now >= deadline || !std::isfinite(scale)) remaining = 0;
  const double dt = std::clamp(now - last, 0.0, 0.25);
  last = now;
  // The renderer may take another present to accept the switch to 1x.
  // Fast ticks may never consume the final flight settling interval.
  if (remaining > kSettle)
    remaining = std::max(kSettle, remaining - dt * std::clamp(scale, 0.0f, fast));
  else if (scale > 0 && scale <= 1.0f)
    remaining = std::max(0.0, remaining - dt * scale);
  return remaining > 0;
}

ExplosionSeek ExplosionCursor::Follow(double target_age, double current_age, bool playing, bool hold_live) {
  if (playing) {
    offset = 0;
  } else if (rolling && hold_live && target_age >= 0.0) {
    // Anchor only on the live-to-stopped edge. A newly created wreck or a
    // deliberate seek must still be advanced from its actual elapsed age.
    offset = std::clamp(target_age, kMinExplosionFreezeSeconds, kMaxExplosionSeekSeconds) - current_age;
  }
  rolling = playing;
  const auto plan = PlanExplosionSeek(true, target_age, Elapsed(current_age), playing);
  // Keep a rewind pending until removal succeeds and the new vehicle resets the cursor.
  if (plan == ExplosionSeek::ResetAndSeek && target_age < last_target - 1e-6) return plan;
  last_target = target_age;
  return plan == ExplosionSeek::ResetAndSeek ? ExplosionSeek::Hold : plan;
}

}  // namespace bf6d
