#include "plugin/light_commands.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "core/light_track.h"
#include "core/protocol.h"
#include "plugin/director.h"
#include "plugin/fly.h"
#include "plugin/lights.h"

namespace bf6d::light_commands {
namespace {

using protocol::Reply;
using Tokens = std::vector<std::string>;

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

bool ParseOnOff(const std::string& text, bool* on) {
  if (text == "on") {
    *on = true;
    return true;
  }
  if (text == "off") {
    *on = false;
    return true;
  }
  return false;
}

float DistanceBetween(const float* a, const float* b) {
  const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

std::string LightReply(const lights::Light& light) {
  return Reply()
      .Bool("ok", true)
      .Addr("entity", light.entity)
      .Str("kind", LightKindName(light.kind))
      .Raw("position", Floats(light.position, 3))
      .Bool("on", light.on)
      .Bool("fades", light.fades)
      .Done();
}

std::string Keys(const std::vector<int>& keys, const std::vector<uint8_t>& switches) {
  std::string list = "[";
  for (size_t i = 0; i < keys.size(); ++i) {
    if (i) list.push_back(',');
    const bool on = i >= switches.size() || switches[i] != 0;
    list += "[" + std::to_string(keys[i]) + "," + (on ? "1" : "0") + "]";
  }
  return list + "]";
}

std::string FilmLightsReply() {
  std::string list = "[";
  for (const director::LightState& light : director::FilmLights()) {
    if (list.size() > 1) list.push_back(',');
    list += Reply()
                .U64("item", static_cast<uint64_t>(light.item))
                .Str("name", light.name)
                .Str("kind", LightKindName(light.kind))
                .Raw("position", Floats(light.position, 3))
                .Bool("used", light.used)
                .Raw("keys", Keys(light.keys, light.switches))
                .Raw("here", std::to_string(light.here))
                .Bool("looked", light.now.looked)   // false for a few ms after an add: found means nothing yet
                .Bool("found", light.now.found)
                .Bool("on", light.now.on)
                .Bool("held", light.now.held)
                .Bool("own", light.now.own)
                .U64("fights", static_cast<uint64_t>(std::max(0, light.now.fights)))
                .Bool("shared", light.now.shared)
                .Raw("distance", Number(light.now.distance))
                .Done();
  }
  list.push_back(']');
  return Reply().Bool("ok", true).Raw("lights", list).Done();
}

}  // namespace

std::string Light(const Tokens& t) {
  const std::string usage =
      "usage: light list [metres] [most] | light read <entity> | light set <entity> on|off [soft] | light state";
  if (t.size() < 2) return protocol::Error(usage);
  std::string error;
  if (t[1] == "list" && t.size() <= 4) {
    float metres = 1.0e9f;
    int most = 40;
    if (t.size() >= 3 && !ParseFloat(t[2], &metres)) return protocol::Error(usage);
    if (t.size() == 4 && !ParseInt(t[3], &most)) return protocol::Error(usage);
    const auto began = std::chrono::steady_clock::now();
    std::vector<lights::Light> all = lights::List();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    size_t counts[5] = {};
    size_t lit[5] = {};
    for (const lights::Light& light : all) {
      const size_t kind = static_cast<size_t>(light.kind);
      if (kind < 5) {
        ++counts[kind];
        lit[kind] += light.on ? 1 : 0;
      }
    }
    const fly::State camera = fly::Get();
    struct Near {
      const lights::Light* light;
      float distance;
    };
    std::vector<Near> near;
    for (const lights::Light& light : all) {
      const float distance = camera.flying ? DistanceBetween(camera.position, light.position) : -1.0f;
      if (distance <= metres) near.push_back(Near{&light, distance});
    }
    std::sort(near.begin(), near.end(), [](const Near& a, const Near& b) { return a.distance < b.distance; });
    if (near.size() > static_cast<size_t>(most)) near.resize(static_cast<size_t>(most));
    std::string list = "[";
    for (const Near& one : near) {
      if (list.size() > 1) list.push_back(',');
      list += Reply()
                  .Addr("entity", one.light->entity)
                  .Str("kind", LightKindName(one.light->kind))
                  .Raw("position", Floats(one.light->position, 3))
                  .Bool("on", one.light->on)
                  .Bool("fades", one.light->fades)
                  .Raw("distance", Number(one.distance))
                  .Done();
    }
    list.push_back(']');
    std::string by_kind = "{";
    for (size_t k = 0; k < 5; ++k) {
      if (k) by_kind.push_back(',');
      by_kind += std::string("\"") + LightKindName(static_cast<LightKind>(k)) + "\":[" + std::to_string(counts[k]) + "," +
                 std::to_string(lit[k]) + "]";
    }
    by_kind.push_back('}');
    return Reply()
        .Bool("ok", true)
        .U64("count", all.size())
        .Raw("by_kind", by_kind)   // kind: [found, on]
        .Raw("ms", Number(ms))
        .Raw("lights", list)
        .Done();
  }
  if (t[1] == "read" && t.size() == 3) {
    uint64_t entity = 0;
    if (!protocol::ParseU64(t[2], &entity)) return protocol::Error(usage);
    lights::Light light;
    if (!lights::Read(static_cast<uintptr_t>(entity), &light)) return protocol::Error("no light of the level there");
    return LightReply(light);
  }
  if (t[1] == "set" && (t.size() == 4 || (t.size() == 5 && t[4] == "soft"))) {
    uint64_t entity = 0;
    bool on = false;
    if (!protocol::ParseU64(t[2], &entity) || !ParseOnOff(t[3], &on)) return protocol::Error(usage);
    if (!lights::Switch(static_cast<uintptr_t>(entity), on, t.size() == 4, &error)) return protocol::Error(error);
    lights::Light light;
    if (!lights::Read(static_cast<uintptr_t>(entity), &light)) return protocol::Error("the light left the level");
    return LightReply(light);
  }
  if (t[1] == "state" && t.size() == 2) {
    const lights::State state = lights::Get();
    std::string held = "[";
    for (const lights::Held& one : state.held) {
      if (held.size() > 1) held.push_back(',');
      held += Reply()
                  .U64("item", static_cast<uint64_t>(one.item))
                  .Str("kind", LightKindName(one.kind))
                  .Raw("position", Floats(one.position, 3))
                  .Addr("entity", one.entity)
                  .Bool("on", one.on)
                  .Raw("wanted", std::to_string(one.wanted))
                  .Bool("held", one.held)
                  .Bool("own", one.own)
                  .U64("fights", static_cast<uint64_t>(std::max(0, one.fights)))
                  .Bool("shared", one.shared)
                  .Done();
    }
    held.push_back(']');
    return Reply()
        .Bool("ok", true)
        .Bool("supported", state.supported)
        .Bool("running", state.running)
        .Bool("playing", state.playing)
        .U64("serial", state.serial)
        .U64("kept", state.kept)
        .U64("switches", state.switches)
        .U64("give_backs", state.give_backs)
        .U64("batches", state.batches)
        .U64("failed", state.failed)
        .U64("lost", state.lost)
        .Str("error", state.error)
        .Raw("held", held)
        .Done();
  }
  return protocol::Error(usage);
}

std::string Film(const Tokens& t) {
  const std::string usage =
      "usage: film light list | film light add <entity> | film light key <item> on|off [frame] | "
      "film light use <item> on|off | film light remove <item>";
  if (t.size() < 3) return protocol::Error(usage);
  std::string error;
  const std::string& verb = t[2];
  if (verb == "list" && t.size() == 3) return FilmLightsReply();
  if (verb == "add" && t.size() == 4) {
    uint64_t entity = 0;
    if (!protocol::ParseU64(t[3], &entity)) return protocol::Error(usage);
    const int item = director::AddLight(static_cast<uintptr_t>(entity), &error);
    if (item == 0) return protocol::Error(error);
    return Reply().Bool("ok", true).U64("item", static_cast<uint64_t>(item)).Done();
  }
  int item = 0;
  if (t.size() < 4 || !ParseInt(t[3], &item)) return protocol::Error(usage);
  bool done = false;
  if (verb == "key" && (t.size() == 5 || t.size() == 6)) {
    bool on = false;
    int frame = -1;
    if (!ParseOnOff(t[4], &on) || (t.size() == 6 && !ParseInt(t[5], &frame))) return protocol::Error(usage);
    done = director::KeyLight(item, frame, on, &error);
  } else if (verb == "use" && t.size() == 5) {
    bool on = false;
    if (!ParseOnOff(t[4], &on)) return protocol::Error(usage);
    done = director::UseLight(item, on, &error);
  } else if (verb == "remove" && t.size() == 4) {
    done = director::RemoveLight(item, &error);
  } else {
    return protocol::Error(usage);
  }
  if (!done) return protocol::Error(error);
  return FilmLightsReply();
}

}  // namespace bf6d::light_commands
