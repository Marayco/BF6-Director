// The person's shelf of clips (core/pose_shelf.h): poses kept under a name, starred clips, the clips
// used last, a pose put on a track as a freeze frame, and the shelf as settings.json keeps it.

#include <string>

#include "check.h"
#include "core/json.h"
#include "core/pose_shelf.h"

using namespace bf6d;

namespace {

Pose MakePose(const char* name, const char* clip, int moment) {
  Pose pose;
  pose.name = name;
  pose.clip = clip;
  pose.moment = moment;
  return pose;
}

void TestPosesAreKeptUnderTheirNames() {
  Shelf shelf;
  CHECK(NextPoseName(shelf) == "Pose 1");
  int index = -1;
  CHECK(KeepPose(&shelf, MakePose("  Kneel and aim ", "Game/Anim/Kneel_Aim", 45), &index));
  CHECK(index == 0 && shelf.poses.size() == 1 && shelf.poses[0].name == "Kneel and aim");   // blanks off its ends
  // No name: the next one free.
  CHECK(KeepPose(&shelf, MakePose("", "Game/Anim/Wave", 0), &index));
  CHECK(index == 1 && shelf.poses[1].name == "Pose 1");
  CHECK(NextPoseName(shelf) == "Pose 2");
  CHECK(KeepPose(&shelf, MakePose("   ", "Game/Anim/Wave", 10), &index) && shelf.poses[2].name == "Pose 2");
  // A name it has: the new pose is it (that is how a pose is mended), and there is still one of it.
  CHECK(KeepPose(&shelf, MakePose("Kneel and aim", "Game/Anim/Kneel_Aim", 90), &index));
  CHECK(shelf.poses.size() == 3);
  const Pose* kneel = FindPose(shelf, "Kneel and aim");
  CHECK(kneel != nullptr && kneel->moment == 90);
  // A pose with no clip is no pose.
  CHECK(!KeepPose(&shelf, MakePose("Empty", "", 0)));
  CHECK(shelf.poses.size() == 3 && FindPose(shelf, "Empty") == nullptr);
  // A moment before the clip's start is its start.
  CHECK(KeepPose(&shelf, MakePose("Early", "Game/Anim/Wave", -20)) && FindPose(shelf, "Early")->moment == 0);
  CHECK(RemovePose(&shelf, "Pose 1") && !RemovePose(&shelf, "Pose 1"));
  CHECK(FindPose(shelf, "Pose 1") == nullptr && shelf.poses.size() == 3);
  CHECK(NextPoseName(shelf) == "Pose 1");   // a number freed is used again
  // A name typed with a space at either end is the name kept: Keep a pose says it replaces the one
  // on the shelf exactly when keeping it does (found while building the window, 2026-12-09).
  CHECK(FindPose(shelf, " Kneel and aim  ") != nullptr && FindPose(shelf, "  ") == nullptr);
}

void TestTheShelfHasRoomForSoMany() {
  Shelf shelf;
  for (size_t i = 0; i < kMostPoses; ++i) CHECK(KeepPose(&shelf, MakePose("", "Game/Anim/Wave", 0)));
  CHECK(shelf.poses.size() == kMostPoses);
  CHECK(!KeepPose(&shelf, MakePose("One more", "Game/Anim/Wave", 0)));
  // Mending one that is there still works on a full shelf.
  CHECK(KeepPose(&shelf, MakePose("Pose 3", "Game/Anim/Kneel", 4)) && FindPose(shelf, "Pose 3")->clip == "Game/Anim/Kneel");
}

void TestClipsAreStarred() {
  Shelf shelf;
  CHECK(!IsFavourite(shelf, "Game/Anim/Wave"));
  CHECK(ToggleFavourite(&shelf, "Game/Anim/Wave"));
  CHECK(IsFavourite(shelf, "Game/Anim/Wave"));
  CHECK(ToggleFavourite(&shelf, "Halt, raise fist"));
  CHECK(shelf.favourites.size() == 2 && shelf.favourites[0] == "Game/Anim/Wave");
  CHECK(!ToggleFavourite(&shelf, "Game/Anim/Wave"));   // the star taken away again
  CHECK(!IsFavourite(shelf, "Game/Anim/Wave") && shelf.favourites.size() == 1);
  CHECK(!ToggleFavourite(&shelf, ""));                 // no clip, no star
  CHECK(shelf.favourites.size() == 1);
}

void TestTheClipsUsedLastComeFirst() {
  Shelf shelf;
  NoteRecent(&shelf, "A");
  NoteRecent(&shelf, "B");
  NoteRecent(&shelf, "A");   // used again: to the head, once
  CHECK(shelf.recent.size() == 2 && shelf.recent[0] == "A" && shelf.recent[1] == "B");
  for (int i = 0; i < 20; ++i) NoteRecent(&shelf, "Clip " + std::to_string(i));
  CHECK(shelf.recent.size() == kRecentClips && shelf.recent[0] == "Clip 19");
  NoteRecent(&shelf, "");
  CHECK(shelf.recent[0] == "Clip 19");   // nothing is no clip
}

void TestAPoseOnATrackIsAFreezeFrame() {
  const Clip held = HeldClip(MakePose("Kneel", "Game/Anim/Kneel_Aim", 45), 120, 90);
  CHECK(held.label == "Game/Anim/Kneel_Aim" && held.start == 120 && held.length == 90);
  CHECK(held.hold && held.in == 45 && !held.reverse && held.speed == 1.0f);
  CHECK(HeldClip(MakePose("Kneel", "Game/Anim/Kneel_Aim", 45), 0, 0).length == 1);   // a frame at least
}

void TestTheShelfAsTheFileKeepsIt() {
  Shelf shelf;
  KeepPose(&shelf, MakePose("Kneel and aim", "Game/Anim/Kneel_Aim", 45));
  KeepPose(&shelf, MakePose("Wave", "Halt, raise fist", 0));
  ToggleFavourite(&shelf, "Game/Anim/Wave");
  NoteRecent(&shelf, "Game/Anim/Kneel_Aim");
  Shelf back;
  ReadShelf(ShelfValue(shelf), &back);
  CHECK(back == shelf);

  // Read leniently: what is wrong is passed over, the rest is kept.
  json::Value value;
  std::string error;
  CHECK(json::Parse(R"({
    "poses": [
      {"name": "Good", "clip": "Game/Anim/A", "moment": 12},
      {"name": "No clip"},
      {"name": "Good", "clip": "Game/Anim/B", "moment": 3},
      {"clip": "Game/Anim/C", "moment": -4},
      7
    ],
    "favourites": ["Game/Anim/A", "", "Game/Anim/A", 3, "Game/Anim/B"],
    "recent": ["X", "X", "Y", "Z1", "Z2", "Z3", "Z4", "Z5", "Z6", "Z7"]
  })", &value, &error));
  Shelf read;
  ReadShelf(value, &read);
  CHECK(read.poses.size() == 2);
  if (read.poses.size() == 2) {
    CHECK(read.poses[0].name == "Good" && read.poses[0].clip == "Game/Anim/A" && read.poses[0].moment == 12);
    CHECK(read.poses[1].name == "Pose 1" && read.poses[1].clip == "Game/Anim/C" && read.poses[1].moment == 0);
  }
  CHECK(read.favourites.size() == 2 && read.favourites[1] == "Game/Anim/B");
  CHECK(read.recent.size() == kRecentClips && read.recent[0] == "X" && read.recent[1] == "Y");
  // What the value does not say stays as it was.
  Shelf kept = shelf;
  ReadShelf(json::Value::Object(), &kept);
  CHECK(kept == shelf);
  ReadShelf(json::Value::Number(4), &kept);
  CHECK(kept == shelf);
}

}  // namespace

int main() {
  TestPosesAreKeptUnderTheirNames();
  TestTheShelfHasRoomForSoMany();
  TestClipsAreStarred();
  TestTheClipsUsedLastComeFirst();
  TestAPoseOnATrackIsAFreezeFrame();
  TestTheShelfAsTheFileKeepsIt();
  return test::Finish("pose_shelf_tests");
}
