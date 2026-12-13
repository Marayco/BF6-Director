#include "core/root_motion.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/performance.h"

namespace bf6d {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr size_t kMostKeys = 1 << 16;
constexpr size_t kMostChannels = 4096;
constexpr int kMostTerms = 8;
constexpr float kMostClimb = 0.1f;   // metres the root may rise or sink and still be on the ground
constexpr float kMostTilt = 0.05f;   // of a quaternion's x or z: about 6 degrees

uint16_t U16(const uint8_t* at) { return static_cast<uint16_t>(at[0] | (at[1] << 8)); }

// The engine's reader (0x140831B10): `width` bits from bit `pos` of the stream, the lowest first,
// read as a signed number. Bytes past the end read as 0.
int32_t ReadBits(const uint8_t* stream, size_t size, uint64_t pos, int width) {
  if (width <= 0) return 0;
  const uint64_t aligned = (pos >> 3) & ~uint64_t{3};
  uint64_t word = 0;
  for (int i = 0; i < 8; ++i) {
    if (aligned + i < size) word |= static_cast<uint64_t>(stream[aligned + i]) << (8 * i);
  }
  const uint64_t r = pos - aligned * 8;
  uint64_t value = (word >> r) & ((uint64_t{1} << width) - 1);
  if (value >> (width - 1)) return static_cast<int32_t>(static_cast<int64_t>(value) - (int64_t{1} << width));
  return static_cast<int32_t>(value);
}

struct Channel {
  int terms = 0;
  int16_t base[4] = {0, 0, 0, 0};
  int widths[kMostTerms][4] = {};   // bits of each part of each term
  int bits = 0;                     // of all its terms
  int first_bits = 0;               // of its first term
};

float Yaw(const float q[4]) { return static_cast<float>(2.0 * std::atan2(q[1], q[3])); }

float Wrap(double angle) {
  while (angle > kPi) angle -= 2 * kPi;
  while (angle < -kPi) angle += 2 * kPi;
  return static_cast<float>(angle);
}

// (x, z) turned by `angle` about +y.
void Turn(double angle, double x, double z, float* out_x, float* out_z) {
  const double c = std::cos(angle), s = std::sin(angle);
  *out_x = static_cast<float>(x * c + z * s);
  *out_z = static_cast<float>(-x * s + z * c);
}

// The trajectory between keys, as the engine samples a clip (0x140833580): positions blended in a
// straight line, rotations blended and made unit again.
void Sample(const Trajectory& t, double frame, float rotation[4], float position[3]) {
  const std::vector<TrajectoryKey>& keys = t.keys;
  if (frame <= keys.front().frame) {
    std::memcpy(rotation, keys.front().rotation, sizeof(float) * 4);
    std::memcpy(position, keys.front().position, sizeof(float) * 3);
    return;
  }
  if (frame >= keys.back().frame) {
    std::memcpy(rotation, keys.back().rotation, sizeof(float) * 4);
    std::memcpy(position, keys.back().position, sizeof(float) * 3);
    return;
  }
  const auto next = std::upper_bound(keys.begin(), keys.end(), frame,
                                     [](double f, const TrajectoryKey& key) { return f < key.frame; });
  const TrajectoryKey& b = *next;
  const TrajectoryKey& a = *(next - 1);
  const double span = b.frame - a.frame;
  const double u = span > 0 ? (frame - a.frame) / span : 0.0;
  for (int i = 0; i < 3; ++i) position[i] = static_cast<float>(a.position[i] + (b.position[i] - a.position[i]) * u);
  double dot = 0;
  for (int i = 0; i < 4; ++i) dot += a.rotation[i] * b.rotation[i];
  const double sign = dot < 0 ? -1.0 : 1.0;   // the shorter way round
  double q[4], length = 0;
  for (int i = 0; i < 4; ++i) {
    q[i] = a.rotation[i] * (1 - u) + sign * b.rotation[i] * u;
    length += q[i] * q[i];
  }
  length = std::sqrt(length);
  for (int i = 0; i < 4; ++i) rotation[i] = static_cast<float>(length > 0 ? q[i] / length : (i == 3 ? 1 : 0));
}

}  // namespace

bool DecodeDctTrajectory(const DctClip& clip, float rate, Trajectory* out, std::string* error) {
  const uint8_t* data = clip.data;
  if (!data || clip.size < 12 || !clip.basis) {
    *error = "the clip's data is too short";
    return false;
  }
  const size_t keys = U16(data), rotations = U16(data + 2), vectors = U16(data + 4), others = U16(data + 6);
  const uint16_t divisor = U16(data + 8);
  const double scale = data[10] * 0.1;
  const int wide = data[11];
  const size_t channels = rotations + vectors + others;
  if (keys == 0 || keys > kMostKeys || channels > kMostChannels || divisor == 0 || wide > 32) {
    *error = "the clip's header does not read as one";
    return false;
  }
  if (rotations == 0 || vectors == 0) {
    *error = "the clip has no trajectory";
    return false;
  }
  if (clip.frames && clip.frame_count < keys) {
    *error = "the clip has fewer frames than keys";
    return false;
  }
  if (!(rate > 0) || !std::isfinite(rate)) {
    *error = "the clip's rate is not known";
    return false;
  }
  size_t at = (12 + channels + 1) & ~size_t{1};
  if (at > clip.size) {
    *error = "the clip's data is too short";
    return false;
  }
  std::vector<Channel> list(channels);
  int64_t block_bits = 0, first_bits = 0;
  for (size_t c = 0; c < channels; ++c) {
    Channel& one = list[c];
    one.terms = data[12 + c] >> 4;
    if (one.terms > kMostTerms || at + 8 + 2 * static_cast<size_t>(one.terms) > clip.size) {
      *error = "the clip's channels do not read as such";
      return false;
    }
    for (int i = 0; i < 4; ++i) one.base[i] = static_cast<int16_t>(U16(data + at + 2 * i));
    for (int k = 0; k < one.terms; ++k) {
      const uint16_t word = U16(data + at + 8 + 2 * k);
      for (int i = 0; i < 4; ++i) {
        const int nibble = (word >> (12 - 4 * i)) & 0xF;
        one.widths[k][i] = nibble == 15 ? wide : nibble;
        one.bits += one.widths[k][i];
        if (k == 0) one.first_bits += one.widths[k][i];
      }
    }
    block_bits += one.bits;
    first_bits += one.first_bits;
    at += 8 + 2 * static_cast<size_t>(one.terms);
  }
  const uint8_t* stream = data + at;
  const size_t stream_size = clip.size - at;
  const size_t blocks = (keys + 7) / 8;
  // Each block after the first starts where its number of whole blocks would, less the first terms
  // the first block does not store.
  if (blocks > 1 && static_cast<int64_t>(blocks - 1) * block_bits - first_bits > static_cast<int64_t>(stream_size) * 8) {
    *error = "the clip's data is shorter than its keys";
    return false;
  }
  double weights[kMostTerms];
  for (int k = 0; k < kMostTerms; ++k) weights[k] = (k * scale + 1.0) / divisor;
  const size_t wanted[2] = {0, rotations};   // the first rotation channel and the first vector channel
  out->rate = rate;
  out->keys.assign(keys, TrajectoryKey{});
  for (size_t b = 0; b < blocks; ++b) {
    const uint64_t start = b == 0 ? 0 : static_cast<uint64_t>(static_cast<int64_t>(b) * block_bits - first_bits);
    uint64_t pos = start;
    int32_t terms[2][kMostTerms][4] = {};
    for (size_t c = 0; c < channels; ++c) {
      const Channel& one = list[c];
      const int keep = c == wanted[0] ? 0 : c == wanted[1] ? 1 : -1;
      for (int k = start == 0 ? 1 : 0; k < one.terms; ++k) {
        for (int i = 0; i < 4; ++i) {
          const int32_t value = ReadBits(stream, stream_size, pos, one.widths[k][i]);
          pos += one.widths[k][i];
          if (keep >= 0) terms[keep][k][i] = value;
        }
      }
      if (keep >= 0) {
        for (int i = 0; i < 4; ++i) {
          terms[keep][0][i] = static_cast<int16_t>(static_cast<uint16_t>(terms[keep][0][i] + one.base[i]));
        }
      }
    }
    for (size_t f = b * 8; f < std::min(keys, b * 8 + 8); ++f) {
      const float* row = clip.basis + (f & 7) * 8 * 4;
      double value[2][4] = {};
      for (int which = 0; which < 2; ++which) {
        for (int i = 0; i < 4; ++i) {
          for (int k = 0; k < kMostTerms; ++k) value[which][i] += terms[which][k][i] * weights[k] * row[k * 4 + i];
        }
      }
      double length = 0;
      for (int i = 0; i < 4; ++i) length += value[0][i] * value[0][i];
      length = std::sqrt(length);
      TrajectoryKey& key = out->keys[f];
      key.frame = clip.frames ? clip.frames[f] : static_cast<float>(f);   // no list: a key on every frame
      for (int i = 0; i < 4; ++i) key.rotation[i] = static_cast<float>(length > 0 ? value[0][i] / length : (i == 3 ? 1 : 0));
      for (int i = 0; i < 3; ++i) key.position[i] = static_cast<float>(value[1][i]);
    }
  }
  for (size_t f = 1; f < keys; ++f) {
    if (out->keys[f].frame < out->keys[f - 1].frame) {
      *error = "the clip's frames are not in order";
      return false;
    }
  }
  return true;
}

bool DecodeRawTrajectory(const RawClip& clip, float rate, Trajectory* out, std::string* error) {
  const size_t moving_rotations = clip.moving_rotations, moving_vectors = clip.moving_vectors;
  const size_t moving_floats = clip.moving_floats;
  const size_t still_rotations = clip.still_rotations, still_vectors = clip.still_vectors;
  const size_t still_floats = clip.still_floats;
  const size_t rotations = moving_rotations + still_rotations;
  const size_t vectors = moving_vectors + still_vectors;
  const size_t channels = rotations + vectors + moving_floats + still_floats;
  const size_t moving = moving_rotations + moving_vectors + moving_floats;
  if (rotations == 0 || vectors == 0) {
    *error = "the clip has no trajectory";
    return false;
  }
  if (!clip.places || clip.place_count < channels || channels > kMostChannels) {
    *error = "the clip's channels do not read as such";
    return false;
  }
  if (!(rate > 0) || !std::isfinite(rate)) {
    *error = "the clip's rate is not known";
    return false;
  }
  // A key: the moving channels, four floats a rotation or vector, one a float, padded to four.
  const size_t per_key = (4 * (moving_rotations + moving_vectors) + moving_floats + 3) & ~size_t{3};
  if (per_key == 0 ? clip.key_floats != 0 : clip.key_floats % per_key != 0) {
    *error = "the clip's keys are not whole";
    return false;
  }
  const size_t keys = per_key ? clip.key_floats / per_key : 0;
  if (keys == 0 || keys > kMostKeys || !clip.keys) {
    *error = "the clip has no keys";
    return false;
  }
  if (clip.frames && clip.frame_count < keys) {
    *error = "the clip has fewer frames than keys";
    return false;
  }
  const size_t still_size = 4 * (still_rotations + still_vectors) + still_floats;
  if (still_size && (!clip.still || clip.still_floats_stored < still_size)) {
    *error = "the clip's still channels are missing";
    return false;
  }
  // Where a rotation or vector channel's four floats are: in key `k`'s, or in the still ones.
  const auto at = [&](size_t channel, size_t k) -> const float* {
    const size_t place = clip.places[channel];
    if (place < moving) {
      if (place >= moving_rotations + moving_vectors) return nullptr;   // a float, not four
      return clip.keys + k * per_key + 4 * place;
    }
    const size_t still = place - moving;
    if (still >= still_rotations + still_vectors) return nullptr;
    return clip.still + 4 * still;
  };
  const size_t wanted[2] = {0, rotations};   // the first rotation channel and the first vector channel
  // A rotation channel's place must be a rotation's, a vector's a vector's.
  const size_t place_rotation = clip.places[wanted[0]], place_vector = clip.places[wanted[1]];
  const bool rotation_fits = place_rotation < moving_rotations ||
                             (place_rotation >= moving && place_rotation - moving < still_rotations);
  const bool vector_fits = (place_vector >= moving_rotations && place_vector < moving_rotations + moving_vectors) ||
                           (place_vector >= moving + still_rotations && place_vector - moving - still_rotations < still_vectors);
  if (!rotation_fits || !vector_fits) {
    *error = "the clip's trajectory is not where its channels say";
    return false;
  }
  out->rate = rate;
  out->keys.assign(keys, TrajectoryKey{});
  for (size_t k = 0; k < keys; ++k) {
    const float* rotation = at(wanted[0], k);
    const float* position = at(wanted[1], k);
    TrajectoryKey& key = out->keys[k];
    key.frame = clip.frames ? clip.frames[k] : static_cast<float>(k);
    double length = 0;
    for (int i = 0; i < 4; ++i) length += static_cast<double>(rotation[i]) * rotation[i];
    length = std::sqrt(length);
    for (int i = 0; i < 4; ++i) key.rotation[i] = static_cast<float>(length > 0 ? rotation[i] / length : (i == 3 ? 1 : 0));
    for (int i = 0; i < 3; ++i) key.position[i] = position[i];
    if (k > 0 && key.frame < out->keys[k - 1].frame) {
      *error = "the clip's frames are not in order";
      return false;
    }
  }
  return true;
}

// Retain only the roll's elevation. Its rotation must not tilt the character controller.
bool KeepFallHeight(Trajectory* t) {
  if (t->keys.empty() || !std::isfinite(t->rate) || t->rate <= 0) return false;
  const float floor = t->keys.front().position[1];
  for (auto& k : t->keys) {
    const float delta = k.position[1] - floor;
    if (!std::isfinite(delta) || !std::isfinite(k.frame) || std::fabs(delta) > 2.0f) return false;
    const float frame = k.frame;
    k = TrajectoryKey{};
    k.frame = frame;
    // This is a grounded reaction to nearby debris. The clip's full
    // trajectory launches him 1.61 m. Keep the shape and timing, with
    // just enough clearance for the head and shoulders during the roll.
    k.position[1] = std::clamp(0.30f * delta, 0.0f, 0.48f);
  }
  return t->keys.back().position[1] < 0.03f;
}

float FallHeight(const CueTravel* cue, const Clip& clip, double time, int fps) {
  if (time < clip.start) return 0;
  const double end = static_cast<double>(clip.start) + std::max(0, clip.length - 1);
  const double seconds = ClipMoment(clip, std::min(time, end), fps) / 60.0;
  if (clip.label.find("Stand_Death_Right_Explosion_02") != std::string::npos) {
    // The pose folds from standing to horizontal during the first 16
    // frames. Gravity acts on the body's centre, not the animation origin.
    // Compensate for that drop until the shoulder hits, then let the
    // remaining clearance run out as the torso rolls flat on the road.
    constexpr double contact = 27.0 / 60, flat = 38.0 / 60;
    constexpr double drop = 0.65, clearance = 0.23, gravity = 9.81;
    // At inversion the head extends below the shoulder pivot. Supply
    // clearance through the roll, tapering to zero before the final pose.
    const double u = std::clamp((seconds * 60 - 19) / 26, 0.0, 1.0);
    const double roll = 0.28 * 16 * u * u * (1 - u) * (1 - u);
    if (seconds >= contact) {
      const double left = std::clamp((flat - seconds) / (flat - contact), 0.0, 1.0);
      return static_cast<float>(roll + clearance * left * left);
    }
    const double t = std::max(seconds, 0.0);
    const double fold = std::clamp((t * 60 - 2) / 14, 0.0, 1.0);
    constexpr double lift = (clearance - drop) / contact + 0.5 * gravity * contact;
    return static_cast<float>(roll + drop * fold * fold * (3 - 2 * fold) + t * (lift - 0.5 * gravity * t));
  }
  if (!cue || cue->trajectory.keys.empty()) return 0;
  const auto& t = cue->trajectory;
  float q[4], p[3];
  Sample(t, t.keys.front().frame + seconds * t.rate, q, p);
  return std::max(0.0f, p[1] - t.keys.front().position[1]);
}

bool Grounded(const Trajectory& t) {
  if (t.keys.empty()) return false;
  const float y0 = t.keys.front().position[1];
  for (const TrajectoryKey& key : t.keys) {
    if (std::fabs(key.position[1] - y0) > kMostClimb) return false;
    if (std::fabs(key.rotation[0]) > kMostTilt || std::fabs(key.rotation[2]) > kMostTilt) return false;
    for (float v : key.position) {
      if (!std::isfinite(v)) return false;
    }
  }
  return true;
}

Travel Then(const Travel& a, const Travel& b) {
  Travel out;
  float x = 0, z = 0;
  Turn(a.turn, b.side, b.ahead, &x, &z);
  out.side = a.side + x;
  out.ahead = a.ahead + z;
  out.turn = Wrap(static_cast<double>(a.turn) + b.turn);
  return out;
}

Travel Undone(const Travel& travel) {
  Travel out;
  Turn(-static_cast<double>(travel.turn), -static_cast<double>(travel.side), -static_cast<double>(travel.ahead), &out.side,
       &out.ahead);
  out.turn = Wrap(-static_cast<double>(travel.turn));
  return out;
}

Travel TravelAt(const Trajectory& t, double seconds) {
  Travel out;
  if (t.keys.empty() || !(t.rate > 0)) return out;
  const TrajectoryKey& first = t.keys.front();
  float rotation[4], position[3];
  Sample(t, first.frame + seconds * t.rate, rotation, position);
  const double yaw0 = Yaw(first.rotation);
  out.turn = Wrap(static_cast<double>(Yaw(rotation)) - yaw0);
  Turn(-yaw0, position[0] - first.position[0], position[2] - first.position[2], &out.side, &out.ahead);
  return out;
}

Travel TravelInto(const CueTravel& cue, double seconds) {
  if (seconds <= 0) return Travel{};
  const double length = cue.length / 60.0;
  if (length <= 0) return TravelAt(cue.trajectory, seconds);
  if (!cue.loops) return TravelAt(cue.trajectory, std::min(seconds, length));
  const double rounds = std::floor(seconds / length);
  const Travel round = TravelAt(cue.trajectory, length);
  Travel out;
  for (int i = 0; i < static_cast<int>(std::min(rounds, 1000.0)); ++i) out = Then(out, round);
  return Then(out, TravelAt(cue.trajectory, seconds - rounds * length));
}

Travel TravelBetween(const CueTravel& cue, double from, double to) {
  return Then(Undone(TravelInto(cue, from)), TravelInto(cue, to));
}

bool Moves(const CueTravel& cue) {
  const Trajectory& t = cue.trajectory;
  if (t.keys.empty() || !(t.rate > 0)) return false;
  for (const TrajectoryKey& key : t.keys) {
    const Travel at = TravelAt(t, (key.frame - t.keys.front().frame) / t.rate);
    if (std::hypot(at.side, at.ahead) > 0.01f || std::fabs(at.turn) > 0.5 * kPi / 180) return true;
  }
  return false;
}

const CueTravel* TravelKeeper::Of(const std::string& cue, const std::function<uint64_t()>& era, const Reader& read) {
  const auto found = known_.find(cue);
  if (found != known_.end() && found->second.kept) return found->second.travel.get();
  const uint64_t now = era ? era() : 0;
  if (found != known_.end() && found->second.failed_in == now) return nullptr;
  CueTravel travel;
  const Read got = read ? read(&travel) : Read::Failed;
  if (got == Read::NotYet) return nullptr;
  Known& known = known_[cue];
  known.kept = got != Read::Failed;
  known.failed_in = now;
  known.travel = got == Read::Moves ? std::make_unique<CueTravel>(std::move(travel)) : nullptr;
  return known.travel.get();
}

Placement Moved(const Placement& from, const Travel& travel) {
  Placement out = from;
  float x = 0, z = 0;
  Turn(static_cast<double>(from.heading) + kPi, travel.side, travel.ahead, &x, &z);
  out.position[0] = from.position[0] + x;
  out.position[2] = from.position[2] + z;
  out.heading = Wrap(static_cast<double>(from.heading) + travel.turn);
  return out;
}

Placement Before(const Placement& to, const Travel& travel) {
  Placement out = to;
  out.heading = Wrap(static_cast<double>(to.heading) - travel.turn);
  float x = 0, z = 0;
  Turn(static_cast<double>(out.heading) + kPi, travel.side, travel.ahead, &x, &z);
  out.position[0] = to.position[0] - x;
  out.position[2] = to.position[2] - z;
  return out;
}

Travel TravelAlong(const std::vector<Clip>& clips, double time, int fps, const TravelOf& travel_of) {
  Travel travel;
  for (const Clip& clip : clips) {
    if (time <= clip.start) break;
    const CueTravel* cue = travel_of ? travel_of(clip.label) : nullptr;
    if (!cue) continue;
    // The stretch of the cue the clip shows up to now (core/performance.h ClipMoment): from its in
    // point at its speed, backward when reversed, nowhere when it is a freeze frame.
    const double begins = ClipMoment(clip, static_cast<double>(clip.start), fps) / 60.0;
    const double now = ClipMoment(clip, std::min(time, static_cast<double>(clip.start) + clip.length), fps) / 60.0;
    travel = Then(travel, TravelBetween(*cue, begins, now));
  }
  return travel;
}

Placement PlacementAt(const std::vector<Clip>& clips, double time, int fps, const Placement& mark,
                      const TravelOf& travel_of) {
  return Moved(mark, TravelAlong(clips, time, fps, travel_of));
}

}  // namespace bf6d
