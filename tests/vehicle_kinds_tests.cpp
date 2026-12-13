#include "core/vehicle_kinds.h"

#include <cmath>
#include <string>
#include <vector>

#include "check.h"
#include "core/cast.h"
#include "core/drive_plan.h"

#define CHECK_EQ(a, b) CHECK((a) == (b))

using namespace bf6d;

namespace {

const std::string kRoot = "Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/";

VehicleKind Parsed(const std::string& path, uint32_t id = 1) {
  VehicleKind kind;
  CHECK(ParseVehicleKind(path, &kind));
  kind.id = id;
  return kind;
}

// A campaign record names its model and version; the model gives the tab, not the game's folder.
void ARecordNamesItsModelAndVersion() {
  const VehicleKind abrams = Parsed(kRoot + "CombatGround/Vehicle_Abrams_Team_SP");
  CHECK_EQ(abrams.model, "Abrams");
  CHECK_EQ(abrams.title, "M1 Abrams");
  CHECK_EQ(abrams.version, "Team");
  CHECK(abrams.group == VehicleGroup::Tanks);
  CHECK_EQ(Parsed(kRoot + "CombatGround/Vehicle_Abrams_SP").version, "Standard");
  // The Beast is a car, though the game keeps it among its exotics with the boat.
  CHECK(Parsed(kRoot + "Exotics/Vehicle_TheBeast_SP").group == VehicleGroup::Cars);
  CHECK(Parsed(kRoot + "Exotics/Vehicle_RHIB_SP").group == VehicleGroup::Other);
  CHECK(Parsed(kRoot + "TransportAir/Vehicle_UH60_Enemy_SP").group == VehicleGroup::Helicopters);
  CHECK(Parsed(kRoot + "Planes/Vehicle_JAS39_Enemy_SP").group == VehicleGroup::Jets);
  CHECK(Parsed(kRoot + "Stationary/Vehicle_BGM-71TOW_Squad_SP").group == VehicleGroup::Guns);
  CHECK(Parsed(kRoot + "Vehicle_Drone_SP").group == VehicleGroup::Other);
}

// Words after "_SP" belong to the version too; mission tags are left out.
void AVersionReadsInWords() {
  CHECK_EQ(Parsed(kRoot + "CombatGround/Vehicle_Abrams_Player_SP_M07_NoTurret").version, "Player, no turret");
  CHECK_EQ(Parsed(kRoot + "CombatAir/Vehicle_AH6M_Team_M05_Cine_SP").version, "Team, cinematic");
  CHECK_EQ(Parsed(kRoot + "CombatGround/Vehicle_Bradley_M03_Escort_PersistentWreck_SP").version, "Escort, wreck");
  CHECK_EQ(Parsed(kRoot + "TransportGround/Vehicle_Marauder_Enemy_SP_LightsOn").version, "Enemy, lights on");
  CHECK_EQ(Parsed(kRoot + "TransportGround/Vehicle_Vector_Player_Exotic_CarChase_SP").version, "Player, car chase");
  CHECK_EQ(Parsed(kRoot + "CombatAir/Vehicle_Eurocopter_NightRaid_Enemy_SP").version, "Night raid, Enemy");
}

// The multiplayer game's kits share the catalog and are not offered; nor is anything else.
void OnlyTheCampaignsVehiclesAreOffered() {
  VehicleKind kind;
  CHECK(!ParseVehicleKind("Game/GlacierMP/Kits/Vehicle_Coalition_Tank_MBT", &kind));
  CHECK(!ParseVehicleKind("Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Assault_M01", &kind));
  CHECK(!ParseVehicleKind(kRoot + "CombatGround/NotAVehicle", &kind));
  CHECK(!ParseVehicleKind(kRoot + "CombatGround/Vehicle_", &kind));
  CHECK(!ParseVehicleKind("", &kind));
}

// An unknown model keeps its own name and goes by the game's folder.
void AnUnknownModelGoesByItsFolder() {
  const VehicleKind kind = Parsed(kRoot + "TransportGround/Vehicle_Humvee_Team_SP");
  CHECK_EQ(kind.title, "Humvee");
  CHECK(kind.group == VehicleGroup::Cars);
}

void ALabelSaysModelAndVersion() {
  CHECK_EQ(VehicleLabel(kRoot + "CombatGround/Vehicle_Abrams_SP"), "M1 Abrams");
  CHECK_EQ(VehicleLabel(kRoot + "TransportAir/Vehicle_UH60_Team_Prologue_SP"), "UH-60 Black Hawk (Team, Prologue)");
  CHECK_EQ(VehicleLabel("Game/GlacierMP/Kits/Vehicle_Coalition_Tank_MBT"), "Vehicle_Coalition_Tank_MBT");
}

// A tab lists its models by title, each with its plain version first; a kind listed twice is shown once.
void ATabListsItsModelsWithTheirVersions() {
  const std::vector<VehicleKind> kinds = {
      Parsed(kRoot + "CombatGround/Vehicle_CV90_Enemy_SP", 1),
      Parsed(kRoot + "CombatGround/Vehicle_Abrams_Team_SP", 2),
      Parsed(kRoot + "CombatGround/Vehicle_Abrams_SP", 3),
      Parsed(kRoot + "CombatGround/Vehicle_Abrams_SP", 3),
      Parsed(kRoot + "CombatGround/Vehicle_CV90_SP", 4),
      Parsed(kRoot + "TransportAir/Vehicle_UH60_SP", 5),
  };
  const std::vector<VehicleModel> tanks = ModelsOf(kinds, VehicleGroup::Tanks);
  CHECK_EQ(tanks.size(), 2u);
  if (tanks.size() != 2) return;
  CHECK_EQ(tanks[0].title, "CV90");
  CHECK_EQ(tanks[1].title, "M1 Abrams");
  CHECK_EQ(tanks[1].versions.size(), 2u);
  CHECK_EQ(tanks[1].versions[0].version, "Standard");
  CHECK_EQ(tanks[1].versions[1].version, "Team");
  CHECK_EQ(tanks[0].versions[0].version, "Standard");
  CHECK_EQ(ModelsOf(kinds, VehicleGroup::Helicopters).size(), 1u);
  CHECK(ModelsOf(kinds, VehicleGroup::Jets).empty());
}

// Each tab has a title and a short name.
void EveryGroupHasNames() {
  for (int i = 0; i < kVehicleGroups; ++i) {
    const VehicleGroup group = static_cast<VehicleGroup>(i);
    CHECK(std::string(VehicleGroupTitle(group)).size() > 0);
    CHECK(std::string(VehicleGroupTab(group)).size() <= 6);
  }
}

bool Near(float a, float b, float within = 1e-5f) { return std::fabs(a - b) <= within; }

// The spawner's transform faces the heading as an actor does (left, up, forward, position), and its
// turn is the one the keeper writes (measured live: the rows veh_trial.py wrote made it so).
void ThePlaceFacesTheHeading() {
  const float at[3] = {1, 2, 3};
  for (const float h : {0.0f, 0.7f, 1.5707964f, -2.5f}) {
    float m[16];
    VehiclePlace(at, h, m);
    CHECK(Near(m[8], -std::sin(h)) && Near(m[9], 0) && Near(m[10], -std::cos(h)));   // forward
    CHECK(Near(m[0], -std::cos(h)) && Near(m[2], std::sin(h)));                      // left
    CHECK(Near(m[5], 1));
    CHECK(Near(m[12], 1) && Near(m[13], 2) && Near(m[14], 3) && Near(m[15], 1));
    // left = up x forward (h = 0: forward -z, left -x).
    const float lx = m[5] * m[10] - m[6] * m[9], lz = m[4] * m[9] - m[5] * m[8];
    CHECK(Near(lx, m[0]) && Near(lz, m[2]));
    float q[4];
    VehicleTurn(h, q);
    CHECK(Near(HeadingApart(HeadingOfRotation(q), h), 0, 1e-4f));
  }
}

// It is put back when it has gone along the ground or turned, not when physics settles it.
void ItIsPutBackOnlyWhenItStrayed() {
  const float wanted[3] = {10, 5, -3};
  const float h = 0.5f;
  float q[4];
  VehicleTurn(h, q);
  const float there[3] = {10, 5, -3};
  CHECK(!VehicleStrayed(wanted, h, there, q));
  const float settled[3] = {10.005f, 4.8f, -3.004f};   // the ground under it is a little lower
  CHECK(!VehicleStrayed(wanted, h, settled, q));
  const float sunk[3] = {10, 4.6f, -3};
  CHECK(VehicleStrayed(wanted, h, sunk, q));
  const float pushed[3] = {10.03f, 5, -3};
  CHECK(VehicleStrayed(wanted, h, pushed, q));
  float turned[4];
  VehicleTurn(h + 0.03f, turned);
  CHECK(VehicleStrayed(wanted, h, there, turned));
  VehicleTurn(h + 0.01f, turned);
  CHECK(!VehicleStrayed(wanted, h, there, turned));
  const float nothing[4] = {0, 0, 0, 0};
  CHECK(VehicleStrayed(wanted, h, there, nothing));
  const float lost[3] = {std::nanf(""), 5, -3};
  CHECK(VehicleStrayed(wanted, h, lost, q));
}

// Its height over uneven ground is the ground's (live 2026-12-09: an M1 Abrams wished 0.08 m over
// the floor under its middle came to rest 0.34 m higher on its tracks, and the keeper put it back
// 70 times a second for as long as it stood there). Only a vehicle that sank or fell, or one thrown
// up, is put back.
void UnevenGroundLiftsAVehicleWithoutAFight() {
  const float wanted[3] = {-958, 199.18f, 163};
  const float h = 3.927f;
  float q[4];
  VehicleTurn(h, q);
  const float on_its_tracks[3] = {-958.005f, 199.52f, 162.99f};
  CHECK(!VehicleStrayed(wanted, h, on_its_tracks, q));
  const float on_a_kerb[3] = {-958, 200.6f, 163};
  CHECK(!VehicleStrayed(wanted, h, on_a_kerb, q));
  const float thrown[3] = {-958, 199.18f + kVehicleThrown + 0.1f, 163};
  CHECK(VehicleStrayed(wanted, h, thrown, q));
  const float fallen[3] = {-958, 199.18f - kVehicleHeight - 0.05f, 163};
  CHECK(VehicleStrayed(wanted, h, fallen, q));
  // A helicopter wished in the air that dropped to the ground is put back up.
  const float hover[3] = {-958, 212, 163};
  const float dropped[3] = {-958, 199.2f, 163};
  CHECK(VehicleStrayed(hover, h, dropped, q));
}

// A vehicle's ground: the real vehicle's size, its corners turned with it.
void AVehicleCoversItsGround() {
  const std::string root = "Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/";
  const VehicleSize tank = VehicleSizeOf(root + "CombatGround/Vehicle_Abrams_Team_SP");
  CHECK(Near(tank.length, 9.8f) && Near(tank.width, 3.7f));
  const VehicleSize heli = VehicleSizeOf(root + "TransportAir/Vehicle_UH60_Enemy_SP");
  CHECK(heli.length > 19 && heli.width > 16);   // the rotor
  const VehicleSize unknown = VehicleSizeOf(root + "CombatGround/Vehicle_T90_Enemy_SP");
  CHECK(unknown.length > 7 && unknown.width > 3);   // a tank by its folder
  CHECK(VehicleSizeOf("nothing").length > 0);
  // Heading 0 faces -z: the front corners at z = -l/2, the right ones at +x.
  const float middle[3] = {10, 0, 20};
  float c[8];
  VehicleFootprint(middle, 0, {4, 2}, c);
  CHECK(Near(c[0], 9) && Near(c[1], 18));    // front left
  CHECK(Near(c[2], 11) && Near(c[3], 18));   // front right
  CHECK(Near(c[4], 11) && Near(c[5], 22));   // back right
  CHECK(Near(c[6], 9) && Near(c[7], 22));    // back left
  // A quarter turn (h = pi/2 faces -x).
  VehicleFootprint(middle, 1.5707964f, {4, 2}, c);
  CHECK(Near(c[0], 8, 1e-4f) && Near(c[1], 21, 1e-4f));
  const float near_front[3] = {8.2f, 0, 20.5f};
  CHECK(OnVehicleFootprint(near_front, middle, 1.5707964f, {4, 2}, 0));
  CHECK(!OnVehicleFootprint(near_front, middle, 0, {4, 2}, 0));
  CHECK(OnVehicleFootprint(near_front, middle, 0, {4, 2}, 0.9f));   // 0.8 m off its left side
  CHECK(!OnVehicleFootprint(near_front, middle, 0, {4, 2}, 0.7f));
}

// Two vehicles meet when their ground comes within the clearance, turned as they are; one high over
// the other does not meet it. The F-16 made across the Marauder (live 2026-12-09) blew up.
void TwoVehiclesMeetWhereTheirGroundDoes() {
  const std::string root = "Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/";
  const VehicleSize jet = VehicleSizeOf(root + "Planes/Vehicle_F16_Team_SP");
  const VehicleSize car = VehicleSizeOf(root + "TransportGround/Vehicle_Marauder_Enemy_SP");
  const float f16[3] = {-957, 199.18f, 176};
  const float marauder[3] = {-957.6f, 199.39f, 172.3f};
  CHECK(VehiclesOverlap(f16, 1.5707964f, jet, marauder, 3.4907f, car));
  CHECK(VehiclesOverlap(marauder, 3.4907f, car, f16, 1.5707964f, jet));
  // Side by side, 1 m between them: clear. 0.3 m: within the clearance.
  const float a[3] = {0, 0, 0};
  const float b[3] = {3.0f, 0, 0};    // 2 m wide each: 1 m between
  const float c[3] = {2.3f, 0, 0};    // 0.3 m between
  CHECK(!VehiclesOverlap(a, 0, {5, 2}, b, 0, {5, 2}));
  CHECK(VehiclesOverlap(a, 0, {5, 2}, c, 0, {5, 2}));
  const float d[3] = {0, 0, -6};
  CHECK(!VehiclesOverlap(a, 0, {5, 2}, d, 0, {5, 2}));   // end to end, 1 m between
  // Turned: beside it 1.5 m off along it; turned across, its end reaches a's side.
  const float f[3] = {3.5f, 0, 0};
  CHECK(!VehiclesOverlap(a, 0, {5, 2}, f, 0, {5, 2}));
  CHECK(VehiclesOverlap(a, 0, {5, 2}, f, 1.5707964f, {5, 2}));
  // Diagonal corners apart: separated though their circles would touch.
  const float e[3] = {4.5f, 0, -4.5f};
  CHECK(!VehiclesOverlap(a, 0, {5, 2}, e, 0.7853982f, {5, 2}));
  // High over it.
  const float over[3] = {0, 12, 0};
  CHECK(!VehiclesOverlap(a, 0, {5, 2}, over, 0, {5, 2}));
}

// The keeper is given each vehicle where the film has it unless that is inside another's: the one that
// moved waits at its last place, the one that did not keeps its own; a new one inside another is not
// made until it is clear.
void TheOneDraggedIntoAnotherWaits() {
  const auto spot = [](int item, float x, float z) {
    VehicleSpot s;
    s.item = item;
    s.position[0] = x;
    s.position[2] = z;
    s.size = {6, 3};
    return s;
  };
  std::vector<VehicleWait> waiting;
  // Nothing given yet, two apart: both made where wanted.
  std::vector<VehicleSpot> given = ClearVehicleSpots({spot(1, 0, 0), spot(2, 10, 0)}, {}, &waiting);
  CHECK(given.size() == 2 && waiting.empty());
  // 2 dragged onto 1: 1 stays, 2 waits where it was.
  std::vector<VehicleSpot> now = ClearVehicleSpots({spot(1, 0, 0), spot(2, 1, 0)}, given, &waiting);
  CHECK(now.size() == 2);
  CHECK(waiting.size() == 1 && waiting[0].item == 2 && waiting[0].inside == 1 && waiting[0].held);
  for (const VehicleSpot& s : now) {
    if (s.item == 2) CHECK(Near(s.position[0], 10));
    if (s.item == 1) CHECK(Near(s.position[0], 0));
  }
  // 1 dragged onto 2 instead (2 listed second): still the one that moved waits.
  now = ClearVehicleSpots({spot(1, 9, 0), spot(2, 10, 0)}, given, &waiting);
  CHECK(waiting.size() == 1 && waiting[0].item == 1 && waiting[0].inside == 2 && waiting[0].held);
  for (const VehicleSpot& s : now) {
    if (s.item == 1) CHECK(Near(s.position[0], 0));
  }
  // Then 2 is dragged a little while 1 waits (review 2026-12-09): 1's place is still inside 2, so 1
  // goes on waiting at its last place and 2 goes where it was dragged. Before, 1 (listed first) took
  // its film place beside 2's old one, and 2, the one actually dragged, was not made at all. In either
  // order of the film.
  for (int order = 0; order < 2; ++order) {
    const std::vector<VehicleSpot> wanted = order == 0 ? std::vector<VehicleSpot>{spot(1, 9, 0), spot(2, 10.5f, 0)}
                                                       : std::vector<VehicleSpot>{spot(2, 10.5f, 0), spot(1, 9, 0)};
    const std::vector<VehicleSpot> later = ClearVehicleSpots(wanted, now, &waiting);
    CHECK(later.size() == 2);
    CHECK(waiting.size() == 1 && waiting[0].item == 1 && waiting[0].inside == 2 && waiting[0].held);
    for (const VehicleSpot& s : later) {
      if (s.item == 1) CHECK(Near(s.position[0], 0));
      if (s.item == 2) CHECK(Near(s.position[0], 10.5f));
    }
  }
  // 2 dragged away from the waiting 1: 1 gets its place a pass later, once 2 no longer stands where it
  // was (the keeper moves 2 in the pass that gives it its new place). In either order of the film.
  for (int order = 0; order < 2; ++order) {
    const std::vector<VehicleSpot> wanted = order == 0 ? std::vector<VehicleSpot>{spot(1, 9, 0), spot(2, 30, 0)}
                                                       : std::vector<VehicleSpot>{spot(2, 30, 0), spot(1, 9, 0)};
    std::vector<VehicleSpot> later = ClearVehicleSpots(wanted, now, &waiting);
    CHECK(later.size() == 2 && waiting.size() == 1 && waiting[0].item == 1 && waiting[0].held);
    for (const VehicleSpot& s : later) {
      if (s.item == 1) CHECK(Near(s.position[0], 0));
      if (s.item == 2) CHECK(Near(s.position[0], 30));
    }
    later = ClearVehicleSpots(wanted, later, &waiting);
    CHECK(later.size() == 2 && waiting.empty());
    for (const VehicleSpot& s : later) {
      if (s.item == 1) CHECK(Near(s.position[0], 9));
    }
  }
  // Two that swap places both wait where they were: neither is put where the other still stands.
  now = ClearVehicleSpots({spot(1, 10, 0), spot(2, 0, 0)}, given, &waiting);
  CHECK(now.size() == 2 && waiting.size() == 2 && waiting[0].held && waiting[1].held);
  for (const VehicleSpot& s : now) {
    if (s.item == 1) CHECK(Near(s.position[0], 0));
    if (s.item == 2) CHECK(Near(s.position[0], 10));
  }
  // A new one made inside 1: not made at all.
  now = ClearVehicleSpots({spot(1, 0, 0), spot(2, 10, 0), spot(3, 0.5f, 0)}, given, &waiting);
  CHECK(now.size() == 2);
  CHECK(waiting.size() == 1 && waiting[0].item == 3 && !waiting[0].held);
  // A film opened with two inside each other: the first is made, the second waits.
  now = ClearVehicleSpots({spot(1, 0, 0), spot(2, 1, 0)}, {}, &waiting);
  CHECK(now.size() == 1 && now[0].item == 1);
  CHECK(waiting.size() == 1 && waiting[0].item == 2 && !waiting[0].held);
}

// A fight the keeper cannot win slows to once a second after a second of it.
void ALostFightSlowsDown() {
  CHECK(VehiclePutPause(0) == kVehiclePutEvery);
  CHECK(VehiclePutPause(kVehicleUnsettledPuts - 1) == kVehiclePutEvery);
  CHECK(VehiclePutPause(kVehicleUnsettledPuts) == 1.0);
  CHECK(VehiclePutPause(5000) == 1.0);
  // A fight that never even ends near the place (the level's crew and spline follower flying it off,
  // live 2026-12-09) is given up: the vehicle is taken away after three slow puts.
  CHECK(!VehicleStuck(kVehicleUnsettledPuts));
  CHECK(!VehicleStuck(kVehicleUnsettledPuts + 2));
  CHECK(VehicleStuck(kVehicleUnsettledPuts + 3));
}

// After a lost fight it is left where the game holds it when that is near the film's place: the tank
// put against a crate (live 2026-12-09) stood 0.2 m off and tilted and jumped back once a second.
void ANearPlaceIsLeftToTheGame() {
  const float wanted[3] = {-958, 199.18f, 163};
  const float h = 3.927f;
  float q[4];
  VehicleTurn(h, q);
  const float against_the_crate[3] = {-958.134f, 199.79f, 163.148f};
  CHECK(VehicleStrayed(wanted, h, against_the_crate, q));
  CHECK(VehicleWithinGiveWay(wanted, h, against_the_crate, q));
  float nudged[4];
  VehicleTurn(h + 0.5f, nudged);
  CHECK(VehicleWithinGiveWay(wanted, h, against_the_crate, nudged));
  VehicleTurn(h + 0.9f, nudged);
  CHECK(!VehicleWithinGiveWay(wanted, h, against_the_crate, nudged));
  // The Marauder wished half into a container stood 3.1 m off.
  const float out_of_the_container[3] = {-961.1f, 199.09f, 163.4f};
  CHECK(VehicleWithinGiveWay(wanted, h, out_of_the_container, q));
  const float rolled[3] = {-952.5f, 199.2f, 163};
  CHECK(!VehicleWithinGiveWay(wanted, h, rolled, q));
  const float fallen[3] = {-958, 198.5f, 163};
  CHECK(!VehicleWithinGiveWay(wanted, h, fallen, q));
  const float lost[3] = {std::nanf(""), 199.18f, 163};
  CHECK(!VehicleWithinGiveWay(wanted, h, lost, q));
}

// A command names a kind by its path, its key, or words of its title and version: the plain version
// when the words name only the model.
void ACommandFindsAKindByItsWords() {
  const std::vector<VehicleKind> kinds = {
      Parsed(kRoot + "CombatGround/Vehicle_Abrams_Team_SP", 0x10),
      Parsed(kRoot + "CombatGround/Vehicle_Abrams_SP", 0x11),
      Parsed(kRoot + "CombatGround/Vehicle_Abrams_Player_SP_M07_NoTurret", 0x12),
      Parsed(kRoot + "TransportAir/Vehicle_UH60_Enemy_SP", 0xABCDEF01),
      Parsed(kRoot + "Exotics/Vehicle_RHIB_SP", 0x14),
  };
  CHECK_EQ(FindVehicleKind(kinds, "abrams"), 1);
  CHECK_EQ(FindVehicleKind(kinds, "Abrams"), 1);
  CHECK_EQ(FindVehicleKind(kinds, "abrams:team"), 0);
  CHECK_EQ(FindVehicleKind(kinds, "abrams:no turret"), 2);
  CHECK_EQ(FindVehicleKind(kinds, "abrams:noturret"), 2);   // the record's own spelling
  CHECK_EQ(FindVehicleKind(kinds, "black hawk"), 3);
  CHECK_EQ(FindVehicleKind(kinds, "uh60"), 3);              // no plain version: the shortest there is
  CHECK_EQ(FindVehicleKind(kinds, "0xABCDEF01"), 3);
  CHECK_EQ(FindVehicleKind(kinds, kRoot + "Exotics/Vehicle_RHIB_SP"), 4);
  CHECK_EQ(FindVehicleKind(kinds, "boat"), 4);
  CHECK_EQ(FindVehicleKind(kinds, "gripen"), -1);
  CHECK_EQ(FindVehicleKind(kinds, "abrams:enemy"), -1);
  CHECK_EQ(FindVehicleKind(kinds, ""), -1);
  CHECK_EQ(FindVehicleKind({}, "abrams"), -1);
}

// A new vehicle is named after its model, numbered from the second of a name on.
void ANewVehicleIsNamedAfterItsModel() {
  CHECK_EQ(NewVehicleName({}, "M1 Abrams"), "M1 Abrams");
  CHECK_EQ(NewVehicleName({"M1 Abrams"}, "M1 Abrams"), "M1 Abrams 2");
  CHECK_EQ(NewVehicleName({"M1 Abrams", "M1 Abrams 2", "CV90"}, "M1 Abrams"), "M1 Abrams 3");
  CHECK_EQ(NewVehicleName({"M1 Abrams 2"}, "M1 Abrams"), "M1 Abrams");
  CHECK_EQ(NewVehicleName({"CV90"}, ""), "Vehicle");
}

// The pointer takes a vehicle seen at its roof as well as one seen at its wheels, and not one behind
// the camera or off to the side.
void ThePointerReachesAVehicleUpToItsRoof() {
  const float base[3] = {0, 0, -20};   // 20 m ahead of a camera at the origin, 1.7 m above its ground
  const float origin[3] = {0, 1.7f, 0};
  float along = 0;
  // Straight ahead, level: passes the upright at 1.7 m.
  const float ahead[3] = {0, 0, -1};
  CHECK(Near(DistanceToUpright(origin, ahead, base, 2.6f, &along), 0, 1e-4f));
  CHECK(Near(along, 20, 1e-3f));
  // Looking down at its foot.
  float down[3] = {0, -1.7f, -20};
  const float length = std::sqrt(down[1] * down[1] + down[2] * down[2]);
  down[1] /= length;
  down[2] /= length;
  CHECK(Near(DistanceToUpright(origin, down, base, 2.6f, &along), 0, 1e-3f));
  // Over its roof, 3 m above the ground at it: 0.4 m over the 2.6 m upright.
  float over[3] = {0, 1.3f, -20};
  const float over_length = std::sqrt(over[1] * over[1] + over[2] * over[2]);
  over[1] /= over_length;
  over[2] /= over_length;
  const float above = DistanceToUpright(origin, over, base, 2.6f, &along);
  CHECK(above > 0.35f && above < 0.41f);
  // Five metres to its side.
  float side[3] = {5, 0, -20};
  const float side_length = std::sqrt(side[0] * side[0] + side[2] * side[2]);
  side[0] /= side_length;
  side[2] /= side_length;
  CHECK(DistanceToUpright(origin, side, base, 2.6f, &along) > 4.0f);
  // Behind the camera: only the camera's own place counts.
  const float back[3] = {0, 0, 1};
  CHECK(Near(DistanceToUpright(origin, back, base, 2.6f, &along), 20, 1e-3f));
  CHECK(Near(along, 0));
  // Straight down onto it from above.
  const float top[3] = {0, 10, -20};
  const float straight_down[3] = {0, -1, 0};
  CHECK(Near(DistanceToUpright(top, straight_down, base, 2.6f, &along), 0, 1e-4f));
  CHECK(Near(along, 7.4f, 1e-3f));
}

// "Make it again" counts the wish's take up and nothing else: the keeper must see that as a new wish
// (live 2026-12-09: `film vehicle remake 13` left the F-16 as it was, the keeper's serial unchanged).
void ARemakeIsANewWish() {
  VehicleWish one;
  one.item = 13;
  one.kind = 0x04B775FD;
  one.position[0] = -889.4f;
  one.position[1] = 199.1f;
  one.position[2] = 164.7f;
  one.heading = 4.468f;
  const std::vector<VehicleWish> before{one};
  CHECK(SameVehicleWishes(before, before));
  VehicleWish again = one;
  again.take = 1;
  CHECK(!SameVehicleWishes(before, {again}));
  VehicleWish moved = one;
  moved.position[2] += 0.5f;
  CHECK(!SameVehicleWishes(before, {moved}));
  VehicleWish turned = one;
  turned.heading += 0.1f;
  CHECK(!SameVehicleWishes(before, {turned}));
  VehicleWish other = one;
  other.kind = 0x339363EC;
  CHECK(!SameVehicleWishes(before, {other}));
  // A wreck wished (an Explode cue the film has passed, core/vehicle_cue.h) is a new wish for the keeper:
  // fails if the keeper is never told, or never told it is whole again.
  VehicleWish wreck = one;
  wreck.wrecked = true;
  CHECK(!SameVehicleWishes(before, {wreck}));
  CHECK(!SameVehicleWishes({wreck}, before));
  CHECK(SameVehicleWishes({wreck}, {wreck}));
  VehicleWish older = wreck;
  older.wreck_age = 1.0;
  CHECK(!SameVehicleWishes({wreck}, {older}));
  VehicleWish paused = wreck;
  paused.hold_live = true;
  CHECK(!SameVehicleWishes({wreck}, {paused}));
  VehicleWish catching_up = paused;
  catching_up.settling_walk = true;
  CHECK(!SameVehicleWishes({paused}, {catching_up}));
  older.playing = true;
  CHECK(!SameVehicleWishes({wreck}, {older}));
  wreck.playing = true;
  CHECK(SameVehicleWishes({wreck}, {older}));
  // An engine switched off (its rotors run down) is a new wish too.
  VehicleWish quiet = one;
  quiet.engine = false;
  CHECK(!SameVehicleWishes(before, {quiet}));
  CHECK(SameVehicleWishes({quiet}, {quiet}));
  CHECK(!SameVehicleWishes(before, {}));
  CHECK(!SameVehicleWishes(before, {one, again}));
}

// The note of how a vehicle holds tells of this pass only: a give-way note goes once the vehicle is
// thrown beyond the give-way (seen in `vehicle state` 2026-12-09: "the game keeps it ... cm off" on a
// Marauder flown off by the level), and every note goes once it stands where the film has it.
void AHoldNoteTellsOfThisPassOnly() {
  CHECK_EQ(VehicleHoldNote(false, false, 0, 0), "");
  CHECK_EQ(VehicleHoldNote(true, false, 3, 0.4f), "");   // a young fight says nothing
  const std::string gave = VehicleHoldNote(true, true, kVehicleUnsettledPuts, 3.1f);
  CHECK_EQ(gave, "the game keeps it 310 cm off its place: something there is in its way");
  const std::string thrown = VehicleHoldNote(true, false, kVehicleUnsettledPuts + 1, 191);
  CHECK(thrown != gave);
  CHECK(thrown.find("cm off") == std::string::npos);
  CHECK_EQ(VehicleHoldNote(false, false, kVehicleUnsettledPuts + 1, 0), "");
  CHECK_EQ(VehicleHoldNote(true, true, 30, std::nanf("")),
           "the game keeps it 0 cm off its place: something there is in its way");
}

// A helicopter made in the air fell after every put and stood on its place only for a moment each
// time (live 2026-12-09): the count of puts must not start again for that, or the fight never ends.
void AFightIsOverOnlyOnceItStaysPut() {
  CHECK_EQ(VehicleUnsettledAfter(7, true, 0), 7u);       // strayed: the count stands (a put adds one)
  CHECK_EQ(VehicleUnsettledAfter(7, false, 0.0), 7u);    // on its place just after a put
  CHECK_EQ(VehicleUnsettledAfter(7, false, 0.25), 7u);   // the moment between two falls
  CHECK_EQ(VehicleUnsettledAfter(7, false, kVehicleSettledSeconds), 0u);
  CHECK_EQ(VehicleUnsettledAfter(7, false, 30), 0u);
  // The falling UH-60, one look every 0.05 s: put, on its place 0.25 s, fallen 0.3 s, put again.
  unsigned unsettled = 0;
  double placed_since = -1;
  for (int step = 0; step < 400 && !VehicleStuck(unsettled); ++step) {
    const double now = step * 0.05;
    const bool strayed = std::fmod(now, 0.55) >= 0.25;
    if (!strayed && placed_since < 0) placed_since = now;
    if (strayed) placed_since = -1;
    unsettled = VehicleUnsettledAfter(unsettled, strayed, strayed ? 0 : now - placed_since);
    if (strayed && std::fmod(now, 0.55) < 0.30) ++unsettled;   // one put per fall
  }
  CHECK(VehicleStuck(unsettled));
}

// One wished over the ground is made on it and lifted after it settled; one on the ground (its origin
// kVehicleRest over it, or lifted a little by uneven ground) is made where wished.
void AVehicleInTheAirIsMadeOnTheGroundFirst() {
  CHECK(VehicleAirborne(211.1f, 199.1f));                          // the UH-60 12 m up
  CHECK(!VehicleAirborne(199.1f + kVehicleRest, 199.1f));          // on the ground
  CHECK(!VehicleAirborne(199.1f + kVehicleRest + 0.6f, 199.1f));   // on a kerb
  CHECK(VehicleAirborne(199.1f + kVehicleRest + kVehicleAirborne + 0.1f, 199.1f));
  CHECK(!VehicleAirborne(211.1f, std::nanf("")));                   // ground not known: made where wished
  CHECK(!VehicleAirborne(std::nanf(""), 199.1f));
  CHECK(kVehicleSettleSeconds >= 1.5);   // 0.5 s was too short, 1.5 s held
}

// A running follower is paused whoever paused it before (found reading the keeper: one it had paused
// once and the level started again was skipped, and would have flown the film's vehicle on).
void ARunningFollowerIsPausedWhoeverPausedItBefore() {
  CHECK(FollowerToPause(kFollowerRunning));
  CHECK(!FollowerToPause(kFollowerPaused));
  CHECK(!FollowerToPause(kFollowerJumping));   // a pause sent while it jumps does not hold
  CHECK(!FollowerToPause(kFollowerIdle));
  CHECK(!FollowerToPause(kFollowerStopped));
}

// A vehicle is taken away only once the game has set it up (kVehicleMatureSeconds). The young ages are
// those of the vehicles taken away last before the game died on 2026-12-09 (26, 32, 67 and 430 ms);
// 12 s is the stress test's, which ran clean.
void AYoungVehicleIsNotTakenAway() {
  CHECK(!VehicleMayGo(0.026));
  CHECK(!VehicleMayGo(0.032));
  CHECK(!VehicleMayGo(0.067));
  CHECK(!VehicleMayGo(0.43));
  CHECK(!VehicleMayGo(kVehicleMatureSeconds - 0.01));
  CHECK(VehicleMayGo(kVehicleMatureSeconds));
  CHECK(VehicleMayGo(12.0));
  CHECK(!VehicleMayGo(-0.5));            // made after now: not yet
  CHECK(!VehicleMayGo(std::nan("")));
  CHECK(kVehicleMatureSeconds >= 2.0);   // dozens taken away at 2 s or more, none harmed the game
}

}  // namespace

// How each kind moves on a drive (core/drive_plan.h): by its group (tanks and cars on the ground,
// helicopters and jets in the air, guns never, the rest on the water), but for the models that go
// otherwise than their group: the RHIB on the water and the drone in the air, though both are "Other".
// A path the director cannot read is driven on the ground.
void EachKindMovesAsItDoes() {
  CHECK(MoverOf(kRoot + "CombatGround/Vehicle_Abrams_Team_SP") == VehicleMover::Ground);
  CHECK(MoverOf(kRoot + "CombatGround/Vehicle_Bradley_SP") == VehicleMover::Ground);
  CHECK(MoverOf(kRoot + "TransportGround/Vehicle_Marauder_SP") == VehicleMover::Ground);
  CHECK(MoverOf(kRoot + "Exotics/Vehicle_TheBeast_MarineOne_SP") == VehicleMover::Ground);   // a car, kept with the boat
  CHECK(MoverOf(kRoot + "CombatAir/Vehicle_AH64E_SP") == VehicleMover::Air);
  CHECK(MoverOf(kRoot + "TransportAir/Vehicle_UH60_Team_SP") == VehicleMover::Air);
  CHECK(MoverOf(kRoot + "Planes/Vehicle_F16_SP") == VehicleMover::Air);
  CHECK(MoverOf(kRoot + "Stationary/Vehicle_M2MG_SP") == VehicleMover::Fixed);
  CHECK(MoverOf(kRoot + "Stationary/Vehicle_BGM-71TOW_SP") == VehicleMover::Fixed);
  CHECK(MoverOf(kRoot + "Exotics/Vehicle_RHIB_SP") == VehicleMover::Water);
  CHECK(MoverOf(kRoot + "Exotics/Vehicle_Drone_SP") == VehicleMover::Air);
  // A model the director does not know goes by its folder's group: one of "Other" on the water.
  CHECK(MoverOf(kRoot + "Exotics/Vehicle_Hovercraft_SP") == VehicleMover::Water);
  CHECK(MoverOf(kRoot + "CombatGround/Vehicle_T90_SP") == VehicleMover::Ground);
  CHECK(MoverOf(kRoot + "Planes/Vehicle_Su57_SP") == VehicleMover::Air);
  CHECK(MoverOf("") == VehicleMover::Ground);
  CHECK(MoverOf("Game/Multiplayer/Vehicles/Vehicle_Abrams_MP") == VehicleMover::Ground);
  // The kind gives the same as its path.
  const VehicleKind boat = Parsed(kRoot + "Exotics/Vehicle_RHIB_SP");
  CHECK(MoverOf(boat) == VehicleMover::Water);
  CHECK(std::string(VehicleMoverName(VehicleMover::Air)) == "air");
  CHECK(std::string(VehicleMoverName(VehicleMover::Fixed)) == "fixed");
}

// The rotation a vehicle is given on a drive: upright, exactly the turn an upright one has always had
// (so nothing changes for a vehicle that does not tilt); its nose up with pitch, its right side down with
// bank; and its heading read back whatever it pitches and banks.
void AnAttitudeIsAHeadingAPitchAndABank() {
  const float headings[] = {0.0f, 0.5f, -1.25f, 3.0f, -3.1f, 1.5707964f};
  for (const float h : headings) {
    float level[4], turn[4];
    VehicleAttitude(h, 0, 0, level);
    HeadingRotation(h, turn);
    for (int i = 0; i < 4; ++i) CHECK(level[i] == turn[i]);
  }
  const auto rotate = [](const float q[4], const float v[3], float out[3]) {
    // v' = v + 2w (q x v) + 2 q x (q x v)
    const float t[3] = {2 * (q[1] * v[2] - q[2] * v[1]), 2 * (q[2] * v[0] - q[0] * v[2]), 2 * (q[0] * v[1] - q[1] * v[0])};
    out[0] = v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]);
    out[1] = v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]);
    out[2] = v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0]);
  };
  const float forward[3] = {0, 0, 1}, left[3] = {1, 0, 0};
  const float h = 0.8f, p = 0.3f, b = 0.4f;
  float q[4], f[3], l[3];
  VehicleAttitude(h, p, 0, q);
  rotate(q, forward, f);
  CHECK(Near(f[0], -std::sin(h) * std::cos(p)) && Near(f[1], std::sin(p)) && Near(f[2], -std::cos(h) * std::cos(p)));
  // Banked right: the left side goes up, the right down; the nose stays where it points.
  VehicleAttitude(h, p, b, q);
  rotate(q, left, l);
  CHECK(l[1] > 0.3f);
  float fb[3];
  rotate(q, forward, fb);
  CHECK(Near(fb[0], f[0]) && Near(fb[1], f[1]) && Near(fb[2], f[2]));
  VehicleAttitude(h, 0, -b, q);
  rotate(q, left, l);
  CHECK(l[1] < -0.3f);
  // The heading comes back through any pitch short of straight up and any bank, of q and -q alike.
  const float pitches[] = {-1.4f, -0.6f, -0.1f, 0.0f, 0.25f, 0.9f, 1.4f};
  const float banks[] = {-1.0f, -0.2f, 0.0f, 0.5f, 1.2f};
  for (const float hh : headings) {
    for (const float pp : pitches) {
      for (const float bb : banks) {
        float r[4];
        VehicleAttitude(hh, pp, bb, r);
        CHECK(HeadingApart(HeadingOfAttitude(r), hh) < 1e-4f);
        const float minus[4] = {-r[0], -r[1], -r[2], -r[3]};
        CHECK(HeadingApart(HeadingOfAttitude(minus), hh) < 1e-4f);
      }
    }
    float turn[4];
    HeadingRotation(hh, turn);
    CHECK(HeadingApart(HeadingOfAttitude(turn), HeadingOfRotation(turn)) < 1e-5f);
  }
  // Straight up it still has one.
  float up[4];
  VehicleAttitude(0.7f, 1.5707964f, 0, up);
  CHECK(std::isfinite(HeadingOfAttitude(up)) && HeadingApart(HeadingOfAttitude(up), 0.7f) < 1e-3f);
}

// A vehicle that leans where the film has it lean (a drive over a hill, a helicopter banking) has not
// strayed for its heading: the keeper reads the heading through the tilt. Upright, nothing changed (the
// tests above).
void ATiltedVehicleIsNotPutBackForItsHeading() {
  const float wanted[3] = {10, 5, -3};
  const float h = -2.0f;
  float tilted[4];
  VehicleAttitude(h, 0.52f, 0.35f, tilted);   // 30 degrees up, 20 banked
  CHECK(!VehicleStrayed(wanted, h, wanted, tilted));
  float off[4];
  VehicleAttitude(h + 0.03f, 0.52f, 0.35f, off);
  CHECK(VehicleStrayed(wanted, h, wanted, off));
}

// A vehicle on a drive (VehicleSpot::moving) is always given where its track has it, and counts as
// there for the others: the bake keeps it clear of every still vehicle's place and of the other movers,
// so one standing in its way can only be one dragged there since, which waits.
void AMovingVehicleIsGivenItsPlace() {
  const auto spot = [](int item, float x, float z, bool moving) {
    VehicleSpot s;
    s.item = item;
    s.position[0] = x;
    s.position[2] = z;
    s.size = {6, 3};
    s.moving = moving;
    return s;
  };
  std::vector<VehicleWait> waiting;
  const std::vector<VehicleSpot> given = ClearVehicleSpots({spot(1, 0, 0, false), spot(2, 20, 0, true)}, {}, &waiting);
  CHECK(given.size() == 2 && waiting.empty());
  // The mover comes to where the still one stands: it is given its place all the same (listed first or
  // second), and the still one waits for it, held where it was only while that is clear.
  for (int order = 0; order < 2; ++order) {
    const std::vector<VehicleSpot> wanted = order == 0 ? std::vector<VehicleSpot>{spot(1, 0, 0, false), spot(2, 1, 0, true)}
                                                       : std::vector<VehicleSpot>{spot(2, 1, 0, true), spot(1, 0, 0, false)};
    const std::vector<VehicleSpot> now = ClearVehicleSpots(wanted, given, &waiting);
    bool mover = false, still = false;
    for (const VehicleSpot& s : now) {
      if (s.item == 2) mover = Near(s.position[0], 1);
      if (s.item == 1) still = true;
    }
    CHECK(mover && !still);
    CHECK(waiting.size() == 1 && waiting[0].item == 1 && waiting[0].inside == 2 && !waiting[0].held);
  }
  // A still one dragged into a mover's place waits where it was, as one dragged into a still one does.
  const std::vector<VehicleSpot> dragged = ClearVehicleSpots({spot(1, 19, 0, false), spot(2, 20, 0, true)}, given, &waiting);
  CHECK(dragged.size() == 2);
  CHECK(waiting.size() == 1 && waiting[0].item == 1 && waiting[0].inside == 2 && waiting[0].held);
  // Two movers are both given theirs (keeping them apart is the bake's).
  const std::vector<VehicleSpot> both = ClearVehicleSpots({spot(3, 0, 50, true), spot(4, 0, 51, true)}, {}, &waiting);
  CHECK(both.size() == 2 && waiting.empty());
}

// A wish that differs only in its track (core/drive_plan.h DriveTrack, by the object: the bake keeps the
// one an edit did not touch) is a new wish; the same track, or none on either side, is not.
void ADriveIsPartOfTheWish() {
  VehicleWish one;
  one.item = 4;
  one.kind = 0x04B775FD;
  one.position[0] = 3;
  one.heading = 1;
  const auto track = std::make_shared<DriveTrack>();
  const auto other = std::make_shared<DriveTrack>();
  VehicleWish driven = one;
  driven.track = track;
  CHECK(SameVehicleWishes({one}, {one}));
  CHECK(!SameVehicleWishes({one}, {driven}));
  VehicleWish same = driven;
  CHECK(SameVehicleWishes({driven}, {same}));
  VehicleWish rebaked = driven;
  rebaked.track = other;
  CHECK(!SameVehicleWishes({driven}, {rebaked}));
}

int main() {
  EachKindMovesAsItDoes();
  AnAttitudeIsAHeadingAPitchAndABank();
  ATiltedVehicleIsNotPutBackForItsHeading();
  AMovingVehicleIsGivenItsPlace();
  ADriveIsPartOfTheWish();
  ThePointerReachesAVehicleUpToItsRoof();
  ACommandFindsAKindByItsWords();
  ANewVehicleIsNamedAfterItsModel();
  ARecordNamesItsModelAndVersion();
  AVersionReadsInWords();
  OnlyTheCampaignsVehiclesAreOffered();
  AnUnknownModelGoesByItsFolder();
  ALabelSaysModelAndVersion();
  ATabListsItsModelsWithTheirVersions();
  EveryGroupHasNames();
  ThePlaceFacesTheHeading();
  ItIsPutBackOnlyWhenItStrayed();
  UnevenGroundLiftsAVehicleWithoutAFight();
  ALostFightSlowsDown();
  AVehicleCoversItsGround();
  TwoVehiclesMeetWhereTheirGroundDoes();
  TheOneDraggedIntoAnotherWaits();
  ANearPlaceIsLeftToTheGame();
  ARemakeIsANewWish();
  AHoldNoteTellsOfThisPassOnly();
  ARunningFollowerIsPausedWhoeverPausedItBefore();
  AFightIsOverOnlyOnceItStaysPut();
  AVehicleInTheAirIsMadeOnTheGroundFirst();
  AYoungVehicleIsNotTakenAway();
  return test::Finish("vehicle_kinds_tests");
}
