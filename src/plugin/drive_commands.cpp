#include "plugin/drive_commands.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include "core/drive_plan.h"
#include "core/json.h"
#include "core/protocol.h"
#include "core/walk_plan.h"
#include "plugin/director.h"
#include "plugin/vehicles.h"

namespace bf6d::drive_commands {
namespace {

using protocol::Reply;
using Tokens = std::vector<std::string>;

constexpr double kDegrees = 180.0 / 3.14159265358979323846;

std::string Number(double value) {
  char text[48];
  std::snprintf(text, sizeof(text), "%.4f", std::isfinite(value) ? value : 0.0);
  return text;
}

bool ParseFloat(const std::string& text, float* out) {
  char* end = nullptr;
  const double value = std::strtod(text.c_str(), &end);
  if (end == text.c_str() || *end != 0 || !std::isfinite(value)) return false;
  *out = static_cast<float>(value);
  return true;
}

bool ParseInt(const std::string& text, int* out) {
  uint64_t value = 0;
  if (!protocol::ParseU64(text, &value) || value > 0x7FFFFFFF) return false;
  *out = static_cast<int>(value);
  return true;
}

// x y z, three at a time, from t[from] to the end.
bool ParsePoints(const Tokens& t, size_t from, std::vector<WalkPoint>* out) {
  if (from >= t.size() || (t.size() - from) % 3 != 0) return false;
  for (size_t i = from; i < t.size(); i += 3) {
    WalkPoint point{};
    for (size_t k = 0; k < 3; ++k) {
      if (!ParseFloat(t[i + k], &point[k])) return false;
    }
    out->push_back(point);
  }
  return true;
}

std::string Points(const std::vector<WalkPoint>& points) {
  std::string list = "[";
  for (const WalkPoint& point : points) {
    if (list.size() > 1) list.push_back(',');
    list += "[" + Number(point[0]) + "," + Number(point[1]) + "," + Number(point[2]) + "]";
  }
  return list + "]";
}

std::string Triple(const float v[3]) { return "[" + Number(v[0]) + "," + Number(v[1]) + "," + Number(v[2]) + "]"; }

std::string Quad(const float v[4]) {
  return "[" + Number(v[0]) + "," + Number(v[1]) + "," + Number(v[2]) + "," + Number(v[3]) + "]";
}

// Degrees in (-180, 180].
double Degrees(double radians) {
  double degrees = std::fmod(radians * kDegrees, 360.0);
  if (degrees <= -180.0) degrees += 360.0;
  if (degrees > 180.0) degrees -= 360.0;
  return degrees;
}

std::string ClashReply(const DriveClash& clash) {
  return Reply()
      .Raw("item", std::to_string(clash.item))
      .Raw("frame", std::to_string(clash.frame))
      .Raw("blocker", std::to_string(clash.blocker))   // -1: the person's own soldier
      .Bool("still", clash.still)
      .Done();
}

// A vehicle's drives as the film has them, timed, and how its kind goes.
std::string Listing(int item) {
  director::DriveListing listing;
  std::string error;
  if (!director::DriveListingOf(item, &listing, &error)) return protocol::Error(error);
  std::string drives = "[";
  for (size_t i = 0; i < listing.drives.size(); ++i) {
    const Drive& drive = listing.drives[i];
    const DriveBlock block = i < listing.blocks.size() ? listing.blocks[i] : DriveBlock{};
    if (drives.size() > 1) drives.push_back(',');
    drives += Reply()
                  .U64("index", i)
                  .U64("start", static_cast<uint64_t>(block.start))
                  .U64("frames", static_cast<uint64_t>(block.frames))
                  .Raw("metres", Number(block.metres))
                  .Raw("seconds", Number(block.seconds))
                  .Raw("speed", Number(DriveSpeed(drive, listing.timing)))   // what it goes at
                  .Raw("asked", Number(drive.speed))                         // 0: its kind's own
                  .Raw("curve", Number(drive.curve))
                  .Bool("rolling_start", drive.rolling_start)
                  .Bool("rolling_end", drive.rolling_end)
                  .Raw("points", Points(drive.points))
                  .Raw("from", Triple(block.from.data()))
                  .Raw("to", Triple(block.to.data()))
                  .Str("take", drive.take.empty() ? std::string() : drive.name)   // "" for a drawn drive
                  .U64("take_keys", drive.take.size())
                  .Done();
  }
  drives.push_back(']');
  return Reply()
      .Bool("ok", true)
      .U64("item", static_cast<uint64_t>(listing.item))
      .Str("name", listing.name)
      .Str("kit", listing.kit)
      .Str("mover", VehicleMoverName(listing.mover))
      .Raw("size", "[" + Number(listing.size.length) + "," + Number(listing.size.width) + "]")
      .U64("fps", static_cast<uint64_t>(listing.fps))
      .Raw("cruise", Number(listing.timing.cruise))
      .Raw("slowest", Number(listing.timing.slowest))
      .Raw("fastest", Number(listing.timing.fastest))
      .Bool("track", listing.track)
      .Bool("profiled", listing.profiled)
      .Raw("clash", ClashReply(listing.clash))
      .Raw("drives", drives)
      .Done();
}

// The drive `index` of the vehicle `item`, as the film has it; false with the reason.
bool FindDrive(int item, int index, Drive* out, std::string* error) {
  director::DriveListing listing;
  if (!director::DriveListingOf(item, &listing, error)) return false;
  if (index < 0 || index >= static_cast<int>(listing.drives.size())) {
    *error = "no such drive";
    return false;
  }
  *out = listing.drives[static_cast<size_t>(index)];
  return true;
}

std::string Clashes() {
  const director::DriveClashes now = director::DriveClashesNow();
  std::string clashes = "[";
  for (const DriveClash& clash : now.clashes) {
    if (clashes.size() > 1) clashes.push_back(',');
    clashes += ClashReply(clash);
  }
  clashes.push_back(']');
  std::string warnings = "[";
  for (const DriveWarning& warning : now.warnings) {
    if (warnings.size() > 1) warnings.push_back(',');
    warnings += Reply()
                    .Raw("item", std::to_string(warning.item))
                    .Raw("frame", std::to_string(warning.frame))
                    .Raw("actor", std::to_string(warning.actor))
                    .Done();
  }
  warnings.push_back(']');
  return Reply().Bool("ok", true).Bool("profiled", now.profiled).Raw("clashes", clashes).Raw("warnings", warnings).Done();
}

std::string PoseAt(int item, float frame) {
  director::DrivePose at;
  std::string error;
  if (!director::DrivePoseAt(item, frame, &at, &error)) return protocol::Error(error);
  return Reply()
      .Bool("ok", true)
      .U64("item", static_cast<uint64_t>(item))
      .Raw("frame", Number(frame))
      .Raw("x", Number(at.pose.position[0]))
      .Raw("y", Number(at.pose.position[1]))
      .Raw("z", Number(at.pose.position[2]))
      .Raw("heading", Number(Degrees(at.pose.heading)))
      .Raw("pitch", Number(at.pose.pitch * kDegrees))
      .Raw("bank", Number(at.pose.bank * kDegrees))
      .Raw("rotation", Quad(at.pose.rotation))
      .Raw("drive", std::to_string(at.drive))
      .Bool("track", at.track)
      .Bool("held", at.held)
      .Bool("profiled", at.profiled)
      .Done();
}

// A drive taken from a file of samples, [[seconds, x, y, z, heading], ...] (as `record` takes them),
// thinned to its keys (core/walk_plan.h KeysOfBody).
bool ReadTake(const std::string& path, std::vector<BodyKey>* keys, std::string* error) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    *error = "cannot read " + path;
    return false;
  }
  const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  json::Value samples;
  std::string why;
  if (!json::Parse(text, &samples, &why) || !samples.is_array()) {
    *error = "not a list of samples: " + why;
    return false;
  }
  std::vector<BodySample> body;
  for (const json::Value& one : samples.items()) {
    if (!one.is_array() || one.items().size() != 5) continue;
    BodySample s;
    s.seconds = one.items()[0].as_number();
    for (int i = 0; i < 3; ++i) s.place[static_cast<size_t>(i)] = static_cast<float>(one.items()[1 + i].as_number());
    s.heading = static_cast<float>(one.items()[4].as_number());
    body.push_back(s);
  }
  *keys = KeysOfBody(body);
  return true;
}

std::string DriveState() {
  const vehicles::DriveState keeper = vehicles::GetDrives();
  const director::DriveGround ground = director::DriveGroundState();
  std::string movers = "[";
  for (const vehicles::Mover& mover : keeper.movers) {
    if (movers.size() > 1) movers.push_back(',');
    movers += Reply()
                  .U64("item", static_cast<uint64_t>(mover.item))
                  .Bool("made", mover.made)
                  .Bool("moving", mover.moving)
                  .Bool("lifting", mover.lifting)
                  .Bool("posed", mover.posed)
                  .Bool("waited", mover.waited)
                  .U64("posed_epoch", mover.posed_epoch)
                  .U64("writes", mover.writes)
                  .U64("stalls", mover.stalls)
                  .Raw("lag_ms", Number(mover.lag_ms))
                  .Raw("clock_frame", Number(mover.clock_frame))
                  .Raw("wanted", Triple(mover.wanted))
                  .Raw("wanted_turn", Quad(mover.wanted_turn))
                  .Raw("at", Triple(mover.at))
                  .Raw("turn", Quad(mover.turn))
                  .Str("error", mover.error)
                  .Done();
  }
  movers.push_back(']');
  return Reply()
      .Bool("ok", true)
      .Bool("supported", keeper.supported)
      .Bool("glide", keeper.glide)
      .Bool("tilt", ground.tilt)
      .Bool("reading", ground.reading)
      .U64("profiles", ground.profiles)
      .U64("wanted", ground.wanted)
      .U64("casts", ground.casts)
      .Bool("profiled", ground.profiled)
      .Bool("has_own", ground.has_own)
      .Raw("own", Triple(ground.own))
      .U64("world_serial", ground.world_serial)
      .U64("bakes", ground.bakes)
      .Raw("clock_frame", Number(keeper.clock_frame))
      .Raw("clock_rate", Number(keeper.clock_rate))
      .U64("epoch", keeper.epoch)
      .U64("glides", keeper.glides)
      .U64("writes", keeper.writes)
      .Raw("movers", movers)
      .Done();
}

}  // namespace

std::string Film(const Tokens& t) {
  const std::string usage =
      "usage: film drive list <item> | film drive add <item> <frame> <x> <y> <z> [...] | "
      "film drive points <item> <n> <x> <y> <z> [...] | film drive speed <item> <n> <m/s|0> | "
      "film drive seconds <item> <n> <s> | film drive start <item> <n> <frame> | film drive curve <item> <n> <0 to 1> | "
      "film drive rolling <item> <n> start|end on|off | film drive lift <item> <n> <metres> | "
      "film drive spin <item> <frame|off> | film drive remove <item> <n> | film drive at <item> <frame> | film drive clashes | "
      "film drive take <item> <frame> <file of [[seconds, x, y, z, heading], ...]>";
  std::string error;
  if (t.size() == 3 && t[2] == "clashes") return Clashes();
  int item = 0;
  if (t.size() < 4 || !ParseInt(t[3], &item)) return protocol::Error(usage);
  if (t[2] == "spin" && t.size() == 5) {
    int frame = -1;
    if (t[4] != "off" && (!ParseInt(t[4], &frame) || frame < 0)) return protocol::Error(usage);
    if (!director::SetSpinOut(item, frame, &error)) return protocol::Error(error);
    return Listing(item);
  }
  if (t[2] == "list" && t.size() == 4) return Listing(item);
  if (t[2] == "at" && t.size() == 5) {
    float frame = 0;
    if (!ParseFloat(t[4], &frame) || frame < 0) return protocol::Error(usage);
    return PoseAt(item, frame);
  }
  if (t[2] == "add" && t.size() >= 8) {
    int start = 0;
    std::vector<WalkPoint> points;
    if (!ParseInt(t[4], &start) || !ParsePoints(t, 5, &points)) return protocol::Error(usage);
    if (director::AddDrive(item, start, points, &error) < 0) return protocol::Error(error);
    return Listing(item);
  }
  if (t[2] == "take" && t.size() == 6) {
    int start = 0;
    if (!ParseInt(t[4], &start)) return protocol::Error(usage);
    std::vector<BodyKey> keys;
    if (!ReadTake(t[5], &keys, &error)) return protocol::Error(error);
    if (director::AddDriveTake(item, start, keys, &error) < 0) return protocol::Error(error);
    return Listing(item);
  }
  int index = 0;
  if (t.size() < 5 || !ParseInt(t[4], &index)) return protocol::Error(usage);
  if (t[2] == "remove" && t.size() == 5) {
    if (!director::RemoveDrive(item, index, &error)) return protocol::Error(error);
    return Listing(item);
  }
  if (t[2] == "seconds" && t.size() == 6) {
    float seconds = 0;
    if (!ParseFloat(t[5], &seconds)) return protocol::Error(usage);
    if (!director::SetDriveSeconds(item, index, seconds, &error)) return protocol::Error(error);
    return Listing(item);
  }
  if (t[2] == "lift" && t.size() == 6) {
    float metres = 0;
    if (!ParseFloat(t[5], &metres)) return protocol::Error(usage);
    if (!director::LiftDrive(item, index, metres, &error)) return protocol::Error(error);
    return Listing(item);
  }
  const bool known = t[2] == "points" || t[2] == "speed" || t[2] == "start" || t[2] == "curve" || t[2] == "rolling";
  if (!known) return protocol::Error(usage);
  Drive drive;
  if (!FindDrive(item, index, &drive, &error)) return protocol::Error(error);
  if (t[2] == "points" && t.size() >= 8) {
    drive.points.clear();
    if (!ParsePoints(t, 5, &drive.points)) return protocol::Error(usage);
  } else if (t[2] == "speed" && t.size() == 6) {
    if (!ParseFloat(t[5], &drive.speed) || drive.speed < 0) return protocol::Error(usage);
  } else if (t[2] == "start" && t.size() == 6) {
    if (!ParseInt(t[5], &drive.start)) return protocol::Error(usage);
  } else if (t[2] == "curve" && t.size() == 6) {
    if (!ParseFloat(t[5], &drive.curve)) return protocol::Error(usage);
  } else if (t[2] == "rolling" && t.size() == 7 && (t[5] == "start" || t[5] == "end") && (t[6] == "on" || t[6] == "off")) {
    (t[5] == "start" ? drive.rolling_start : drive.rolling_end) = t[6] == "on";
  } else {
    return protocol::Error(usage);
  }
  if (!director::EditDrive(item, index, drive, &error)) return protocol::Error(error);
  return Listing(item);
}

std::string Vehicle(const Tokens& t) {
  const std::string usage = "usage: vehicle drive state | vehicle drive tilt on|off | vehicle drive glide on|off | "
                            "vehicle drive reread";
  if (t.size() == 3 && t[2] == "state") return DriveState();
  if (t.size() == 3 && t[2] == "reread") {
    director::ReadDriveGroundAgain();
    return DriveState();
  }
  if (t.size() == 4 && (t[3] == "on" || t[3] == "off")) {
    if (t[2] == "tilt") {
      director::SetDriveTilt(t[3] == "on");
      return DriveState();
    }
    if (t[2] == "glide") {
      vehicles::SetGlide(t[3] == "on");
      return DriveState();
    }
  }
  return protocol::Error(usage);
}

}  // namespace bf6d::drive_commands
