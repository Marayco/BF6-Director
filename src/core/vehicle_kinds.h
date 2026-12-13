#pragma once

// The kinds of vehicle the director offers, from the paths of the game's vehicle records (plugin/
// vehicles.h): "Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/CombatGround/
// Vehicle_Abrams_Team_SP" is the M1 Abrams in its Team version. The picker shows them in tabs, each
// tab's models with their versions under them.
//
// And how the keeper holds one: where its origin goes, the transform its spawner makes it at, and
// when it has gone far enough from its place to be put back.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace bf6d {

struct DriveTrack;   // core/drive_plan.h

enum class VehicleGroup { Tanks, Helicopters, Jets, Cars, Guns, Other };
inline constexpr int kVehicleGroups = 6;
const char* VehicleGroupTitle(VehicleGroup group);   // "Helicopters"
const char* VehicleGroupTab(VehicleGroup group);     // "Helis": short enough for a tab

struct VehicleKind {
  uint32_t id = 0;            // its key in the game's catalog: what a spawner is given
  std::string path;
  std::string model;          // "Abrams"
  std::string title;          // "M1 Abrams"
  std::string version;        // "Team", "Player, no turret"; "Standard" for the plain one
  VehicleGroup group = VehicleGroup::Other;
  int preview = -1;           // its preview cell in FrameInput::vehicle_previews (core/portrait.h); -1 when none
};

// The kind a record's path names. False for a path that is not a vehicle of the campaign's own (the
// multiplayer game's kits share the catalog: not offered, never tried).
bool ParseVehicleKind(const std::string& path, VehicleKind* out);
// "M1 Abrams" for its plain version, "M1 Abrams (Team)" for another; a path that does not parse
// gives its last part.
std::string VehicleLabel(const std::string& path);

struct VehicleModel {
  std::string model;
  std::string title;
  VehicleGroup group = VehicleGroup::Other;
  std::vector<VehicleKind> versions;   // the plain one first, then by name
};
// The models of `group` among `kinds`, by title. A kind listed twice (one key) is shown once.
std::vector<VehicleModel> ModelsOf(const std::vector<VehicleKind>& kinds, VehicleGroup group);

// How a kind goes on a drive (core/drive_plan.h): on the ground (it rides the ground's profile and
// pitches with it), on the water (it keeps to its points' height), in the air (it flies at its points'
// heights and leans and banks), or not at all (a gun stays where it is put). By its group (tanks and cars
// on the ground, helicopters and jets in the air, guns fixed, the rest on the water), but for the models
// the director knows to go otherwise (the RHIB on the water and the drone in the air, both "Other"). A
// path that does not parse is driven on the ground.
enum class VehicleMover { Ground, Water, Air, Fixed };
const char* VehicleMoverName(VehicleMover mover);   // "ground", "water", "air", "fixed"
VehicleMover MoverOf(const VehicleKind& kind);
VehicleMover MoverOf(const std::string& path);

// The kind `words` names, for a command: its path, its key ("0x5A1B2C3D"), or words of its model,
// title and version, apart at ':' ("abrams", "abrams:team", "black hawk:enemy"), each found in it
// without regard to case. Words that name a model give its plain version, else its shortest. The
// index into `kinds`; -1 for none.
int FindVehicleKind(const std::vector<VehicleKind>& kinds, const std::string& words);
// A name for a new vehicle of the film: `title`, then "title 2", "title 3"... past those `taken`.
std::string NewVehicleName(const std::vector<std::string>& taken, const std::string& title);

// How much ground a vehicle covers, in metres: its length (front to back, the gun and the rotors
// included) and its width (a helicopter's turning rotor). Published figures of the real vehicles,
// not read from the game; a model not known by its group's typical size. A guide for the ring in the
// picture and for keeping two of the film's vehicles out of each other (live 2026-12-09: an F-16 made
// across a Marauder blew up, and the blast set the yard on fire).
struct VehicleSize {
  float length = 0;
  float width = 0;
};
VehicleSize VehicleSizeOf(const std::string& path);
// Its four corners on the ground (x z, front left, front right, back right, back left), around the
// middle at `position`, turned to `heading` (radians).
void VehicleFootprint(const float position[3], float heading, VehicleSize size, float corners[8]);
// Whether two vehicles' ground would come within `clearance` metres of each other. Ones far apart in
// height (a helicopter over a tank, a car on a bridge) do not meet.
inline constexpr float kVehicleClearance = 0.5f;
inline constexpr float kVehicleApartInHeight = 4.0f;
bool VehiclesOverlap(const float a[3], float a_heading, VehicleSize a_size, const float b[3], float b_heading,
                     VehicleSize b_size, float clearance = kVehicleClearance);
// Whether the point (x z) on the ground is on the vehicle's ground, `margin` metres around it.
bool OnVehicleFootprint(const float point[3], const float position[3], float heading, VehicleSize size, float margin);

// The places the keeper is given for the film's vehicles. Each where the film has it, unless that is
// inside another's: then where it was given last (`given`; that place was clear), else nowhere yet.
// The vehicles that did not move keep their places first, so the one dragged into another is the one
// that waits; and where each of the others that moved was given last counts as taken until the next
// pass (it stands there until the keeper moves it), so one that already waits never takes the place
// of one that was dragged. `waiting` gets each that is not where the film has it, with the item it
// would meet.
//
// A vehicle on a drive (`moving`, at its track's pose for this moment) is always given its place and
// counts as standing there for the others: the bake of the drives (core/drive_plan.h BakeDrives) keeps a
// mover clear of every still vehicle's place and of the other movers, so a still one in its way can only
// be one dragged there, and that one waits.
struct VehicleSpot {
  int item = 0;
  float position[3] = {0, 0, 0};
  float heading = 0;   // radians
  VehicleSize size;
  bool moving = false;
};
struct VehicleWait {
  int item = 0;
  int inside = 0;      // the item it would stand inside
  bool held = false;   // it stays at the place it was given last; false: not made until it is clear
};
std::vector<VehicleSpot> ClearVehicleSpots(const std::vector<VehicleSpot>& wanted, const std::vector<VehicleSpot>& given,
                                           std::vector<VehicleWait>* waiting);

// How near the line of sight from `origin` along `direction` (of length 1; only ahead of the origin)
// comes to the upright from `base` up to `height` metres: a vehicle seen at its roof is as near the
// pointer as one seen at its wheels. `along`: how far along the line that is.
float DistanceToUpright(const float origin[3], const float direction[3], const float base[3], float height, float* along);

// Where a vehicle's origin rests above the ground it stands on (measured live 2026-12-09: 0.07 to
// 0.1 m for an Abrams, a CV90 and a UH-60 settled by the game).
inline constexpr float kVehicleRest = 0.08f;

// The place a spawner makes a vehicle at: a 64-byte transform as the game keeps one (rows left, up,
// forward, then the position, each four floats), turned to `heading` (radians, forward (-sin h, 0,
// -cos h), as an actor's).
void VehiclePlace(const float position[3], float heading, float out[16]);
// The turn its motion machine keeps (x y z w), as an actor's (core/cast HeadingRotation).
void VehicleTurn(float heading, float out[4]);
// The same turn leaning on a drive (x y z w): `heading` as VehicleTurn's, then its nose up by `pitch` and
// its right side down by `bank` (radians). Its local axes are left, up and forward (+Z): it looks along
// (-sin h cos p, sin p, -cos h cos p). Exactly VehicleTurn's at no pitch and no bank.
void VehicleAttitude(float heading, float pitch, float bank, float out[4]);
// The heading of a turn, upright or leaning (q and -q alike): the way its nose points along the ground,
// whatever it pitches and banks; straight up or down, the way its left side gives. For an upright turn,
// core/cast HeadingOfRotation's.
float HeadingOfAttitude(const float q[4]);

// Whether a vehicle that stands at `place` turned by `turn` (x y z w) must be put back where the film
// has it (`wanted`, `heading`). Its height is the ground's: physics settles it on what is under its
// wheels or tracks, which over uneven ground lifts it (an Abrams rested 0.34 m over its wish, live
// 2026-12-09), so it is put back only when it is more than kVehicleHeight below the wish (it sank or
// fell) or more than kVehicleThrown above it; along the ground kVehicleAlong, and kVehicleTurned of a
// turn. The heading is read through any tilt (HeadingOfAttitude): one the ground or a drive leans is not
// put back for it.
inline constexpr float kVehicleAlong = 0.02f;
inline constexpr float kVehicleHeight = 0.3f;
inline constexpr float kVehicleThrown = 2.0f;
inline constexpr float kVehicleTurned = 0.0175f;   // radians: a degree
bool VehicleStrayed(const float wanted[3], float heading, const float place[3], const float turn[4]);

// Seconds until a vehicle is put back again, after `unsettled` puts in a row that did not keep it
// (something the keeper cannot win against: a wall, a helicopter wished in the air that falls). The
// first second at kVehiclePutEvery, then once a second, so a lost fight never runs at full rate.
inline constexpr double kVehiclePutEvery = 0.05;
inline constexpr unsigned kVehicleUnsettledPuts = 20;
double VehiclePutPause(unsigned unsettled);
// How the keeper counts a fight: the puts in a row go back to 0 only once the vehicle has stood on its
// place for kVehicleSettledSeconds. One that falls again right after each put (a helicopter made in
// the air, live 2026-12-09: on its place for a moment after each put, so the count began again each
// time and 52 puts in 5 s went on for ever) keeps counting, and its fight ends (VehicleStuck).
inline constexpr double kVehicleSettledSeconds = 0.5;
unsigned VehicleUnsettledAfter(unsigned unsettled, bool strayed, double placed_for);

// A vehicle wished more than kVehicleAirborne over the ground under it (a helicopter, a jet in the
// air) is made on that ground and lifted once it has stood there kVehicleSettleSeconds. One made in
// the air falls at once, and a put lifts it only to fall again; one that settled first and is then put
// up hovers (live 2026-12-09, a UH-60 12 m up: settled 1.5 s or 3 s, 1 put and held; 0.5 s, it fell).
// False while the ground under it is not known (NaN).
inline constexpr float kVehicleAirborne = 1.0f;
inline constexpr double kVehicleSettleSeconds = 2.0;
bool VehicleAirborne(float wish_height, float ground_height);

// Whether a vehicle put back `unsettled` times in a row, and never left near its place, is to be taken
// away until the film moves it or makes it again, so that it does not fly about the level. Seen live
// 2026-12-09: a Marauder thrown 35 m and then 191 m by each put. That was NOT the container it was
// wished into, as first thought, but the level: a spawn the level hears of is boarded by its crew and
// flown off by its spline follower (vehicles.cpp, Quiet), which a slot write does not overcome. Three
// of the slow puts after the fast ones.
inline constexpr unsigned kVehicleStuckPuts = kVehicleUnsettledPuts + 3;
bool VehicleStuck(unsigned unsettled);

// Whether a vehicle made `age` seconds ago may be taken away. The game goes on setting a new vehicle up
// for a while after its spawn returns; one taken away before that is done leaves work behind that
// later touches what was torn down. Seen 2026-12-09 on the quiet path: the game died 1 to 4 s after a
// vehicle 26 to 430 ms old was taken away (three times: pids 5044, 3808, 11672), and a skeleton of a
// vehicle taken away 26 ms after it was made was updated 115 ms later with its body gone. Since this
// rule, about 250 taken away at two seconds or more did no harm: 4 of them still had a skeleton
// update arrive after the body was gone, which the physics guard's gate skipped (physics_guard.h).
// (The first crash, pid 3280, followed a 4.3 s old one with three of the level's soldiers aboard,
// before the quiet make kept crews out.) A removal asked earlier waits (vehicles.cpp).
inline constexpr double kVehicleMatureSeconds = 2.0;
bool VehicleMayGo(double age);

// After a lost fight, whether the place the game holds it at is near enough to the film's to leave it
// there: along the ground within kVehicleGiveWay, turned within kVehicleGiveWayTurn, not sunk. A tank
// put against a crate was pushed off it 0.3 m and tilted, a Marauder put half into a container 3.1 m
// (live 2026-12-09): each then stands still where the game holds it instead of jumping back into the
// obstacle once a second. Further off (it rolled away, something shoved it), it is put back.
inline constexpr float kVehicleGiveWay = 5.0f;
inline constexpr float kVehicleGiveWayTurn = 0.785f;   // radians: 45 degrees
bool VehicleWithinGiveWay(const float wanted[3], float heading, const float place[3], const float turn[4]);

// What the keeper says of how a vehicle holds, worked out afresh at each pass from what it sees there,
// so that no note outlives what it tells of (a give-way note once stayed on a vehicle thrown far off).
// Empty while it stands where the film has it, or while a fight to put it back is young. `strayed`
// is VehicleStrayed; `gave_way`, that it is left where the game holds it, near (VehicleWithinGiveWay
// after kVehicleUnsettledPuts); `unsettled`, the puts in a row; `off`, metres along the ground.
std::string VehicleHoldNote(bool strayed, bool gave_way, unsigned unsettled, float off);

// A level's spline follower (table 0x1486237F8): the state at +0x130, and whether one is to be paused
// for the film. Only a running one can be (a pause sent while it jumps does not hold), whoever paused
// it before: the level may start one again that the keeper paused.
inline constexpr uint32_t kFollowerIdle = 0, kFollowerJumping = 1, kFollowerRunning = 2, kFollowerPaused = 3,
                          kFollowerStopped = 4;
bool FollowerToPause(uint32_t state);

// A vehicle of the film's, as the director hands it to the keeper (plugin/vehicles.h).
struct VehicleWish {
  int item = 0;
  uint32_t kind = 0;               // VehicleKind::id
  float position[3] = {0, 0, 0};   // where its origin goes: the ground under it + kVehicleRest
  float heading = 0;               // radians, as an actor's (forward is (-sin h, 0, -cos h))
  uint32_t take = 0;               // a new number: the one made is taken away and another made (a wreck replaced)
  // Its drives' track (core/drive_plan.h), none for one that stands on its mark: the keeper moves it along
  // the track on the film's clock. `position` and `heading` stay its mark.
  std::shared_ptr<const DriveTrack> track;
  // Wanted a wreck now (an Explode cue the film has passed, core/vehicle_cue.h): the keeper sends the game's
  // Destroy once the vehicle is made, and stops holding it; wished whole again, it takes the wreck away
  // and makes a new vehicle.
  bool wrecked = false;
  // Seconds past the Explode cue when paused (negative when whole or not seeking), and whether the film
  // is currently playing/exporting (so the explosion runs freely rather than freezing at wreck_age).
  double wreck_age = -1.0;
  bool hold_live = false;   // paused at the last frame submitted by rolling playback
  bool settling_walk = false;  // a walking actor is still behind that frame
  int burst_frame = -1;  // last frame a vehicle follows its path before becoming a wreck
  bool playing = false;
  // Its engine runs (Item::engine; core/vehicle_engine.h): a helicopter's rotors turn while it stands, and
  // run down when it is switched off.
  bool engine = true;
};
// Whether two lists of wishes ask the same of the keeper, item by item: anything that differs, the take
// and the track (the same object, not the same poses: the bake hands out a new one only when they
// changed) included, is a new wish for it to act on.
bool SameVehicleWishes(const std::vector<VehicleWish>& a, const std::vector<VehicleWish>& b);

}  // namespace bf6d
