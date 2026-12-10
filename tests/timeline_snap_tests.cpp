#include "core/timeline_snap.h"

#include <algorithm>
#include <vector>

#include "check.h"
#include "core/drive_plan.h"
#include "core/walk_plan.h"

#define CHECK_EQ(a, b) CHECK((a) == (b))

using namespace bf6d;

namespace {

Clip Make(int start, int length) {
  Clip clip;
  clip.start = start;
  clip.length = length;
  clip.label = "Kneel";
  return clip;
}

Shot TwoActorsAndACamera() {
  Shot shot;
  shot.length = 600;
  Item camera;
  camera.id = 1;
  camera.kind = ItemKind::Camera;
  camera.keys = {50, 300};
  shot.items.push_back(camera);
  Item a;
  a.id = 2;
  a.kind = ItemKind::Actor;
  a.marked = true;
  a.clips = {Make(100, 60), Make(200, 30)};
  shot.items.push_back(a);
  Item b;
  b.id = 3;
  b.kind = ItemKind::Actor;
  b.marked = true;
  b.clips = {Make(400, 20)};
  Walk walk;
  walk.start = 450;
  walk.points = {{6, 0, 0}};
  b.walks = {walk};
  shot.items.push_back(b);
  return shot;
}

bool Has(const std::vector<int>& edges, int frame) { return std::find(edges.begin(), edges.end(), frame) != edges.end(); }

// Every clip's and walk's edges, on every actor's row, the camera's keys, the playhead and the
// film's ends; the one dragged is left out.
void TheEdgesOfEverythingOnTheTimeline() {
  const Shot shot = TwoActorsAndACamera();
  const std::vector<int> edges = SnapEdges(shot, 77, 60, 2, 0, -1);
  CHECK(std::is_sorted(edges.begin(), edges.end()));
  CHECK(std::adjacent_find(edges.begin(), edges.end()) == edges.end());
  for (const int frame : {0, 600, 77, 50, 300, 200, 230, 400, 420, 450}) CHECK(Has(edges, frame));
  CHECK(!Has(edges, 100) && !Has(edges, 160));   // the clip being dragged
  const WalkBlock walk = WalkBlocksOf(shot.items[2], 60, MeasuredGaits())[0];
  CHECK(Has(edges, walk.start + walk.frames));
  // The walk being dragged is left out instead.
  const std::vector<int> walking = SnapEdges(shot, 77, 60, 3, -1, 0);
  CHECK(!Has(walking, 450) && Has(walking, 100) && Has(walking, 400));
}

// A film vehicle's drives (core/drive_plan.h) are blocks on its row as an actor's walks are: their starts
// and ends are edges, and the drive being dragged is left out. An actor's walk is still told apart by its
// own index, whatever the vehicles have.
void TheEdgesOfAVehiclesDrives() {
  Shot shot = TwoActorsAndACamera();
  Item tank;
  tank.id = 4;
  tank.kind = ItemKind::Vehicle;
  tank.kit = "Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/CombatGround/Vehicle_Abrams_SP";
  Drive out;
  out.start = 120;
  out.points = {{40, 0, 0}};
  Drive back;
  back.start = 900;
  back.points = {{0, 0, 10}};
  tank.drives = {out, back};
  shot.items.push_back(tank);
  shot.length = 1800;
  const std::vector<DriveBlock> blocks = DriveBlocks(tank, 60);
  CHECK(blocks.size() == 2);
  if (blocks.size() != 2) return;
  const int out_end = blocks[0].start + blocks[0].frames, back_end = blocks[1].start + blocks[1].frames;
  CHECK(out_end > 121 && back_end > 901);   // drives of some length
  const std::vector<int> edges = SnapEdges(shot, 77, 60, 2, 0, -1);
  for (const int frame : {120, out_end, 900, back_end, 450, 230}) CHECK(Has(edges, frame));
  // The first drive dragged: its edges go, the second's and everything else's stay.
  const std::vector<int> dragging = SnapEdges(shot, 77, 60, 4, -1, -1, 0);
  CHECK(!Has(dragging, 120) && !Has(dragging, out_end));
  CHECK(Has(dragging, 900) && Has(dragging, back_end) && Has(dragging, 450) && Has(dragging, 100));
  // A drive index names only the vehicle's drive, never another item's walk or clip.
  const std::vector<int> other = SnapEdges(shot, 77, 60, 3, -1, -1, 0);
  CHECK(Has(other, 120) && Has(other, 450));
  // The walk being dragged is left out as before, the vehicle's drives kept.
  const std::vector<int> walking = SnapEdges(shot, 77, 60, 3, -1, 0);
  CHECK(!Has(walking, 450) && Has(walking, 120) && Has(walking, 900));
}

void ABlockNearAnEdgeLandsOnIt() {
  const std::vector<int> edges = {0, 100, 230, 600};
  int edge = 0;
  // Its start near 100: on it.
  CHECK_EQ(SnapBlock(104, 40, edges, 6, &edge), 100);
  CHECK_EQ(edge, 100);
  // Its end (start + length) near 230: so that it ends there.
  CHECK_EQ(SnapBlock(187, 40, edges, 6, &edge), 190);
  CHECK_EQ(edge, 230);
  // Nothing near: where the pointer put it.
  CHECK_EQ(SnapBlock(150, 20, edges, 6, &edge), 150);
  CHECK_EQ(edge, -1);
  // No reach: no snap.
  CHECK_EQ(SnapBlock(104, 40, edges, 0, &edge), 104);
  CHECK_EQ(SnapBlock(104, 40, edges, 6, nullptr), 100);
}

void TheNearerOfItsTwoEdgesWins() {
  const std::vector<int> edges = {100, 230};
  int edge = 0;
  // Start 3 off 100, end 1 off 230: the end wins.
  CHECK_EQ(SnapBlock(103, 128, edges, 6, &edge), 102);
  CHECK_EQ(edge, 230);
  // Start 1 off, end 3 off: the start.
  CHECK_EQ(SnapBlock(101, 126, edges, 6, &edge), 100);
  CHECK_EQ(edge, 100);
}

void AnEndNearAnEdgeLandsOnIt() {
  const std::vector<int> edges = {0, 100, 230};
  int edge = 0;
  CHECK_EQ(SnapFrame(226, edges, 6, &edge), 230);
  CHECK_EQ(edge, 230);
  CHECK_EQ(SnapFrame(160, edges, 6, &edge), 160);
  CHECK_EQ(edge, -1);
  CHECK_EQ(SnapFrame(226, {}, 6, &edge), 226);
}

}  // namespace

int main() {
  TheEdgesOfEverythingOnTheTimeline();
  TheEdgesOfAVehiclesDrives();
  ABlockNearAnEdgeLandsOnIt();
  TheNearerOfItsTwoEdgesWins();
  AnEndNearAnEdgeLandsOnIt();
  return test::Finish("timeline_snap_tests");
}
