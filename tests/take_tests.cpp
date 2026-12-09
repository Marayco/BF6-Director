#include <cmath>
#include <vector>

#include "check.h"
#include "core/camera_path.h"
#include "core/camera_track.h"
#include "core/film.h"
#include "core/take.h"

using namespace bf6d;

namespace {

constexpr float kPi = 3.14159265f;
constexpr int kFps = 60;

TakeSample Sample(double seconds, float x, float y, float z, float yaw = 0, float pitch = 0, float roll = 0,
                  float fov = 55) {
  TakeSample sample;
  sample.seconds = seconds;
  sample.pose.position[0] = x;
  sample.pose.position[1] = y;
  sample.pose.position[2] = z;
  sample.pose.yaw = yaw;
  sample.pose.pitch = pitch;
  sample.pose.roll = roll;
  sample.fov = fov;
  return sample;
}

// The take's keys as the film would fly them.
CameraPath PathThrough(const std::vector<TakeKey>& keys) {
  CameraPath path;
  for (const TakeKey& key : keys) path.Set(static_cast<float>(key.frame) / kFps, key.pose, key.fov);
  return path;
}

float AngleApart(float a, float b) {
  float d = std::fmod(std::fabs(a - b), 2 * kPi);
  return d > kPi ? 2 * kPi - d : d;
}

// How far the flown path strays from the samples, the worst over all of them, in metres and
// in radians.
void Stray(const std::vector<TakeSample>& samples, const std::vector<TakeKey>& keys, float* metres, float* radians) {
  const CameraPath path = PathThrough(keys);
  *metres = 0;
  *radians = 0;
  for (const TakeSample& sample : samples) {
    FlyPose pose;
    float fov = 0;
    path.Sample(static_cast<float>(sample.seconds - samples.front().seconds), &pose, &fov);
    float d2 = 0;
    for (int i = 0; i < 3; ++i) d2 += (pose.position[i] - sample.pose.position[i]) * (pose.position[i] - sample.pose.position[i]);
    *metres = std::fmax(*metres, std::sqrt(d2));
    *radians = std::fmax(*radians, AngleApart(pose.yaw, sample.pose.yaw));
    *radians = std::fmax(*radians, AngleApart(pose.pitch, sample.pose.pitch));
  }
}

bool KeysAscend(const std::vector<TakeKey>& keys) {
  for (size_t i = 1; i < keys.size(); ++i) {
    if (keys[i].frame <= keys[i - 1].frame) return false;
  }
  return true;
}

void TestAnEmptyTakeHasNoKeys() { CHECK(KeysOfTake({}, kFps).empty()); }

void TestOneSampleIsOneKeyOnTheFirstFrame() {
  const std::vector<TakeKey> keys = KeysOfTake({Sample(812.25, 1, 2, 3, 0.5f, 0.1f, 0, 40)}, kFps);
  CHECK(keys.size() == 1);
  CHECK(keys.size() == 1 && keys[0].frame == 0 && keys[0].pose.position[2] == 3 && keys[0].fov == 40);
}

void TestTheTakeStartsOnTheFirstFrameWhateverTheClockSaid() {
  const std::vector<TakeKey> keys = KeysOfTake({Sample(1000.0, 0, 0, 0), Sample(1002.0, 4, 0, 0)}, kFps);
  CHECK(!keys.empty() && keys.front().frame == 0);
  CHECK(!keys.empty() && keys.back().frame == 120);
  CHECK(!keys.empty() && std::fabs(keys.back().pose.position[0] - 4) < 1e-4f);
}

void TestAStillTakeKeepsAKeyAtLeastEverySecond() {
  std::vector<TakeSample> samples;
  for (int i = 0; i <= 300; ++i) samples.push_back(Sample(i / 100.0, 5, 1.6f, -2, 0.3f));
  const std::vector<TakeKey> keys = KeysOfTake(samples, kFps);
  CHECK(KeysAscend(keys));
  CHECK(!keys.empty() && keys.front().frame == 0 && keys.back().frame == 180);
  for (size_t i = 1; i < keys.size(); ++i) CHECK(keys[i].frame - keys[i - 1].frame <= kFps);
  CHECK(keys.size() <= 5);
}

void TestASteadyWalkNeedsFewKeys() {
  std::vector<TakeSample> samples;
  for (int i = 0; i <= 560; ++i) samples.push_back(Sample(i / 140.0, 1.5f * i / 140.0f, 1.6f, 0, 0.2f));
  const std::vector<TakeKey> keys = KeysOfTake(samples, kFps);
  // One a second, and a few more at the ends, where the film's flight eases in and out.
  CHECK(keys.size() <= 12);
  float metres = 0;
  float radians = 0;
  Stray(samples, keys, &metres, &radians);
  CHECK(metres < 0.02f);
  CHECK(radians < 0.01f);
}

void TestACurvingLookingWalkIsFollowedClosely() {
  // Round a circle of 4 m in 6 s, looking along it, with the head bobbing and the view nodding.
  std::vector<TakeSample> samples;
  for (int i = 0; i <= 6 * 140; ++i) {
    const double t = i / 140.0;
    const float a = static_cast<float>(t / 6.0 * 2 * kPi);
    const float bob = 0.04f * std::sin(static_cast<float>(t) * 2 * kPi * 1.8f);
    const float nod = 0.15f * std::sin(static_cast<float>(t) * 2 * kPi * 0.4f);
    float yaw = -a;
    yaw = std::atan2(std::sin(yaw), std::cos(yaw));   // as the game gives it: within a half turn
    samples.push_back(Sample(t, 4 * std::sin(a), 1.6f + bob, 4 * std::cos(a), yaw, nod));
  }
  const std::vector<TakeKey> keys = KeysOfTake(samples, kFps);
  CHECK(KeysAscend(keys));
  CHECK(keys.size() > 6);
  CHECK(keys.size() < 6 * kFps / 3);   // far fewer than one a frame
  float metres = 0;
  float radians = 0;
  Stray(samples, keys, &metres, &radians);
  CHECK(metres < 0.03f);
  CHECK(radians < 0.015f);
}

void TestATurnThroughTheBackIsTheShortWayRound() {
  // Turning left through the half turn: the game's heading jumps from +pi to -pi.
  std::vector<TakeSample> samples;
  for (int i = 0; i <= 100; ++i) {
    float yaw = 2.6f + 1.2f * i / 100.0f;
    yaw = std::atan2(std::sin(yaw), std::cos(yaw));
    samples.push_back(Sample(i / 100.0, 0, 0, 0, yaw));
  }
  const std::vector<TakeKey> keys = KeysOfTake(samples, kFps);
  float metres = 0;
  float radians = 0;
  Stray(samples, keys, &metres, &radians);
  CHECK(radians < 0.015f);
  for (const TakeKey& key : keys) CHECK(key.pose.yaw > -kPi - 1e-4f && key.pose.yaw <= kPi + 1e-4f);
}

void TestAZoomIsKept() {
  std::vector<TakeSample> samples;
  for (int i = 0; i <= 200; ++i) samples.push_back(Sample(i / 100.0, 0, 0, 0, 0, 0, 0, i < 100 ? 70.0f : 40.0f));
  const std::vector<TakeKey> keys = KeysOfTake(samples, kFps);
  CHECK(!keys.empty() && keys.front().fov == 70.0f && keys.back().fov == 40.0f);
  bool before = false;
  bool after = false;
  for (const TakeKey& key : keys) {
    before = before || (key.frame >= 55 && key.frame <= 60 && key.fov > 69.0f);
    after = after || (key.frame >= 60 && key.frame <= 62 && key.fov < 41.0f);
  }
  CHECK(before && after);
}

void TestSamplesOutOfOrderOrRepeatedAreLeftOut() {
  const std::vector<TakeKey> keys =
      KeysOfTake({Sample(0, 0, 0, 0), Sample(0, 9, 9, 9), Sample(1, 1, 0, 0), Sample(0.5, 9, 9, 9), Sample(2, 2, 0, 0)}, kFps);
  CHECK(!keys.empty() && keys.back().frame == 120);
  for (const TakeKey& key : keys) CHECK(key.pose.position[1] == 0);
}

void TestTakesAreNamedInTurn() {
  Document doc(GameFilm());
  CHECK(NextTakeName(doc.shot()) == "Take 1");
  doc.AddItem(ItemKind::Camera, "Take 1");
  doc.AddItem(ItemKind::Camera, "Take 4");
  doc.AddItem(ItemKind::Camera, "Taken");
  CHECK(NextTakeName(doc.shot()) == "Take 5");
  // An actor's takes (his walks that are takes) count with the cameras'.
  const int actor = doc.AddItem(ItemKind::Actor, "Actor 1");
  Walk take;
  take.name = "Take 7";
  take.take = {BodyKey{}, BodyKey{1.0f, {}, 0}};
  doc.EditItem(actor, "test")->walks = {take};
  CHECK(NextTakeName(doc.shot()) == "Take 8");
}

void TestATakeBecomesACameraInOneUndoStep() {
  Document doc(GameFilm());
  doc.SetPlayhead(200);
  const int length = doc.shot().length;
  const size_t items = doc.shot().items.size();
  std::vector<TakeKey> keys(3);
  keys[0].frame = 0;
  keys[1].frame = 400;
  keys[2].frame = 900;   // past the film's end
  keys[2].pose.position[0] = 7;
  const int id = AddTake(&doc, "Take 1", keys, 15.0);
  const Item* take = doc.selected();
  CHECK(id > 0 && take && take->id == id && take->kind == ItemKind::Camera && take->name == "Take 1");
  CHECK(take && take->keys == std::vector<int>({0, 400, 900}) && take->views.size() == 3);
  CHECK(take && take->views.size() == 3 && take->views[2].position[0] == 7);
  CHECK(take && !take->detail.empty());
  CHECK(doc.shot().length == 901);
  CHECK(doc.playhead() == 0 && !doc.playing());
  CHECK(ViewCamera(doc.shot(), doc.selected_id()) == take);
  CHECK(doc.Undo());
  CHECK(doc.shot().items.size() == items && doc.shot().length == length);
  CHECK(!doc.CanUndo());
}

void TestATakeWithNoKeysIsNotAdded() {
  Document doc(GameFilm());
  const size_t items = doc.shot().items.size();
  CHECK(AddTake(&doc, "Take 1", {}, 0) == 0);
  CHECK(doc.shot().items.size() == items && !doc.CanUndo());
}

// The game's camera moves 30 times a second; frames are shown about 140 times. The repeats are
// left out, so the take moves on smoothly between the views where the camera moved.
void TestTheRecorderLeavesOutTheGamesRepeats() {
  TakeRecorder recorder;
  for (int frame = 0; frame <= 140; ++frame) {
    const double seconds = frame / 140.0;
    const int tick = static_cast<int>(seconds * 30);   // the camera's own step
    recorder.Add(Sample(seconds, tick * 0.05f, 0, 0));   // walking, 1.5 m/s
  }
  CHECK(recorder.seconds() > 0.99 && recorder.seconds() < 1.01);
  const std::vector<TakeSample> samples = recorder.Finish();
  CHECK(samples.size() >= 30 && samples.size() <= 33);
  for (size_t i = 1; i + 1 < samples.size(); ++i) CHECK(samples[i].pose.position[0] != samples[i - 1].pose.position[0]);
  // Smooth: the take's keys need no more than a key at each end and one a second, give or take
  // the ends' easing; a staircase would need one at every step.
  const size_t keys = KeysOfTake(samples, kFps).size();
  CHECK(keys < 15);
}

// A view held still for a while was held: the take stands still there, and does not drift
// slowly towards where the camera went next.
void TestTheRecorderKeepsAHold() {
  TakeRecorder recorder;
  for (int frame = 0; frame <= 140; ++frame) recorder.Add(Sample(frame / 140.0, frame / 140.0f, 0, 0));
  for (int frame = 141; frame <= 420; ++frame) recorder.Add(Sample(frame / 140.0, 1, 0, 0));   // two seconds still
  recorder.Add(Sample(421 / 140.0, 1.01f, 0, 0));
  const std::vector<TakeSample> samples = recorder.Finish();
  bool held_to_the_end = false;
  for (const TakeSample& sample : samples) {
    held_to_the_end = held_to_the_end || (sample.pose.position[0] == 1 && sample.seconds > 2.9);
  }
  CHECK(held_to_the_end);
  const std::vector<TakeKey> keys = KeysOfTake(samples, kFps);
  CameraPath path = PathThrough(keys);
  FlyPose pose;
  float fov = 0;
  path.Sample(2.5f, &pose, &fov);
  CHECK(std::fabs(pose.position[0] - 1) < 0.01f);
}

// A take that ends on a hold ends where it stopped, at the time it stopped.
void TestTheRecorderEndsWithTheLastView() {
  TakeRecorder recorder;
  recorder.Add(Sample(10.0, 0, 0, 0));
  recorder.Add(Sample(10.5, 1, 0, 0));
  recorder.Add(Sample(11.0, 1, 0, 0));
  recorder.Add(Sample(12.0, 1, 0, 0));
  CHECK(recorder.seconds() > 1.99 && recorder.seconds() < 2.01);
  const std::vector<TakeSample> samples = recorder.Finish();
  CHECK(samples.size() == 3 && samples.back().seconds == 12.0);
  CHECK(recorder.Finish().empty());   // finished, it starts again empty
  CHECK(recorder.seconds() == 0);
}

// The time on the recording badge: minutes, seconds and tenths, hours once there are any.
void TestTheTakeClock() {
  CHECK(TakeClock(0) == "00:00.0");
  CHECK(TakeClock(12.46) == "00:12.4");
  CHECK(TakeClock(59.99) == "00:59.9");
  CHECK(TakeClock(61.0) == "01:01.0");
  CHECK(TakeClock(3600 + 62.5) == "1:01:02.5");
  CHECK(TakeClock(-3) == "00:00.0");
}

}  // namespace

int main() {
  TestTheTakeClock();
  TestTheRecorderLeavesOutTheGamesRepeats();
  TestTheRecorderKeepsAHold();
  TestTheRecorderEndsWithTheLastView();
  TestAnEmptyTakeHasNoKeys();
  TestOneSampleIsOneKeyOnTheFirstFrame();
  TestTheTakeStartsOnTheFirstFrameWhateverTheClockSaid();
  TestAStillTakeKeepsAKeyAtLeastEverySecond();
  TestASteadyWalkNeedsFewKeys();
  TestACurvingLookingWalkIsFollowedClosely();
  TestATurnThroughTheBackIsTheShortWayRound();
  TestAZoomIsKept();
  TestSamplesOutOfOrderOrRepeatedAreLeftOut();
  TestTakesAreNamedInTurn();
  TestATakeBecomesACameraInOneUndoStep();
  TestATakeWithNoKeysIsNotAdded();
  return test::Finish("take_tests");
}
