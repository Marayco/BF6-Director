#include "core/performance.h"

#include <string>
#include <vector>

#include "check.h"

#define CHECK_EQ(a, b) CHECK((a) == (b))

using namespace bf6d;

namespace {

Clip Make(int start, int length, const char* label = "Kneel") {
  Clip clip;
  clip.start = start;
  clip.length = length;
  clip.label = label;
  return clip;
}

void PlacingKeepsOrderAndNeverOverlaps() {
  std::vector<Clip> clips;
  CHECK_EQ(PlaceClip(&clips, Make(100, 60), 600), 0);
  CHECK_EQ(PlaceClip(&clips, Make(10, 30), 600), 0);
  CHECK_EQ(clips[0].start, 10);
  CHECK_EQ(clips[1].start, 100);
  // One that would run into the next is cut short where that begins.
  CHECK_EQ(PlaceClip(&clips, Make(50, 200), 600), 1);
  CHECK_EQ(clips[1].start, 50);
  CHECK_EQ(clips[1].length, 50);
  // One that would begin inside another begins where that one ends.
  std::vector<Clip> two;
  PlaceClip(&two, Make(0, 100), 600);
  CHECK_EQ(PlaceClip(&two, Make(40, 30), 600), 1);
  CHECK_EQ(two[1].start, 100);
  CHECK_EQ(two[1].length, 30);
}

void PlacingIsRefusedWithoutRoomOrLabel() {
  std::vector<Clip> clips;
  CHECK_EQ(PlaceClip(&clips, Make(0, 10, ""), 600), -1);
  PlaceClip(&clips, Make(0, 600), 600);
  CHECK_EQ(PlaceClip(&clips, Make(300, 10), 600), -1);
  CHECK_EQ(clips.size(), size_t{1});
  // The shot's end cuts a clip, and a start beyond it is brought inside.
  std::vector<Clip> late;
  CHECK_EQ(PlaceClip(&late, Make(590, 100), 600), 0);
  CHECK_EQ(late[0].length, 10);
  std::vector<Clip> beyond;
  CHECK_EQ(PlaceClip(&beyond, Make(900, 100), 600), 0);
  CHECK_EQ(beyond[0].start, 599);
  CHECK_EQ(beyond[0].length, 1);
  CHECK_EQ(PlaceClip(nullptr, Make(0, 10), 600), -1);
}

void MovingAndResizing() {
  std::vector<Clip> clips;
  PlaceClip(&clips, Make(0, 50, "A"), 600);
  PlaceClip(&clips, Make(100, 50, "B"), 600);
  // Past the other: it changes places in the order and keeps its length.
  CHECK_EQ(MoveClip(&clips, 0, 200, 600), 1);
  CHECK_EQ(clips[1].label, std::string("A"));
  CHECK_EQ(clips[1].start, 200);
  CHECK_EQ(clips[1].length, 50);
  // Into the other: it lands behind it.
  CHECK_EQ(MoveClip(&clips, 1, 120, 600), 1);
  CHECK_EQ(clips[1].start, 150);
  // Where there is no room it stays.
  std::vector<Clip> full;
  PlaceClip(&full, Make(0, 10, "A"), 20);
  PlaceClip(&full, Make(10, 10, "B"), 20);
  CHECK_EQ(MoveClip(&full, 0, 15, 20), 0);
  CHECK_EQ(full[0].start, 0);
  CHECK_EQ(MoveClip(&full, 5, 0, 20), -1);

  CHECK(!ResizeClip(&clips, 0, 500, 600));   // B begins at 100 and A, right behind it, at 150
  CHECK_EQ(clips[0].length, 50);
  CHECK(ResizeClip(&clips, 1, 1000, 600));
  CHECK_EQ(clips[1].length, 450);
  CHECK(ResizeClip(&clips, 1, 0, 600));
  CHECK_EQ(clips[1].length, 1);
  CHECK(!ResizeClip(&clips, 1, 1, 600));
  CHECK(!ResizeClip(&clips, 7, 10, 600));
}

void ClipAtTime() {
  std::vector<Clip> clips;
  PlaceClip(&clips, Make(10, 20), 600);
  CHECK_EQ(ClipAt(clips, 9.9), -1);
  CHECK_EQ(ClipAt(clips, 10.0), 0);
  CHECK_EQ(ClipAt(clips, 29.9), 0);
  CHECK_EQ(ClipAt(clips, 30.0), -1);
}

Shot ShotWith(std::vector<Clip> first, std::vector<Clip> second = {}) {
  Shot shot;
  shot.length = 600;
  Item camera;
  camera.id = 1;
  camera.kind = ItemKind::Camera;
  camera.clips = {Make(0, 100, "Not an actor's")};
  shot.items.push_back(camera);
  Item a;
  a.id = 2;
  a.kind = ItemKind::Actor;
  a.clips = std::move(first);
  shot.items.push_back(a);
  Item b;
  b.id = 3;
  b.kind = ItemKind::Actor;
  b.clips = std::move(second);
  shot.items.push_back(b);
  return shot;
}

void EventsAsTimeGoesOn() {
  const Shot shot = ShotWith({Make(10, 20), Make(30, 10), Make(100, 5)}, {Make(15, 5)});
  // Nothing before the first clip, and a camera's clips ask for nothing.
  CHECK(ClipEventsBetween(shot, 0, 9.5).empty());
  // A clip begins when the time reaches its start, once.
  std::vector<ClipEvent> events = ClipEventsBetween(shot, 9.5, 10.0);
  CHECK_EQ(events.size(), size_t{1});
  CHECK(events[0].item == 2 && events[0].clip == 0 && events[0].begins);
  CHECK(ClipEventsBetween(shot, 10.0, 10.5).empty());
  // In order of time across the actors: B begins at 15 and ends at 20.
  events = ClipEventsBetween(shot, 10.0, 25.0);
  CHECK_EQ(events.size(), size_t{2});
  CHECK(events[0].item == 3 && events[0].begins);
  CHECK(events[1].item == 3 && !events[1].begins);
  // A's first clip ends where its second begins: only the beginning is asked for.
  events = ClipEventsBetween(shot, 25.0, 35.0);
  CHECK_EQ(events.size(), size_t{1});
  CHECK(events[0].item == 2 && events[0].clip == 1 && events[0].begins);
  // The second ends on nothing: he is stopped.
  events = ClipEventsBetween(shot, 35.0, 99.0);
  CHECK_EQ(events.size(), size_t{1});
  CHECK(events[0].item == 2 && events[0].clip == 1 && !events[0].begins);
  // A long step meets everything in it.
  CHECK_EQ(ClipEventsBetween(shot, 0, 600).size(), size_t{7});
}

void UnderwayWhenPlayingStarts() {
  const Shot shot = ShotWith({Make(10, 20)}, {});
  std::vector<ClipEvent> events = ClipsUnderway(shot, 15.0);
  CHECK_EQ(events.size(), size_t{1});   // the actor without clips is left alone
  CHECK(events[0].item == 2 && events[0].clip == 0 && events[0].begins);
  events = ClipsUnderway(shot, 10.0);   // on its very start
  CHECK(events[0].begins);
  events = ClipsUnderway(shot, 40.0);
  CHECK_EQ(events.size(), size_t{1});
  CHECK(events[0].item == 2 && events[0].clip == -1 && !events[0].begins);
}

}  // namespace

int main() {
  PlacingKeepsOrderAndNeverOverlaps();
  PlacingIsRefusedWithoutRoomOrLabel();
  MovingAndResizing();
  ClipAtTime();
  EventsAsTimeGoesOn();
  UnderwayWhenPlayingStarts();
  return test::Finish("performance_tests");
}
