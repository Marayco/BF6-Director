#include "core/clip_fit.h"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <vector>

namespace bf6d {

namespace {

std::string Lower(std::string_view text) {
  std::string out(text);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

// The parts of `text` between the marks `marks`.
std::vector<std::string> Parts(const std::string& text, std::string_view marks) {
  std::vector<std::string> parts;
  size_t begin = 0;
  for (size_t i = 0; i <= text.size(); ++i) {
    if (i < text.size() && marks.find(text[i]) == std::string_view::npos) continue;
    if (i > begin) parts.push_back(text.substr(begin, i - begin));
    begin = i + 1;
  }
  return parts;
}

bool Additive(const std::string& short_name) {
  const std::vector<std::string> words = Parts(short_name, "_ ");
  if (words.empty()) return false;
  const std::string& first = words.front();
  return first == "adtv" || first == "tadtv" || first == "cadtv" || first == "ladtv" || first == "padtv" || first == "padd";
}

bool FirstPerson(const std::vector<std::string>& folders, const std::string& short_name) {
  if (std::find(folders.begin(), folders.end(), "1p") != folders.end()) return true;
  const std::vector<std::string> words = Parts(short_name, "_ ");
  return std::find(words.begin(), words.end(), "1p") != words.end();
}

}  // namespace

ClipFit FitOf(const ClipBody& clip, const ActorRig& actor) {
  if (!clip.loaded) return ClipFit::NotLoaded;
  if (!clip.name.empty()) {
    std::vector<std::string> folders = Parts(Lower(clip.name), "/\\");
    const std::string short_name = folders.empty() ? std::string() : folders.back();
    if (!folders.empty()) folders.pop_back();
    if (Additive(short_name)) return ClipFit::Additive;
    if (FirstPerson(folders, short_name)) return ClipFit::OtherRig;
  }
  if (actor.rigs.empty() && actor.dofs.empty()) return ClipFit::Unknown;
  // A rig is set against his only where both are known.
  if (clip.rig && !actor.rigs.empty() && std::find(actor.rigs.begin(), actor.rigs.end(), clip.rig) == actor.rigs.end()) {
    return ClipFit::OtherRig;
  }
  if (clip.dofs && std::find(actor.dofs.begin(), actor.dofs.end(), clip.dofs) != actor.dofs.end()) return ClipFit::Fits;
  return ClipFit::Partial;
}

const char* FitLabel(ClipFit fit) {
  switch (fit) {
    case ClipFit::Fits: return "fits";
    case ClipFit::Partial: return "partial";
    case ClipFit::OtherRig: return "other rig";
    case ClipFit::NotLoaded: return "not loaded";
    case ClipFit::Additive: return "additive";
    case ClipFit::Unknown: break;
  }
  return "unknown";
}

bool FitShown(ClipFit fit, bool partial, bool every_rig) {
  switch (fit) {
    case ClipFit::Fits:
    case ClipFit::Unknown: return true;
    case ClipFit::Partial: return partial || every_rig;
    case ClipFit::OtherRig:
    case ClipFit::Additive: return every_rig;
    case ClipFit::NotLoaded: return false;
  }
  return false;
}

}  // namespace bf6d
