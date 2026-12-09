// An actor copied beside himself, his performances moved in time together, and a run of them copied
// and put on another (core/actor_copy.h, core/film.h Document::AddCopy).

#include <cmath>
#include <string>
#include <vector>

#include "check.h"
#include "core/actor_copy.h"
#include "core/film.h"

using namespace bf6d;

namespace {

bool Near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

Clip MakeClip(int start, int length, const char* label) {
  Clip clip;
  clip.start = start;
  clip.length = length;
  clip.label = label;
  return clip;
}

Walk MakeWalk(int start, std::vector<WalkPoint> points) {
  Walk walk;
  walk.start = start;
  walk.points = std::move(points);
  return walk;
}

Item Lead() {
  Item lead;
  lead.id = 7;
  lead.kind = ItemKind::Actor;
  lead.name = "Lead";
  lead.tape = 3;
  lead.kit = "Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Assault_M01";
  lead.marked = true;
  lead.position[0] = 10.0f;
  lead.position[1] = 2.0f;
  lead.position[2] = -4.0f;
  lead.faced = true;
  lead.heading = 0.0f;
  Clip wave = MakeClip(10, 20, "Wave");
  wave.speed = 0.5f;
  wave.reverse = true;
  wave.in = 30;
  Clip freeze = MakeClip(40, 10, "Game/Anim/Idle_Look");
  freeze.hold = true;
  freeze.in = 12;
  lead.clips = {wave, freeze};
  lead.walks.push_back(MakeWalk(60, {{12.0f, 2.0f, -4.0f}, {14.0f, 2.5f, -6.0f}}));
  Walk take;
  take.start = 120;
  take.name = "Take 1";
  BodyKey key;
  key.seconds = 0.5f;
  key.place = {1.0f, 0.0f, -2.0f};
  key.heading = 0.3f;
  take.take = {key};
  lead.walks.push_back(take);
  return lead;
}

void TestTheCopyStandsAtHisRight() {
  Item lead = Lead();
  WalkPoint off = BesideOffset(lead);
  // Facing along -z, his right is +x.
  CHECK(Near(off[0], kCopyApart) && Near(off[1], 0.0f) && Near(off[2], 0.0f));
  lead.heading = 90.0f;   // facing along -x: his right is -z
  off = BesideOffset(lead);
  CHECK(Near(off[0], 0.0f) && Near(off[2], -kCopyApart));
  lead.heading = 180.0f;  // facing along +z: his right is -x
  off = BesideOffset(lead);
  CHECK(Near(off[0], -kCopyApart) && Near(off[2], 0.0f));
  // One who was never turned faces as the game had him: the copy goes along x all the same.
  lead.faced = false;
  lead.heading = 123.0f;
  off = BesideOffset(lead);
  CHECK(Near(off[0], kCopyApart) && Near(off[2], 0.0f));
}

void TestACopyDoesWhatHeDoes() {
  Item lead = Lead();
  lead.hidden = true;
  const Item copy = CopyOfActor(lead, {1.0f, 0.0f, 0.5f});
  CHECK(copy.kind == ItemKind::Actor);
  CHECK(copy.kit == lead.kit);                               // the same kind of soldier
  CHECK(copy.marked && Near(copy.position[0], 11.0f) && Near(copy.position[1], 2.0f) && Near(copy.position[2], -3.5f));
  CHECK(copy.faced && Near(copy.heading, lead.heading));
  CHECK(copy.clips.size() == 2);
  if (copy.clips.size() == 2) {
    CHECK(copy.clips[0].start == 10 && copy.clips[0].length == 20 && copy.clips[0].label == "Wave");
    CHECK(Near(copy.clips[0].speed, 0.5f) && copy.clips[0].reverse && copy.clips[0].in == 30);
    CHECK(copy.clips[1].hold && copy.clips[1].in == 12 && copy.clips[1].label == "Game/Anim/Idle_Look");
  }
  CHECK(copy.walks.size() == 2);
  if (copy.walks.size() == 2) {
    // A drawn walk's points are places on the floor: they go where he goes.
    CHECK(copy.walks[0].start == 60 && copy.walks[0].points.size() == 2);
    CHECK(Near(copy.walks[0].points[0][0], 13.0f) && Near(copy.walks[0].points[0][2], -3.5f));
    CHECK(Near(copy.walks[0].points[1][0], 15.0f) && Near(copy.walks[0].points[1][1], 2.5f));
    // A take's keys are where he went from where he stood: they go with him as they are.
    CHECK(copy.walks[1].name == "Take 1" && copy.walks[1].take.size() == 1);
    CHECK(copy.walks[1].take.size() == 1 && Near(copy.walks[1].take[0].place[0], 1.0f) &&
          Near(copy.walks[1].take[0].place[2], -2.0f));
  }
  CHECK(!copy.hidden);                                       // seen where it is put
  CHECK(copy.id == 0 && copy.name.empty());                  // the caller's to give
  // The one copied is as he was.
  CHECK(Near(lead.position[0], 10.0f) && Near(lead.walks[0].points[0][0], 12.0f));
}

Film OneShot() {
  Film film;
  film.title = "Test";
  film.fps = 60;
  Shot shot;
  shot.id = 1;
  shot.name = "One";
  shot.length = 600;
  Item lead = Lead();
  lead.id = 2;
  lead.tape = 0;
  Item camera;
  camera.id = 3;
  camera.kind = ItemKind::Camera;
  camera.name = "Camera 1";
  camera.tape = 1;
  Item world;
  world.id = 4;
  world.kind = ItemKind::World;
  world.name = "World";
  world.tape = 2;
  shot.items = {lead, camera, world};
  film.shots = {shot};
  return film;
}

void TestACopyIsAddedInOneStep() {
  Document doc(OneShot());
  Item copy = CopyOfActor(doc.shot().items[0], BesideOffset(doc.shot().items[0]));
  copy.name = "Actor 2";
  copy.tape = 0;   // whatever it says, the copy gets a colour no other item has
  const int id = doc.AddCopy(copy, "Duplicate actor");
  CHECK(id != 0 && id != 2 && id != 3 && id != 4);
  CHECK(doc.selected_id() == id);
  CHECK(doc.shot().items.size() == 4);
  CHECK(doc.shot().items.back().kind == ItemKind::World);   // the world stays last
  const Item* added = nullptr;
  for (const Item& item : doc.shot().items) {
    if (item.id == id) added = &item;
  }
  CHECK(added != nullptr);
  if (added) {
    CHECK(added->name == "Actor 2" && added->kit == doc.shot().items[0].kit && added->clips.size() == 2);
    CHECK(added->tape != 0 && added->tape != 1 && added->tape != 2);
  }
  CHECK(doc.UndoLabel() == "Duplicate actor");
  CHECK(doc.Undo());
  CHECK(doc.shot().items.size() == 3 && !doc.CanUndo());     // one step, and nothing else
  CHECK(doc.Redo());
  CHECK(doc.shot().items.size() == 4);
  // Another copy has an id of its own.
  const int again = doc.AddCopy(copy, "Duplicate actor");
  CHECK(again != id && again != 0);
}

void TestTheEndOfHisPerformances() {
  CHECK(ClipsEnd({}) == 0);
  CHECK(ClipsEnd({MakeClip(10, 20, "A"), MakeClip(40, 5, "B")}) == 45);
  Item none;
  CHECK(FirstStart(none) == -1);
  Item lead = Lead();
  CHECK(FirstStart(lead) == 10);
  lead.clips.clear();
  CHECK(FirstStart(lead) == 60);   // his first walk
}

void TestHisPerformancesMoveTogether() {
  Item lead = Lead();
  CHECK(ShiftPerformances(&lead, 30) == 30);
  CHECK(lead.clips[0].start == 40 && lead.clips[1].start == 70);
  CHECK(lead.walks[0].start == 90 && lead.walks[1].start == 150);
  CHECK(lead.clips[0].length == 20 && lead.clips[1].length == 10);   // their lengths are their own
  // Earlier: never before the film's start. The first was at 40: the rest move by as much.
  CHECK(ShiftPerformances(&lead, -100) == -40);
  CHECK(lead.clips[0].start == 0 && lead.clips[1].start == 30 && lead.walks[0].start == 50 && lead.walks[1].start == 110);
  CHECK(ShiftPerformances(&lead, -5) == 0);                       // at the start already
  CHECK(lead.clips[0].start == 0);
  Item none;
  CHECK(ShiftPerformances(&none, 25) == 0);                       // nothing to move
  // Walks alone move as well.
  Item walker = Lead();
  walker.clips.clear();
  CHECK(ShiftPerformances(&walker, -100) == -60 && walker.walks[0].start == 0 && walker.walks[1].start == 60);
}

void TestARunOfPerformancesIsCopied() {
  const std::vector<Clip> clips = {MakeClip(10, 20, "A"), MakeClip(40, 10, "B"), MakeClip(60, 5, "C")};
  std::vector<Clip> copied = CopyClips(clips, 0, 1);
  CHECK(copied.size() == 2);
  if (copied.size() == 2) {
    CHECK(copied[0].start == 0 && copied[0].length == 20 && copied[0].label == "A");
    CHECK(copied[1].start == 30 && copied[1].length == 10 && copied[1].label == "B");
  }
  CHECK(CopiedSpan(copied) == 40);
  copied = CopyClips(clips, 2, 1);   // picked the other way round
  CHECK(copied.size() == 2 && copied[0].label == "B" && copied[0].start == 0 && copied[1].start == 20);
  CHECK(CopiedSpan(copied) == 25);
  CHECK(CopyClips(clips, 1, 1).size() == 1 && CopyClips(clips, 1, 1)[0].start == 0);
  CHECK(CopyClips(clips, 0, 5).empty());   // not his
  CHECK(CopyClips(clips, -1, 1).empty());
  CHECK(CopiedSpan({}) == 0);
  // A copy keeps how each is performed.
  std::vector<Clip> timed = clips;
  timed[1].speed = 2.0f;
  timed[1].hold = true;
  timed[1].in = 40;
  copied = CopyClips(timed, 1, 1);
  CHECK(copied.size() == 1 && Near(copied[0].speed, 2.0f) && copied[0].hold && copied[0].in == 40);
}

void TestACopiedRunIsPutOnAnother() {
  const std::vector<Clip> copied = {MakeClip(0, 20, "A"), MakeClip(30, 10, "B")};
  // On an empty track at frame 100: each where it was from the first.
  std::vector<Clip> track;
  std::vector<int> placed;
  CHECK(PasteClips(&track, copied, 100, 600, &placed) == 2);
  CHECK(track.size() == 2 && track[0].start == 100 && track[0].length == 20 && track[1].start == 130);
  CHECK(placed.size() == 2 && placed[0] == 0 && placed[1] == 1);
  // Over a performance of his own: the one that would begin inside it begins where it ends.
  track = {MakeClip(120, 30, "Own")};
  CHECK(PasteClips(&track, copied, 100, 600, &placed) == 2);
  CHECK(track.size() == 3 && track[0].start == 100 && track[0].length == 20);
  CHECK(track[1].label == "Own" && track[2].start == 150 && track[2].length == 10);
  CHECK(placed.size() == 2 && placed[0] == 0 && placed[1] == 2);
  // Past the end of the shot: cut short there, and one with no room at all is left out.
  track.clear();
  CHECK(PasteClips(&track, copied, 590, 600, &placed) == 1);
  CHECK(track.size() == 1 && track[0].start == 590 && track[0].length == 10);
  CHECK(placed.size() == 2 && placed[0] == 0 && placed[1] == -1);
  // Nothing copied, nothing put.
  track.clear();
  CHECK(PasteClips(&track, {}, 0, 600) == 0 && track.empty());
}

void TestACopyIsNamedAsANewActorIs() {
  Shot shot;
  CHECK(FreeActorName(shot) == "Actor 1");
  Item one;
  one.kind = ItemKind::Actor;
  one.name = "Actor 1";
  Item three = one;
  three.name = "Actor 3";
  Item camera;
  camera.kind = ItemKind::Camera;
  camera.name = "Actor 2";   // a camera of that name is no actor's
  shot.items = {one, three, camera};
  CHECK(FreeActorName(shot) == "Actor 2");
  one.name = "Actor 2";
  shot.items.push_back(one);
  CHECK(FreeActorName(shot) == "Actor 4");
}

}  // namespace

int main() {
  TestTheCopyStandsAtHisRight();
  TestACopyIsNamedAsANewActorIs();
  TestACopyDoesWhatHeDoes();
  TestACopyIsAddedInOneStep();
  TestTheEndOfHisPerformances();
  TestHisPerformancesMoveTogether();
  TestARunOfPerformancesIsCopied();
  TestACopiedRunIsPutOnAnother();
  return test::Finish("actor_copy_tests");
}
