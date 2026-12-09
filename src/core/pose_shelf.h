#pragma once

// The person's own shelf of clips: poses kept under a name, the clips they starred, and the clips
// they used last, at the top of the animation browser. A pose is a clip and a moment of it; put on
// an actor it is a freeze frame of that moment (Clip::hold), so "kneel and aim" is one click on any
// actor of any film. Kept with the settings (core/settings_io.h, "shelf" in settings.json), so the
// shelf is the person's, not a film's.

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "core/film.h"
#include "core/json.h"

namespace bf6d {

struct Pose {
  std::string name;    // the person's: "Kneel and aim"
  std::string clip;    // the clip's path, or the level cue's name: what a Clip's label is
  int moment = 0;      // where in it, in 60ths of its own time (what a Clip's `in` is)

  bool operator==(const Pose& other) const {
    return name == other.name && clip == other.clip && moment == other.moment;
  }
};

struct Shelf {
  std::vector<Pose> poses;               // in the order they were kept
  std::vector<std::string> favourites;   // starred clips, in the order they were starred
  std::vector<std::string> recent;       // clips last put on a track, the latest first

  bool operator==(const Shelf& other) const {
    return poses == other.poses && favourites == other.favourites && recent == other.recent;
  }
  bool operator!=(const Shelf& other) const { return !(*this == other); }
};

// The recent clips the shelf remembers: as many as a glance takes in.
inline constexpr size_t kRecentClips = 8;
// The poses it keeps at most, so a file mended by hand cannot make the browser crawl.
inline constexpr size_t kMostPoses = 200;
// How long a pose put on a track is, in seconds: a held moment long enough to be seen.
inline constexpr float kPoseSeconds = 2.0f;

// The name a pose is offered under: "Pose 1", or the first such number no pose has.
std::string NextPoseName(const Shelf& shelf);
// Keeps a pose. A name with nothing but blanks gets NextPoseName; one the shelf has already is
// the new pose's, and the old pose under it goes (keeping it again is how a pose is mended). The
// name is kept without blanks at its ends. False for one with no clip, or a shelf that is full;
// its index goes to *index.
bool KeepPose(Shelf* shelf, Pose pose, int* index = nullptr);
// Takes a pose off the shelf by its name; false when there is none.
bool RemovePose(Shelf* shelf, std::string_view name);
// The pose of that name, null when none. Blanks at its ends are not part of it, as KeepPose keeps it.
const Pose* FindPose(const Shelf& shelf, std::string_view name);

bool IsFavourite(const Shelf& shelf, std::string_view clip);
// Stars a clip, or takes its star away when it has one. Returns whether it is starred now.
bool ToggleFavourite(Shelf* shelf, std::string_view clip);
// A clip was put on a track: it goes to the head of the recent ones, once, and the one beyond
// kRecentClips falls off.
void NoteRecent(Shelf* shelf, std::string_view clip);

// A pose as a performance: its clip held at its moment, from `start` for `length` frames.
Clip HeldClip(const Pose& pose, int start, int length);

// The shelf as settings.json keeps it, and read back: a pose with no clip, a name given twice (the
// first one stays), a starred or recent clip given twice or as no text, and what lies past the
// limits are passed over; what the value does not say stays as it was.
json::Value ShelfValue(const Shelf& shelf);
void ReadShelf(const json::Value& value, Shelf* shelf);

}  // namespace bf6d
