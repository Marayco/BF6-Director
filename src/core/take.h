#pragma once

// A take: the camera as the game showed it while the person played in first person (record
// mode), sampled as it was shown, and the camera of the film made from it.
//
// The samples come at the game's pace, unevenly. They are put on the film's frames first, then
// thinned to the keys the film needs: a key wherever leaving it out would make the camera stray
// from the take by more than the tolerance, and at least one a `most_seconds`, so that a still
// or steady stretch keeps handles to edit. The first sample is the film's first frame.

#include <string>
#include <vector>

#include "core/film.h"
#include "core/fly_camera.h"

namespace bf6d {

struct TakeSample {
  double seconds = 0;   // on any clock that goes forward; only the differences count
  FlyPose pose;
  float fov = 55.0f;    // degrees
};

struct TakeTolerance {
  float metres = 0.01f;
  float radians = 0.0035f;   // a fifth of a degree
  float degrees = 0.25f;     // of the field of view
  float most_seconds = 1.0f;
};

struct TakeKey {
  int frame = 0;
  FlyPose pose;   // heading and roll within a half turn either way
  float fov = 55.0f;
};

// Collects a take's samples as the game shows them. The game's camera moves at its own pace,
// slower than frames are shown, so the same view comes on several frames in a row: such a
// repeat is left out, and the take moves on smoothly between the views where the camera moved.
// A view repeated for longer than kHeldSeconds was held still, and is kept at both ends.
class TakeRecorder {
 public:
  static constexpr double kHeldSeconds = 0.1;

  void Add(const TakeSample& sample);
  // The samples so far, the last view included, and starts again empty.
  std::vector<TakeSample> Finish();
  // From the first sample to the latest; 0 before two.
  double seconds() const;
  size_t size() const { return samples_.size(); }

 private:
  std::vector<TakeSample> samples_;
  TakeSample repeat_;          // the latest repeat of the last kept view
  bool has_repeat_ = false;
};

// The keys of a take, on frames of a film at `fps`, ascending. Samples whose time does not come
// after the one before are left out.
std::vector<TakeKey> KeysOfTake(const std::vector<TakeSample>& samples, int fps,
                                const TakeTolerance& tolerance = TakeTolerance());

// The time a take has run, as the recording badge shows it: "00:12.4", "1:01:02.5" past an hour.
std::string TakeClock(double seconds);

// "Take N", N one more than the highest take of the shot.
std::string NextTakeName(const Shot& shot);

// Adds the take to the document as a camera of its own, selected and seen through, its keys
// from the first frame, the film made longer when the take is; all one undo step. The playhead
// goes to the start. Returns the camera's id; 0, and nothing changed, for a take without keys.
int AddTake(Document* doc, const std::string& name, const std::vector<TakeKey>& keys, double seconds);

}  // namespace bf6d
