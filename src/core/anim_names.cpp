#include "core/anim_names.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

namespace bf6d {
namespace {

constexpr size_t kLongestName = 255;
constexpr char kRoot[] = "Animations/";
constexpr float kLongestClip = 1.0e6f;   // frames: more is a misread, not a clip

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string LowerCopy(const std::string& text) {
  std::string out = text;
  for (char& c : out) c = Lower(c);
  return out;
}

std::vector<std::string> Words(const std::string& text) {
  std::vector<std::string> words;
  std::string word;
  for (const char c : text) {
    if (c == ' ') {
      if (!word.empty()) words.push_back(word);
      word.clear();
    } else {
      word.push_back(Lower(c));
    }
  }
  if (!word.empty()) words.push_back(word);
  return words;
}

// A folder's path in its parts: "3P/Weapons" -> {"3P", "Weapons"}.
std::vector<std::string> Split(const std::string& path) {
  std::vector<std::string> parts;
  size_t start = 0;
  for (size_t slash = path.find('/'); slash != std::string::npos; slash = path.find('/', start)) {
    parts.push_back(path.substr(start, slash - start));
    start = slash + 1;
  }
  parts.push_back(path.substr(start));
  return parts;
}

}  // namespace

bool PlausibleClipName(const char* text, size_t length) {
  if (!text || length == 0 || length > kLongestName) return false;
  bool visible = false;
  for (size_t i = 0; i < length; ++i) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (c < 0x20 || c > 0x7E) return false;
    if (c != ' ') visible = true;
  }
  return visible;
}

std::string ClipShortName(const std::string& name) {
  const size_t slash = name.rfind('/');
  if (slash == std::string::npos || slash + 1 >= name.size()) return name;
  return name.substr(slash + 1);
}

std::string ClipFolder(const std::string& name) {
  const size_t slash = name.rfind('/');
  if (slash == std::string::npos) return {};
  std::string folder = name.substr(0, slash);
  const std::string root(kRoot, sizeof(kRoot) - 2);   // "Animations", without its slash
  if (folder == root) return {};
  if (folder.compare(0, sizeof(kRoot) - 1, kRoot) == 0) folder.erase(0, sizeof(kRoot) - 1);
  // <project>/Assets, and what follows it.
  const size_t project = folder.find('/');
  if (project != std::string::npos && project > 0 && folder.compare(project, 7, "/Assets") == 0) {
    const size_t after = project + 7;
    if (after == folder.size()) return {};
    if (folder[after] == '/') folder.erase(0, after + 1);
  }
  return folder;
}

bool ClipMatches(const std::string& name, const std::string& filter) {
  const std::vector<std::string> words = Words(filter);
  if (words.empty()) return true;
  const std::string haystack = LowerCopy(name);
  for (const std::string& word : words) {
    if (haystack.find(word) == std::string::npos) return false;
  }
  return true;
}

std::string ClipLength(float frames, float fps) {
  if (!std::isfinite(frames) || frames <= 0 || frames > kLongestClip) return {};
  char text[32];
  if (std::isfinite(fps) && fps > 0) {
    const float seconds = frames / fps;
    std::snprintf(text, sizeof(text), seconds < 10.0f ? "%.1f s" : "%.0f s", seconds);
    return text;
  }
  const float whole = std::round(frames);
  std::snprintf(text, sizeof(text), whole == 1.0f ? "%.0f frame" : "%.0f frames", whole);
  return text;
}

bool IsClipPath(const std::string& label) { return label.find('/') != std::string::npos; }

std::string ClipLengthText(int sixtieths) {
  if (sixtieths <= 0) return {};
  return ClipLength(static_cast<float>(sixtieths), 60.0f);
}

ClipSection SectionOf(const std::string& name) {
  const std::string folder = ClipFolder(name) + "/";
  const std::string clip = ClipShortName(name);
  const auto starts = [](const std::string& text, const char* with) { return text.compare(0, std::strlen(with), with) == 0; };
  const auto has = [](const std::string& text, const char* part) { return text.find(part) != std::string::npos; };
  if (starts(folder, "1P/") || has(folder, "/1P/")) return ClipSection::FirstPerson;
  if (has(folder, "Cinematics/") || has(folder, "Cinematic/")) return ClipSection::Cinematics;
  if (starts(clip, "AI_3P_") || starts(clip, "AISE_")) return ClipSection::AiCues;
  if (starts(folder, "3P/Weapons/")) return ClipSection::Weapons;
  if (starts(folder, "3P/")) return ClipSection::Body;
  return ClipSection::Other;
}

const char* SectionLabel(ClipSection section) {
  switch (section) {
    case ClipSection::Body: return "Body";
    case ClipSection::Cinematics: return "Cinematics";
    case ClipSection::AiCues: return "AI cues";
    case ClipSection::Weapons: return "Weapons";
    case ClipSection::FirstPerson: return "First person";
    case ClipSection::Other: break;
  }
  return "Other";
}

bool ClipNameLess(const std::string& a, const std::string& b) {
  const auto digit = [](char c) { return c >= '0' && c <= '9'; };
  size_t i = 0, j = 0;
  while (i < a.size() && j < b.size()) {
    if (digit(a[i]) && digit(b[j])) {
      // A number against a number: by value, leading zeros left out (and fewer of them first on a tie).
      size_t ei = i, ej = j;
      while (ei < a.size() && digit(a[ei])) ++ei;
      while (ej < b.size() && digit(b[ej])) ++ej;
      size_t si = i, sj = j;
      while (si + 1 < ei && a[si] == '0') ++si;
      while (sj + 1 < ej && b[sj] == '0') ++sj;
      if (ei - si != ej - sj) return ei - si < ej - sj;
      const int order = a.compare(si, ei - si, b, sj, ej - sj);
      if (order != 0) return order < 0;
      i = ei;
      j = ej;
      continue;
    }
    const char la = Lower(a[i]), lb = Lower(b[j]);
    if (la != lb) return la < lb;
    ++i;
    ++j;
  }
  if (i < a.size() || j < b.size()) return j < b.size() && i >= a.size();   // a prefix comes first
  return a < b;   // the same to a reader: the case (and the zeros) break the tie
}

const std::vector<std::string>& ClipChips() {
  static const std::vector<std::string> chips = {
      "Stand", "Crouch", "Prone",                                                            // stance
      "Idle", "Walk", "Run", "Sprint", "Reload", "React", "Explosion", "Fire", "Gesture",     // action
      "Fwd", "Bwd", "Left", "Right", "From_Front", "From_Back"};                             // direction
  return chips;
}

std::string FilterWithChips(const std::string& filter, const std::vector<std::string>& chips) {
  if (chips.empty()) return filter;
  std::string out;
  for (const char c : filter) {
    if (c != ' ' || (!out.empty() && out.back() != ' ')) out.push_back(c);
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  for (const std::string& chip : chips) out += (out.empty() ? "" : " ") + chip;
  return out;
}

bool ClipInFolder(const std::string& name, const std::string& folder) {
  if (folder.empty()) return true;
  const std::string own = ClipFolder(name);
  if (own.size() < folder.size() || own.compare(0, folder.size(), folder) != 0) return false;
  return own.size() == folder.size() || own[folder.size()] == '/';
}

std::vector<ClipFolderNode> ClipFolders(const std::vector<std::string>& names) {
  // Each folder and every folder above it gets the clip counted.
  std::map<std::string, size_t> counts;
  for (const std::string& name : names) {
    const std::string folder = ClipFolder(name);
    if (folder.empty()) continue;
    for (size_t slash = folder.find('/'); slash != std::string::npos; slash = folder.find('/', slash + 1)) {
      ++counts[folder.substr(0, slash)];
    }
    ++counts[folder];
  }
  std::vector<std::vector<std::string>> parts;
  parts.reserve(counts.size());
  for (const auto& entry : counts) parts.push_back(Split(entry.first));
  // Part by part: a folder comes before what is in it, and side by side by name in any case.
  std::sort(parts.begin(), parts.end(), [](const std::vector<std::string>& a, const std::vector<std::string>& b) {
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
      const std::string la = LowerCopy(a[i]);
      const std::string lb = LowerCopy(b[i]);
      if (la != lb) return la < lb;
      if (a[i] != b[i]) return a[i] < b[i];
    }
    return a.size() < b.size();
  });
  std::vector<ClipFolderNode> tree;
  tree.reserve(parts.size());
  for (const std::vector<std::string>& path : parts) {
    ClipFolderNode node;
    for (size_t i = 0; i < path.size(); ++i) node.path += (i ? "/" : "") + path[i];
    node.label = path.back();
    node.depth = static_cast<int>(path.size()) - 1;
    node.clips = counts[node.path];
    tree.push_back(std::move(node));
  }
  return tree;
}

bool ClipLoops(const std::string& name) {
  const std::string clip = LowerCopy(ClipShortName(name));
  // Its words: what lies between the underscores, spaces and other marks of the name.
  size_t begin = 0;
  for (size_t i = 0; i <= clip.size(); ++i) {
    const bool letter = i < clip.size() && ((clip[i] >= 'a' && clip[i] <= 'z') || (clip[i] >= '0' && clip[i] <= '9'));
    if (letter) continue;
    const std::string word = clip.substr(begin, i - begin);
    if (word == "idle" || word == "loop") return true;
    // The game names its cycles C_ (a walk, a run, a crawl), its actions A_ and its turns T_.
    if (begin == 0 && word == "c" && i < clip.size()) return true;
    begin = i + 1;
  }
  return false;
}

}  // namespace bf6d