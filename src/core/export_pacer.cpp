#include "core/export_pacer.h"

#include <algorithm>

namespace bf6d {

ExportPacer::ExportPacer(double per_frame, double planned)
    : per_(per_frame), nominal_(planned > 0 ? per_frame / planned : per_frame), each_(planned > 0 ? planned : 0.12) {}

double ExportPacer::Next(int index, double now) {
  if (started_) {
    const double dt = std::max(0.0, now - last_now_);
    given_ += last_scale_ * dt;
    if (dt > 0) each_ = 0.6 * each_ + 0.4 * dt;
  }
  started_ = true;
  last_now_ = now;
  // Where the world should be when the next frame is placed, from where it is now.
  const double owed = (index + 1) * per_ - given_;
  const double scale = std::clamp(owed / each_, 0.05 * nominal_, 4.0 * nominal_);
  last_scale_ = scale;
  return scale;
}

}  // namespace bf6d
