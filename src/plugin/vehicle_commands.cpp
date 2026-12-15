#include "plugin/vehicle_commands.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "core/protocol.h"
#include "core/vehicle_kinds.h"
#include "plugin/director.h"
#include "plugin/drawn_pins.h"
#include "plugin/drive_commands.h"
#include "plugin/fly.h"
#include "plugin/ground.h"
#include "plugin/vehicles.h"

namespace bf6d::vehicle_commands {
namespace {

using protocol::Reply;
using Tokens = std::vector<std::string>;

constexpr float kPi = 3.14159265f;

std::string Number(double value) {
  char text[48];
  std::snprintf(text, sizeof(text), "%.4f", value);
  return text;
}

std::string Floats(const float* values, size_t count) {
  std::string list = "[";
  for (size_t i = 0; i < count; ++i) {
    if (i) list.push_back(',');
    list += Number(values[i]);
  }
  return list + "]";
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

std::string Key(uint32_t id) {
  char text[16];
  std::snprintf(text, sizeof(text), "0x%08X", id);
  return text;
}

std::string KindReply(const VehicleKind& kind) {
  return Reply()
      .Str("key", Key(kind.id))
      .Str("title", kind.title)
      .Str("version", kind.version)
      .Str("group", VehicleGroupTitle(kind.group))
      .Str("path", kind.path)
      .Done();
}

// "[{"frame": 120, "kind": "explode"}, ...]"
std::string CuesOf(int item) {
  std::string out = "[";
  for (const VehicleCue& cue : director::VehicleCuesOf(item)) {
    if (out.size() > 1) out.push_back(',');
    out += Reply().U64("frame", static_cast<uint64_t>(cue.frame)).Str("kind", VehicleCueName(cue.kind)).Done();
  }
  out.push_back(']');
  return out;
}

std::string FilmVehiclesReply() {
  std::string list = "[";
  for (const director::VehicleState& one : director::FilmVehicles()) {
    if (list.size() > 1) list.push_back(',');
    list += Reply()
                .U64("item", static_cast<uint64_t>(one.item))
                .Str("name", one.name)
                .Str("label", one.label)
                .Str("kit", one.kit)
                .Raw("position", Floats(one.position, 3))
                .Raw("heading", Number(one.heading))
                .Bool("hidden", one.hidden)
                .Bool("engine", one.engine)
                .Raw("rpm", Number(one.now.rpm))
                .Bool("looked", one.now.looked)
                .Bool("made", one.now.made)
                .Bool("placed", one.now.placed)
                .Bool("failed", one.now.failed)
                .Str("note", one.now.note)
                .U64("waiting", static_cast<uint64_t>(one.now.waiting))
                .Raw("at", Floats(one.now.position, 3))
                .U64("crew", one.now.crew)
                .Raw("distance", Number(one.now.distance))
                .Bool("moving", one.now.moving)   // along one of its drives now
                .Bool("wrecked", one.now.wrecked)
                .Raw("cues", CuesOf(one.item))
                .Raw("lag_ms", Number(one.now.lag_ms))
                .Done();
  }
  list.push_back(']');
  return Reply().Bool("ok", true).Raw("vehicles", list).Done();
}

// The ground `metres` ahead of the camera along the way it looks (level), and the heading that shows a
// vehicle there side on, its front to the right of the picture.
bool Ahead(float metres, float ground[3], float* degrees, std::string* error) {
  const fly::State camera = fly::Get();
  if (!camera.flying) {
    *error = "the free camera is off: no camera to place it ahead of";
    return false;
  }
  const float x = camera.position[0] - std::sin(camera.yaw) * metres;
  const float z = camera.position[2] - std::cos(camera.yaw) * metres;
  const float from[3] = {x, camera.position[1], z};
  const float to[3] = {x, camera.position[1] - 200.0f, z};
  float hit[3];
  if (!ground::CastNextFrame(from, to, hit, 1500, error)) {
    if (error->empty()) *error = "no ground under that place";
    return false;
  }
  ground[0] = x;
  ground[1] = hit[1];
  ground[2] = z;
  *degrees = (camera.yaw - kPi * 0.5f) * 180.0f / kPi;
  return true;
}

}  // namespace

std::string Vehicle(const Tokens& t) {
  const std::string usage =
      "usage: vehicle kinds [words] | vehicle state | vehicle followers | vehicle follower <address> "
      "pause|resume|start|stop | vehicle event <item> destroy|selfdestruct|enable|disable|0x<hash> | "
      "vehicle quiet on|off|state | vehicle pin on|off|state | vehicle drive state|tilt|glide|reread";
  if (t.size() < 2) return protocol::Error(usage);
  if (t[1] == "drive") return drive_commands::Vehicle(t);
  // The film's pose handed to the game for a vehicle's drawn body (plugin/drawn_pins.h). Off for the
  // census and the recorder's player, which stand on the same calls.
  if (t[1] == "pin" && t.size() == 3 && (t[2] == "on" || t[2] == "off" || t[2] == "state")) {
    if (t[2] != "state") drawn_pins::Enable(t[2] == "on");
    const drawn_pins::State state = drawn_pins::Get();
    return Reply()
        .Bool("ok", true)
        .Bool("supported", state.supported)
        .Bool("enabled", state.enabled)
        .Bool("holding", state.holding)
        .U64("pins", static_cast<uint64_t>(state.pins))
        .U64("given", state.given)
        .U64("refused", state.refused)
        .Raw("behind", Number(state.behind))
        .Raw("turn_off", Number(state.turn_off))
        .Str("note", state.note)
        .Done();
  }
  if (t[1] == "quiet" && t.size() == 3 && (t[2] == "on" || t[2] == "off" || t[2] == "state")) {
    if (t[2] != "state") vehicles::SetQuiet(t[2] == "on");
    const vehicles::State state = vehicles::Get();
    return Reply()
        .Bool("ok", true)
        .Bool("quiet", state.quiet)
        .U64("quiet_makes", state.quiet_makes)
        .Str("last_cut", vehicles::CutNames(state.last_cut))
        .Done();
  }
  if (t[1] == "followers" && t.size() == 2) {
    std::string list = "[";
    for (const vehicles::Follower& one : vehicles::Followers()) {
      if (list.size() > 1) list.push_back(',');
      list += Reply()
                  .Addr("follower", one.address)
                  .U64("state", one.state)
                  .Addr("body", one.body)
                  .U64("item", static_cast<uint64_t>(one.item))
                  .Done();
    }
    list.push_back(']');
    return Reply().Bool("ok", true).Raw("followers", list).Done();
  }
  if (t[1] == "follower" && t.size() == 4) {
    uint64_t address = 0;
    if (!protocol::ParseU64(t[2], &address)) return protocol::Error(usage);
    std::string error;
    if (!vehicles::TellFollower(static_cast<uintptr_t>(address), t[3], &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  // vehicle event <item> destroy|selfdestruct|enable|disable|0x<hash>: research for the Explode cue.
  if (t[1] == "event" && t.size() == 4) {
    uint64_t item = 0;
    if (!protocol::ParseU64(t[2], &item)) return protocol::Error(usage);
    std::string error;
    uint32_t sent = 0;
    if (!vehicles::TellVehicle(static_cast<int>(item), t[3], &sent, &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).U64("item", item).Addr("event", sent).Done();
  }
  if (t[1] == "kinds" && t.size() <= 3) {
    const std::vector<VehicleKind> kinds = vehicles::Kinds();
    std::string list = "[";
    int named = -1;
    if (t.size() == 3) {
      named = FindVehicleKind(kinds, t[2]);
      if (named < 0) return protocol::Error("no vehicle of the game's is '" + t[2] + "'");
      list += KindReply(kinds[static_cast<size_t>(named)]);
    }
    size_t groups[kVehicleGroups] = {};
    for (size_t i = 0; i < kinds.size(); ++i) {
      ++groups[static_cast<size_t>(kinds[i].group)];
      if (static_cast<int>(i) == named) continue;
      if (list.size() > 1) list.push_back(',');
      list += KindReply(kinds[i]);
    }
    list.push_back(']');
    std::string by_group = "{";
    for (int g = 0; g < kVehicleGroups; ++g) {
      if (g) by_group.push_back(',');
      by_group += std::string("\"") + VehicleGroupTitle(static_cast<VehicleGroup>(g)) + "\":" + std::to_string(groups[g]);
    }
    by_group.push_back('}');
    return Reply().Bool("ok", true).U64("count", kinds.size()).Raw("groups", by_group).Raw("kinds", list).Done();
  }
  if (t[1] == "state" && t.size() == 2) {
    const vehicles::State state = vehicles::Get();
    std::string held = "[";
    for (const vehicles::Held& one : state.held) {
      if (held.size() > 1) held.push_back(',');
      held += Reply()
                  .U64("item", static_cast<uint64_t>(one.item))
                  .Str("key", Key(one.kind))
                  .Addr("vehicle", one.vehicle)
                  .Addr("handle", one.handle)
                  .Addr("spawner", one.spawner)
                  .Raw("position", Floats(one.position, 3))
                  .Raw("heading", Number(one.heading))
                  .Bool("placed", one.placed)
                  .U64("puts", one.puts)
                  .U64("crew", one.crew)
                  .Bool("failed", one.failed)
                  .Bool("stuck", one.stuck)
                  .Bool("moving", one.moving)
                  .Bool("wrecked", one.wrecked)
                  .Bool("rotors", one.rotors)
                  .Bool("engine", one.engine)
                  .Raw("rpm", Number(one.rpm))
                  .Raw("lag_ms", Number(one.lag_ms))
                  .Str("note", one.note)
                  .Done();
    }
    held.push_back(']');
    return Reply()
        .Bool("ok", true)
        .Bool("supported", state.supported)
        .Bool("running", state.running)
        .U64("serial", state.serial)
        .U64("kept", state.kept)
        .U64("made", state.made)
        .U64("removed", state.removed)
        .U64("waits", state.waits)
        .U64("remove_thread", state.remove_thread)
        .U64("remove_from", state.remove_from)
        .U64("remove_to", state.remove_to)
        .U64("puts", state.puts)
        .U64("paused", state.paused)
        .U64("resumed", state.resumed)
        .U64("spawners", state.spawners)
        .U64("followers", state.followers)
        .U64("kinds", state.kinds)
        .Bool("quiet", state.quiet)
        .U64("quiet_makes", state.quiet_makes)
        .Str("last_cut", vehicles::CutNames(state.last_cut))
        .Bool("level_blasted", vehicles::LevelBlasted())
        .U64("blast_count", vehicles::BlastCount())
        .Str("error", state.error)
        .Raw("held", held)
        .Done();
  }
  return protocol::Error(usage);
}

std::string Film(const Tokens& t) {
  const std::string usage =
      "usage: film vehicle list | film vehicle add <kind> x y z [deg] | film vehicle add <kind> here [metres] [deg] | "
      "film vehicle move <item> x y z [deg] | film vehicle turn <item> <deg> | film vehicle version <item> <kind> | "
      "film vehicle show <item> on|off | film vehicle engine <item> on|off | film vehicle remove <item> | "
      "film vehicle remake <item> | film vehicle cue <item> explode <frame> | film vehicle uncue <item> <frame>";
  if (t.size() < 3) return protocol::Error(usage);
  std::string error;
  const std::string& verb = t[2];
  if (verb == "list" && t.size() == 3) return FilmVehiclesReply();
  if (verb == "add" && t.size() >= 5) {
    float ground[3] = {};
    float degrees = 0;
    if (t[4] == "here" && t.size() <= 7) {
      float metres = 12.0f;
      if (t.size() >= 6 && !ParseFloat(t[5], &metres)) return protocol::Error(usage);
      if (!Ahead(metres, ground, &degrees, &error)) return protocol::Error(error);
      if (t.size() == 7 && !ParseFloat(t[6], &degrees)) return protocol::Error(usage);
    } else if (t.size() == 7 || t.size() == 8) {
      for (int i = 0; i < 3; ++i) {
        if (!ParseFloat(t[4 + static_cast<size_t>(i)], &ground[i])) return protocol::Error(usage);
      }
      if (t.size() == 8 && !ParseFloat(t[7], &degrees)) return protocol::Error(usage);
    } else {
      return protocol::Error(usage);
    }
    const int item = director::AddVehicle(t[3], ground, degrees, &error);
    if (item == 0) return protocol::Error(error);
    return Reply().Bool("ok", true).U64("item", static_cast<uint64_t>(item)).Raw("ground", Floats(ground, 3)).Done();
  }
  int item = 0;
  if (t.size() < 4 || !ParseInt(t[3], &item)) return protocol::Error(usage);
  bool done = false;
  if (verb == "move" && (t.size() == 7 || t.size() == 8)) {
    float ground[3] = {};
    float degrees = -10000.0f;
    for (int i = 0; i < 3; ++i) {
      if (!ParseFloat(t[4 + static_cast<size_t>(i)], &ground[i])) return protocol::Error(usage);
    }
    if (t.size() == 8 && !ParseFloat(t[7], &degrees)) return protocol::Error(usage);
    done = director::MoveVehicle(item, ground, degrees, &error);
  } else if (verb == "turn" && t.size() == 5) {
    float degrees = 0;
    if (!ParseFloat(t[4], &degrees)) return protocol::Error(usage);
    bool found = false;
    for (const director::VehicleState& one : director::FilmVehicles()) {
      if (one.item != item) continue;
      found = true;
      done = director::MoveVehicle(item, one.position, degrees, &error);
    }
    if (!found) return protocol::Error("no vehicle " + std::to_string(item) + " in the film");
  } else if (verb == "version" && t.size() == 5) {
    done = director::RecastVehicle(item, t[4], &error);
  } else if (verb == "show" && t.size() == 5 && (t[4] == "on" || t[4] == "off")) {
    done = director::ShowVehicle(item, t[4] == "on", &error);
  } else if (verb == "engine" && t.size() == 5 && (t[4] == "on" || t[4] == "off")) {
    done = director::SetVehicleEngine(item, t[4] == "on", &error);
  } else if (verb == "remove" && t.size() == 4) {
    done = director::RemoveVehicle(item, &error);
  } else if (verb == "cue" && t.size() == 6 && t[4] == "explode") {
    int frame = 0;
    if (!ParseInt(t[5], &frame)) return protocol::Error(usage);
    done = director::AddVehicleCue(item, frame, &error);
  } else if (verb == "uncue" && t.size() == 5) {
    int frame = 0;
    if (!ParseInt(t[4], &frame)) return protocol::Error(usage);
    done = director::RemoveVehicleCue(item, frame, &error);
  } else if (verb == "remake" && t.size() == 4) {
    done = director::RemakeVehicle(item, &error);
  } else {
    return protocol::Error(usage);
  }
  if (!done) return protocol::Error(error);
  return FilmVehiclesReply();
}

}  // namespace bf6d::vehicle_commands
