#include "core/anim_names.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <utility>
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

bool ClipCurated(const std::string& name, int sixtieths) {
  if (sixtieths > 0 && sixtieths < 24) return false;
  if (SectionOf(name) == ClipSection::FirstPerson) return false;
  const std::string lower_name = LowerCopy(name);
  const std::string lower_short = LowerCopy(ClipShortName(name));
  const auto starts = [](const std::string& text, const char* prefix) {
    const size_t n = std::strlen(prefix);
    return text.size() >= n && text.compare(0, n, prefix) == 0;
  };
  for (const char* prefix : {"t_", "p_", "hposes_", "adtv_", "cadtv_", "tadtv_", "padtv_", "ladtv_", "padd_", "1p_", "test_"}) {
    if (starts(lower_short, prefix)) return false;
  }
  for (const char* bad : {"_deprecated", "deprecated/", "placeholder", "tinysteps", "_face", "/face/", "vehicleanim",
                          "condor", "hind", "mh47", "_1p_", "/1p/", "_pose_", "/poses/", "swim", "parachute",
                          "ladder", "zipline", "openseat", "externalseat", "anyseat", "driver", "gunner", "steering",
                          "proneonback", "additive", "_adtv", "/transitions/", "_trans_"}) {
    if (lower_name.find(bad) != std::string::npos) return false;
  }
  return true;
}

namespace {

// --- titles -------------------------------------------------------------------------------------
// The words of the game's names, as found in 2,921 clips of the Prologue (2026-12-08).

// Words that tell a person nothing: the game's prefixes, the view, the holder (the folder says it).
bool Noise(const std::string& w) {
  static const std::set<std::string> words = {
      "3p", "1p", "a", "t", "p", "c", "l", "b", "r", "adtv", "tadtv", "cadtv", "padtv", "ladtv", "ai", "sp", "aise",
      "oma", "rtc", "an", "cin", "igc", "gra", "br", "as", "ui", "cq", "glacier", "kingston", "rifle", "lmg", "sniper",
      "pistol", "unarmed", "shotgun", "smg", "dmr", "launcher", "2hgadget", "gadget1h", "1hgadget", "generic", "any",
      "mm", "fb", "to", "from", "rf", "lf", "stand", "extstate", "fullbody", "upperbody", "lowerbody", "legs", "oneoff",
      "inplace", "even", "mid", "weapon", "common"};
  return words.count(w) != 0;
}

const char* Find(const std::map<std::string, const char*>& table, const std::string& w) {
  const auto found = table.find(w);
  return found == table.end() ? nullptr : found->second;
}

const std::map<std::string, const char*>& Directions() {
  static const std::map<std::string, const char*> table = {
      {"fwd", "forward"}, {"bwd", "back"}, {"left", "left"}, {"right", "right"}, {"fwdleft", "forward-left"},
      {"fwdright", "forward-right"}, {"bwdleft", "back-left"}, {"bwdright", "back-right"}, {"left1", "left"},
      {"left2", "left"}, {"right1", "right"}, {"right2", "right"}, {"front", "front"}, {"back", "back"},
      {"backl", "back-left"}, {"backr", "back-right"}, {"frontl", "front-left"}, {"frontr", "front-right"},
      {"backleft", "back-left"}, {"backright", "back-right"}, {"45left", "left"}, {"45right", "right"}};
  return table;
}

const std::map<std::string, const char*>& TurnsTo() {
  static const std::map<std::string, const char*> table = {
      {"tofwd", "forward"}, {"tobwd", "back"}, {"toleft", "left"}, {"toright", "right"}, {"tofwdleft", "forward-left"},
      {"tofwdright", "forward-right"}, {"tobwdleft", "back-left"}, {"tobwdright", "back-right"}};
  return table;
}

const std::map<std::string, const char*>& Stances() {
  static const std::map<std::string, const char*> table = {
      {"crouch", "Crouched"}, {"prone", "Prone"}, {"proneonback", "On his back"}, {"proneleftside", "Prone"},
      {"pronerightside", "Prone"}, {"sit", "Seated"}, {"sitting", "Seated"}};
  return table;
}

const std::map<std::string, const char*>& StanceChanges() {
  static const std::map<std::string, const char*> table = {
      {"pronetocrouch", "Prone to crouch"}, {"pronetostand", "Prone to stand"}, {"crouchtostand", "Crouch to stand"},
      {"standtocrouch", "Stand to crouch"}, {"crouchtoprone", "Crouch to prone"}, {"sprinttocrouch", "Sprint to crouch"}};
  return table;
}

const std::map<std::string, const char*>& Gaits() {
  static const std::map<std::string, const char*> table = {
      {"walk", "walking"}, {"fastwalk", "walking"}, {"run", "running"}, {"sprint", "sprinting"},
      {"crouchsprint", "sprinting"}, {"sneak", "sneaking"}, {"slowsneak", "sneaking"}, {"crawl", "crawling"}};
  return table;
}

// What the body does, strongest first: the first of these in a name titles it.
enum class Kind { Other, Hit, Turn, Door, Gait, Stance };
struct Action {
  const char* title;
  Kind kind;
  std::vector<const char*> words;
};
const std::vector<Action>& Actions() {
  static const std::vector<Action> table = {
      {"Death", Kind::Hit, {"death"}},
      {"Takedown", Kind::Other, {"takedown"}},
      {"Stumble", Kind::Hit, {"stagger", "wallimpact"}},
      {"Damaged", Kind::Hit, {"hitreact", "hitreaction", "reaction", "react"}},
      {"Reload", Kind::Other, {"reloadempty", "reloadtactical", "reload"}},
      {"Throw", Kind::Other, {"throw"}},
      {"Melee", Kind::Other, {"attack", "stab", "melee"}},
      {"Fire", Kind::Other, {"fire", "livefire", "singleshot", "singlefire", "altfire", "shoot"}},
      {"Put away", Kind::Other, {"undeploy"}},
      {"Deploy", Kind::Other, {"deploy"}},
      {"Inspect", Kind::Other, {"inspect"}},
      {"Switch weapon", Kind::Other, {"switchto", "switchfrom"}},
      {"Vault", Kind::Other, {"vault"}},
      {"Step", Kind::Other, {"stepup", "stepback"}},
      {"Ladder", Kind::Other, {"ladder"}},
      {"Zip line", Kind::Other, {"zipline"}},
      {"Land", Kind::Other, {"landing"}},
      {"Jump", Kind::Other, {"jump"}},
      {"Skydive", Kind::Other, {"skydive"}},
      {"Dive", Kind::Other, {"dive"}},
      {"Fall", Kind::Other, {"falling", "inair"}},
      {"Parachute", Kind::Other, {"parachute"}},
      {"Revive", Kind::Other, {"defib", "revive", "reviverequest"}},
      {"Dragged", Kind::Other, {"beingdragged"}},
      {"Drag", Kind::Other, {"dragging"}},
      {"Down", Kind::Other, {"mandown", "entermandown", "bleedout"}},
      {"Gesture", Kind::Other, {"emote", "callout", "entercallout", "givingorders", "gesture"}},
      {"", Kind::Stance, {"pronetocrouch", "pronetostand", "crouchtostand", "standtocrouch", "crouchtoprone", "sprinttocrouch"}},
      {"Sharp turn", Kind::Turn, {"drasticturn"}},
      {"Turn", Kind::Turn, {"turn"}},
      {"Enter", Kind::Door, {"enter"}},
      {"Exit", Kind::Door, {"exit"}},
      {"Lean", Kind::Other, {"leanout", "peekout", "lean", "leanover", "leanleft", "leanright"}},
      {"Sprint", Kind::Gait, {"sprint", "crouchsprint", "dash"}},
      {"Run", Kind::Gait, {"run"}},
      {"Fast walk", Kind::Gait, {"fastwalk"}},
      {"Walk", Kind::Gait, {"walk"}},
      {"Sneak", Kind::Gait, {"slowsneak", "sneak"}},
      {"Crawl", Kind::Gait, {"crawl"}},
      {"Side step", Kind::Gait, {"strafe", "shuffle", "sidestep"}},
      {"Swim", Kind::Gait, {"swim"}},
      {"Idle", Kind::Other, {"idle", "idlebreak", "idlebreaker", "fidget", "idlepose", "loop"}},
      {"Pose", Kind::Other, {"pose", "hposes", "standpose", "basepose", "pronepose", "attachpose"}},
      {"In a vehicle", Kind::Other, {"driver", "gunner", "steering", "openseat", "externalseat", "anyseat"}},
  };
  return table;
}

// The rank (index in Actions) of a word that names what the body does; -1 for any other.
int ActionRank(const std::string& w) {
  static const std::map<std::string, int> ranks = [] {
    std::map<std::string, int> out;
    const std::vector<Action>& actions = Actions();
    for (size_t i = 0; i < actions.size(); ++i) {
      for (const char* word : actions[i].words) out.emplace(word, static_cast<int>(i));
    }
    return out;
  }();
  const auto found = ranks.find(w);
  return found == ranks.end() ? -1 : found->second;
}

// "Reload empty", "Land heavy", and aiming anywhere.
const char* Extra(const std::string& w) {
  static const std::map<std::string, const char*> table = {
      {"empty", "empty"}, {"reloadempty", "empty"}, {"tactical", "tactical"}, {"reloadtactical", "tactical"},
      {"heavy", "heavy"}, {"medium", "medium"}, {"light", "light"}, {"ads", "aiming"}};
  return Find(table, w);
}

bool IsDigit(char c) { return c >= '0' && c <= '9'; }
bool IsUpper(char c) { return c >= 'A' && c <= 'Z'; }
bool IsLower(char c) { return c >= 'a' && c <= 'z'; }

// An angle such as L090 or R135: "90° left".
std::string Angle(const std::string& w) {
  if (w.size() != 4 || (w[0] != 'l' && w[0] != 'r') || !IsDigit(w[1]) || !IsDigit(w[2]) || !IsDigit(w[3])) return {};
  return std::to_string(std::stoi(w.substr(1))) + "\xC2\xB0 " + (w[0] == 'l' ? "left" : "right");
}

// A model's name: a digit in it (M4A1, HK433), or capitals only (SCARL, MPX).
bool ModelName(const std::string& token) {
  if (std::any_of(token.begin(), token.end(), IsDigit)) return true;
  return token.size() > 1 && std::all_of(token.begin(), token.end(), IsUpper);
}

// A token's own words, in lower case: "CheckWatch" -> check, watch; "HKSomething" -> hk, something.
std::vector<std::string> WordsOf(const std::string& token) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i < token.size()) {
    size_t j = i;
    if (IsDigit(token[i])) {
      while (j < token.size() && IsDigit(token[j])) ++j;
    } else if (IsUpper(token[i])) {
      while (j < token.size() && IsUpper(token[j])) ++j;
      if (j < token.size() && IsLower(token[j])) {
        if (j - i > 1) {
          --j;   // the last capital begins the next word
        } else {
          while (j < token.size() && IsLower(token[j])) ++j;
        }
      }
    } else if (IsLower(token[i])) {
      while (j < token.size() && IsLower(token[j])) ++j;
    } else {
      ++i;
      continue;
    }
    out.push_back(LowerCopy(token.substr(i, j - i)));
    i = j;
  }
  return out;
}

std::string Capital(std::string text) {
  if (!text.empty() && IsLower(text[0])) text[0] = static_cast<char>(text[0] - 'a' + 'A');
  return text;
}

std::string Small(std::string text) {
  if (!text.empty() && IsUpper(text[0])) text[0] = static_cast<char>(text[0] - 'A' + 'a');
  return text;
}

bool Has(const std::vector<std::string>& words, const char* w) { return std::find(words.begin(), words.end(), w) != words.end(); }

// The title, and the game's number (its name's last part, when all digits); -1 without one.
std::string TitleAndNumber(const std::string& name, int* number) {
  const std::string short_name = ClipShortName(name);
  std::vector<std::string> tokens;
  std::string token;
  for (const char c : short_name) {
    if (c == '_' || c == '.') {
      if (!token.empty()) tokens.push_back(token);
      token.clear();
    } else {
      token.push_back(c);
    }
  }
  if (!token.empty()) tokens.push_back(token);
  *number = -1;
  if (tokens.size() > 1 && std::all_of(tokens.back().begin(), tokens.back().end(), IsDigit) && tokens.back().size() < 6) {
    *number = std::stoi(tokens.back());
    tokens.pop_back();
  }
  std::vector<std::string> low;
  for (const std::string& t : tokens) low.push_back(LowerCopy(t));

  int best = -1;
  size_t at = 0;
  for (size_t i = 0; i < low.size(); ++i) {
    const int rank = ActionRank(low[i]);
    if (rank >= 0 && (best < 0 || rank < best)) {
      best = rank;
      at = i;
    }
  }
  const std::vector<Action>& actions = Actions();
  const bool cover = Has(low, "cover");
  const bool explosion = Has(low, "explosion");
  // Into cover and out of it: the door, not the gait.
  if (cover) {
    for (size_t i = 0; i < low.size(); ++i) {
      if (low[i] != "enter" && low[i] != "exit") continue;
      const bool weaker = best < 0 || ((actions[best].kind == Kind::Gait || actions[best].kind == Kind::Other) &&
                                       std::strcmp(actions[best].title, "Reload") != 0 && std::strcmp(actions[best].title, "Fire") != 0 &&
                                       std::strcmp(actions[best].title, "Idle") != 0 && std::strcmp(actions[best].title, "Lean") != 0);
      if (weaker) {
        best = ActionRank(low[i]);
        at = i;
      }
      break;
    }
  }
  const char* stance = nullptr;
  for (const std::string& w : low) {
    if ((stance = Find(Stances(), w)) != nullptr) break;
  }
  if (best < 0) {
    // None of its words is ours: what is left of its own.
    std::string text;
    for (const std::string& t : tokens) {
      const std::string l = LowerCopy(t);
      if (Noise(l) || ModelName(t) || Find(Stances(), l)) continue;
      for (const std::string& w : WordsOf(t)) text += (text.empty() ? "" : " ") + w;
    }
    if (text.empty()) text = "clip";
    return stance ? std::string(stance) + " " + text : Capital(text);
  }
  const Action& action = actions[best];
  std::string title = action.title;
  std::vector<std::string> details;
  const auto add = [&details](const std::string& detail) {
    if (!detail.empty() && std::find(details.begin(), details.end(), detail) == details.end()) details.push_back(detail);
  };
  if (action.kind == Kind::Stance) {
    title = Find(StanceChanges(), low[at]);
    stance = nullptr;
  }
  if (explosion && action.kind == Kind::Hit && title != "Death") title = "Stumble";
  if (explosion && title == "Death") add("by explosion");
  for (const std::string& w : low) {
    const char* extra = Extra(w);
    if (extra && (title == "Reload" || title == "Land" || std::strcmp(extra, "aiming") == 0)) add(extra);
  }
  const auto gait_in = [&](size_t from, size_t to) -> const char* {
    const char* gait = nullptr;
    for (size_t i = from; i < to && i < low.size(); ++i) {
      if (const char* g = Find(Gaits(), low[i])) {
        if (!gait) gait = g;
      }
    }
    return gait;
  };
  if (action.kind == Kind::Hit) {
    const char* before = nullptr;
    for (size_t i = 0; i < at; ++i) {
      if (const char* g = Find(Gaits(), low[i])) before = g;
    }
    const char* direction = nullptr;
    std::string angle;
    for (size_t i = at + 1; i < low.size(); ++i) {
      if (!direction) direction = Find(Directions(), low[i]);
      if (angle.empty()) angle = Angle(low[i]);
    }
    bool head = false;
    for (size_t i = at + 1; i < low.size(); ++i) head = head || low[i] == "head";
    if (head) add("in the head");
    if (direction) {
      add(std::string("from ") + direction);
    } else if (!angle.empty()) {
      add("from " + angle);
    }
    if (title == "Death" && Has(low, "fire")) add("by fire");
    if (before) title = Capital(before) + " " + Small(title);
  } else if (action.kind == Kind::Turn) {
    std::string first, to;
    for (size_t k = 0; k < low.size(); ++k) {
      if (const char* t = Find(TurnsTo(), low[k])) {
        to = t;
      } else if (low[k] == "to" && k + 1 < low.size() && Find(Directions(), low[k + 1])) {
        to = Find(Directions(), low[k + 1]);
        ++k;
      } else if (const char* d = Find(Directions(), low[k])) {
        if (first.empty()) first = d;
      } else if (first.empty()) {
        first = Angle(low[k]);
      }
    }
    if (!first.empty() && !to.empty()) {
      add(first + " to " + to);
    } else if (!to.empty()) {
      add("to " + to);
    } else {
      add(first);
    }
    if (const char* gait = gait_in(0, low.size())) add(gait);
  } else if (action.kind == Kind::Door) {
    if (cover) title += " cover";
    for (const std::string& w : low) {
      const std::string angle = Angle(w);
      if (!angle.empty()) {
        add("from " + angle);
        break;
      }
    }
    if (const char* gait = gait_in(0, low.size())) add(gait);
  } else {
    if (action.kind == Kind::Gait) {
      if (Has(low, "start")) {
        title = "Start " + Small(title);
      } else if (Has(low, "stop")) {
        title = "Stop " + Small(title);
      }
    }
    std::string direction;
    for (size_t i = action.kind == Kind::Gait ? at + 1 : 0; i < low.size() && direction.empty(); ++i) {
      const char* d = Find(Directions(), low[i]);
      direction = d ? d : Angle(low[i]);
    }
    add(direction);
    if (cover) add("in cover");
  }
  if (title == "Gesture") {
    for (size_t i = at + 1; i < tokens.size(); ++i) {
      if (Noise(low[i]) || ModelName(tokens[i])) continue;
      for (const std::string& w : WordsOf(tokens[i])) details.push_back(w);
    }
  }
  if (Has(low, "entercallout")) add("to calling out");
  if (Has(low, "entermandown")) add("to down");
  const bool feet = action.kind == Kind::Turn || action.kind == Kind::Gait || action.kind == Kind::Other;
  if (feet && Has(low, "lf")) add("left foot");
  if (feet && Has(low, "rf")) add("right foot");
  std::string out = stance ? std::string(stance) + " " + Small(title) : title;
  for (const std::string& detail : details) out += " " + detail;
  if (!low.empty() && (low[0] == "adtv" || low[0] == "cadtv" || low[0] == "tadtv" || low[0] == "padtv" || low[0] == "ladtv")) {
    out += " layer";   // added onto another clip, not a whole body's
  }
  return out;
}

}  // namespace

std::string ClipTitle(const std::string& name) {
  int number = -1;
  return TitleAndNumber(name, &number);
}

std::string ClipTitleAlone(const std::string& name) {
  int number = -1;
  std::string title = TitleAndNumber(name, &number);
  if (number >= 0) title += " " + std::to_string(number);
  return title;
}

std::vector<std::string> ClipTitles(const std::vector<std::string>& names) {
  std::vector<std::string> titles(names.size()), alone(names.size());
  // By folder and title: the clips that share them.
  std::map<std::pair<std::string, std::string>, std::vector<size_t>> groups;
  for (size_t i = 0; i < names.size(); ++i) {
    int number = -1;
    titles[i] = TitleAndNumber(names[i], &number);
    alone[i] = number >= 0 ? titles[i] + " " + std::to_string(number) : titles[i];
    const size_t slash = names[i].rfind('/');
    groups[{slash == std::string::npos ? std::string() : names[i].substr(0, slash), titles[i]}].push_back(i);
  }
  for (auto& group : groups) {
    std::vector<size_t>& members = group.second;
    std::set<std::string> seen;
    bool clash = false;
    for (const size_t i : members) clash = clash || !seen.insert(alone[i]).second;
    if (!clash) {
      for (const size_t i : members) titles[i] = alone[i];
      continue;
    }
    std::stable_sort(members.begin(), members.end(), [&names](size_t a, size_t b) { return ClipNameLess(names[a], names[b]); });
    for (size_t n = 0; n < members.size(); ++n) titles[members[n]] += " " + std::to_string(n + 1);
  }
  return titles;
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