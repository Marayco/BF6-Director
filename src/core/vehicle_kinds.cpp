#include "core/vehicle_kinds.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "core/cast.h"

namespace bf6d {
namespace {

// The campaign's vehicle records sit under this folder, in folders by use (CombatGround, Planes...).
constexpr const char* kCampaignFolder = "/Vehicles/CustomazationAssets/";

// How a model goes on a drive when not as its group does (MoverOf).
enum class Goes { ByGroup, Water, Air };

struct Model {
  const char* token;   // as the record's name has it, after "Vehicle_"
  const char* title;
  VehicleGroup group;
  float length;        // metres, published figures of the real vehicle (VehicleSize)
  float width;
  Goes goes = Goes::ByGroup;
};
// The campaign's models (the Prologue's catalog, read live 2026-12-09), by what they are rather than
// the folder the game keeps them in: The Beast is among its "Exotics" with the boat. Lengths with the
// gun forward and the rotors turning; widths of a helicopter its rotor's.
constexpr Model kModels[] = {
    {"AAV7A1", "AAV-7A1", VehicleGroup::Tanks, 7.9f, 3.3f},
    {"Abrams", "M1 Abrams", VehicleGroup::Tanks, 9.8f, 3.7f},
    {"Bradley", "M2 Bradley", VehicleGroup::Tanks, 6.6f, 3.6f},
    {"CV90", "CV90", VehicleGroup::Tanks, 7.0f, 3.2f},
    {"Cheetah", "Cheetah", VehicleGroup::Tanks, 7.7f, 3.7f},
    {"Gepard", "Gepard", VehicleGroup::Tanks, 7.7f, 3.7f},
    {"Leopard", "Leopard 2", VehicleGroup::Tanks, 10.0f, 3.8f},
    {"AH64E", "AH-64E Apache", VehicleGroup::Helicopters, 17.7f, 14.6f},
    {"AH6M", "AH-6M Little Bird", VehicleGroup::Helicopters, 9.9f, 8.3f},
    {"MH6M", "MH-6M Little Bird", VehicleGroup::Helicopters, 9.9f, 8.3f},
    {"Eurocopter", "Eurocopter", VehicleGroup::Helicopters, 13.0f, 11.0f},
    {"MH47", "MH-47 Chinook", VehicleGroup::Helicopters, 30.1f, 18.3f},
    {"UH60", "UH-60 Black Hawk", VehicleGroup::Helicopters, 19.8f, 16.4f},
    {"F16", "F-16", VehicleGroup::Jets, 15.1f, 10.0f},
    {"JAS39", "JAS 39 Gripen", VehicleGroup::Jets, 14.1f, 8.4f},
    {"Flyer60", "Flyer 60", VehicleGroup::Cars, 5.3f, 2.0f},
    {"Marauder", "Marauder", VehicleGroup::Cars, 6.5f, 2.7f},
    {"QuadBike", "Quad bike", VehicleGroup::Cars, 2.1f, 1.2f},
    {"TheBeast", "The Beast", VehicleGroup::Cars, 5.5f, 2.0f},
    {"Vector", "Vector", VehicleGroup::Cars, 4.8f, 2.0f},
    {"BGM-71TOW", "TOW launcher", VehicleGroup::Guns, 2.0f, 1.5f},
    {"GDF009", "GDF-009", VehicleGroup::Guns, 7.8f, 4.0f},
    {"M2MG", "M2 machine gun", VehicleGroup::Guns, 1.7f, 1.0f},
    {"RHIB", "RHIB boat", VehicleGroup::Other, 11.0f, 3.4f, Goes::Water},
    {"Drone", "Drone", VehicleGroup::Other, 1.0f, 1.0f, Goes::Air},
};

// A model's size when it is not in kModels: its group's typical one.
VehicleSize SizeOfGroup(VehicleGroup group) {
  switch (group) {
    case VehicleGroup::Tanks: return {8.0f, 3.6f};
    case VehicleGroup::Helicopters: return {16.0f, 14.0f};
    case VehicleGroup::Jets: return {15.0f, 10.0f};
    case VehicleGroup::Cars: return {5.5f, 2.4f};
    case VehicleGroup::Guns: return {3.0f, 2.0f};
    case VehicleGroup::Other: break;
  }
  return {6.0f, 3.0f};
}

// The words of a version, in the order the record's name has them. Mission tags ("M05") say only
// where the game uses it and are left out.
struct Word {
  const char* token;
  const char* text;
};
constexpr Word kWords[] = {
    {"Enemy", "Enemy"},
    {"Team", "Team"},
    {"Squad", "Squad"},
    {"Player", "Player"},
    {"NoTurret", "no turret"},
    {"PersistentWreck", "wreck"},
    {"LightsOn", "lights on"},
    {"Cine", "cinematic"},
    {"MarineOne", "Marine One"},
    {"NightRaid", "night raid"},
    {"CarChase", "car chase"},
    {"Exotic", ""},
};

bool IsMissionTag(const std::string& token) {
  return token.size() == 3 && token[0] == 'M' && std::isdigit(static_cast<unsigned char>(token[1])) &&
         std::isdigit(static_cast<unsigned char>(token[2]));
}

std::vector<std::string> Split(const std::string& text, char by) {
  std::vector<std::string> out;
  size_t from = 0;
  while (true) {
    const size_t at = text.find(by, from);
    out.push_back(text.substr(from, at == std::string::npos ? std::string::npos : at - from));
    if (at == std::string::npos) break;
    from = at + 1;
  }
  return out;
}

std::string LastPart(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

// Where a kind goes when its model is not in kModels: by the folder the game keeps it in.
VehicleGroup GroupOfFolder(const std::string& path) {
  const auto in = [&](const char* folder) { return path.find(folder) != std::string::npos; };
  if (in("/CombatGround/")) return VehicleGroup::Tanks;
  if (in("/CombatAir/") || in("/TransportAir/")) return VehicleGroup::Helicopters;
  if (in("/Planes/")) return VehicleGroup::Jets;
  if (in("/TransportGround/")) return VehicleGroup::Cars;
  if (in("/Stationary/")) return VehicleGroup::Guns;
  return VehicleGroup::Other;
}

}  // namespace

const char* VehicleGroupTitle(VehicleGroup group) {
  switch (group) {
    case VehicleGroup::Tanks: return "Tanks";
    case VehicleGroup::Helicopters: return "Helicopters";
    case VehicleGroup::Jets: return "Jets";
    case VehicleGroup::Cars: return "Cars";
    case VehicleGroup::Guns: return "Guns";
    case VehicleGroup::Other: return "Other";
  }
  return "Other";
}

const char* VehicleGroupTab(VehicleGroup group) {
  return group == VehicleGroup::Helicopters ? "Helis" : VehicleGroupTitle(group);
}

bool ParseVehicleKind(const std::string& path, VehicleKind* out) {
  if (path.find(kCampaignFolder) == std::string::npos) return false;
  std::string name = LastPart(path);
  if (name.rfind("Vehicle_", 0) != 0) return false;
  name = name.substr(std::strlen("Vehicle_"));
  const std::vector<std::string> tokens = Split(name, '_');
  if (tokens.empty() || tokens[0].empty()) return false;
  VehicleKind kind;
  kind.path = path;
  kind.model = tokens[0];
  kind.title = tokens[0];
  kind.group = GroupOfFolder(path);
  for (const Model& model : kModels) {
    if (kind.model == model.token) {
      kind.title = model.title;
      kind.group = model.group;
    }
  }
  std::string version;
  for (size_t i = 1; i < tokens.size(); ++i) {
    const std::string& token = tokens[i];
    if (token.empty() || token == "SP" || IsMissionTag(token)) continue;
    std::string text = token;
    for (const Word& word : kWords) {
      if (token == word.token) text = word.text;
    }
    if (text.empty()) continue;
    if (!version.empty()) version += ", ";
    version += text;
  }
  if (version.empty()) {
    version = "Standard";
  } else {
    version[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(version[0])));
  }
  kind.version = version;
  *out = kind;
  return true;
}

std::string VehicleLabel(const std::string& path) {
  VehicleKind kind;
  if (!ParseVehicleKind(path, &kind)) return LastPart(path);
  return kind.version == "Standard" ? kind.title : kind.title + " (" + kind.version + ")";
}

std::vector<VehicleModel> ModelsOf(const std::vector<VehicleKind>& kinds, VehicleGroup group) {
  std::vector<VehicleModel> models;
  for (const VehicleKind& kind : kinds) {
    if (kind.group != group) continue;
    auto found = std::find_if(models.begin(), models.end(), [&](const VehicleModel& m) { return m.model == kind.model; });
    if (found == models.end()) {
      VehicleModel model;
      model.model = kind.model;
      model.title = kind.title;
      model.group = kind.group;
      models.push_back(model);
      found = models.end() - 1;
    }
    const bool known = std::any_of(found->versions.begin(), found->versions.end(),
                                   [&](const VehicleKind& v) { return v.id == kind.id; });
    if (!known) found->versions.push_back(kind);
  }
  for (VehicleModel& model : models) {
    std::stable_sort(model.versions.begin(), model.versions.end(), [](const VehicleKind& a, const VehicleKind& b) {
      const bool a_plain = a.version == "Standard", b_plain = b.version == "Standard";
      if (a_plain != b_plain) return a_plain;
      return a.version < b.version;
    });
  }
  std::sort(models.begin(), models.end(), [](const VehicleModel& a, const VehicleModel& b) { return a.title < b.title; });
  return models;
}

namespace {

std::string Lower(std::string text) {
  for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

std::string Trimmed(const std::string& text) {
  const size_t first = text.find_first_not_of(" \t");
  if (first == std::string::npos) return {};
  return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

}  // namespace

int FindVehicleKind(const std::vector<VehicleKind>& kinds, const std::string& words) {
  if (Trimmed(words).empty()) return -1;
  for (size_t i = 0; i < kinds.size(); ++i) {
    if (kinds[i].path == words) return static_cast<int>(i);
  }
  if (words.size() > 2 && words[0] == '0' && (words[1] == 'x' || words[1] == 'X')) {
    char* end = nullptr;
    const unsigned long long key = std::strtoull(words.c_str() + 2, &end, 16);
    if (end && *end == 0) {
      for (size_t i = 0; i < kinds.size(); ++i) {
        if (kinds[i].id == key) return static_cast<int>(i);
      }
      return -1;
    }
  }
  std::vector<std::string> wanted;
  for (const std::string& word : Split(words, ':')) {
    const std::string trimmed = Lower(Trimmed(word));
    if (!trimmed.empty()) wanted.push_back(trimmed);
  }
  if (wanted.empty()) return -1;
  int best = -1;
  for (size_t i = 0; i < kinds.size(); ++i) {
    const VehicleKind& kind = kinds[i];
    const std::string text = Lower(kind.model + " " + kind.title + " " + kind.version + " " + LastPart(kind.path));
    const bool all = std::all_of(wanted.begin(), wanted.end(),
                                 [&](const std::string& word) { return text.find(word) != std::string::npos; });
    if (!all) continue;
    if (best < 0) {
      best = static_cast<int>(i);
      continue;
    }
    const VehicleKind& other = kinds[static_cast<size_t>(best)];
    const bool plain = kind.version == "Standard", other_plain = other.version == "Standard";
    if (plain != other_plain ? plain : kind.version.size() < other.version.size()) best = static_cast<int>(i);
  }
  return best;
}

std::string NewVehicleName(const std::vector<std::string>& taken, const std::string& title) {
  const std::string base = title.empty() ? std::string("Vehicle") : title;
  const auto used = [&](const std::string& name) { return std::find(taken.begin(), taken.end(), name) != taken.end(); };
  if (!used(base)) return base;
  for (int number = 2;; ++number) {
    const std::string name = base + " " + std::to_string(number);
    if (!used(name)) return name;
  }
}

float DistanceToUpright(const float origin[3], const float direction[3], const float base[3], float height, float* along) {
  // The nearest points of the two lines, taken in turn onto the ray and the upright: both are convex,
  // so a few rounds come to the nearest pair.
  const float w[3] = {origin[0] - base[0], origin[1] - base[1], origin[2] - base[2]};
  const float dy = direction[1];
  const float wd = w[0] * direction[0] + w[1] * direction[1] + w[2] * direction[2];
  const float lean = 1.0f - dy * dy;   // 0 for a line of sight straight up or down
  float s = lean > 1e-6f ? (dy * w[1] - wd) / lean : 0.0f;
  float t = 0;
  for (int round = 0; round < 6; ++round) {
    s = std::max(0.0f, s);
    t = std::min(std::max(w[1] + s * dy, 0.0f), std::max(0.0f, height));
    s = std::max(0.0f, t * dy - wd);
  }
  t = std::min(std::max(w[1] + s * dy, 0.0f), std::max(0.0f, height));
  const float gap[3] = {origin[0] + s * direction[0] - base[0], origin[1] + s * direction[1] - base[1] - t,
                        origin[2] + s * direction[2] - base[2]};
  if (along) *along = s;
  return std::sqrt(gap[0] * gap[0] + gap[1] * gap[1] + gap[2] * gap[2]);
}

void VehiclePlace(const float position[3], float heading, float out[16]) {
  const float s = std::sin(heading), c = std::cos(heading);
  const float rows[16] = {-c, 0, s, 0,   // left
                          0, 1, 0, 0,    // up
                          -s, 0, -c, 0,  // forward
                          position[0], position[1], position[2], 1};
  std::memcpy(out, rows, sizeof(rows));
}

void VehicleTurn(float heading, float out[4]) { HeadingRotation(heading, out); }

const char* VehicleMoverName(VehicleMover mover) {
  switch (mover) {
    case VehicleMover::Ground: return "ground";
    case VehicleMover::Water: return "water";
    case VehicleMover::Air: return "air";
    case VehicleMover::Fixed: return "fixed";
  }
  return "ground";
}

VehicleMover MoverOf(const VehicleKind& kind) {
  for (const Model& model : kModels) {
    if (kind.model != model.token) continue;
    if (model.goes == Goes::Water) return VehicleMover::Water;
    if (model.goes == Goes::Air) return VehicleMover::Air;
  }
  switch (kind.group) {
    case VehicleGroup::Tanks:
    case VehicleGroup::Cars: return VehicleMover::Ground;
    case VehicleGroup::Helicopters:
    case VehicleGroup::Jets: return VehicleMover::Air;
    case VehicleGroup::Guns: return VehicleMover::Fixed;
    case VehicleGroup::Other: return VehicleMover::Water;
  }
  return VehicleMover::Ground;
}

VehicleMover MoverOf(const std::string& path) {
  VehicleKind kind;
  if (!ParseVehicleKind(path, &kind)) return VehicleMover::Ground;
  return MoverOf(kind);
}

void VehicleAttitude(float heading, float pitch, float bank, float out[4]) {
  if (pitch == 0 && bank == 0) {
    HeadingRotation(heading, out);   // exactly the upright turn
    return;
  }
  // The turn about the vertical (HeadingRotation's: heading + pi), then the nose up about its left axis
  // (a turn of -pitch: its forward (0, 0, 1) goes to (0, sin p, cos p)), then the right side down about
  // its forward axis (its left (1, 0, 0) goes to (cos b, sin b, 0)).
  const double yaw = (static_cast<double>(heading) + 3.14159265358979323846) / 2, up = -static_cast<double>(pitch) / 2,
               roll = static_cast<double>(bank) / 2;
  const double y[4] = {0, std::sin(yaw), 0, std::cos(yaw)};
  const double x[4] = {std::sin(up), 0, 0, std::cos(up)};
  const double z[4] = {0, 0, std::sin(roll), std::cos(roll)};
  // Hamilton products (x y z w): a then b.
  const auto times = [](const double a[4], const double b[4], double r[4]) {
    r[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    r[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    r[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    r[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
  };
  double yx[4], q[4];
  times(y, x, yx);
  times(yx, z, q);
  for (int i = 0; i < 4; ++i) out[i] = static_cast<float>(q[i]);
}

float HeadingOfAttitude(const float q[4]) {
  // Its forward and left axes, in a form that does not need q to be of length 1.
  const double x = q[0], y = q[1], z = q[2], w = q[3];
  const double fx = 2 * (x * z + w * y), fz = w * w - x * x - y * y + z * z;
  const double scale = x * x + y * y + z * z + w * w;
  if (fx * fx + fz * fz > 1e-8 * scale * scale) return static_cast<float>(std::atan2(-fx, -fz));
  // Straight up or down: the way its left side gives (left is (-cos h, 0, sin h) for an upright turn).
  const double lx = w * w + x * x - y * y - z * z, lz = 2 * (x * z - w * y);
  return static_cast<float>(std::atan2(lz, -lx));
}

bool VehicleStrayed(const float wanted[3], float heading, const float place[3], const float turn[4]) {
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(place[i])) return true;
  }
  const float dx = place[0] - wanted[0], dz = place[2] - wanted[2];
  if (dx * dx + dz * dz > kVehicleAlong * kVehicleAlong) return true;
  const float up = place[1] - wanted[1];
  if (up < -kVehicleHeight || up > kVehicleThrown) return true;
  const float length = turn[0] * turn[0] + turn[1] * turn[1] + turn[2] * turn[2] + turn[3] * turn[3];
  if (!std::isfinite(length) || std::fabs(length - 1) > 0.05f) return true;
  return HeadingApart(HeadingOfAttitude(turn), heading) > kVehicleTurned;
}

VehicleSize VehicleSizeOf(const std::string& path) {
  VehicleKind kind;
  if (!ParseVehicleKind(path, &kind)) return SizeOfGroup(VehicleGroup::Other);
  for (const Model& model : kModels) {
    if (kind.model == model.token) return {model.length, model.width};
  }
  return SizeOfGroup(kind.group);
}

void VehicleFootprint(const float position[3], float heading, VehicleSize size, float corners[8]) {
  // Forward (-sin h, -cos h) on x z, right (cos h, -sin h).
  const float fx = -std::sin(heading), fz = -std::cos(heading);
  const float rx = std::cos(heading), rz = -std::sin(heading);
  const float l = size.length * 0.5f, w = size.width * 0.5f;
  const float along[4] = {l, l, -l, -l};
  const float side[4] = {-w, w, w, -w};
  for (int i = 0; i < 4; ++i) {
    corners[i * 2] = position[0] + fx * along[i] + rx * side[i];
    corners[i * 2 + 1] = position[2] + fz * along[i] + rz * side[i];
  }
}

bool VehiclesOverlap(const float a[3], float a_heading, VehicleSize a_size, const float b[3], float b_heading,
                     VehicleSize b_size, float clearance) {
  if (std::fabs(a[1] - b[1]) > kVehicleApartInHeight) return false;
  // Each grown by half the clearance, then the separating axes of two rectangles: their four sides.
  a_size.length += clearance;
  a_size.width += clearance;
  b_size.length += clearance;
  b_size.width += clearance;
  float ca[8], cb[8];
  VehicleFootprint(a, a_heading, a_size, ca);
  VehicleFootprint(b, b_heading, b_size, cb);
  const float axes[4][2] = {{-std::sin(a_heading), -std::cos(a_heading)},
                            {std::cos(a_heading), -std::sin(a_heading)},
                            {-std::sin(b_heading), -std::cos(b_heading)},
                            {std::cos(b_heading), -std::sin(b_heading)}};
  for (const auto& axis : axes) {
    float a_min = 1e30f, a_max = -1e30f, b_min = 1e30f, b_max = -1e30f;
    for (int i = 0; i < 4; ++i) {
      const float pa = ca[i * 2] * axis[0] + ca[i * 2 + 1] * axis[1];
      const float pb = cb[i * 2] * axis[0] + cb[i * 2 + 1] * axis[1];
      a_min = std::min(a_min, pa);
      a_max = std::max(a_max, pa);
      b_min = std::min(b_min, pb);
      b_max = std::max(b_max, pb);
    }
    if (a_max <= b_min || b_max <= a_min) return false;
  }
  return true;
}

bool OnVehicleFootprint(const float point[3], const float position[3], float heading, VehicleSize size, float margin) {
  const float dx = point[0] - position[0], dz = point[2] - position[2];
  const float along = dx * -std::sin(heading) + dz * -std::cos(heading);
  const float side = dx * std::cos(heading) + dz * -std::sin(heading);
  return std::fabs(along) <= size.length * 0.5f + margin && std::fabs(side) <= size.width * 0.5f + margin;
}

std::vector<VehicleSpot> ClearVehicleSpots(const std::vector<VehicleSpot>& wanted, const std::vector<VehicleSpot>& given,
                                           std::vector<VehicleWait>* waiting) {
  if (waiting) waiting->clear();
  const auto given_of = [&](int item) -> const VehicleSpot* {
    for (const VehicleSpot& spot : given) {
      if (spot.item == item) return &spot;
    }
    return nullptr;
  };
  const auto same = [](const VehicleSpot& a, const VehicleSpot& b) {
    return a.position[0] == b.position[0] && a.position[1] == b.position[1] && a.position[2] == b.position[2] &&
           a.heading == b.heading && a.size.length == b.size.length && a.size.width == b.size.width;
  };
  std::vector<VehicleSpot> out;
  const auto meets = [&](const VehicleSpot& spot) {
    for (const VehicleSpot& other : out) {
      if (VehiclesOverlap(spot.position, spot.heading, spot.size, other.position, other.heading, other.size)) {
        return other.item;
      }
    }
    return 0;
  };
  // Those on a drive first, where their tracks have them: the bake keeps them clear of each other and of
  // every still vehicle's place, so what stands in their way was dragged there and waits.
  for (const VehicleSpot& spot : wanted) {
    if (spot.moving) out.push_back(spot);
  }
  // Then those that stand where they were given, as they are (two given overlapping, as a film opened
  // that way, are sorted out in the second round like the rest).
  std::vector<const VehicleSpot*> moved;
  for (const VehicleSpot& spot : wanted) {
    if (spot.moving) continue;
    const VehicleSpot* last = given_of(spot.item);
    if (last && same(*last, spot) && meets(spot) == 0) {
      out.push_back(spot);
    } else {
      moved.push_back(&spot);
    }
  }
  // Then the rest in the film's order. The places the others among them were given last count as taken,
  // as their vehicles stand there until the keeper moves them. So one that waits (its place inside
  // another's, it counts as moved at every pass) never takes the place of one that was dragged: that
  // one, met where it stood, would have had neither its new place nor its old one (review 2026-12-09).
  // One that waits for a vehicle dragged away gets its place a pass later, and two that swap places
  // both wait.
  for (size_t i = 0; i < moved.size(); ++i) {
    const VehicleSpot* spot = moved[i];
    int inside = meets(*spot);
    for (size_t j = 0; j < moved.size() && inside == 0; ++j) {
      if (j == i) continue;
      const VehicleSpot* stands = given_of(moved[j]->item);
      if (stands && VehiclesOverlap(spot->position, spot->heading, spot->size, stands->position, stands->heading,
                                    stands->size)) {
        inside = stands->item;
      }
    }
    if (inside == 0) {
      out.push_back(*spot);
      continue;
    }
    VehicleWait wait;
    wait.item = spot->item;
    wait.inside = inside;
    const VehicleSpot* last = given_of(spot->item);
    if (last && meets(*last) == 0) {
      out.push_back(*last);
      wait.held = true;
    }
    if (waiting) waiting->push_back(wait);
  }
  return out;
}

bool VehicleWithinGiveWay(const float wanted[3], float heading, const float place[3], const float turn[4]) {
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(place[i])) return false;
  }
  const float dx = place[0] - wanted[0], dz = place[2] - wanted[2];
  if (dx * dx + dz * dz > kVehicleGiveWay * kVehicleGiveWay) return false;
  const float up = place[1] - wanted[1];
  if (up < -kVehicleHeight || up > kVehicleThrown) return false;
  const float length = turn[0] * turn[0] + turn[1] * turn[1] + turn[2] * turn[2] + turn[3] * turn[3];
  if (!std::isfinite(length) || std::fabs(length - 1) > 0.05f) return false;
  return HeadingApart(HeadingOfRotation(turn), heading) <= kVehicleGiveWayTurn;
}

std::string VehicleHoldNote(bool strayed, bool gave_way, unsigned unsettled, float off) {
  if (!strayed) return {};
  if (gave_way) {
    const long cm = std::isfinite(off) ? std::lround(std::fabs(off) * 100) : 0;
    return "the game keeps it " + std::to_string(cm) + " cm off its place: something there is in its way";
  }
  if (unsettled >= kVehicleUnsettledPuts) return "the game keeps moving it off its place; it is put back once a second";
  return {};
}

bool FollowerToPause(uint32_t state) { return state == kFollowerRunning; }

unsigned VehicleUnsettledAfter(unsigned unsettled, bool strayed, double placed_for) {
  if (strayed) return unsettled;
  return placed_for >= kVehicleSettledSeconds ? 0 : unsettled;
}

bool VehicleAirborne(float wish_height, float ground_height) {
  if (!std::isfinite(wish_height) || !std::isfinite(ground_height)) return false;
  return wish_height - ground_height > kVehicleRest + kVehicleAirborne;
}

bool VehicleStuck(unsigned unsettled) { return unsettled >= kVehicleStuckPuts; }

bool VehicleMayGo(double age) { return std::isfinite(age) && age >= kVehicleMatureSeconds; }

double VehiclePutPause(unsigned unsettled) {
  return unsettled < kVehicleUnsettledPuts ? kVehiclePutEvery : 1.0;
}

bool SameVehicleWishes(const std::vector<VehicleWish>& a, const std::vector<VehicleWish>& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i].item != b[i].item || a[i].kind != b[i].kind || a[i].heading != b[i].heading || a[i].take != b[i].take ||
        a[i].track.get() != b[i].track.get() || a[i].wrecked != b[i].wrecked ||
        a[i].burst_frame != b[i].burst_frame || a[i].playing != b[i].playing ||
        a[i].hold_live != b[i].hold_live || a[i].settling_walk != b[i].settling_walk ||
        (!a[i].playing && a[i].wreck_age != b[i].wreck_age) || a[i].engine != b[i].engine) {
      return false;
    }
    for (int k = 0; k < 3; ++k) {
      if (a[i].position[k] != b[i].position[k]) return false;
    }
  }
  return true;
}

}  // namespace bf6d
