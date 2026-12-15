#include "core/settings_io.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "core/json.h"

namespace bf6d {
namespace {

constexpr char kFormat[] = "bf6-director-settings";
// 2 since 2026-12-08: N went from "freeze" (the world and the film together) to "pause" (the
// timeline alone), and "freeze" became the world's own binding, with no key by default.
constexpr int kVersion = 2;

// One binding as the file gives it, read and found good.
struct Given {
  std::string id;
  Chord chords[2];
};

// The keys the file gives a binding; false when one of them cannot be read or given to it.
bool ReadBinding(const KeyBinding& binding, const json::Value& value, Given* out) {
  if (!value.is_array() || value.items().size() > 2) return false;
  out->id = binding.id;
  for (size_t slot = 0; slot < value.items().size(); ++slot) {
    const json::Value& item = value.items()[slot];
    if (!item.is_string()) return false;
    if (item.as_string().empty()) continue;
    Chord chord;
    if (!ParseChord(item.as_string(), &chord) || !CanBind(binding, chord)) return false;
    out->chords[slot] = chord;
  }
  return true;
}

// The panels' sizes as the file names them, with the least each keeps.
struct PanelField {
  const char* name;
  float PanelSizes::*size;
  float least;
};
constexpr PanelField kPanelFields[] = {
    {"outliner", &PanelSizes::left, kOutlinerLeast},
    {"properties", &PanelSizes::right, kPropertiesLeast},
    {"timeline", &PanelSizes::timeline, kTimelineLeast},
};

}  // namespace

std::string SettingsToText(const Settings& settings) {
  json::Value root = json::Value::Object();
  root.Set("format", json::Value::String(kFormat));
  root.Set("version", json::Value::Number(kVersion));
  root.Set("interface_size", json::Value::Number(settings.interface_size));
  root.Set("camera_label", json::Value::Bool(settings.camera_label));
  const char* paths = "selected";
  if (settings.path_overlays == PathOverlayMode::Always) paths = "always";
  if (settings.path_overlays == PathOverlayMode::Transparent) paths = "always-transparent";
  root.Set("path_overlays", json::Value::String(paths));
  root.Set("animations", json::Value::Bool(settings.motion));
  root.Set("accent", json::Value::String(AccentText(settings.accent)));
  root.Set("turn_follows_mouse", json::Value::Bool(settings.turn_follows_mouse));
  root.Set("catalog_preview", json::Value::Bool(settings.catalog_preview));
  root.Set("hold_mission", json::Value::Bool(settings.hold_mission));
  root.Set("perform_open", json::Value::Bool(settings.perform_open));
  root.Set("export", ExportSettingsValue(settings.video));
  root.Set("still", StillSettingsValue(settings.still));
  json::Value panels = json::Value::Object();
  for (const PanelField& field : kPanelFields) {
    const float size = settings.panels.*field.size;
    if (std::isfinite(size) && size > 0) panels.Set(field.name, json::Value::Number(std::round(size)));
  }
  root.Set("panels", std::move(panels));
  root.Set("shelf", ShelfValue(settings.shelf));
  json::Value keys = json::Value::Object();
  for (const KeyBinding& binding : settings.keys.bindings()) {
    json::Value chords = json::Value::Array();
    for (const Chord& chord : binding.chords) chords.Push(json::Value::String(ChordText(chord)));
    keys.Set(binding.id, std::move(chords));
  }
  root.Set("keys", std::move(keys));
  return json::Write(root);
}

bool SettingsFromText(std::string_view text, Settings* settings, std::string* error) {
  json::Value root;
  std::string reason;
  if (!json::Parse(text, &root, &reason)) {
    *error = "settings.json cannot be read: " + reason;
    return false;
  }
  const json::Value* format = root.Find("format");
  if (!root.is_object() || !format || format->as_string() != kFormat) {
    *error = "not BF6 Director settings";
    return false;
  }
  if (const json::Value* version = root.Find("version"); version && version->as_int(kVersion) > kVersion) {
    *error = "made by a newer BF6 Director (format version " + std::to_string(version->as_int()) + ")";
    return false;
  }

  Settings read = *settings;
  if (const json::Value* size = root.Find("interface_size"); size && size->is_number() && std::isfinite(size->as_number())) {
    read.interface_size = std::clamp(static_cast<float>(size->as_number()), kInterfaceSizeLeast, kInterfaceSizeMost);
  }
  if (const json::Value* label = root.Find("camera_label"); label && label->is_bool()) read.camera_label = label->as_bool();
  if (const json::Value* paths = root.Find("path_overlays"); paths && paths->is_string()) {
    const auto mode = paths->as_string();
    if (mode == "selected") read.path_overlays = PathOverlayMode::Selected;
    if (mode == "always") read.path_overlays = PathOverlayMode::Always;
    if (mode == "always-transparent") read.path_overlays = PathOverlayMode::Transparent;
  }
  if (const json::Value* motion = root.Find("animations"); motion && motion->is_bool()) read.motion = motion->as_bool();
  if (const json::Value* turn = root.Find("turn_follows_mouse"); turn && turn->is_bool()) {
    read.turn_follows_mouse = turn->as_bool();
  }
  if (const json::Value* preview = root.Find("catalog_preview"); preview && preview->is_bool()) {
    read.catalog_preview = preview->as_bool();
  }
  if (const json::Value* hold = root.Find("hold_mission"); hold && hold->is_bool()) read.hold_mission = hold->as_bool();
  if (const json::Value* perform = root.Find("perform_open"); perform && perform->is_bool()) {
    read.perform_open = perform->as_bool();
  }
  if (const json::Value* video = root.Find("export")) ReadExportSettings(*video, &read.video);
  if (const json::Value* still = root.Find("still")) ReadStillSettings(*still, &read.still);
  if (const json::Value* panels = root.Find("panels"); panels && panels->is_object()) {
    // 0 or less gives the size back to the layout; a size is kept to the unit, between the least
    // the panel's content needs and kPanelMost.
    for (const PanelField& field : kPanelFields) {
      const json::Value* size = panels->Find(field.name);
      if (!size || !size->is_number() || !std::isfinite(size->as_number())) continue;
      const double units = std::round(size->as_number());
      read.panels.*field.size =
          units > 0 ? std::clamp(static_cast<float>(std::min(units, 1e6)), field.least, kPanelMost) : 0.0f;
    }
  }
  if (const json::Value* shelf = root.Find("shelf")) ReadShelf(*shelf, &read.shelf);
  if (const json::Value* accent = root.Find("accent"); accent && accent->is_string()) {
    uint32_t rgb = 0;
    if (ParseAccent(accent->as_string(), &rgb)) read.accent = rgb;
  }
  if (const json::Value* keys = root.Find("keys"); keys && keys->is_object()) {
    // A file of version 1 (or of none) knew the pause key as "freeze": it is read as "pause".
    const json::Value* version = root.Find("version");
    const bool before_pause = !version || version->as_int(1) < 2;
    // Every binding the file gives good keys is emptied first and then given them, so that the
    // file's keys meet only each other: a key it gives twice goes to the later binding.
    std::vector<Given> given;
    for (const auto& [named, value] : keys->members()) {
      const std::string id = before_pause && named == "freeze" ? std::string("pause") : named;
      const KeyBinding* binding = read.keys.Find(id);
      Given one;
      if (binding && ReadBinding(*binding, value, &one)) given.push_back(one);
    }
    for (const Given& one : given) {
      read.keys.Clear(one.id, 0);
      read.keys.Clear(one.id, 1);
    }
    for (const Given& one : given) {
      for (int slot = 0; slot < 2; ++slot) {
        if (one.chords[slot].key != 0) read.keys.Set(one.id, slot, one.chords[slot]);
      }
    }
  }
  *settings = std::move(read);
  return true;
}

float EditorScale(float base, float interface_size) {
  constexpr float kStep = 0.01f;
  constexpr float kLeast = 0.6f;
  constexpr float kMost = 2.5f;
  const float size = std::isfinite(interface_size) ? std::clamp(interface_size, kInterfaceSizeLeast, kInterfaceSizeMost) : 1.0f;
  const float scale = std::round(base * size / kStep) * kStep;
  if (!std::isfinite(scale)) return 1.0f;
  return std::clamp(scale, kLeast, kMost);
}

float EditorScaleFor(unsigned dpi, float interface_size, float width, float height) {
  return std::min(EditorScale(DpiScale(dpi), interface_size), RoomScale(width, height));
}

bool InterfaceSizeFromText(std::string_view text, float* size) {
  const auto blank = [](char c) { return c == ' ' || c == '\t'; };
  while (!text.empty() && blank(text.front())) text.remove_prefix(1);
  while (!text.empty() && blank(text.back())) text.remove_suffix(1);
  if (!text.empty() && text.back() == '%') text.remove_suffix(1);
  while (!text.empty() && blank(text.back())) text.remove_suffix(1);
  // Digits with at most one point among them: nothing else is a percentage.
  double percent = 0;
  double place = 0;   // 0 before the point, then the worth of the next digit
  bool any = false;
  for (const char c : text) {
    if (c == '.' && place == 0) {
      place = 0.1;
    } else if (c >= '0' && c <= '9') {
      any = true;
      if (place == 0) {
        percent = std::min(1e6, percent * 10 + (c - '0'));
      } else {
        percent += (c - '0') * place;
        place *= 0.1;
      }
    } else {
      return false;
    }
  }
  if (!any) return false;
  *size = std::clamp(static_cast<float>(std::round(percent) / 100.0), kInterfaceSizeLeast, kInterfaceSizeMost);
  return true;
}

std::string InterfaceSizeText(float size) {
  return std::to_string(static_cast<int>(std::lround(static_cast<double>(size) * 100.0)));
}

}  // namespace bf6d
