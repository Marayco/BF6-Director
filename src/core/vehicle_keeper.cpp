#include "core/vehicle_keeper.h"

#include <algorithm>
#include <cmath>

namespace bf6d {

void ExportPositionCorrection::Begin(uint64_t frame_epoch, int64_t now_ns) {
  if (epoch == frame_epoch && next_sample) return;
  epoch = frame_epoch;
  next_sample = now_ns + 45'000'000;  // allow the previous frame's pose to propagate
}

void ExportPositionCorrection::Defer(int64_t now_ns) {
  if (!next_sample) return;
  next_sample = std::max(next_sample, now_ns + 60'000'000);
}

void ExportPositionCorrection::Observe(const float wanted[3], const float actual[3], int64_t now_ns, bool flies) {
  if (!next_sample || now_ns < next_sample) return;
  const float dx = wanted[0] - actual[0], dy = wanted[1] - actual[1], dz = wanted[2] - actual[2];
  const float miss = std::sqrt(dx * dx + dy * dy + dz * dz);
  const float max_miss = flies ? 2.0f : 0.30f;
  // Never chase a teleport, a missing read or a flight that is still lifting.
  // If a sustained overshoot outlasts several samples while an offset is active, decay the offset
  // so a wound-up correction can never wedge the aircraft off-target for the rest of the export.
  if (!std::isfinite(miss) || miss < 0.02f) {
    if (std::isfinite(miss)) stale_misses = 0;
    return;
  }
  if (miss > max_miss) {
    next_sample = now_ns + 45'000'000;
    const float offset_len2 = offset[0] * offset[0] + offset[1] * offset[1] + offset[2] * offset[2];
    if (offset_len2 > 1e-6f && ++stale_misses >= 4) {
      for (float& value : offset) value *= 0.5f;
    }
    return;
  }
  stale_misses = 0;
  next_sample = now_ns + 45'000'000;
  const float gain = std::min(0.8f, 0.40f / miss);
  float length2 = 0;
  for (int i = 0; i < 3; ++i) {
    if (i == 1 && !flies) continue;  // never change the road contact height
    offset[i] += gain * (wanted[i] - actual[i]);
    length2 += offset[i] * offset[i];
  }
  // A banking helicopter can have a persistent 1.8 m origin offset.
  // Limit compensation to the same radius as a valid flight sample.
  // This does not relax the 5 cm check against the authored position.
  const float limit = flies ? 2.0f : 0.15f;
  if (length2 > limit * limit) {
    const float scale = limit / std::sqrt(length2);
    for (float& value : offset) value *= scale;
  }
}

bool ShouldCalmVelocityForBlast(double frame, int burst_frame, bool flies) {
  return !flies && burst_frame >= 0 && std::isfinite(frame) &&
         frame >= static_cast<double>(burst_frame) - kPreBlastCalmFrames;
}

double ClockFrame(const VehicleClock& clock, int64_t now_ns) {
  const int64_t since = std::clamp<int64_t>(now_ns - clock.wall_ns, 0, kClockReachNs);
  return clock.frame + clock.rate * static_cast<double>(since) / 1e9;
}

double VehicleMotionRate(const VehicleClock& clock, int track_fps, int64_t now_ns) {
  if (track_fps <= 0) return 0.0;
  if (clock.exporting) return static_cast<double>(track_fps);
  if (clock.rate > 0.0 && now_ns - clock.wall_ns <= kClockReachNs) return static_cast<double>(track_fps);
  return 0.0;
}

void ResetScrubMotion(ScrubMotion* state) {
  if (state) *state = ScrubMotion{};
}

double VehicleScrubRate(ScrubMotion* state, double frame, int track_fps, int64_t now_ns) {
  if (!state || track_fps <= 0 || !std::isfinite(frame)) return 0.0;
  if (!state->has) {
    state->frame = frame;
    state->at_ns = now_ns;
    state->rate = 0.0;
    state->has = true;
    return 0.0;
  }
  const double df = frame - state->frame;
  const int64_t dt_ns = now_ns - state->at_ns;
  if (std::fabs(df) > 1e-4) {
    const double dt = std::clamp(static_cast<double>(dt_ns) / 1e9, 1.0 / 240.0, 0.25);
    const double limit = static_cast<double>(track_fps) * 4.0;
    const double inst = std::clamp(df / dt, -limit, limit);
    const bool same_dir = (state->rate > 0.0 && inst > 0.0) || (state->rate < 0.0 && inst < 0.0);
    state->rate = (same_dir && dt_ns <= kScrubStopNs) ? 0.5 * state->rate + 0.5 * inst : inst;
    state->frame = frame;
    state->at_ns = now_ns;
    return state->rate;
  }
  if (dt_ns > kScrubStopNs) state->rate = 0.0;
  return state->rate;
}

float MotionWorldScale(float world, float speed, bool needs_motion) {
  const float scale = world * speed;
  if (!(scale > 0.0f) || !std::isfinite(scale)) return 0.0f;
  return needs_motion && scale <= 0.25f ? kMotionWorldScale : scale;
}

double WheelRateFactor(float requested, float actual) {
  return requested > 0 && actual > requested ? static_cast<double>(requested) / actual : 1.0;
}

float EmitterRateFactor(float requested, float actual) {
  if (!(requested > 0.0f) || !(actual > requested) || !std::isfinite(requested) || !std::isfinite(actual)) return 1.0f;
  return std::clamp(requested / actual, 0.01f, 1.0f);
}

HoldWay HoldWayOf(bool has_track, double rate, int64_t ns_since_pose_change, bool flies, bool exporting) {
  if (!has_track) return HoldWay::Still;
  if (flies || exporting) return HoldWay::Moving;
  return rate != 0 || ns_since_pose_change < kSettlesAfterNs ? HoldWay::Moving : HoldWay::Still;
}

bool VehiclePosedWithin(const float wanted[3], const float wanted_turn[4], const float place[3], const float turn[4],
                        float metres, float radians) {
  double apart = 0;
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(wanted[i]) || !std::isfinite(place[i])) return false;
    const double d = static_cast<double>(place[i]) - wanted[i];
    apart += d * d;
  }
  if (apart > static_cast<double>(metres) * metres) return false;
  double a[4], b[4], la = 0, lb = 0;
  for (int i = 0; i < 4; ++i) {
    a[i] = wanted_turn[i];
    b[i] = turn[i];
    if (!std::isfinite(a[i]) || !std::isfinite(b[i])) return false;
    la += a[i] * a[i];
    lb += b[i] * b[i];
  }
  if (!(la > 1e-12) || !(lb > 1e-12)) return false;   // no rotation at all
  // The turn from one to the other, conj(a) b, and its angle: well measured however small (q and -q
  // alike, by the size of its scalar part).
  const double w = a[3] * b[3] + a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
  const double x = a[3] * b[0] - a[0] * b[3] - a[1] * b[2] + a[2] * b[1];
  const double y = a[3] * b[1] + a[0] * b[2] - a[1] * b[3] - a[2] * b[0];
  const double z = a[3] * b[2] - a[0] * b[1] + a[1] * b[0] - a[2] * b[3];
  const double angle = 2 * std::atan2(std::sqrt(x * x + y * y + z * z), std::fabs(w));
  return angle <= radians;
}

bool ShouldRespawnOnTrackDrop(bool was_flying, bool has_track, bool flies) {
  return was_flying && (!has_track || !flies);
}

void BeginVehicleFight(VehicleFight* fight, double lift_at) { *fight = VehicleFight{lift_at}; }

bool VehicleNoteOutlived(bool wished, bool stands) { return wished && stands; }

VehicleRemoval VehicleRemovalAfter(SpawnerCallEnd end) {
  switch (end) {
    case SpawnerCallEnd::kRan:
      return VehicleRemoval::kTakenAway;
    case SpawnerCallEnd::kFaulted:
      return VehicleRemoval::kFaulted;
    default:
      return VehicleRemoval::kTryAgain;
  }
}

bool VehicleRemovalOver(VehicleRemoval how) { return how != VehicleRemoval::kWaits && how != VehicleRemoval::kTryAgain; }

bool VehicleRemovalClean(VehicleRemoval how) {
  return how == VehicleRemoval::kTakenAway || how == VehicleRemoval::kGoneAlready;
}

std::string VehicleStuckNote(VehicleRemoval how, int off, const std::string& why) {
  const std::string thrown = "the game threw it " + std::to_string(off) + " m off its place again and again";
  if (VehicleRemovalClean(how)) return thrown + ". Taken away: move it, or Make it again, to try once more";
  return thrown + ", and it could not be taken away cleanly (" + why +
         "): it may still stand in the level. Move it, or Make it again, to try once more";
}

}  // namespace bf6d
