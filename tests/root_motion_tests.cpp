#include "core/root_motion.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "check.h"

using namespace bf6d;

namespace {

constexpr float kPi = 3.14159265358979f;

bool Near(double a, double b, double within = 1e-4) { return std::fabs(a - b) <= within; }

float Deg(float degrees) { return degrees * kPi / 180.0f; }

// A clip's data built by hand, as DctClip describes it.
struct Blob {
  std::vector<uint8_t> bytes;
  void U16(uint16_t v) {
    bytes.push_back(static_cast<uint8_t>(v & 0xFF));
    bytes.push_back(static_cast<uint8_t>(v >> 8));
  }
  void S16(int16_t v) { U16(static_cast<uint16_t>(v)); }
};

// Bits, lowest first, as the game's reader takes them.
struct Bits {
  std::vector<uint8_t> bytes;
  size_t at = 0;
  void Put(int value, int width) {
    for (int i = 0; i < width; ++i, ++at) {
      if (bytes.size() <= at / 8) bytes.push_back(0);
      if ((static_cast<unsigned>(value) >> i) & 1u) bytes[at / 8] |= static_cast<uint8_t>(1u << (at % 8));
    }
  }
};

// The basis the tests use: term 0 is 1 at every key, term 1 is (key in its block) + 1, the rest 0.
std::vector<float> TestBasis() {
  std::vector<float> basis(8 * 8 * 4, 0.0f);
  for (int f = 0; f < 8; ++f) {
    for (int i = 0; i < 4; ++i) {
      basis[(f * 8 + 0) * 4 + i] = 1.0f;
      basis[(f * 8 + 1) * 4 + i] = static_cast<float>(f + 1);
    }
  }
  return basis;
}

void ConstantChannelsComeFromTheirBases() {
  Blob blob;
  blob.U16(2);   // keys
  blob.U16(1);   // rotation channels
  blob.U16(1);   // vector channels
  blob.U16(0);
  blob.U16(1);   // divisor
  blob.bytes.push_back(0);   // scale: every term weighs 1 / divisor
  blob.bytes.push_back(0);
  blob.bytes.push_back(0x10);   // one term each, which the first block does not store
  blob.bytes.push_back(0x10);
  // descriptors from offset 14
  blob.S16(0); blob.S16(3); blob.S16(0); blob.S16(4); blob.U16(0);
  blob.S16(2); blob.S16(0); blob.S16(-4); blob.S16(0); blob.U16(0);
  const uint16_t frames[2] = {0, 10};
  const std::vector<float> basis = TestBasis();
  Trajectory t;
  std::string error;
  CHECK(DecodeDctTrajectory(DctClip{blob.bytes.data(), blob.bytes.size(), frames, 2, basis.data()}, 30.0f, &t, &error));
  CHECK(error.empty());
  CHECK(t.keys.size() == 2);
  CHECK(Near(t.rate, 30.0));
  CHECK(Near(t.keys[0].frame, 0) && Near(t.keys[1].frame, 10));
  // The rotation is made a unit quaternion: (0, 3, 0, 4) / 5.
  CHECK(Near(t.keys[1].rotation[0], 0) && Near(t.keys[1].rotation[1], 0.6) && Near(t.keys[1].rotation[3], 0.8));
  CHECK(Near(t.keys[1].position[0], 2) && Near(t.keys[1].position[1], 0) && Near(t.keys[1].position[2], -4));
}

// Two blocks: the first stores only the second term, the next both, at the widths given, and the
// first term is added to the base.
void TermsAreReadBlockByBlock() {
  Blob blob;
  blob.U16(9);
  blob.U16(1);
  blob.U16(1);
  blob.U16(0);
  blob.U16(2);                 // divisor
  blob.bytes.push_back(10);    // scale 1.0: term k weighs (k + 1) / 2
  blob.bytes.push_back(0);
  blob.bytes.push_back(0x10);  // the rotation: one term
  blob.bytes.push_back(0x20);  // the position: two
  blob.S16(0); blob.S16(0); blob.S16(0); blob.S16(1); blob.U16(0);
  blob.S16(10); blob.S16(0); blob.S16(0); blob.S16(0); blob.U16(0x4444); blob.U16(0x3333);
  Bits bits;
  // Block 0: the position's second term, 3 bits a part.
  for (int v : {1, -1, 2, 0}) bits.Put(v, 3);
  // Block 1: the rotation's first term (no bits), the position's first (4 bits) and second (3).
  for (int v : {3, -2, 0, 1}) bits.Put(v, 4);
  for (int v : {0, 1, -3, 0}) bits.Put(v, 3);
  blob.bytes.insert(blob.bytes.end(), bits.bytes.begin(), bits.bytes.end());
  std::vector<uint16_t> frames;
  for (uint16_t f = 0; f < 9; ++f) frames.push_back(static_cast<uint16_t>(f * 2));
  const std::vector<float> basis = TestBasis();
  Trajectory t;
  std::string error;
  CHECK(DecodeDctTrajectory(DctClip{blob.bytes.data(), blob.bytes.size(), frames.data(), frames.size(), basis.data()}, 60.0f,
                            &t, &error));
  CHECK(t.keys.size() == 9);
  if (t.keys.size() != 9) return;
  // Key 2: base 10 * 1/2 + (1, -1, 2) * 1 * 3.
  CHECK(Near(t.keys[2].position[0], 8) && Near(t.keys[2].position[1], -3) && Near(t.keys[2].position[2], 6));
  CHECK(Near(t.keys[2].frame, 4));
  // Key 8, the first of block 1: (13, -2, 0) / 2 + (0, 1, -3) * 1 * 1.
  CHECK(Near(t.keys[8].position[0], 6.5) && Near(t.keys[8].position[1], 0) && Near(t.keys[8].position[2], -3));
  CHECK(Near(t.keys[8].rotation[3], 1));
}

void DataThatDoesNotAddUpIsRefused() {
  const std::vector<float> basis = TestBasis();
  const uint16_t frames[2] = {0, 1};
  Trajectory t;
  std::string error;
  const uint8_t short_data[6] = {2, 0, 1, 0, 1, 0};
  CHECK(!DecodeDctTrajectory(DctClip{short_data, sizeof(short_data), frames, 2, basis.data()}, 60.0f, &t, &error));
  CHECK(!error.empty());
  // No vector channel: no trajectory.
  Blob blob;
  blob.U16(2); blob.U16(1); blob.U16(0); blob.U16(0); blob.U16(1);
  blob.bytes.push_back(0); blob.bytes.push_back(0); blob.bytes.push_back(0x10);
  blob.bytes.push_back(0);
  blob.S16(0); blob.S16(0); blob.S16(0); blob.S16(1); blob.U16(0);
  error.clear();
  CHECK(!DecodeDctTrajectory(DctClip{blob.bytes.data(), blob.bytes.size(), frames, 2, basis.data()}, 60.0f, &t, &error));
  CHECK(!error.empty());
  // Fewer frames than keys.
  Blob two;
  two.U16(2); two.U16(1); two.U16(1); two.U16(0); two.U16(1);
  two.bytes.push_back(0); two.bytes.push_back(0); two.bytes.push_back(0x10); two.bytes.push_back(0x10);
  two.S16(0); two.S16(0); two.S16(0); two.S16(1); two.U16(0);
  two.S16(0); two.S16(0); two.S16(0); two.S16(0); two.U16(0);
  CHECK(!DecodeDctTrajectory(DctClip{two.bytes.data(), two.bytes.size(), frames, 1, basis.data()}, 60.0f, &t, &error));
}

// Regression (2026-12-08): 84 clips (deaths, sharp turns, leans) read "the clip's frames are not in
// order". Their record lists no frames (its count, at +0, is 0, and its frame pointer is the data's
// own): such a clip has a key on every frame (121 keys for a 120-frame death, 3 for a 2-frame
// lean).
void AClipWithNoFrameListHasAKeyOnEveryFrame() {
  Blob blob;
  blob.U16(3);   // keys
  blob.U16(1);
  blob.U16(1);
  blob.U16(0);
  blob.U16(1);
  blob.bytes.push_back(0);
  blob.bytes.push_back(0);
  blob.bytes.push_back(0x10);
  blob.bytes.push_back(0x10);
  blob.S16(0); blob.S16(0); blob.S16(0); blob.S16(1); blob.U16(0);
  blob.S16(0); blob.S16(0); blob.S16(2); blob.S16(0); blob.U16(0);
  const std::vector<float> basis = TestBasis();
  Trajectory t;
  std::string error;
  CHECK(DecodeDctTrajectory(DctClip{blob.bytes.data(), blob.bytes.size(), nullptr, 0, basis.data()}, 60.0f, &t, &error));
  CHECK(error.empty());
  CHECK(t.keys.size() == 3);
  if (t.keys.size() != 3) return;
  CHECK(Near(t.keys[0].frame, 0) && Near(t.keys[1].frame, 1) && Near(t.keys[2].frame, 2));
  CHECK(Near(t.keys[2].position[2], 2));
}

// 383 of the body's clips (walks, runs, sprints, starts and stops of the LMG and others) are kept
// raw, not DCT: they played in place. A raw clip keeps its moving channels whole at every key
// (rotations, then vectors, then floats, four floats each but one for a float, each key padded to
// four) and its still channels once; each channel's place among them is listed (ChannelIndices),
// the moving ones first. Channel 0 (a rotation) and the first vector channel are the trajectory, as
// in a DCT clip.
struct RawBlob {
  std::vector<uint16_t> places;
  std::vector<float> keys;
  std::vector<float> still;
  RawClip Clip(uint16_t mf, uint16_t mv, uint16_t mr, uint16_t sf, uint16_t sv, uint16_t sr) const {
    RawClip clip;
    clip.moving_floats = mf;
    clip.moving_vectors = mv;
    clip.moving_rotations = mr;
    clip.still_floats = sf;
    clip.still_vectors = sv;
    clip.still_rotations = sr;
    clip.places = places.data();
    clip.place_count = places.size();
    clip.keys = keys.data();
    clip.key_floats = keys.size();
    clip.still = still.data();
    clip.still_floats_stored = still.size();
    return clip;
  }
};

void ARawClipsTrajectoryIsReadKeyByKey() {
  // Channels: 0 rotation (still, a quarter turn), 1 rotation (moving), 2 vector (moving: the
  // trajectory's place), 3 float (moving). Moving places: rotation 1 -> 0, vector 2 -> 1, float 3 -> 2;
  // still: rotation 0 -> 3.
  RawBlob blob;
  blob.places = {3, 0, 1, 2};
  const float s = std::sin(Deg(90) / 2), c = std::cos(Deg(90) / 2);
  for (int k = 0; k < 3; ++k) {
    const float key[12] = {0, 0, 0, 1,                                    // rotation 1
                           0.5f * k, 0, 1.25f * k, 0,                     // vector 2
                           7.0f,                                          // float 3
                           0, 0, 0};                                      // padding to four
    blob.keys.insert(blob.keys.end(), key, key + 12);
  }
  blob.still = {0, s, 0, c};
  Trajectory t;
  std::string error;
  CHECK(DecodeRawTrajectory(blob.Clip(1, 1, 1, 0, 0, 1), 30.0f, &t, &error));
  CHECK(error.empty());
  CHECK(Near(t.rate, 30));
  CHECK(t.keys.size() == 3);
  if (t.keys.size() != 3) return;
  CHECK(Near(t.keys[0].frame, 0) && Near(t.keys[2].frame, 2));
  CHECK(Near(t.keys[2].position[0], 1.0f) && Near(t.keys[2].position[2], 2.5f));
  CHECK(Near(t.keys[1].rotation[1], s) && Near(t.keys[1].rotation[3], c));
}

void ARawClipsMovingTurnAndItsFrameList() {
  // Channel 0 a moving rotation, channel 1 a still vector: the root turns in place. Keys at frames
  // 0 and 10 (a list).
  RawBlob blob;
  blob.places = {0, 1};
  const float s = std::sin(Deg(40) / 2), c = std::cos(Deg(40) / 2);
  blob.keys = {0, 0, 0, 1, 0, s, 0, c};
  blob.still = {2, 0, 3, 0};
  const uint16_t frames[2] = {0, 10};
  RawClip clip = blob.Clip(0, 0, 1, 0, 1, 0);
  clip.frames = frames;
  clip.frame_count = 2;
  Trajectory t;
  std::string error;
  CHECK(DecodeRawTrajectory(clip, 60.0f, &t, &error));
  CHECK(t.keys.size() == 2);
  if (t.keys.size() != 2) return;
  CHECK(Near(t.keys[1].frame, 10));
  CHECK(Near(t.keys[1].rotation[1], s));
  CHECK(Near(t.keys[0].position[0], 2) && Near(t.keys[1].position[2], 3));
  CHECK(Near(TravelAt(t, 10.0 / 60).turn, Deg(40), 1e-3));
}

void RawDataThatDoesNotAddUpIsRefused() {
  RawBlob blob;
  blob.places = {0, 1};
  blob.keys = {0, 0, 0, 1, 1, 2, 3, 0};
  std::string error;
  Trajectory t;
  // Fine as it is: one key of a moving rotation and a moving vector.
  CHECK(DecodeRawTrajectory(blob.Clip(0, 1, 1, 0, 0, 0), 60.0f, &t, &error));
  // A place past the channels stored.
  blob.places = {0, 5};
  CHECK(!DecodeRawTrajectory(blob.Clip(0, 1, 1, 0, 0, 0), 60.0f, &t, &error));
  CHECK(!error.empty());
  blob.places = {0, 1};
  // Keys that are not whole.
  blob.keys.push_back(0);
  error.clear();
  CHECK(!DecodeRawTrajectory(blob.Clip(0, 1, 1, 0, 0, 0), 60.0f, &t, &error));
  CHECK(!error.empty());
  blob.keys.pop_back();
  // No vector channel: no trajectory.
  blob.places = {0};
  error.clear();
  CHECK(!DecodeRawTrajectory(blob.Clip(0, 0, 1, 0, 0, 0), 60.0f, &t, &error));
  // No keys at all.
  blob.places = {0, 1};
  RawClip clip = blob.Clip(0, 1, 1, 0, 0, 0);
  clip.keys = nullptr;
  clip.key_floats = 0;
  error.clear();
  CHECK(!DecodeRawTrajectory(clip, 60.0f, &t, &error));
  // A frame list shorter than the keys (two of them).
  blob.keys.insert(blob.keys.end(), {0, 0, 0, 1, 1, 2, 3, 0});
  const uint16_t frames[1] = {0};
  clip = blob.Clip(0, 1, 1, 0, 0, 0);
  clip.frames = frames;
  clip.frame_count = 1;
  error.clear();
  CHECK(!DecodeRawTrajectory(clip, 60.0f, &t, &error));
  CHECK(!error.empty());
}

TrajectoryKey Key(float frame, float yaw_degrees, float x, float y, float z) {
  TrajectoryKey key;
  key.frame = frame;
  key.rotation[1] = std::sin(Deg(yaw_degrees) / 2);
  key.rotation[3] = std::cos(Deg(yaw_degrees) / 2);
  key.position[0] = x;
  key.position[1] = y;
  key.position[2] = z;
  return key;
}

void TravelIsCountedFromTheFirstKey() {
  Trajectory t;
  t.rate = 30;
  t.keys = {Key(0, 0, 0, 0, 0), Key(30, 90, 0, 0, 2)};
  Travel half = TravelAt(t, 0.5);
  CHECK(Near(half.ahead, 1) && Near(half.side, 0));
  CHECK(Near(half.turn, Deg(45)));   // rotations are blended as the game blends them
  Travel end = TravelAt(t, 5.0);     // held at the last key
  CHECK(Near(end.ahead, 2) && Near(end.turn, Deg(90)));
  Travel before = TravelAt(t, -1.0);
  CHECK(Near(before.ahead, 0) && Near(before.turn, 0));
  // A trajectory that starts away from the clip's origin, turned (the idles placed at a station):
  // only what changes counts, in the terms of where it starts.
  Trajectory placed;
  placed.keys = {Key(0, 25, -4, 0, -50), Key(60, 25, -4, 0, -50)};
  Travel still = TravelAt(placed, 0.7);
  CHECK(Near(still.ahead, 0) && Near(still.side, 0) && Near(still.turn, 0));
  // Started turned a quarter to the left: moving along +x of the clip is moving ahead.
  Trajectory turned;
  turned.keys = {Key(0, 90, 0, 0, 0), Key(60, 90, 1, 0, 0)};
  Travel on = TravelAt(turned, 1.0);
  CHECK(Near(on.ahead, 1) && Near(on.side, 0) && Near(on.turn, 0));
}

void OnlyTravelAlongTheGroundIsCarried() {
  Trajectory flat;
  flat.keys = {Key(0, 0, 0, 0, 0), Key(30, 180, 0.2f, 0.02f, 1.7f)};
  CHECK(Grounded(flat));
  Trajectory climbs;
  climbs.keys = {Key(0, 0, 0, 0, 0), Key(30, 0, 0, 1.5f, 0)};
  CHECK(!Grounded(climbs));
  Trajectory tilts = flat;
  tilts.keys[1].rotation[0] = 0.3f;
  CHECK(!Grounded(tilts));
  CHECK(!Grounded(Trajectory{}));
}

void TravelsFollowOneAnother() {
  Travel quarter{0, 0, Deg(90)};
  Travel ahead{0, 1, 0};
  // Turned a quarter to his left, then a metre ahead: a metre to the left of where he started.
  Travel both = Then(quarter, ahead);
  CHECK(Near(both.side, 1) && Near(both.ahead, 0) && Near(both.turn, Deg(90)));
  Travel other = Then(ahead, quarter);
  CHECK(Near(other.side, 0) && Near(other.ahead, 1) && Near(other.turn, Deg(90)));
}

void CuesThatLoopTravelOnEachRound() {
  CueTravel cue;
  cue.trajectory.rate = 60;
  cue.trajectory.keys = {Key(0, 0, 0, 0, 0), Key(60, 0, 0, 0, 1)};
  cue.length = 60;
  cue.loops = true;
  CHECK(Near(TravelInto(cue, 2.5).ahead, 2.5));
  cue.loops = false;
  CHECK(Near(TravelInto(cue, 2.5).ahead, 1));
  CHECK(Moves(cue));
  CueTravel still;
  still.trajectory.keys = {Key(0, 10, 3, 0, 3), Key(60, 10.2f, 3.005f, 0, 3)};
  still.length = 60;
  CHECK(!Moves(still));
}

void PlacedInTheWorldByHisHeading() {
  Placement mark;
  mark.position[0] = 10;
  mark.position[1] = 2;
  mark.position[2] = 20;
  // Heading 0 looks along -z; his left is -x.
  Placement on = Moved(mark, Travel{0, 1, 0});
  CHECK(Near(on.position[0], 10) && Near(on.position[1], 2) && Near(on.position[2], 19));
  Placement left = Moved(mark, Travel{1, 0, 0});
  CHECK(Near(left.position[0], 9) && Near(left.position[2], 20));
  // Heading 90 degrees looks along -x.
  mark.heading = Deg(90);
  Placement turned = Moved(mark, Travel{0, 1, Deg(30)});
  CHECK(Near(turned.position[0], 9) && Near(turned.position[2], 20));
  CHECK(Near(turned.heading, Deg(120)));
  // And back: where he stood before a travel that ended there.
  const Travel some{0.4f, -1.2f, Deg(-75)};
  const Placement back = Before(Moved(mark, some), some);
  CHECK(Near(back.position[0], mark.position[0]) && Near(back.position[2], mark.position[2]) &&
        Near(back.heading, mark.heading) && Near(back.position[1], 2));
}

Clip MakeClip(int start, int length, const char* label) {
  Clip clip;
  clip.start = start;
  clip.length = length;
  clip.label = label;
  return clip;
}

void TheFilmsClipsTakeHimAlong() {
  std::map<std::string, CueTravel> cues;
  CueTravel& stumble = cues["Stumble"];
  stumble.trajectory.rate = 60;
  stumble.trajectory.keys = {Key(0, 0, 0, 0, 0), Key(60, 0, 0, 0, 1)};   // a metre ahead in a second
  stumble.length = 60;
  CueTravel& about = cues["About"];
  about.trajectory.rate = 60;
  about.trajectory.keys = {Key(0, 0, 0, 0, 0), Key(60, 90, 0, 0, 0)};   // a quarter turn to the left
  about.length = 60;
  const TravelOf travel_of = [&](const std::string& label) -> const CueTravel* {
    const auto found = cues.find(label);
    return found == cues.end() ? nullptr : &found->second;
  };
  // At 30 frames a second: Stumble from 30 to 60, About from 60 to 90, Idle (no travel) after.
  const std::vector<Clip> clips = {MakeClip(30, 30, "Stumble"), MakeClip(60, 30, "About"), MakeClip(90, 30, "Idle")};
  Placement mark;   // heading 0: ahead is -z, his left -x
  Placement before = PlacementAt(clips, 10, 30, mark, travel_of);
  CHECK(Near(before.position[2], 0) && Near(before.heading, 0));
  Placement halfway = PlacementAt(clips, 45, 30, mark, travel_of);
  CHECK(Near(halfway.position[2], -0.5));
  Placement turning = PlacementAt(clips, 75, 30, mark, travel_of);
  CHECK(Near(turning.position[2], -1) && Near(turning.heading, Deg(45)));
  Placement after = PlacementAt(clips, 200, 30, mark, travel_of);
  CHECK(Near(after.position[2], -1) && Near(after.position[0], 0) && Near(after.heading, Deg(90)));
  // A clip cut short ends its cue where it ends: half the stumble.
  const std::vector<Clip> cut = {MakeClip(30, 15, "Stumble")};
  CHECK(Near(PlacementAt(cut, 100, 30, mark, travel_of).position[2], -0.5));
}

// The travel that takes him back where it began, and the travel between two moments of a cue.
void TravelUndoneAndBetweenTwoMoments() {
  // A metre ahead while turning a quarter to the left: back is a metre to his left (where he came
  // from is behind his first facing, which is his right now), turning a quarter to the right.
  const Travel arc{0, 1, Deg(90)};
  const Travel back = Undone(arc);
  CHECK(Near(back.side, 1) && Near(back.ahead, 0) && Near(back.turn, Deg(-90)));
  const Travel none = Then(arc, back);
  CHECK(Near(none.side, 0) && Near(none.ahead, 0) && Near(none.turn, 0));
  CueTravel cue;
  cue.trajectory.rate = 60;
  cue.trajectory.keys = {Key(0, 0, 0, 0, 0), Key(60, 0, 0, 0, 1)};   // a metre ahead in a second
  cue.length = 60;
  CHECK(Near(TravelBetween(cue, 0.25, 0.75).ahead, 0.5));
  CHECK(Near(TravelBetween(cue, 0.75, 0.25).ahead, -0.5));   // backward
  CHECK(Near(TravelBetween(cue, 0.4, 0.4).ahead, 0));
}

// A clip's speed, direction, in point and freeze frame (core/performance.h ClipMoment) take him along
// the stretch of its cue the clip shows, in its direction, from where he stands as it begins.
void AClipsSettingsTakeHimAlongWhatItShows() {
  std::map<std::string, CueTravel> cues;
  CueTravel& stumble = cues["Stumble"];
  stumble.trajectory.rate = 60;
  stumble.trajectory.keys = {Key(0, 0, 0, 0, 0), Key(120, 0, 0, 0, 2)};   // two metres ahead in two seconds
  stumble.length = 120;
  CueTravel& arc = cues["Arc"];
  arc.trajectory.rate = 60;
  arc.trajectory.keys = {Key(0, 0, 0, 0, 0), Key(60, 90, 0, 0, 1)};   // a metre ahead, a quarter to the left
  arc.length = 60;
  const TravelOf travel_of = [&](const std::string& label) -> const CueTravel* {
    const auto found = cues.find(label);
    return found == cues.end() ? nullptr : &found->second;
  };
  const auto along = [&](const Clip& clip, double time) { return TravelAlong({clip}, time, 30, travel_of); };
  // From frame 0 for 60 frames of 30 a second: two seconds.
  Clip clip = MakeClip(0, 60, "Stumble");
  CHECK(Near(along(clip, 30).ahead, 1));
  clip.speed = 0.5f;
  CHECK(Near(along(clip, 30).ahead, 0.5));
  CHECK(Near(along(clip, 90).ahead, 1));   // the clip shows a second of the cue
  clip.speed = 1.0f;
  clip.in = 60;   // begun a second in: he starts where he stands
  CHECK(Near(along(clip, 0).ahead, 0));
  CHECK(Near(along(clip, 15).ahead, 0.5));
  CHECK(Near(along(clip, 90).ahead, 1));   // the cue is over a second later: the rest of it
  clip.in = 0;
  clip.reverse = true;   // backward from where it would end
  CHECK(Near(along(clip, 30).ahead, -1));
  CHECK(Near(along(clip, 90).ahead, -2));
  clip.hold = true;   // a freeze frame goes nowhere
  CHECK(Near(along(clip, 30).ahead, 0) && Near(along(clip, 90).ahead, 0));
  // Reversed, a turning cue takes him back the way it came: to his left, turning right.
  Clip reversed = MakeClip(0, 30, "Arc");
  reversed.reverse = true;
  const Travel undone = along(reversed, 30);
  CHECK(Near(undone.side, 1) && Near(undone.ahead, 0) && Near(undone.turn, Deg(-90)));
}

// Regression (2026-12-09, found in the actor stability audit): the director kept every failed reading
// of a cue's travel as "goes nowhere" for the plugin's life. A browser clip missed by one reading of
// the level's clips (they come and go: 485, 1015 and 1126 in three readings of one level), or not in
// memory at that moment, then played in place for good after it was found: steps that go nowhere.
void AFailedTravelReadingIsAskedAgainAndAnAnswerIsKept() {
  CueTravel stumble;
  stumble.length = 60;
  stumble.trajectory.keys.resize(2);
  stumble.trajectory.keys[1].frame = 30;
  stumble.trajectory.keys[1].position[2] = -1;   // a metre back
  int asked = 0;
  TravelKeeper::Read next = TravelKeeper::Read::Failed;
  const auto read = [&](CueTravel* out) {
    ++asked;
    if (next == TravelKeeper::Read::Moves) *out = stumble;
    return next;
  };
  // The readings of the level and its clips so far.
  const auto era = [](uint64_t readings) { return [readings] { return readings; }; };
  TravelKeeper keeper;
  // Not to be read yet (the stage has not read the level): asked again at once, nothing kept.
  next = TravelKeeper::Read::NotYet;
  CHECK(!keeper.Of("C_3P_Stumble", era(1), read) && asked == 1);
  next = TravelKeeper::Read::Failed;
  CHECK(!keeper.Of("C_3P_Stumble", era(1), read) && asked == 2);
  // Failed: not asked again until the level or its clips were read anew, then found.
  next = TravelKeeper::Read::Moves;
  CHECK(!keeper.Of("C_3P_Stumble", era(1), read) && asked == 2);
  const CueTravel* found = keeper.Of("C_3P_Stumble", era(2), read);
  CHECK(found && asked == 3 && found->length == 60);
  // Found is kept for good, and so is "goes nowhere".
  next = TravelKeeper::Read::Failed;
  CHECK(keeper.Of("C_3P_Stumble", era(9), read) == found && asked == 3);
  next = TravelKeeper::Read::Nowhere;
  CHECK(!keeper.Of("Idle", era(2), read) && asked == 4);
  next = TravelKeeper::Read::Moves;
  CHECK(!keeper.Of("Idle", era(9), read) && asked == 4);
}

void FallFollowsSourceAtEveryFrame() {
  CueTravel source;
  auto& t = source.trajectory;
  for (int frame = 0; frame <= 100; ++frame) {
    auto& k = t.keys.emplace_back();
    k.frame = static_cast<float>(frame);
    k.position[0] = 3;
    k.position[1] = 1 + 0.01f * std::max(0, 25 - std::abs(frame - 25));
  }
  CHECK(!Grounded(t));
  CHECK(KeepFallHeight(&t));
  Clip clip;
  clip.start = 595;
  clip.length = 100;
  for (int i = 0; i < 1453; ++i) {
    for (int frame : {i, 1452 - i, (i * 137) % 1453}) {
      CHECK(Near(FallHeight(&source, clip, frame, 60), 0.003 * std::max(0, 25 - std::abs(frame - 620))));
    }
  }
  CHECK(Near(FallHeight(nullptr, clip, 620, 60), 0));
  clip.speed = 2;
  CHECK(Near(FallHeight(&source, clip, 607.5, 60), 0.075));
  clip.length = 6;
  CHECK(Near(FallHeight(&source, clip, 700, 60), 0.03));
  clip = {595, 100, "A_3P_Stand_Death_Right_Explosion_02"};
  const auto height = [&](double f) { return FallHeight(nullptr, clip, 595 + f, 60); };
  CHECK(height(0) == 0 && height(19) > 0.54f && height(19) < 0.6f);
  for (int f = 1; f <= 100; ++f) {
    if (f <= 14) CHECK(height(f) > height(f - 1));
    if (f >= 16) CHECK(height(f) <= height(f - 1));
    if (f >= 18 && f <= 19)
      CHECK(std::fabs((height(f) - 2 * height(f-1) + height(f-2)) * 3600 + 9.81) < 0.002);
    CHECK(Near(height(f), FallHeight(&source, clip, 595 + f, 60)));
    if (f >= 45) CHECK(height(f) == 0);
  }
  CHECK(height(30) > 0.35 && height(34) > 0.25);
  clip.speed = 2;
  CHECK(Near(height(9.5), FallHeight(nullptr, clip, 614, 120)));
  clip.in = 19;
  clip.hold = true;
  CHECK(Near(height(0), height(70)) && height(0) > 0.48f);
  t.keys[21].position[1] = NAN;
  CHECK(!KeepFallHeight(&t));
}

}  // namespace

int main() {
  FallFollowsSourceAtEveryFrame();
  TravelUndoneAndBetweenTwoMoments();
  AClipsSettingsTakeHimAlongWhatItShows();
  ConstantChannelsComeFromTheirBases();
  TermsAreReadBlockByBlock();
  DataThatDoesNotAddUpIsRefused();
  AClipWithNoFrameListHasAKeyOnEveryFrame();
  ARawClipsTrajectoryIsReadKeyByKey();
  ARawClipsMovingTurnAndItsFrameList();
  RawDataThatDoesNotAddUpIsRefused();
  TravelIsCountedFromTheFirstKey();
  OnlyTravelAlongTheGroundIsCarried();
  TravelsFollowOneAnother();
  CuesThatLoopTravelOnEachRound();
  PlacedInTheWorldByHisHeading();
  TheFilmsClipsTakeHimAlong();
  AFailedTravelReadingIsAskedAgainAndAnAnswerIsKept();
  return test::Finish("root_motion_tests");
}
