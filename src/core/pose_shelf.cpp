#include "core/pose_shelf.h"

#include <algorithm>
#include <utility>

namespace bf6d {
namespace {

std::string Trimmed(std::string_view text) {
  const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
  while (!text.empty() && blank(text.front())) text.remove_prefix(1);
  while (!text.empty() && blank(text.back())) text.remove_suffix(1);
  return std::string(text);
}

bool Has(const std::vector<std::string>& list, std::string_view text) {
  return std::find(list.begin(), list.end(), text) != list.end();
}

}  // namespace

std::string NextPoseName(const Shelf& shelf) {
  for (int n = 1;; ++n) {
    std::string name = "Pose " + std::to_string(n);
    if (!FindPose(shelf, name)) return name;
  }
}

bool KeepPose(Shelf* shelf, Pose pose, int* index) {
  if (pose.clip.empty()) return false;
  pose.name = Trimmed(pose.name);
  if (pose.name.empty()) pose.name = NextPoseName(*shelf);
  pose.moment = std::max(0, pose.moment);
  for (size_t i = 0; i < shelf->poses.size(); ++i) {
    if (shelf->poses[i].name != pose.name) continue;
    // Kept again under its name: that is how a pose is mended. It keeps its place on the shelf.
    shelf->poses[i] = std::move(pose);
    if (index) *index = static_cast<int>(i);
    return true;
  }
  if (shelf->poses.size() >= kMostPoses) return false;
  shelf->poses.push_back(std::move(pose));
  if (index) *index = static_cast<int>(shelf->poses.size()) - 1;
  return true;
}

bool RemovePose(Shelf* shelf, std::string_view name) {
  const auto found = std::find_if(shelf->poses.begin(), shelf->poses.end(), [&](const Pose& pose) { return pose.name == name; });
  if (found == shelf->poses.end()) return false;
  shelf->poses.erase(found);
  return true;
}

const Pose* FindPose(const Shelf& shelf, std::string_view name) {
  // As KeepPose keeps it: a space typed at either end is not part of the name.
  const std::string wanted = Trimmed(name);
  if (wanted.empty()) return nullptr;
  for (const Pose& pose : shelf.poses) {
    if (pose.name == wanted) return &pose;
  }
  return nullptr;
}

bool IsFavourite(const Shelf& shelf, std::string_view clip) { return Has(shelf.favourites, clip); }

bool ToggleFavourite(Shelf* shelf, std::string_view clip) {
  if (clip.empty()) return false;
  const auto found = std::find(shelf->favourites.begin(), shelf->favourites.end(), clip);
  if (found != shelf->favourites.end()) {
    shelf->favourites.erase(found);
    return false;
  }
  shelf->favourites.emplace_back(clip);
  return true;
}

void NoteRecent(Shelf* shelf, std::string_view clip) {
  if (clip.empty()) return;
  const auto found = std::find(shelf->recent.begin(), shelf->recent.end(), clip);
  if (found != shelf->recent.end()) shelf->recent.erase(found);
  shelf->recent.insert(shelf->recent.begin(), std::string(clip));
  if (shelf->recent.size() > kRecentClips) shelf->recent.resize(kRecentClips);
}

Clip HeldClip(const Pose& pose, int start, int length) {
  Clip clip;
  clip.start = start;
  clip.length = std::max(1, length);
  clip.label = pose.clip;
  clip.hold = true;
  clip.in = std::max(0, pose.moment);
  return clip;
}

json::Value ShelfValue(const Shelf& shelf) {
  json::Value value = json::Value::Object();
  json::Value poses = json::Value::Array();
  for (const Pose& pose : shelf.poses) {
    json::Value one = json::Value::Object();
    one.Set("name", json::Value::String(pose.name));
    one.Set("clip", json::Value::String(pose.clip));
    one.Set("moment", json::Value::Number(pose.moment));
    poses.Push(std::move(one));
  }
  value.Set("poses", std::move(poses));
  const auto strings = [](const std::vector<std::string>& list) {
    json::Value array = json::Value::Array();
    for (const std::string& text : list) array.Push(json::Value::String(text));
    return array;
  };
  value.Set("favourites", strings(shelf.favourites));
  value.Set("recent", strings(shelf.recent));
  return value;
}

void ReadShelf(const json::Value& value, Shelf* shelf) {
  if (!value.is_object()) return;
  if (const json::Value* poses = value.Find("poses"); poses && poses->is_array()) {
    Shelf read;
    for (const json::Value& one : poses->items()) {
      const json::Value* clip = one.Find("clip");
      if (!clip || !clip->is_string() || clip->as_string().empty()) continue;
      Pose pose;
      pose.clip = clip->as_string();
      if (const json::Value* name = one.Find("name"); name && name->is_string()) pose.name = Trimmed(name->as_string());
      // A name given twice is the first pose's: the second is passed over, not put over it.
      if (!pose.name.empty() && FindPose(read, pose.name)) continue;
      if (const json::Value* moment = one.Find("moment")) pose.moment = std::max(0, moment->as_int(0));
      if (!KeepPose(&read, std::move(pose))) break;   // full
    }
    shelf->poses = std::move(read.poses);
  }
  const auto strings = [](const json::Value* list, size_t most, std::vector<std::string>* out) {
    if (!list || !list->is_array()) return;
    std::vector<std::string> read;
    for (const json::Value& one : list->items()) {
      if (!one.is_string() || one.as_string().empty() || Has(read, one.as_string())) continue;
      if (read.size() >= most) break;
      read.push_back(one.as_string());
    }
    *out = std::move(read);
  };
  strings(value.Find("favourites"), kMostPoses, &shelf->favourites);
  strings(value.Find("recent"), kRecentClips, &shelf->recent);
}

}  // namespace bf6d
