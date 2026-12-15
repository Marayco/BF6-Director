// A film vehicle's drives (core/drive_plan.h): how fast each kind goes and gathers speed, the path it
// takes from where it stands, its blocks on the timeline, the ground under it, the way it leans, and the
// track baked for the whole film, in which two vehicles never pass through each other.

#include "core/drive_plan.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "check.h"
#include "core/cast.h"
#include "core/film.h"
#include "core/vehicle_kinds.h"
#include "core/walk_plan.h"

#define CHECK_NEAR(a, b, within) CHECK(std::fabs(static_cast<double>(a) - static_cast<double>(b)) <= (within))

using namespace bf6d;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegree = kPi / 180.0;

const std::string kRoot = "Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/";
const std::string kTank = kRoot + "CombatGround/Vehicle_Abrams_SP";       // 9.8 x 3.7 m
const std::string kCar = kRoot + "TransportGround/Vehicle_Marauder_SP";   // 6.5 x 2.7 m
const std::string kHeli = kRoot + "TransportAir/Vehicle_UH60_SP";         // 19.8 x 16.4 m
const std::string kJet = kRoot + "Planes/Vehicle_F16_SP";
const std::string kBoat = kRoot + "Exotics/Vehicle_RHIB_SP";
const std::string kDrone = kRoot + "Exotics/Vehicle_Drone_SP";
const std::string kGun = kRoot + "Stationary/Vehicle_M2MG_SP";

double Wrapped(double a) { return std::remainder(a, 2 * kPi); }

Item Vehicle(int id, const std::string& kit, float x, float y, float z, float heading_degrees) {
  Item item;
  item.id = id;
  item.kind = ItemKind::Vehicle;
  item.kit = kit;
  item.position[0] = x;
  item.position[1] = y;
  item.position[2] = z;
  item.heading = heading_degrees;
  return item;
}

Drive Through(int start, std::vector<WalkPoint> points, float curve = kDriveCurve) {
  Drive drive;
  drive.start = start;
  drive.points = std::move(points);
  drive.curve = curve;
  return drive;
}

// The world as the host would hand it in: every path's ground read through ProfileReader from a ground
// that is `ground(x, z)` high everywhere (a cast finds it when it looks down past it).
using GroundFn = std::function<float(float x, float z)>;
DriveWorld WorldOver(const std::vector<Item>& items, int fps, const GroundFn& ground, uint64_t serial = 1) {
  DriveWorld world;
  world.serial = serial;
  for (const ProfileWant& want : ProfilesWanted(items, fps, world)) {
    ProfileReader reader(want);
    ProfileReader::Cast cast;
    int guard = 0;
    while (reader.NextCast(&cast) && guard++ < 1000000) {
      const float g = ground(cast.x, cast.z);
      reader.Took(g <= cast.from_y && g >= cast.from_y - cast.depth, g);
    }
    world.profiles[reader.key()] = reader.Profile();
  }
  return world;
}
float Flat(float, float) { return 0.0f; }

bool Meet(const VehiclePose& a, VehicleSize a_size, const VehiclePose& b, VehicleSize b_size) {
  return VehiclesOverlap(a.position, a.heading, a_size, b.position, b.heading, b_size);
}

const VehiclePose& PoseAt(const DriveTrack& track, size_t frame) {
  static const VehiclePose none;
  if (track.poses.empty()) return none;
  return track.poses[std::min(frame, track.poses.size() - 1)];
}

// --- timing ---

// Each kind goes at its own speeds (the plan's table, metres a second); a drive asks one inside its
// kind's range, its kind's own when it asks none. Fails if a row of DriveTimingOf changes or DriveSpeed
// stops holding a drive to its range.
void SpinAndBlastFollowTheFilm() {
  Item heli = Vehicle(6, kHeli, 0, 0, 0, 0);
  heli.drives.push_back(Through(0, {{0, 30, 100}, {0, 30, 220}}));
  const auto original = TrackOf(BakeDrives({heli},60,DriveWorld{}),6);
  heli.spin_out = 390;
  const auto spin = TrackOf(BakeDrives({heli},60,DriveWorld{}),6);
  CHECK(original && spin);
  const VehiclePose start = TrackAt(*spin,390);
  CHECK_NEAR(start.position[1],TrackAt(*original,390).position[1],1e-5);
  for (double frame = 0; frame < 690; frame += 0.5) {
    const auto sample = TrackAt(*spin, frame);
    CHECK(std::fabs(sample.bank) < 1.2f);
    CHECK(std::fabs(sample.pitch) < 1.2f);
    if (frame <= 390) CHECK_NEAR(sample.bank, TrackAt(*original,frame).bank, 1e-5);
  }
  const VehiclePose midway = TrackAt(*spin,450);
  CHECK(midway.position[1] < start.position[1]);
  CHECK(std::fabs(midway.heading - start.heading) > 0.3f);
  CHECK(TrackAt(*spin,690).position[1] < 3);
  CHECK(spin->touchdown > 390 && original->touchdown < 0);
  CHECK(original->RotorDrive(1452) == 1);
  const auto rest = TrackAt(*spin,1452);
  CHECK(std::fabs(rest.pitch) + std::fabs(rest.bank) > 0.1f);
  const auto& impactCues = PlaybackCues(heli, spin.get());
  const int hit = spin->touchdown;
  CHECK(impactCues.size() == 1 && FirstExplodeFrame(impactCues) == hit);
  CHECK(heli.cues.empty() && PlaybackCues(heli, original.get()).empty());
  CHECK(!WreckedAt(impactCues, hit - 0.01) && WreckedAt(impactCues, hit));
  CHECK(WreckWanted(impactCues, 1452, false, false, kCueRestNs));
  CHECK(!WreckWanted(impactCues, hit - 1, false, true, kCueRewindRestNs));
  CHECK_NEAR(ExplosionAgeSeconds(impactCues, hit + 60, 60), 1, 1e-6);
  CHECK_NEAR(TrackAt(*spin, hit).position[1], kVehicleRest + kSpinOutClearance, 1e-4);
  CHECK(TrackAt(*spin, hit).position[1] > kVehicleRest + 0.5f);
  CHECK(TrackAt(*spin, hit - 1).position[1] > rest.position[1]);
  Item manual = heli;
  manual.cues = {{hit - 8, VehicleCueKind::Explode}};
  CHECK(FirstExplodeFrame(PlaybackCues(manual, spin.get())) == hit - 8);
  manual.cues.front().frame = hit + 5;
  CHECK(FirstExplodeFrame(PlaybackCues(manual, spin.get())) == hit);
  CHECK(manual.cues.front().frame == hit + 5);
  CHECK_NEAR(rest.position[1], kVehicleRest + kSpinOutClearance, 1e-4);
  CHECK(spin->RotorDrive(hit) == 0);
  for (int f = 1452; f >= 0; --f) {
    const auto sample = TrackAt(*spin,f);
    if (f < spin->touchdown) CHECK(spin->RotorDrive(f) == 1);
    if (f < spin->touchdown) continue;
    CHECK(spin->RotorDrive(f) == 0);
    CHECK_NEAR(sample.heading,rest.heading,1e-6);
    CHECK_NEAR(sample.position[1],rest.position[1],1e-6);
  }
  CHECK_NEAR(TrackAt(*spin,450).heading,midway.heading,1e-6);
  Item car = Vehicle(5,kCar,3,0,2,0);
  car.cues.push_back({589,VehicleCueKind::Explode});
  Clip death;
  death.label = "A_3P_Stand_Death_Right_Explosion_02";
  death.start = 591;
  death.length = 100;
  float feet[3]{};
  BlastReaction({car},nullptr,death,591,60,feet);
  CHECK(feet[0] == 0 && feet[2] == 0);
  BlastReaction({car},nullptr,death,604,60,feet);
  CHECK(feet[0] < 0 && feet[2] < 0);
  auto displacement = [&](double f) {
    float at[3]{};
    BlastReaction({car},nullptr,death,591+f,60,at);
    return std::hypot(at[0],at[2]);
  };
  const float impact = displacement(38);
  CHECK(displacement(2) < displacement(4) * 0.5);
  CHECK(displacement(38) - displacement(35) < displacement(32) - displacement(29));
  car.hidden = true;
  CHECK_NEAR(displacement(38), impact, 1e-6);
  for (int f = 1; f <= 100; ++f) CHECK(displacement(f) >= displacement(f - 1));
  car.hidden = false;
  death.in = 19;
  const auto trimmed = displacement(0);
  death.in = 0;
  CHECK_NEAR(trimmed, displacement(19), 1e-6);
  CHECK(displacement(54) > impact && displacement(54) < 1.2 * impact);
  CHECK_NEAR(displacement(60), displacement(1000), 1e-6);
  death.speed = 2;
  CHECK_NEAR(displacement(19), impact, 1e-6);
  death.speed = 1;
  death.length = 20;
  CHECK_NEAR(displacement(99), displacement(19), 1e-6);
  car.cues.front().frame = 557;
  float far[3]{};
  BlastReaction({car},nullptr,death,604,60,far);
  CHECK(far[0] == 0 && far[2] == 0);
  // A death clip authored slightly before the explosion cue (e.g. 587 vs 589) still receives blast impulse.
  car.cues.front().frame = 589;
  death.start = 587;
  death.length = 100;
  float early[3]{};
  BlastReaction({car},nullptr,death,620,60,early);
  CHECK(early[0] < 0 && early[2] < 0 && std::hypot(early[0], early[2]) > 1.0f);
}

void OnlyVisibleWalksAndSurfaceDrivesNeedMotion() {
  Item actor;
  actor.walks.emplace_back();
  CHECK(NeedsMotionClock({actor}, nullptr));
  actor.hidden = true;
  CHECK(!NeedsMotionClock({actor}, nullptr));
  Item car = Vehicle(1, kCar, 0, 0, 0, 0);
  CHECK(!NeedsMotionClock({car}, nullptr));
  car.drives.push_back(Through(0, {{0, 0, 30}}));
  const auto road = BakeDrives({car}, 60, DriveWorld{});
  CHECK(NeedsMotionClock({car}, &road));
  car.hidden = true;
  CHECK(!NeedsMotionClock({car}, &road));
  Item heli = Vehicle(2, kHeli, 0, 20, 0, 0);
  heli.drives.push_back(Through(0, {{0, 20, 60}}));
  const auto flight = BakeDrives({heli}, 60, DriveWorld{});
  CHECK(TrackOf(flight, 2));
  CHECK(!NeedsMotionClock({heli}, &flight));
}

void EachKindHasItsTiming() {
  const DriveTiming tank = DriveTimingOf(kTank);
  CHECK(tank.mover == VehicleMover::Ground && tank.cruise == 8.0f && tank.slowest == 1.0f && tank.fastest == 19.0f);
  CHECK(tank.accel == 1.5f && tank.decel == 3.0f && !tank.rolling && tank.bank_cap == 0.0f);
  const DriveTiming car = DriveTimingOf(kCar);
  CHECK(car.mover == VehicleMover::Ground && car.cruise == 14.0f && car.fastest == 33.0f && car.accel == 3.0f &&
        car.decel == 6.0f);
  const DriveTiming heli = DriveTimingOf(kHeli);
  CHECK(heli.mover == VehicleMover::Air && heli.cruise == 20.0f && heli.slowest == 0.5f && heli.fastest == 80.0f);
  CHECK_NEAR(heli.bank_cap, 30 * kDegree, 1e-5);
  CHECK_NEAR(heli.cruise_lean, 14 * kDegree, 1e-5);
  CHECK(!heli.climbs && !heli.rolling);
  const DriveTiming jet = DriveTimingOf(kJet);
  CHECK(jet.mover == VehicleMover::Air && jet.cruise == 120.0f && jet.slowest == 60.0f && jet.fastest == 300.0f);
  CHECK(jet.rolling && jet.climbs);
  CHECK_NEAR(jet.bank_cap, 60 * kDegree, 1e-5);
  const DriveTiming boat = DriveTimingOf(kBoat);
  CHECK(boat.mover == VehicleMover::Water && boat.cruise == 10.0f && boat.fastest == 20.0f && boat.decel == 3.0f);
  const DriveTiming drone = DriveTimingOf(kDrone);
  CHECK(drone.mover == VehicleMover::Air && drone.cruise == 8.0f && drone.fastest == 20.0f && drone.accel == 4.0f);
  CHECK_NEAR(drone.bank_cap, 20 * kDegree, 1e-5);
  CHECK(DriveTimingOf(kGun).mover == VehicleMover::Fixed);
  CHECK(DriveTimingOf("").mover == VehicleMover::Ground && DriveTimingOf("").cruise == 14.0f);

  Drive drive;
  CHECK(DriveSpeed(drive, tank) == 8.0f);
  drive.speed = 12.5f;
  CHECK(DriveSpeed(drive, tank) == 12.5f);
  drive.speed = 50.0f;
  CHECK(DriveSpeed(drive, tank) == 19.0f);
  drive.speed = 0.25f;
  CHECK(DriveSpeed(drive, tank) == 1.0f);
  drive.speed = std::nanf("");
  CHECK(DriveSpeed(drive, tank) == 8.0f);
  drive.speed = -3.0f;
  CHECK(DriveSpeed(drive, tank) == 8.0f);
  // A jet's new drive is in flight at both ends; a tank's starts and ends at a stand.
  const Drive flight = NewDrive(jet);
  CHECK(flight.rolling_start && flight.rolling_end && flight.curve == kDriveCurve && flight.speed == 0.0f);
  const Drive ground = NewDrive(tank);
  CHECK(!ground.rolling_start && !ground.rolling_end);
}

DriveRun Run(double speed, double accel, double decel, bool rolling_start = false, bool rolling_end = false) {
  DriveRun run;
  run.speed = speed;
  run.accel = accel;
  run.decel = decel;
  run.rolling_start = rolling_start;
  run.rolling_end = rolling_end;
  return run;
}

// The length of a drive on the timeline is the trapezoid's (or the triangle's, when it never reaches its
// speed), with or without rolling ends. Fails if the S ramps are given their own (longer) time, or the
// short-run peak is worked out wrong.
void ItsTimeIsTheTrapezoids() {
  CHECK_NEAR(DriveSeconds(100, Run(10, 2, 4)), 2.5 + 10 + 1.25, 1e-9);
  const double peak = std::sqrt(2.0 * 10 * 2 * 4 / 6);
  CHECK_NEAR(DriveSeconds(10, Run(10, 2, 4)), peak / 2 + peak / 4, 1e-9);
  CHECK_NEAR(DriveSeconds(100, Run(10, 2, 4, true, false)), 10 + 1.25, 1e-9);
  CHECK_NEAR(DriveSeconds(100, Run(10, 2, 4, false, true)), 2.5 + 10, 1e-9);
  CHECK_NEAR(DriveSeconds(100, Run(10, 2, 4, true, true)), 10, 1e-9);
  // At speed when it begins, but too short a stretch to stop from it: it goes at what it can stop from.
  CHECK_NEAR(DriveSeconds(5, Run(10, 2, 4, true, false)), std::sqrt(2.0 * 4 * 5) / 4, 1e-9);
  CHECK_NEAR(DriveSeconds(5, Run(10, 2, 4, false, true)), std::sqrt(2.0 * 2 * 5) / 2, 1e-9);
  CHECK(DriveSeconds(0, Run(10, 2, 4)) == 0);
  CHECK(DriveSeconds(-3, Run(10, 2, 4)) == 0);
}

// It covers its stretch in an S: never back, all of it at the end, the share 2x^3 - x^4 of the ramp's
// stretch by the share x of its time, from a stand to its speed with no jolt. Fails if the ramps go back
// to an even gathering (the share at half the ramp would be 0.25).
void ItGathersSpeedInAnS() {
  const DriveRun run = Run(10, 2, 4);
  const double metres = 100;
  const double total = DriveSeconds(metres, run);
  double before = -1;
  for (int i = 0; i <= 400; ++i) {
    const double t = total * i / 400.0;
    const double d = DriveDistanceAt(t, metres, run);
    CHECK(d >= before - 1e-12);
    before = d;
  }
  CHECK_NEAR(DriveDistanceAt(total, metres, run), metres, 1e-9);
  CHECK_NEAR(DriveDistanceAt(total + 5, metres, run), metres, 1e-9);
  CHECK(DriveDistanceAt(-1, metres, run) == 0);
  const double ramp = 10.0 / 2, ramp_metres = 10.0 * 10 / (2 * 2);
  CHECK_NEAR(DriveDistanceAt(ramp, metres, run), ramp_metres, 1e-9);
  CHECK_NEAR(DriveDistanceAt(ramp / 2, metres, run), ramp_metres * (2 * 0.125 - 0.0625), 1e-9);
  const double stop = 10.0 / 4, stop_metres = 10.0 * 10 / (2 * 4);
  CHECK_NEAR(metres - DriveDistanceAt(total - stop / 2, metres, run), stop_metres * (2 * 0.125 - 0.0625), 1e-9);
  // Its speed: none at a stand, its own in the middle, no step anywhere.
  CHECK_NEAR(DriveSpeedAt(0, metres, run), 0, 1e-9);
  CHECK_NEAR(DriveSpeedAt(ramp, metres, run), 10, 1e-9);
  CHECK_NEAR(DriveSpeedAt(total / 2, metres, run), 10, 1e-9);
  CHECK_NEAR(DriveSpeedAt(total, metres, run), 0, 1e-9);
  double was = 0;
  for (int i = 1; i <= 1000; ++i) {
    const double v = DriveSpeedAt(total * i / 1000.0, metres, run);
    CHECK(std::fabs(v - was) <= 1.5 * 4 * total / 1000.0 + 1e-9);   // never more than 1.5 x its rate
    was = v;
  }
  // Rolling: at speed from the first moment.
  CHECK_NEAR(DriveSpeedAt(0, metres, Run(10, 2, 4, true, true)), 10, 1e-9);
  CHECK_NEAR(DriveDistanceAt(3, metres, Run(10, 2, 4, true, true)), 30, 1e-9);
}

// The end of a drive's bar dragged on the timeline sets its speed: the time a speed gives comes back to
// that speed inside the kind's range, and outside it the nearest the kind can do. Fails if SpeedForSeconds
// stops clamping or searches the wrong way.
void TheSpeedForATime() {
  const DriveTiming car = DriveTimingOf(kCar);
  for (const double v : {2.0, 5.0, 8.0, 12.0, 20.0}) {
    Drive drive;
    drive.speed = static_cast<float>(v);
    const double seconds = DriveSeconds(400, RunOf(drive, car));
    CHECK_NEAR(SpeedForSeconds(400, seconds, drive, car), v, 1e-3);
  }
  Drive drive;
  CHECK(SpeedForSeconds(400, 10000, drive, car) == car.slowest);
  CHECK(SpeedForSeconds(4000, 1, drive, car) == car.fastest);
  // A short drive never reaches its top speed: the slowest speed that is as quick as it can be.
  const float quickest = SpeedForSeconds(10, 0.01, drive, car);
  CHECK(quickest < car.fastest && quickest > car.slowest);
  Drive at_top = drive;
  at_top.speed = car.fastest;
  Drive at_quickest = drive;
  at_quickest.speed = quickest;
  CHECK_NEAR(DriveSeconds(10, RunOf(at_quickest, car)), DriveSeconds(10, RunOf(at_top, car)), 1e-4);
  // A rolling drive (a jet's) the same way.
  const DriveTiming jet = DriveTimingOf(kJet);
  Drive flight = NewDrive(jet);
  flight.speed = 150;
  CHECK_NEAR(SpeedForSeconds(3000, DriveSeconds(3000, RunOf(flight, jet)), flight, jet), 150, 1e-2);
}

// --- the path ---

// A vehicle sets off along the way it faces: the lead-in point min(half its length, half the first leg)
// ahead, its height on the way to the first point's; none when that is under 2 cm. Fails if the lead-in
// is left out or laid along another axis.
void ALeadInSetsOffAlongItsFacing() {
  const float length = VehicleSizeOf(kTank).length;
  const WalkPoint from{0, 0, 0};
  std::vector<WalkPoint> path = DrivePath(from, 0, Through(0, {{20, 10, -20}}, 0), length);
  CHECK(path.size() == 2);
  if (path.size() == 2) {
    const double first = std::hypot(20.0, 20.0);
    const double d = std::min(0.5 * length, 0.5 * first);
    CHECK_NEAR(path[0][0], 0, 1e-6);
    CHECK_NEAR(path[0][2], -d, 1e-5);
    CHECK_NEAR(path[0][1], 10 * d / first, 1e-5);
    CHECK(path[1] == (WalkPoint{20, 10, -20}));
  }
  // A short first leg: half of it.
  path = DrivePath(from, 0, Through(0, {{0, 0, -6}}, 0), length);
  CHECK(path.size() == 2 && std::fabs(path[0][2] + 3) < 1e-5f);
  // Facing another way: along it.
  path = DrivePath(from, 1.0f, Through(0, {{-40, 0, -40}}, 0), length);
  CHECK(path.size() == 2);
  if (path.size() == 2) {
    CHECK_NEAR(path[0][0], -std::sin(1.0) * 0.5 * length, 1e-5);
    CHECK_NEAR(path[0][2], -std::cos(1.0) * 0.5 * length, 1e-5);
  }
  // Under 2 cm: none.
  path = DrivePath(from, 0, Through(0, {{0, 0, -0.03f}}, 0), length);
  CHECK(path.size() == 1);
  CHECK(DrivePath(from, 0, Through(0, {}), length).empty());
}

// The heading along a drive turns into each corner over the vehicle's wheelbase, never on the spot: no
// more than 2 degrees for each 0.1 m it goes, round a lead-in corner and round 90 degree turns, at the
// curve a new drive has. Fails if the heading is taken from the path's pieces as a walk's is (the pieces
// of a rounded corner turn 15 degrees in a few tens of centimetres).
void ItTurnsIntoCornersNeverOnTheSpot() {
  for (const std::vector<WalkPoint>& points :
       {std::vector<WalkPoint>{{0, 0, -30}, {30, 0, -30}, {30, 0, 0}}, std::vector<WalkPoint>{{30, 0, -10}, {30, 0, 30}},
        std::vector<WalkPoint>{{-25, 0, -25}, {-50, 0, 0}}}) {
    Item tank = Vehicle(2, kTank, 0, 0, 0, 0);
    tank.drives = {Through(0, points)};
    const DriveTracks tracks = BakeDrives({tank}, 120, DriveWorld{});
    const std::shared_ptr<const DriveTrack> track = TrackOf(tracks, 2);
    CHECK(track != nullptr && !track->poses.empty());
    if (!track || track->poses.empty()) continue;
    double worst = 0;
    for (size_t i = 1; i < track->poses.size(); ++i) {
      const VehiclePose& a = track->poses[i - 1];
      const VehiclePose& b = track->poses[i];
      const double ds = std::hypot(b.position[0] - a.position[0], b.position[2] - a.position[2]);
      const double dh = std::fabs(Wrapped(static_cast<double>(b.heading) - a.heading));
      CHECK(dh <= 2 * kDegree * ds / 0.1 + 1e-4);
      if (ds > 1e-3) worst = std::max(worst, dh / ds);
    }
    CHECK(worst > 0.01);   // it does turn
    // It ends facing along its last leg.
    const WalkPoint& a = points.size() > 1 ? points[points.size() - 2] : WalkPoint{0, 0, 0};
    const WalkPoint& b = points.back();
    const double last = std::atan2(-(b[0] - a[0]), -(b[2] - a[2]));
    CHECK(std::fabs(Wrapped(track->poses.back().heading - last)) < 2 * kDegree);
    CHECK_NEAR(track->poses.back().position[0], b[0], 1e-3);
    CHECK_NEAR(track->poses.back().position[2], b[2], 1e-3);
  }
}

// --- blocks ---

// A vehicle's drives on the timeline: each as long as its run (frames: max(1, ceil(seconds x fps))),
// each setting off where and as the one before left it; settled so that none overlaps the one before,
// and put in by its start. Fails if a block stops chaining from the drive before or the frames formula
// changes.
void BlocksFollowOneAnother() {
  Item tank = Vehicle(2, kTank, 5, 1, 5, 90);   // facing -x
  tank.drives = {Through(10, {{5, 1, -40}, {40, 2, -40}}), Through(30, {{40, 2, 20}})};
  std::vector<DriveBlock> blocks = DriveBlocks(tank, 60);
  CHECK(blocks.size() == 2);
  if (blocks.size() != 2) return;
  const DriveTiming timing = DriveTimingOf(kTank);
  for (size_t i = 0; i < 2; ++i) {
    CHECK(blocks[i].frames == std::max(1, static_cast<int>(std::ceil(blocks[i].seconds * 60 - 1e-9))));
    CHECK_NEAR(blocks[i].seconds, DriveSeconds(blocks[i].metres, RunOf(tank.drives[i], timing)), 1e-9);
  }
  CHECK(blocks[0].from == (WalkPoint{5, 1, 5}));
  CHECK_NEAR(blocks[0].from_heading, 90 * kDegree, 1e-6);
  CHECK(blocks[1].from == (WalkPoint{40, 2, -40}) && blocks[0].to == blocks[1].from);
  CHECK(blocks[1].from_heading == blocks[0].to_heading);
  CHECK(std::fabs(Wrapped(blocks[0].to_heading - (-kPi / 2))) < 2 * kDegree);   // last leg along +x
  CHECK(blocks[0].metres > 45 + 35 - 10 && blocks[0].metres < 45 + 35 + 10);
  // Settled: the second set off before the first ended, so it now sets off where that ends.
  SettleDrives(&tank, 60);
  blocks = DriveBlocks(tank, 60);
  CHECK(tank.drives[0].start == 10 && tank.drives[1].start == 10 + blocks[0].frames);
  // Put in by its start, settled: one placed between the two pushes the second along.
  Drive middle = Through(tank.drives[1].start - 5, {{60, 2, -40}});
  const int at = PlaceDrive(&tank, middle, 60);
  CHECK(at == 1 && tank.drives.size() == 3);
  blocks = DriveBlocks(tank, 60);
  CHECK(blocks.size() == 3 && tank.drives[1].start == blocks[0].start + blocks[0].frames);
  CHECK(tank.drives[2].start == blocks[1].start + blocks[1].frames);
  CHECK(DrivesEnd(blocks) == blocks[2].start + blocks[2].frames);
  CHECK(DriveAt(blocks, blocks[1].start + 0.5) == 1 && DriveAt(blocks, 0) == -1);
  // A drive that shrinks leaves those after it where they are.
  const int third = tank.drives[2].start;
  tank.drives[1].points = {{45, 2, -40}};
  SettleDrives(&tank, 60);
  CHECK(tank.drives[2].start == third);
  // A drive of no points lasts a frame and goes nowhere.
  Item still = Vehicle(3, kCar, 0, 0, 0, 0);
  still.drives = {Through(0, {})};
  const std::vector<DriveBlock> none = DriveBlocks(still, 60);
  CHECK(none.size() == 1 && none[0].frames == 1 && none[0].metres == 0);
  CHECK(PlaceDrive(nullptr, middle, 60) == -1);
}

// --- the ground ---

// The ground is read cast by cast: each looks down from 1.5 m over the higher of the path's own height
// and the ground found last, a miss looks again from 6 m over, and one probe missed between two found is
// their mean. Fails if a miss is not tried again or two misses in a row are made up.
void TheGroundIsReadCastByCast() {
  ProfileWant want;
  want.key = ProfileKey{2, 0, 77};
  want.begins = -1;
  want.step = 1;
  for (int i = 0; i < 8; ++i) want.probes.push_back({static_cast<float>(i - 1), 0.0f, 0.0f});
  ProfileReader reader(want);
  CHECK(reader.key() == want.key && !reader.Done());
  ProfileReader::Cast cast;
  CHECK(reader.NextCast(&cast) && cast.x == -1 && cast.from_y == kProfileOver && cast.depth == kProfileDepth);
  reader.Took(true, 3.0f);
  CHECK(reader.NextCast(&cast) && cast.x == 0 && cast.from_y == 3.0f + kProfileOver);   // over what was found
  reader.Took(false, 0);
  CHECK(reader.NextCast(&cast) && cast.x == 0 && cast.from_y == 3.0f + kProfileRetry);   // again, higher
  reader.Took(true, 4.0f);
  // Probe 2: a miss both times; probe 3 found; probes 4 and 5 missed both times; 6 and 7 found.
  CHECK(reader.NextCast(&cast) && cast.x == 1);
  reader.Took(false, 0);
  reader.Took(false, 0);
  CHECK(reader.NextCast(&cast) && cast.x == 2);
  reader.Took(true, 6.0f);
  for (int i = 0; i < 4; ++i) reader.Took(false, 0);
  reader.Took(true, 1.0f);
  CHECK(!reader.Done());
  reader.Took(true, 1.0f);
  CHECK(reader.Done() && !reader.NextCast(&cast));
  const GroundProfile profile = reader.Profile();
  CHECK(profile.heights.size() == 8 && profile.begins == -1 && profile.step == 1);
  if (profile.heights.size() == 8) {
    CHECK(profile.heights[0] == 3 && profile.heights[1] == 4 && profile.heights[3] == 6);
    CHECK(profile.heights[2] == 5);   // one missed between two: their mean
    CHECK(std::isnan(profile.heights[4]) && std::isnan(profile.heights[5]));
    CHECK_NEAR(ProfileHeight(profile, 0.5), 4.5, 1e-6);   // between readings
    CHECK(std::isnan(ProfileHeight(profile, 3.5)));
  }
  CHECK(std::isnan(ProfileHeight(GroundProfile{}, 1)));
}

GroundProfile ProfileOf(const std::function<float(double)>& height, double from, double to) {
  GroundProfile profile;
  profile.begins = static_cast<float>(from);
  profile.step = 0.25f;
  for (double s = from; s <= to + 1e-9; s += 0.25) profile.heights.push_back(height(s));
  return profile;
}

// It rides over a ditch shorter than itself (on the ground under its front and back) and goes down into
// a wider one; it pitches with a slope, as steep as the slope up to 35 degrees. Fails if RideHeight
// follows the ground under its middle alone, or LandPitch stops clamping.
void ItRidesTheGround() {
  const float length = 9.8f;
  const GroundProfile ditch = ProfileOf([](double s) { return s >= 20 && s <= 23 ? -2.0f : 0.0f; }, -10, 60);
  CHECK_NEAR(RideHeight(ditch, 21.5, length), 0, 1e-6);
  CHECK_NEAR(RideHeight(ditch, 10, length), 0, 1e-6);
  const GroundProfile wide = ProfileOf([](double s) { return s >= 20 && s <= 40 ? -2.0f : 0.0f; }, -10, 60);
  CHECK_NEAR(RideHeight(wide, 30, length), -2, 1e-6);
  const double slope = std::tan(10 * kDegree);
  const GroundProfile hill = ProfileOf([&](double s) { return static_cast<float>(s * slope); }, -10, 60);
  CHECK_NEAR(LandPitch(hill, 20, length), 10 * kDegree, 1e-4);
  CHECK_NEAR(LandPitch(hill, 0, length), 10 * kDegree, 1e-4);   // at its start, the profile behind it
  const GroundProfile down = ProfileOf([&](double s) { return static_cast<float>(-s * slope); }, -10, 60);
  CHECK_NEAR(LandPitch(down, 20, length), -10 * kDegree, 1e-4);
  const GroundProfile cliff = ProfileOf([](double s) { return static_cast<float>(s * std::tan(60 * kDegree)); }, -10, 60);
  CHECK_NEAR(LandPitch(cliff, 20, length), kMostLandPitch, 1e-6);
  CHECK(LandPitch(GroundProfile{}, 1, length) == 0);
  CHECK(std::isnan(RideHeight(GroundProfile{}, 1, length)));
}

// The paths whose ground is wanted: a vehicle on the ground and one in the air (to keep it off the
// ground), not a boat or a gun; none once the world has it; a path that changed is wanted anew. A track
// says whether its ground was read. Fails if ProfilesWanted skips a mover or the key misses a change.
void TheGroundIsWantedForEachPath() {
  Item tank = Vehicle(2, kTank, 0, 0, 0, 0);
  tank.drives = {Through(0, {{0, 0, -40}}), Through(400, {{30, 0, -40}})};
  Item heli = Vehicle(3, kHeli, 50, 0, 0, 0);
  heli.drives = {Through(0, {{50, 30, -60}})};
  Item boat = Vehicle(4, kBoat, -50, 0, 0, 0);
  boat.drives = {Through(0, {{-50, 0, -60}})};
  Item gun = Vehicle(5, kGun, 0, 0, 50, 0);
  gun.drives = {Through(0, {{0, 0, 60}})};
  const std::vector<Item> items = {tank, heli, boat, gun};
  const std::vector<ProfileWant> wanted = ProfilesWanted(items, 60, DriveWorld{});
  CHECK(wanted.size() == 3);
  for (const ProfileWant& want : wanted) {
    CHECK(want.key.item == 2 || want.key.item == 3);
    CHECK(want.probes.size() >= 40);
    CHECK(want.step <= kProfileStep + 1e-6f && want.step > 0.5f);
    CHECK(want.begins < 0);   // from behind where it sets off
    // A flight looks down from well over its way (a roof it would fly into is found), and a miss under it
    // is nothing near; a vehicle on the ground looks from just over it, and again from higher.
    if (want.key.item == 3) CHECK(want.over == kAirLookOver && want.retry == 0);
    if (want.key.item == 2) CHECK(want.over == kProfileOver && want.retry == kProfileRetry);
  }
  CHECK(TrackOf(BakeDrives(items, 60, DriveWorld{}), 2) && !TrackOf(BakeDrives(items, 60, DriveWorld{}), 2)->profiled);
  const DriveWorld world = WorldOver(items, 60, Flat);
  CHECK(world.profiles.size() == 3 && ProfilesWanted(items, 60, world).empty());
  const DriveTracks baked = BakeDrives(items, 60, world);
  CHECK(baked.profiled);
  for (const int item : {2, 3, 4}) CHECK(TrackOf(baked, item) && TrackOf(baked, item)->profiled);
  // The first drive's path changed: it, and the second (it sets off where the first ends), are wanted.
  Item moved = tank;
  moved.drives[0].points[0][0] = 5;
  const std::vector<ProfileWant> again = ProfilesWanted({moved, heli, boat, gun}, 60, world);
  CHECK(again.size() == 2);
  // The same path at another start is the same ground.
  Item later = tank;
  later.drives[0].start = 50;
  later.drives[1].start = 500;
  CHECK(ProfilesWanted({later, heli, boat, gun}, 60, world).empty());
}

// A tank driven over a hill rides it, pitched with it; before the ground is read it keeps to its points'
// heights. Fails if the bake stops reading the profile for ground vehicles.
void ATankRidesTheHill() {
  const GroundFn hill = [](float x, float) { return x > 20 && x < 60 ? 8.0f * std::sin((x - 20) / 40.0f * 3.14159265f) : 0.0f; };
  Item tank = Vehicle(2, kTank, 0, 0, 0, -90);   // facing +x
  tank.drives = {Through(0, {{80, 0, 0}})};
  const DriveWorld world = WorldOver({tank}, 60, hill);
  const std::shared_ptr<const DriveTrack> track = TrackOf(BakeDrives({tank}, 60, world), 2);
  CHECK(track && track->profiled && !track->poses.empty());
  if (!track || track->poses.empty()) return;
  bool climbed = false, pitched_up = false, pitched_down = false;
  for (const VehiclePose& pose : track->poses) {
    const float ground = hill(pose.position[0], pose.position[2]);
    CHECK(pose.position[1] >= ground + kVehicleRest - 0.05f);   // never in the ground
    if (pose.position[0] > 35 && pose.position[0] < 45) climbed = climbed || pose.position[1] > 7.0f;
    pitched_up = pitched_up || pose.pitch > 10 * kDegree;
    pitched_down = pitched_down || pose.pitch < -10 * kDegree;
    CHECK(std::fabs(pose.bank) < 1e-6f);
    CHECK(std::fabs(pose.pitch) <= kMostLandPitch + 1e-6f);
  }
  CHECK(climbed && pitched_up && pitched_down);
  CHECK_NEAR(track->poses.back().position[1], kVehicleRest, 1e-3);
  // Unread: on its points' heights, level.
  const std::shared_ptr<const DriveTrack> blind = TrackOf(BakeDrives({tank}, 60, DriveWorld{}), 2);
  CHECK(blind && !blind->profiled);
  if (blind) {
    for (const VehiclePose& pose : blind->poses) CHECK(std::fabs(pose.position[1] - kVehicleRest) < 1e-4f && pose.pitch == 0);
  }
}

// --- the air ---

// A flight flies its points' heights but never lower than 2 m over the ground read under it (after it
// has lifted off its mark: it rises into that over its first stretch, from where it stood), and climbs
// before a cliff in its way rather than jumping at it. Fails if the floor is not kept, is put in at once
// (a jump off the mark), or follows the ground's steps.
void AFlightKeepsOffTheGround() {
  const GroundFn hill = [](float, float z) { return z < -40 && z > -80 ? 15.0f : 0.0f; };
  Item heli = Vehicle(2, kHeli, 0, 0, 0, 0);
  heli.drives = {Through(0, {{0, 10, -60}, {0, 10, -120}})};
  const DriveWorld world = WorldOver({heli}, 60, hill);
  const std::shared_ptr<const DriveTrack> track = TrackOf(BakeDrives({heli}, 60, world), 2);
  CHECK(track && !track->poses.empty());
  if (!track || track->poses.empty()) return;
  CHECK_NEAR(track->poses[0].position[1], kVehicleRest, 1e-5);   // on its mark
  const float length = VehicleSizeOf(kHeli).length;
  double travelled = 0;
  for (size_t i = 1; i < track->poses.size(); ++i) {
    const VehiclePose& a = track->poses[i - 1];
    const VehiclePose& p = track->poses[i];
    travelled += std::hypot(p.position[0] - a.position[0], p.position[2] - a.position[2]);
    CHECK(std::fabs(p.position[1] - a.position[1]) < 0.5f);   // no jump
    if (travelled > length) CHECK(p.position[1] >= hill(p.position[0], p.position[2]) + kAirClearance + kVehicleRest - 1e-3f);
  }
  CHECK(track->poses.back().position[1] > 9.9f && track->poses.back().position[1] < 10.5f);
  CHECK(track->flies);   // the keeper holds it every few milliseconds (core/vehicle_keeper.h HoldWayOf)
  Item tank = Vehicle(3, kTank, 30, 0, 0, 0);
  tank.drives = {Through(0, {{30, 0, -60}})};
  const std::shared_ptr<const DriveTrack> ground = TrackOf(BakeDrives({tank}, 60, WorldOver({tank}, 60, hill)), 3);
  CHECK(ground && !ground->flies);
}

// A helicopter banks into a turn (its right side down in a turn to the right) and leans nose down as it
// gathers speed; a jet banks too, each never past its kind's most. A vehicle on the ground never banks.
// With tilt off every vehicle is upright. Fails if the bank's sign is turned round or its cap is lost.
void ItBanksIntoATurn() {
  const auto most = [](const std::string& kit, const std::vector<WalkPoint>& points, float* bank, float* least,
                       float* lean, bool tilt) {
    Item item = Vehicle(2, kit, 0, 50, 0, 0);   // facing -z, in the air
    item.drives = {Through(0, points)};
    DriveWorld world;
    world.tilt = tilt;
    const std::shared_ptr<const DriveTrack> track = TrackOf(BakeDrives({item}, 60, world), 2);
    *bank = 0, *least = 0, *lean = 0;
    if (!track) return std::shared_ptr<const DriveTrack>();
    for (const VehiclePose& pose : track->poses) {
      *bank = std::max(*bank, pose.bank);
      *least = std::min(*least, pose.bank);
      *lean = std::min(*lean, pose.pitch);
    }
    return track;
  };
  float bank = 0, least = 0, lean = 0;
  // To the right: -z, then +x.
  const std::vector<WalkPoint> right = {{0, 50, -150}, {150, 50, -150}};
  const std::vector<WalkPoint> left = {{0, 50, -150}, {-150, 50, -150}};
  most(kHeli, right, &bank, &least, &lean, true);
  CHECK(bank > 5 * kDegree && least > -1 * kDegree);
  CHECK(bank <= 30 * kDegree + 1e-5);
  CHECK(lean < -5 * kDegree && lean >= -30 * kDegree - 1e-5);   // nose down as it gathers speed
  most(kHeli, left, &bank, &least, &lean, true);
  CHECK(least < -5 * kDegree && bank < 1 * kDegree);
  // A jet's turn at its speed is a hard one: banked to its most, never past.
  Item jet = Vehicle(2, kJet, 0, 300, 0, 0);
  jet.drives = {Through(0, {{0, 300, -600}, {600, 300, -600}})};
  jet.drives[0].rolling_start = jet.drives[0].rolling_end = true;
  const std::shared_ptr<const DriveTrack> flown = TrackOf(BakeDrives({jet}, 60, DriveWorld{}), 2);
  CHECK(flown);
  if (flown) {
    float jet_bank = 0;
    for (const VehiclePose& pose : flown->poses) jet_bank = std::max(jet_bank, pose.bank);
    CHECK(jet_bank > 30 * kDegree && jet_bank <= 60 * kDegree + 1e-5);
  }
  // A car on the ground never banks.
  Item car = Vehicle(2, kCar, 0, 0, 0, 0);
  car.drives = {Through(0, {{0, 0, -60}, {60, 0, -60}})};
  const std::shared_ptr<const DriveTrack> driven = TrackOf(BakeDrives({car}, 60, DriveWorld{}), 2);
  CHECK(driven);
  if (driven) {
    for (const VehiclePose& pose : driven->poses) CHECK(pose.bank == 0);
  }
  // Tilt off: upright, its rotation exactly the turn of its heading.
  const std::shared_ptr<const DriveTrack> upright = most(kHeli, right, &bank, &least, &lean, false);
  CHECK(upright && bank == 0 && least == 0 && lean == 0);
  if (upright) {
    for (const VehiclePose& pose : upright->poses) {
      float turn[4];
      HeadingRotation(pose.heading, turn);
      for (int i = 0; i < 4; ++i) CHECK(pose.rotation[i] == turn[i]);
    }
  }
}

void AHelicopterLeansWithHorizontalTravel() {
  const auto pitch = [](float speed, const WalkPoint& end) {
    Item item = Vehicle(2, kHeli, 0, 50, 0, 0);
    item.drives = {Through(0, {end})};
    auto& flight = item.drives.front();
    flight.rolling_start = flight.rolling_end = true;
    flight.speed = speed;
    const auto track = TrackOf(BakeDrives({item}, 60, DriveWorld{}), item.id);
    CHECK(track && !track->poses.empty());
    return track && !track->poses.empty() ? track->poses[track->poses.size() / 2].pitch : 0.0f;
  };
  const float level = pitch(20.0f, {0, 50, -120});
  const float slow = pitch(10.0f, {0, 50, -120});
  const float steep = pitch(20.0f, {0, 210, -120});
  CHECK_NEAR(level, -14 * kDegree, 1e-4);
  CHECK(slow < 0 && slow > level / 2);
  CHECK(steep > level / 2 && steep < slow);
  CHECK_NEAR(pitch(20.0f, {0, 170, 0}), 0, 1e-6);
}

void AHelicopterDoesNotStartByFlyingAwayFromItsRoute() {
  Item item = Vehicle(2, kHeli, 0, 50, 0, 180);   // placed pointing away from the first waypoint
  item.drives = {Through(0, {{0, 60, -120}, {40, 60, -160}})};
  item.drives[0].rolling_start = true;
  const auto track = TrackOf(BakeDrives({item}, 60, DriveWorld{}), item.id);
  CHECK(track && track->poses.size() > 30);
  if (!track || track->poses.size() <= 30) return;
  CHECK_NEAR(TrackAt(*track, 0).heading, 0, 1e-4);
  CHECK(TrackAt(*track, 0).pitch < -5 * kDegree);
  for (int f = 1; f <= 30; ++f) {
    const auto pose = TrackAt(*track, f);
    CHECK(pose.position[2] < 0 && std::fabs(pose.heading) < 0.05);
    CHECK(std::fabs(pose.bank) < 0.05);
  }
}

// A rolling jet held below the surface was repeatedly destroyed during the pre-roll.
void BuriedFlightStart() {
  const GroundFn field = [](float, float) { return 198.9584f; };
  Item jet = Vehicle(8, kJet, 0, 197.66325f, 0, 0);
  jet.drives = {Through(419, {{0, 314, -60}, {0, 320, -240}})};
  jet.drives[0].rolling_start = jet.drives[0].rolling_end = true;
  const auto raw = TrackOf(BakeDrives({jet}, 60, DriveWorld{}), 8);
  const auto track = TrackOf(BakeDrives({jet}, 60, WorldOver({jet}, 60, field)), 8);
  CHECK(track && raw);
  if (!track || !raw) return;
  const float start = TrackAt(*track, 419).position[1];
  CHECK(start >= field(0, 0) + kAirClearance);
  for (int f = 0; f < 419; ++f) CHECK_NEAR(TrackAt(*track, f).position[1], start, 1e-5);
  CHECK(TrackAt(*track, 420).position[1] >= start - 0.01f);
  CHECK_NEAR(TrackAt(*raw, 0).position[1], jet.position[1] + kVehicleRest, 1e-4);
  CHECK_NEAR(TrackAt(*track, 450).position[1], TrackAt(*raw, 450).position[1], 1e-4);
  jet.position[1] = field(0, 0);
  const auto valid = TrackOf(BakeDrives({jet}, 60, WorldOver({jet}, 60, field)), 8);
  CHECK(valid && std::fabs(TrackAt(*valid, 0).position[1] - field(0, 0) - kVehicleRest) < 1e-4);
}

// A jet climbs nose up and dives nose down along its path; a boat keeps level on its points. Fails if a
// jet pitches with its speed (as a helicopter leans) or a boat pitches at all.
void AJetPitchesWithItsClimb() {
  Item jet = Vehicle(2, kJet, 0, 100, 0, 0);
  jet.drives = {Through(0, {{0, 100, -400}, {0, 300, -800}, {0, 300, -1600}})};
  jet.drives[0].rolling_start = jet.drives[0].rolling_end = true;
  const std::shared_ptr<const DriveTrack> track = TrackOf(BakeDrives({jet}, 60, DriveWorld{}), 2);
  CHECK(track);
  if (track) {
    float up = 0;
    for (const VehiclePose& pose : track->poses) up = std::max(up, pose.pitch);
    CHECK(up > 15 * kDegree && up <= kMostAirPitch + 1e-5f);
  }
  Item boat = Vehicle(3, kBoat, 0, 0, 0, 0);
  boat.drives = {Through(0, {{0, 0, -50}, {0, 2, -100}})};
  const std::shared_ptr<const DriveTrack> sailed = TrackOf(BakeDrives({boat}, 60, DriveWorld{}), 3);
  CHECK(sailed && !sailed->poses.empty());
  if (sailed && !sailed->poses.empty()) {
    for (const VehiclePose& pose : sailed->poses) CHECK(pose.pitch == 0 && pose.bank == 0);
    CHECK_NEAR(sailed->poses.back().position[1], 2 + kVehicleRest, 1e-4);
  }
}

// --- the track ---

// The pose at a part of a frame: the position straight between, the rotation the short way round (q and
// -q are one turn), held at either end. Fails if TrackAt stops clamping or turns the long way.
void TheTrackBetweenFrames() {
  DriveTrack track;
  VehiclePose a;
  a.position[0] = 0;
  a.heading = 0.2f;
  VehicleAttitude(0.2f, 0, 0, a.rotation);
  VehiclePose b;
  b.position[0] = 2;
  b.position[1] = 1;
  b.heading = 0.4f;
  VehicleAttitude(0.4f, 0, 0, b.rotation);
  for (float& q : b.rotation) q = -q;   // the same turn, the other sign
  track.poses = {a, b};
  const VehiclePose half = TrackAt(track, 0.5);
  CHECK_NEAR(half.position[0], 1, 1e-6);
  CHECK_NEAR(half.position[1], 0.5, 1e-6);
  CHECK_NEAR(half.heading, 0.3, 1e-6);
  CHECK_NEAR(HeadingOfAttitude(half.rotation), 0.3, 1e-4);
  const double length = std::sqrt(half.rotation[0] * half.rotation[0] + half.rotation[1] * half.rotation[1] +
                                   half.rotation[2] * half.rotation[2] + half.rotation[3] * half.rotation[3]);
  CHECK_NEAR(length, 1, 1e-5);
  CHECK(TrackAt(track, -4).position[0] == 0 && TrackAt(track, 99).position[0] == 2);
  CHECK(TrackAt(track, 1).position[0] == 2);
  // Headings either side of a half turn go the short way.
  track.poses[0].heading = 3.1f;
  track.poses[1].heading = -3.1f;
  CHECK(std::fabs(Wrapped(TrackAt(track, 0.5).heading - kPi)) < 1e-4);
  CHECK(TrackAt(DriveTrack{}, 3).position[0] == 0);
}

// Before its first drive a vehicle stands on its mark (its rest over it, turned to its heading); after its
// last, where it ended. A vehicle without drives, and a gun, has no track. Fails if the track starts at
// the first drive instead of frame 0.
void BeforeItsDriveItStandsOnItsMark() {
  Item tank = Vehicle(2, kTank, 3, 1, -2, 30);
  tank.drives = {Through(100, {{3, 1, -40}})};
  const DriveTracks tracks = BakeDrives({tank}, 60, DriveWorld{});
  const std::shared_ptr<const DriveTrack> track = TrackOf(tracks, 2);
  CHECK(track && track->moves_from == 100 && track->fps == 60 && track->clash.frame == -1);
  if (!track || track->poses.size() <= 100) return;
  float turn[4];
  VehicleTurn(MarkHeading(tank), turn);
  for (size_t f = 0; f <= 100; ++f) {
    const VehiclePose& pose = track->poses[f];
    CHECK(pose.position[0] == 3 && pose.position[1] == 1 + kVehicleRest && pose.position[2] == -2);
    for (int i = 0; i < 4; ++i) CHECK(pose.rotation[i] == turn[i]);
  }
  const std::vector<DriveBlock> blocks = DriveBlocks(tank, 60);
  CHECK(track->poses.size() == static_cast<size_t>(DrivesEnd(blocks)) + 1);
  CHECK_NEAR(track->poses.back().position[2], -40, 1e-3);
  CHECK_NEAR(TrackAt(*track, 1e6).position[2], -40, 1e-3);
  Item parked = Vehicle(3, kCar, 20, 0, 0, 0);
  Item gun = Vehicle(4, kGun, 40, 0, 0, 0);
  gun.drives = {Through(0, {{40, 0, -10}})};
  const DriveTracks others = BakeDrives({parked, gun}, 60, DriveWorld{});
  CHECK(!TrackOf(others, 3) && !TrackOf(others, 4) && others.by_item.empty() && others.clashes.empty());
}

// A drive recorded by hand (Drive::take) is the track: where and as the take went, played from where the
// vehicle stands when it begins. Fails if the bake ignores a drive's take.
void ATakeDrivesTheTrack() {
  Item car = Vehicle(2, kCar, 10, 0, 0, 0);
  Drive drive;
  drive.start = 30;
  drive.name = "Drive 1";
  BodyKey a;
  a.place = {100, 0, 100};
  a.heading = 1.0f;
  BodyKey b;
  b.seconds = 1.0f;
  b.place = {100, 0, 90};
  b.heading = 1.0f;
  BodyKey c;
  c.seconds = 2.0f;
  c.place = {108, 0, 84};
  c.heading = 0.3f;
  drive.take = {a, b, c};
  car.drives = {drive};
  const std::vector<DriveBlock> blocks = DriveBlocks(car, 60);
  CHECK(blocks.size() == 1 && blocks[0].frames == 120 && blocks[0].seconds == 2.0);
  const std::shared_ptr<const DriveTrack> track = TrackOf(BakeDrives({car}, 60, DriveWorld{}), 2);
  CHECK(track && track->poses.size() == 151);
  if (!track || track->poses.size() != 151) return;
  const WalkPoint from{10, 0, 0};
  for (const int f : {30, 60, 90, 120, 150}) {
    const OnPath on = TakeAt(drive.take, from, 0.0f, (f - 30) / 60.0);
    CHECK_NEAR(track->poses[static_cast<size_t>(f)].position[0], on.position[0], 1e-3);
    CHECK_NEAR(track->poses[static_cast<size_t>(f)].position[2], on.position[2], 1e-3);
    CHECK(std::fabs(Wrapped(track->poses[static_cast<size_t>(f)].heading - on.heading)) < 1e-4);
  }
  CHECK_NEAR(blocks[0].metres, TakeMetres(drive.take, 2.0), 1e-9);
}

// --- vehicles meeting ---

// Two cars whose drives cross at the same moment: the later item holds where it was last clear, and says
// for whom and from when; the earlier goes on; at no frame do they meet. With the ids the other way round,
// the other holds. Fails if a mover is not checked against the others.
void TwoMoversNeverMeet() {
  for (const bool swapped : {false, true}) {
    Item east = Vehicle(swapped ? 3 : 2, kCar, -40, 0, 0, -90);   // facing +x
    east.drives = {Through(0, {{40, 0, 0}})};
    Item north = Vehicle(swapped ? 2 : 3, kCar, 0, 0, 40, 0);     // facing -z
    north.drives = {Through(0, {{0, 0, -40}})};
    const DriveTracks tracks = BakeDrives({east, north}, 60, DriveWorld{});
    const std::shared_ptr<const DriveTrack> e = TrackOf(tracks, east.id);
    const std::shared_ptr<const DriveTrack> n = TrackOf(tracks, north.id);
    CHECK(e && n && !e->poses.empty() && !n->poses.empty());
    if (!e || !n || e->poses.empty() || n->poses.empty()) continue;
    const std::shared_ptr<const DriveTrack>& later = swapped ? e : n;
    const std::shared_ptr<const DriveTrack>& earlier = swapped ? n : e;
    CHECK(earlier->clash.frame == -1);
    CHECK(later->clash.frame > 0 && later->clash.blocker == (swapped ? north.id : east.id) && !later->clash.still);
    CHECK(tracks.clashes.size() == 1 && tracks.clashes[0].item == later->item);
    const VehicleSize size = VehicleSizeOf(kCar);
    const size_t frames = std::max(e->poses.size(), n->poses.size());
    for (size_t f = 0; f < frames; ++f) CHECK(!Meet(PoseAt(*e, f), size, PoseAt(*n, f), size));
    // It holds still from the clash on.
    for (size_t f = static_cast<size_t>(std::max(1, later->clash.frame)); f < later->poses.size(); ++f) {
      CHECK(later->poses[f].position[0] == later->poses[f - 1].position[0]);
      CHECK(later->poses[f].position[2] == later->poses[f - 1].position[2]);
    }
    // The earlier one reaches its end.
    CHECK_NEAR(earlier->poses.back().position[0], swapped ? 0 : 40, 1e-3);
  }
}

// A vehicle that stands still in a mover's way (no drives, or a gun), or the person's own soldier, holds
// the mover where it was last clear. Fails if still vehicles or the person's soldier are left out.
void SomethingStillInTheWayHoldsIt() {
  Item car = Vehicle(2, kCar, 0, 0, 0, 0);
  car.drives = {Through(0, {{0, 0, -80}})};
  Item tank = Vehicle(3, kTank, 0, 0, -40, 90);   // across its way
  const DriveTracks tracks = BakeDrives({car, tank}, 60, DriveWorld{});
  const std::shared_ptr<const DriveTrack> track = TrackOf(tracks, 2);
  CHECK(track && track->clash.blocker == 3 && track->clash.frame > 0);
  if (track) {
    const float mark[3] = {0, kVehicleRest, -40};
    for (const VehiclePose& pose : track->poses) {
      CHECK(!VehiclesOverlap(pose.position, pose.heading, VehicleSizeOf(kCar), mark, MarkHeading(tank),
                             VehicleSizeOf(kTank)));
    }
    CHECK(track->poses.back().position[2] > -40 + 3);
  }
  // The person's own soldier on the way.
  DriveWorld world;
  world.has_own = true;
  const float raw[3] = {0.3f, 0.2f, -30.4f};
  OwnSoldierSpot(raw, world.own);
  CHECK(world.own[0] == 0 && world.own[1] == 0 && world.own[2] == -30);
  const std::shared_ptr<const DriveTrack> stopped = TrackOf(BakeDrives({car}, 60, world), 2);
  CHECK(stopped && stopped->clash.blocker == kOwnSoldier && stopped->clash.frame > 0);
  if (stopped) {
    for (const VehiclePose& pose : stopped->poses) {
      CHECK(!OnVehicleFootprint(world.own, pose.position, pose.heading, VehicleSizeOf(kCar), kOwnSoldierRadius));
    }
  }
  // Far above it (a helicopter over the soldier), nothing holds it.
  world.own[1] = -50;
  const std::shared_ptr<const DriveTrack> free = TrackOf(BakeDrives({car}, 60, world), 2);
  CHECK(free && free->clash.frame == -1);
}

// A mover already inside something where its first drive sets off goes nowhere: it has no track (it
// stands on its mark as any still vehicle does, and the keeper's ClearVehicleSpots decides between them),
// and the clash says so. One that waits on it then may be held in turn. Fails if a clash at the first
// sample gives a track held at once instead.
void AClashAtOnceStaysOnItsMark() {
  Item car = Vehicle(2, kCar, 0, 0, 0, 0);
  car.drives = {Through(30, {{0, 0, -60}})};
  Item tank = Vehicle(3, kTank, 2, 0, 1, 0);   // its mark overlaps the car's
  DriveTracks tracks = BakeDrives({car, tank}, 60, DriveWorld{});
  CHECK(!TrackOf(tracks, 2) && tracks.clashes.size() == 1);
  if (tracks.clashes.size() == 1) {
    CHECK(tracks.clashes[0].item == 2 && tracks.clashes[0].still && tracks.clashes[0].blocker == 3 &&
          tracks.clashes[0].frame == 30);
  }
  // Two movers whose marks overlap: both stay.
  tank.drives = {Through(0, {{2, 0, 60}})};
  tracks = BakeDrives({car, tank}, 60, DriveWorld{});
  CHECK(!TrackOf(tracks, 2) && !TrackOf(tracks, 3) && tracks.clashes.size() == 2);
  for (const DriveClash& clash : tracks.clashes) CHECK(clash.still);
}

// An actor of the film in a mover's way is told of, not a reason to hold. Fails if actors hold movers or
// are not looked at.
void AnActorInTheWayIsOnlyToldOf() {
  Item car = Vehicle(2, kCar, 0, 0, 0, 0);
  car.drives = {Through(0, {{0, 0, -60}})};
  Item actor;
  actor.id = 7;
  actor.kind = ItemKind::Actor;
  actor.marked = true;
  actor.position[2] = -30;
  Item away = actor;
  away.id = 8;
  away.position[0] = 30;
  const DriveTracks tracks = BakeDrives({car, actor, away}, 60, DriveWorld{});
  const std::shared_ptr<const DriveTrack> track = TrackOf(tracks, 2);
  CHECK(track && track->clash.frame == -1);
  CHECK(tracks.warnings.size() == 1);
  if (tracks.warnings.size() == 1) {
    CHECK(tracks.warnings[0].item == 2 && tracks.warnings[0].actor == 7 && tracks.warnings[0].frame > 0);
  }
  if (track) CHECK_NEAR(track->poses.back().position[2], -60, 1e-3);
}

// The same film and world bake the same tracks. Fails if the bake reads anything but its inputs.
void TheBakeIsTheSameEveryTime() {
  Item a = Vehicle(2, kCar, -40, 0, 0, -90);
  a.drives = {Through(0, {{40, 0, 0}})};
  Item b = Vehicle(3, kHeli, 0, 0, 40, 0);
  b.drives = {Through(10, {{0, 20, -40}, {30, 20, -60}})};
  const DriveWorld world = WorldOver({a, b}, 60, Flat);
  const DriveTracks one = BakeDrives({a, b}, 60, world);
  const DriveTracks two = BakeDrives({a, b}, 60, world);
  CHECK(one.by_item.size() == 2 && two.by_item.size() == 2);
  for (const auto& [item, track] : one.by_item) {
    const std::shared_ptr<const DriveTrack> other = TrackOf(two, item);
    CHECK(other && other->poses.size() == track->poses.size());
    if (!other || other->poses.size() != track->poses.size()) continue;
    for (size_t f = 0; f < track->poses.size(); ++f) {
      for (int i = 0; i < 3; ++i) CHECK(track->poses[f].position[i] == other->poses[f].position[i]);
      for (int i = 0; i < 4; ++i) CHECK(track->poses[f].rotation[i] == other->poses[f].rotation[i]);
    }
  }
}

// The baker the director and the editor share: the same film and world give the same tracks without a
// bake; an edit that touches no drive (a camera's lens) bakes nothing; an edit of one vehicle's drive
// gives that vehicle a new track and keeps the other's (the same object, so its keeper sees no change); a
// new world bakes again but keeps every track that came out the same. Fails if the bakery hands out new
// tracks for poses that did not change.
void TheBakeryKeepsWhatDidNotChange() {
  Film film;
  film.fps = 60;
  Shot shot;
  shot.id = 1;
  shot.length = 2000;
  Item camera;
  camera.id = 1;
  camera.kind = ItemKind::Camera;
  Item a = Vehicle(2, kCar, -40, 0, 0, -90);
  a.drives = {Through(0, {{-10, 0, 0}})};
  Item b = Vehicle(3, kTank, 0, 0, 40, 0);
  b.drives = {Through(10, {{0, 0, 20}})};
  shot.items = {camera, a, b};
  film.shots = {shot};
  Document doc(film);
  DriveBakery bakery;
  DriveWorld world;
  world.serial = 5;
  const std::shared_ptr<const DriveTracks> first = bakery.Get(doc, world);
  CHECK(first && first->by_item.size() == 2 && bakery.bakes() == 1);
  CHECK(bakery.Get(doc, world) == first && bakery.bakes() == 1);
  doc.EditItem(1, "Change focal length")->focal_mm = 50;
  CHECK(bakery.Get(doc, world) == first && bakery.bakes() == 1);
  doc.EditItem(2, "Move a drive's point")->drives[0].points[0][0] = -5;
  const std::shared_ptr<const DriveTracks> second = bakery.Get(doc, world);
  CHECK(second != first && bakery.bakes() == 2);
  CHECK(TrackOf(*second, 2) != TrackOf(*first, 2));
  CHECK(TrackOf(*second, 3) == TrackOf(*first, 3));
  world.serial = 6;
  const std::shared_ptr<const DriveTracks> third = bakery.Get(doc, world);
  CHECK(bakery.bakes() == 3 && TrackOf(*third, 2) == TrackOf(*second, 2) && TrackOf(*third, 3) == TrackOf(*second, 3));
  // Tilt off is a new world too: new tracks only where a pose changed (a tank on flat ground never tilts).
  world.tilt = false;
  const std::shared_ptr<const DriveTracks> upright = bakery.Get(doc, world);
  CHECK(bakery.bakes() == 4 && TrackOf(*upright, 3) == TrackOf(*third, 3));
  // A vehicle's drive removed: no track; undone: one again.
  doc.EditItem(2, "Remove a drive")->drives.clear();
  CHECK(!TrackOf(*bakery.Get(doc, world), 2));
  CHECK(doc.Undo() && TrackOf(*bakery.Get(doc, world), 2));
}

// --- the property: whatever the scene, the keeper's places never overlap ---

uint32_t Next(uint32_t* seed) {
  *seed = *seed * 1664525u + 1013904223u;
  return *seed >> 8;
}
float Between(uint32_t* seed, float low, float high) {
  return low + (high - low) * static_cast<float>(Next(seed) % 100000) / 100000.0f;
}

// 200 scenes of two to five vehicles of every kind but the jet, at random marks and headings, with up to
// two drives each through random points, sometimes the person's soldier among them, baked at 30 frames a
// second. At every frame the keeper's places (ClearVehicleSpots over the movers at their poses and the
// still vehicles on their marks, each pass given the last's) give every mover its pose and never two
// vehicles that overlap; no mover ever stands on the person's soldier; and one held stays held.
void NoSceneEverHasTwoVehiclesInOnePlace() {
  const std::string kinds[] = {kTank, kCar, kHeli, kBoat, kGun, kDrone, kCar};
  uint32_t seed = 20261209;
  int held = 0, stayed = 0, moved = 0;
  for (int scene = 0; scene < 200; ++scene) {
    std::vector<Item> items;
    const int count = 2 + static_cast<int>(Next(&seed) % 4);
    for (int v = 0; v < count; ++v) {
      const std::string& kit = kinds[Next(&seed) % 7];
      const bool air = MoverOf(kit) == VehicleMover::Air;
      Item item = Vehicle(10 + v, kit, Between(&seed, -40, 40), 0, Between(&seed, -40, 40), Between(&seed, -180, 180));
      const int drives = static_cast<int>(Next(&seed) % 3);
      int start = static_cast<int>(Next(&seed) % 60);
      for (int d = 0; d < drives; ++d) {
        std::vector<WalkPoint> points;
        const int many = 1 + static_cast<int>(Next(&seed) % 3);
        for (int p = 0; p < many; ++p) {
          points.push_back({Between(&seed, -50, 50), air ? Between(&seed, 0, 12) : 0.0f, Between(&seed, -50, 50)});
        }
        item.drives.push_back(Through(start, points));
        start += 150 + static_cast<int>(Next(&seed) % 120);
      }
      SettleDrives(&item, 30);
      items.push_back(item);
    }
    DriveWorld world;
    world.has_own = Next(&seed) % 3 == 0;
    const float raw[3] = {Between(&seed, -40, 40), 0, Between(&seed, -40, 40)};
    OwnSoldierSpot(raw, world.own);
    const DriveTracks tracks = BakeDrives(items, 30, world);
    size_t frames = 1;
    for (const auto& [item, track] : tracks.by_item) frames = std::max(frames, track->poses.size());
    std::vector<VehicleSpot> given;
    for (size_t f = 0; f < frames; ++f) {
      std::vector<VehicleSpot> wanted;
      for (const Item& item : items) {
        VehicleSpot spot;
        spot.item = item.id;
        spot.size = VehicleSizeOf(item.kit);
        const std::shared_ptr<const DriveTrack> track = TrackOf(tracks, item.id);
        if (track) {
          const VehiclePose& pose = PoseAt(*track, f);
          for (int i = 0; i < 3; ++i) spot.position[i] = pose.position[i];
          spot.heading = pose.heading;
          spot.moving = true;
          if (world.has_own) {
            CHECK(!(OnVehicleFootprint(world.own, pose.position, pose.heading, spot.size, kOwnSoldierRadius) &&
                    std::fabs(pose.position[1] - kVehicleRest - world.own[1]) <= kVehicleApartInHeight));
          }
        } else {
          for (int i = 0; i < 3; ++i) spot.position[i] = item.position[i];
          spot.position[1] += kVehicleRest;
          spot.heading = MarkHeading(item);
        }
        wanted.push_back(spot);
      }
      std::vector<VehicleWait> waiting;
      const std::vector<VehicleSpot> out = ClearVehicleSpots(wanted, given, &waiting);
      for (const VehicleSpot& spot : wanted) {
        if (!spot.moving) continue;
        bool there = false;
        for (const VehicleSpot& o : out) there = there || (o.item == spot.item && o.position[0] == spot.position[0] &&
                                                           o.position[2] == spot.position[2]);
        CHECK(there);
      }
      for (size_t i = 0; i < out.size(); ++i) {
        for (size_t j = i + 1; j < out.size(); ++j) {
          CHECK(!VehiclesOverlap(out[i].position, out[i].heading, out[i].size, out[j].position, out[j].heading, out[j].size));
        }
      }
      given = out;
    }
    for (const auto& [item, track] : tracks.by_item) {
      if (track->clash.frame < 0) {
        ++moved;
        continue;
      }
      ++held;
      for (size_t f = static_cast<size_t>(std::max(1, track->clash.frame)); f < track->poses.size(); ++f) {
        CHECK(track->poses[f].position[0] == track->poses[f - 1].position[0] &&
              track->poses[f].position[2] == track->poses[f - 1].position[2]);
      }
    }
    for (const DriveClash& clash : tracks.clashes) stayed += clash.still ? 1 : 0;
  }
  // The scenes did put vehicles in each other's way, and most still went.
  CHECK(held > 5 && moved > 50);
  CHECK(stayed > 0);
}

// --- the picture ---

// A point of a flight is put over the ground the pointer is on, at the height asked. Fails if AirPointAt
// puts it on the ground or along the line of sight at that height.
void AFlightsPointIsOverTheGroundUnderThePointer() {
  CameraView view;
  view.position[0] = 0;
  view.position[1] = 20;
  view.position[2] = 0;
  view.pitch = -0.6f;
  view.fov = 60;
  float ground[3], point[3];
  CHECK(GroundAt(view, 16.0f / 9.0f, 0.5f, 0.6f, 2.0f, 500, ground));
  CHECK(AirPointAt(view, 16.0f / 9.0f, 0.5f, 0.6f, 2.0f, 30.0f, 500, point));
  CHECK(point[0] == ground[0] && point[2] == ground[2] && point[1] == 32.0f);
  // Near the horizon, past what it may reach; and in the sky.
  CHECK(!AirPointAt(view, 16.0f / 9.0f, 0.5f, 0.0f, 2.0f, 30.0f, 100, point));
  view.pitch = 0.3f;
  CHECK(!AirPointAt(view, 16.0f / 9.0f, 0.5f, 0.5f, 2.0f, 30.0f, 500, point));
}

}  // namespace

// How fast a vehicle goes along its track, and turns, at the film's rate: what the game's physics is given
// while it glides so that it rolls its wheels and tracks (live 2026-12-10: a Marauder given 5 m/s turned its
// wheels at 7 rad/s). Fails if the rate is not applied, the span of the difference is wrong, the turn's sign
// is the other way, or q and -q (one turn) read as a turn half round.
void TheTrackSaysHowFastItGoes() {
  auto near = [](float a, float b) { return std::fabs(a - b) < 1e-3f; };
  DriveTrack track;
  for (int f = 0; f <= 100; ++f) {
    VehiclePose p;
    p.position[0] = 0.1f * f;
    p.position[1] = 5;
    p.position[2] = -0.05f * f;
    const float a = 0.01f * f;
    p.rotation[1] = std::sin(a / 2);
    p.rotation[3] = std::cos(a / 2);
    track.poses.push_back(p);
  }
  float v[3], w[3];
  TrackMotion(track, 50, 60, v, w);
  CHECK(near(v[0], 6) && near(v[1], 0) && near(v[2], -3));
  CHECK(near(w[0], 0) && near(w[1], 0.6f) && near(w[2], 0));
  TrackMotion(track, 50.25, 30, v, w);   // between frames, the film at half the rate
  CHECK(near(v[0], 3) && near(w[1], 0.3f));
  TrackMotion(track, 50, -60, v, w);     // scrubbing backwards: reversed linear & angular velocity
  CHECK(near(v[0], -6) && near(v[1], 0) && near(v[2], 3));
  CHECK(near(w[0], 0) && near(w[1], -0.6f) && near(w[2], 0));
  TrackMotion(track, 50, 0, v, w);       // the film stands: it goes nowhere
  CHECK(v[0] == 0 && v[2] == 0 && w[1] == 0);
  TrackMotion(track, 100, 60, v, w);     // at the end of its track it stands
  CHECK(v[0] == 0 && w[1] == 0);
  TrackMotion(track, 99.75, 60, v, w);   // near the end: over what is left of the track
  CHECK(near(v[0], 6) && near(w[1], 0.6f));
  TrackMotion(track, 0.25, 60, v, w);    // near the start: the same
  CHECK(near(v[0], 6));
  TrackMotion(track, -3, 60, v, w);
  CHECK(v[0] == 0 && w[1] == 0);
  for (size_t i = 0; i < track.poses.size(); i += 2) {
    for (float& q : track.poses[i].rotation) q = -q;   // the same turns, every other one written as -q
  }
  TrackMotion(track, 50.5, 60, v, w);
  CHECK(near(w[1], 0.6f) && near(w[0], 0) && near(w[2], 0));
  TrackMotion(DriveTrack{}, 3, 60, v, w);
  CHECK(v[0] == 0 && w[1] == 0);
}

// Front-wheel steering along a curve: positive turning left, negative turning right, zero on a straight line
// or when stopped, clamped to [-1, 1], independent of playback speed.
void TheTrackSteersIntoCorners() {
  // Straight drive north (-z): zero steering everywhere.
  Item straight = Vehicle(2, kCar, 0, 0, 0, 0);
  straight.drives = {Through(0, {{0, 0, -40}})};
  const std::shared_ptr<const DriveTrack> st = TrackOf(BakeDrives({straight}, 60, DriveWorld{}), 2);
  CHECK(st && !st->poses.empty());
  if (st) {
    for (size_t f = 0; f < st->poses.size(); f += 10) {
      CHECK(std::fabs(TrackSteering(*st, static_cast<double>(f), 3.5f)) < 1e-4f);
    }
  }
  // Circular arc of radius R = 10 m turning left (counter-clockwise, heading increasing).
  DriveTrack left_arc;
  left_arc.fps = 60;
  const double R = 10.0, speed = 6.0;
  for (int f = 0; f <= 120; ++f) {
    const double s = speed * f / 60.0;
    const double theta = s / R;
    VehiclePose p;
    p.position[0] = static_cast<float>(R * (std::cos(theta) - 1.0));
    p.position[2] = static_cast<float>(-R * std::sin(theta));
    p.heading = static_cast<float>(theta);
    left_arc.poses.push_back(p);
  }
  const float expected_left = static_cast<float>(std::atan(3.5 / R) / kMaxSteerRadians);
  CHECK(std::fabs(TrackSteering(left_arc, 60.0, 3.5f) - expected_left) < 0.02f);
  CHECK(TrackSteering(left_arc, -1.0, 3.5f) == 0.0f);
  CHECK(TrackSteering(left_arc, 120.0, 3.5f) == 0.0f);
  // Mirror to a right turn (clockwise, heading decreasing): negative steering of equal magnitude.
  DriveTrack right_arc = left_arc;
  for (VehiclePose& p : right_arc.poses) {
    p.position[0] = -p.position[0];
    p.heading = -p.heading;
  }
  CHECK(std::fabs(TrackSteering(right_arc, 60.0, 3.5f) + expected_left) < 0.02f);
  // Tight turn (radius 2 m): clamped to +1.0.
  DriveTrack tight;
  tight.fps = 60;
  for (int f = 0; f <= 60; ++f) {
    const double theta = (4.0 * f / 60.0) / 2.0;
    VehiclePose p;
    p.position[0] = static_cast<float>(2.0 * (std::cos(theta) - 1.0));
    p.position[2] = static_cast<float>(-2.0 * std::sin(theta));
    p.heading = static_cast<float>(theta);
    tight.poses.push_back(p);
  }
  CHECK(TrackSteering(tight, 30.0, 3.5f) == 1.0f);
  CHECK(TrackSteering(DriveTrack{}, 0.0, 3.5f) == 0.0f);
  // Frostbite MotionMachine "SteeringAngle" uses the opposite sign (-1 left, +1 right).
  CHECK(MachineSteeringAngle(1.0f) == -1.0f);
  CHECK(MachineSteeringAngle(-0.75f) == 0.75f);
  CHECK(MachineSteeringAngle(0.0f) == 0.0f);
  CHECK(MachineSteeringAngle(2.0f) == -1.0f);
  CHECK(MachineSteeringAngle(-2.0f) == 1.0f);
}

// World-space velocity converts to vehicle-local (+Z forward, +X left, +Y up) across all four headings,
// pitched slopes, and negated quaternions (-q).
void WorldVelocityTurnsIntoVehicleLocal() {
  const auto near = [](float a, float b) { return std::fabs(a - b) < 1e-4f; };
  constexpr float kHalfPi = 1.57079632679f;
  constexpr float kFullPi = 3.14159265359f;
  struct Case {
    float heading;
    float world[3];
    float want[3];
  };
  const Case cases[] = {
      {0.0f, {0, 0, -5}, {0, 0, 5}},          // facing -Z, driving forward -> local +Z
      {kHalfPi, {-5, 0, 0}, {0, 0, 5}},       // facing -X, driving forward -> local +Z
      {kFullPi, {0, 0, 5}, {0, 0, 5}},        // facing +Z, driving forward -> local +Z
      {-kHalfPi, {5, 0, 0}, {0, 0, 5}},       // facing +X, driving forward -> local +Z
      {kHalfPi, {5, 0, 0}, {0, 0, -5}},       // facing -X, reversing -> local -Z
      {0.0f, {-2, 3, -5}, {2, 3, 5}},         // facing -Z, drifting left (-X) and climbing (+Y)
  };
  for (const Case& c : cases) {
    float q[4], local[3];
    VehicleAttitude(c.heading, 0.0f, 0.0f, q);
    WorldToVehicleLocal(q, c.world, local);
    CHECK(near(local[0], c.want[0]) && near(local[1], c.want[1]) && near(local[2], c.want[2]));
    const float mq[4] = {-q[0], -q[1], -q[2], -q[3]};
    WorldToVehicleLocal(mq, c.world, local);
    CHECK(near(local[0], c.want[0]) && near(local[1], c.want[1]) && near(local[2], c.want[2]));
  }
  // Climbing a slope pitched nose-up: forward velocity along the slope maps purely to local +Z.
  float q[4], local[3];
  const float pitch = 0.25f;
  VehicleAttitude(kHalfPi, pitch, 0.0f, q);
  const float slope_vel[3] = {-5.0f * std::cos(pitch), 5.0f * std::sin(pitch), 0.0f};
  WorldToVehicleLocal(q, slope_vel, local);
  CHECK(near(local[0], 0.0f) && near(local[1], 0.0f) && near(local[2], 5.0f));
}

int main() {
  SpinAndBlastFollowTheFilm();
  OnlyVisibleWalksAndSurfaceDrivesNeedMotion();
  EachKindHasItsTiming();
  ItsTimeIsTheTrapezoids();
  ItGathersSpeedInAnS();
  TheSpeedForATime();
  ALeadInSetsOffAlongItsFacing();
  ItTurnsIntoCornersNeverOnTheSpot();
  BlocksFollowOneAnother();
  TheGroundIsReadCastByCast();
  ItRidesTheGround();
  TheGroundIsWantedForEachPath();
  ATankRidesTheHill();
  AFlightKeepsOffTheGround();
  ItBanksIntoATurn();
  AHelicopterLeansWithHorizontalTravel();
  AHelicopterDoesNotStartByFlyingAwayFromItsRoute();
  AJetPitchesWithItsClimb();
  BuriedFlightStart();
  TheTrackBetweenFrames();
  TheTrackSaysHowFastItGoes();
  TheTrackSteersIntoCorners();
  WorldVelocityTurnsIntoVehicleLocal();
  BeforeItsDriveItStandsOnItsMark();
  ATakeDrivesTheTrack();
  TwoMoversNeverMeet();
  SomethingStillInTheWayHoldsIt();
  AClashAtOnceStaysOnItsMark();
  AnActorInTheWayIsOnlyToldOf();
  TheBakeIsTheSameEveryTime();
  TheBakeryKeepsWhatDidNotChange();
  NoSceneEverHasTwoVehiclesInOnePlace();
  AFlightsPointIsOverTheGroundUnderThePointer();
  return test::Finish("drive_plan_tests");
}
