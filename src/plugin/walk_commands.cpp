#include "plugin/walk_commands.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include "core/json.h"
#include "core/protocol.h"
#include "core/walk_plan.h"
#include "plugin/director.h"
#include "plugin/walker.h"

namespace bf6d::walk_commands {
namespace {

using protocol::Reply;
using Tokens = std::vector<std::string>;

std::string Number(double value) {
  char text[48];
  std::snprintf(text, sizeof(text), "%.4f", value);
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

const char* StatusName(MoveStatus status) {
  switch (status) {
    case MoveStatus::Going:
      return "going";
    case MoveStatus::Waiting:
      return "waiting";
    case MoveStatus::Over:
      return "over";
    case MoveStatus::NoPath:
      return "no path";
    default:
      return "none";
  }
}

std::string WalkerReply(uintptr_t soldier) {
  const walker::State s = walker::Read(soldier);
  if (!s.found) return protocol::Error(s.error);
  const walker::Counts counts = walker::Get();
  return Reply()
      .Bool("ok", true)
      .Addr("server", s.server)
      .U64("slot", static_cast<uint64_t>(s.slot))
      .Addr("follower", s.follower)
      .Addr("body", s.body)
      .U64("state", static_cast<uint64_t>(s.state))
      .U64("last_id", s.last_id)
      .U64("active", s.active)
      .U64("queued", s.queued)
      .Bool("enabled", s.enabled)
      .Bool("in_state", s.in_state)
      .Bool("following", s.following)
      .Raw("top_speed", Number(s.top_speed))
      .Raw("scale", Number(s.scale))
      .U64("move_speed", s.move_speed)
      .Raw("order_speed", std::to_string(s.order_speed))
      .Raw("fraction_walk", Number(s.walk))
      .Raw("fraction_run", Number(s.run))
      .Raw("fraction_patrol", Number(s.patrol))
      .Raw("fraction_slow_walk", Number(s.slow_walk))
      .Raw("fraction_investigate_walk", Number(s.investigate_walk))
      .Raw("fraction_investigate_run", Number(s.investigate_run))
      .Raw("arrival_factor", Number(s.arrival_factor))
      .Raw("arrival_distance", Number(s.arrival_distance))
      .Raw("arrival_radius", Number(s.arrival_radius))
      .Raw("path", std::to_string(s.path))
      .Addr("path_flags", s.path_flags)
      .Raw("x", Number(s.position[0]))
      .Raw("y", Number(s.position[1]))
      .Raw("z", Number(s.position[2]))
      .Raw("heading", Number(s.heading))
      .U64("sent", s.sent)
      .Raw("sent_seconds", Number(s.sent_seconds))
      .Str("status", StatusName(s.status))
      .Bool("gave_up", walker::GaveUp(soldier))
      .U64("walks_sent", counts.sent)
      .U64("walks_halted", counts.halted)
      .U64("walks_failed", counts.failed)
      .U64("walks_no_path", counts.no_path)
      .Str("walk_error", counts.error)
      .Done();
}

// "[{"at": 90, "gait": "run"}, ...]": frames after the walk's start.
std::string GaitKeys(const std::vector<GaitKey>& keys) {
  std::string out = "[";
  for (const GaitKey& key : keys) {
    if (out.size() > 1) out.push_back(',');
    out += Reply().U64("at", static_cast<uint64_t>(key.at)).Str("gait", GaitName(key.gait)).Done();
  }
  out.push_back(']');
  return out;
}

std::string WalkList() {
  std::string list = "[";
  for (const director::WalkState& walk : director::Walks()) {
    if (list.size() > 1) list.push_back(',');
    list += Reply()
                .U64("item", static_cast<uint64_t>(walk.item))
                .U64("index", static_cast<uint64_t>(walk.index))
                .U64("start", static_cast<uint64_t>(walk.walk.start))
                .U64("frames", static_cast<uint64_t>(walk.frames))
                .Str("gait", GaitName(walk.walk.gait))
                .Raw("gait_keys", GaitKeys(walk.walk.gait_keys))
                .Raw("curve", Number(walk.walk.curve))
                .Raw("pace", Number(walk.walk.pace))
                .Raw("metres", Number(walk.metres))
                .Raw("seconds", Number(walk.seconds))
                .Bool("walking", walk.walking)
                .Raw("points", Points(walk.walk.points))
                .Str("take", walk.walk.name)   // "" for a drawn walk
                .U64("take_keys", walk.walk.take.size())
                .Done();
  }
  list.push_back(']');
  return Reply().Bool("ok", true).Raw("walks", list).Done();
}

// The walk `index` of the actor `item`, as the film has it.
bool FindWalk(int item, int index, Walk* out) {
  for (const director::WalkState& walk : director::Walks()) {
    if (walk.item == item && walk.index == index) {
      *out = walk.walk;
      return true;
    }
  }
  return false;
}

}  // namespace

bool IsStageWalk(const std::string& verb) {
  return verb == "walk" || verb == "walking" || verb == "walker" || verb == "halt";
}

std::string Stage(const Tokens& t) {
  const std::string usage =
      "usage: stage walk <soldier> walk|run <x> <y> <z> [<x> <y> <z> ...] | stage walking <soldier> | "
      "stage halt <soldier>";
  uint64_t soldier = 0;
  if (t.size() < 3 || !protocol::ParseU64(t[2], &soldier) || !soldier) return protocol::Error(usage);
  std::string error;
  if ((t[1] == "walking" || t[1] == "walker") && t.size() == 3) return WalkerReply(static_cast<uintptr_t>(soldier));
  if (t[1] == "halt" && t.size() == 3) {
    if (!walker::Halt(static_cast<uintptr_t>(soldier), &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  if (t[1] == "walk" && t.size() >= 7) {
    Gait gait = Gait::Walk;
    std::vector<WalkPoint> points;
    if (!GaitFromName(t[3], &gait) || !ParsePoints(t, 4, &points)) return protocol::Error(usage);
    const uint32_t id = walker::Go(static_cast<uintptr_t>(soldier), points, gait, &error);
    if (!id) return protocol::Error(error);
    return Reply().Bool("ok", true).U64("id", id).U64("points", points.size()).Str("gait", GaitName(gait)).Done();
  }
  return protocol::Error(usage);
}

std::string Film(const Tokens& t) {
  const std::string usage =
      "usage: film walk list | film walk add <actor> <frame> walk|run|crouch <x> <y> <z> [...] | "
      "film walk points <actor> <index> <x> <y> <z> [...] | film walk gait <actor> <index> walk|run|crouch | "
      "film walk start <actor> <index> <frame> | film walk curve <actor> <index> <0 to 1> | "
      "film walk gaitkey <actor> <index> <frame> walk|run|crouch | film walk ungaitkey <actor> <index> <frame> | "
      "film walk pace <actor> <index> <0.4 to 1> | film walk remove <actor> <index> | film walk at <actor> <frame> | "
      "film walk take <actor> <frame> <file of [[seconds, x, y, z, heading], ...]>";
  std::string error;
  if (t.size() == 3 && t[2] == "list") return WalkList();
  int item = 0;
  if (t.size() < 5 || !ParseInt(t[3], &item)) return protocol::Error(usage);
  if (t[2] == "at" && t.size() == 5) {
    float frame = 0;
    if (!ParseFloat(t[4], &frame)) return protocol::Error(usage);
    Stand stand;
    if (!director::WalkStand(item, frame, &stand)) return protocol::Error("no actor " + std::to_string(item) + " in the film");
    return Reply()
        .Bool("ok", true)
        .Raw("x", Number(stand.position[0]))
        .Raw("y", Number(stand.position[1]))
        .Raw("z", Number(stand.position[2]))
        .Raw("heading", Number(stand.heading))
        .Raw("walk", std::to_string(stand.walk))
        .Raw("seconds", Number(stand.seconds))
        .Raw("metres", Number(stand.metres))
        .Done();
  }
  // A take from a file of samples, [[seconds, x, y, z, heading], ...] (as `record` would take them
  // of the person's soldier), thinned to its keys and put on the actor's track at the frame.
  if (t[2] == "take" && t.size() == 6) {
    int start = 0;
    if (!ParseInt(t[4], &start)) return protocol::Error(usage);
    std::ifstream file(t[5], std::ios::binary);
    if (!file) return protocol::Error("cannot read " + t[5]);
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    json::Value samples;
    if (!json::Parse(text, &samples, &error) || !samples.is_array()) return protocol::Error("not a list of samples: " + error);
    std::vector<BodySample> body;
    for (const json::Value& one : samples.items()) {
      if (!one.is_array() || one.items().size() != 5) continue;
      BodySample s;
      s.seconds = one.items()[0].as_number();
      for (int i = 0; i < 3; ++i) s.place[static_cast<size_t>(i)] = static_cast<float>(one.items()[1 + i].as_number());
      s.heading = static_cast<float>(one.items()[4].as_number());
      body.push_back(s);
    }
    if (director::AddActorTake(item, start, KeysOfBody(body), &error) < 0) return protocol::Error(error);
    return WalkList();
  }
  if (t[2] == "add" && t.size() >= 9) {
    int start = 0;
    Gait gait = Gait::Walk;
    std::vector<WalkPoint> points;
    if (!ParseInt(t[4], &start) || !GaitFromName(t[5], &gait) || !ParsePoints(t, 6, &points)) return protocol::Error(usage);
    if (director::AddWalk(item, start, gait, points, &error) < 0) return protocol::Error(error);
    return WalkList();
  }
  int index = 0;
  if (!ParseInt(t[4], &index)) return protocol::Error(usage);
  if (t[2] == "remove" && t.size() == 5) {
    if (!director::RemoveWalk(item, index, &error)) return protocol::Error(error);
    return WalkList();
  }
  Walk walk;
  if (!FindWalk(item, index, &walk)) return protocol::Error("no such walk");
  if (t[2] == "points" && t.size() >= 8) {
    walk.points.clear();
    if (!ParsePoints(t, 5, &walk.points)) return protocol::Error(usage);
  } else if (t[2] == "gait" && t.size() == 6) {
    if (!GaitFromName(t[5], &walk.gait)) return protocol::Error(usage);
  } else if (t[2] == "gaitkey" && t.size() == 7) {
    // The gait he goes in from a film frame on: a key `frame - start` frames into the walk.
    int frame = 0;
    Gait gait = Gait::Walk;
    if (!ParseInt(t[5], &frame) || !GaitFromName(t[6], &gait)) return protocol::Error(usage);
    if (frame <= walk.start) return protocol::Error("a gait key goes after the walk's first frame: his gait there is the walk's own");
    walk.gait_keys.push_back(GaitKey{frame - walk.start, gait});
    SettleGaitKeys(&walk.gait_keys);
  } else if (t[2] == "ungaitkey" && t.size() == 6) {
    int frame = 0;
    if (!ParseInt(t[5], &frame)) return protocol::Error(usage);
    const size_t before = walk.gait_keys.size();
    walk.gait_keys.erase(std::remove_if(walk.gait_keys.begin(), walk.gait_keys.end(),
                                        [&](const GaitKey& key) { return walk.start + key.at == frame; }),
                         walk.gait_keys.end());
    if (walk.gait_keys.size() == before) return protocol::Error("no gait key at frame " + std::to_string(frame));
  } else if (t[2] == "start" && t.size() == 6) {
    if (!ParseInt(t[5], &walk.start)) return protocol::Error(usage);
  } else if (t[2] == "curve" && t.size() == 6) {
    if (!ParseFloat(t[5], &walk.curve) || walk.curve < 0 || walk.curve > 1) return protocol::Error("a curve is 0 (straight) to 1");
  } else if (t[2] == "pace" && t.size() == 6) {
    if (!ParseFloat(t[5], &walk.pace) || walk.pace < kSlowestPace || walk.pace > kFastestPace) {
      return protocol::Error("a pace is 0.4 (a slow walk) to 1 (the gait's own)");
    }
  } else {
    return protocol::Error(usage);
  }
  if (!director::EditWalk(item, index, walk, &error)) return protocol::Error(error);
  return WalkList();
}

}  // namespace bf6d::walk_commands
