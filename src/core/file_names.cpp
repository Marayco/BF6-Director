#include "core/file_names.h"

#include <cctype>

namespace bf6d {
namespace {

constexpr size_t kMostBytes = 120;
constexpr char kUntitled[] = "Untitled film";

bool Refused(unsigned char c) {
  if (c < 0x20 || c == 0x7F) return true;
  switch (c) {
    case '<':
    case '>':
    case ':':
    case '"':
    case '/':
    case '\\':
    case '|':
    case '?':
    case '*':
      return true;
    default:
      return false;
  }
}

std::string Lower(std::string_view text) {
  std::string out(text);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

// CON, PRN, AUX, NUL, COM1-COM9 and LPT1-LPT9: Windows takes them for devices, with or
// without an extension after them.
bool DeviceName(std::string_view stem) {
  const std::string name = Lower(stem);
  if (name == "con" || name == "prn" || name == "aux" || name == "nul") return true;
  return name.size() == 4 && (name.compare(0, 3, "com") == 0 || name.compare(0, 3, "lpt") == 0) && name[3] >= '1' &&
         name[3] <= '9';
}

void TrimEnds(std::string* text) {
  size_t first = 0;
  while (first < text->size() && (*text)[first] == ' ') ++first;
  size_t last = text->size();
  while (last > first && ((*text)[last - 1] == ' ' || (*text)[last - 1] == '.')) --last;
  *text = text->substr(first, last - first);
}

}  // namespace

std::string SafeFileName(std::string_view title) {
  std::string name;
  name.reserve(title.size());
  for (const char c : title) {
    const bool space = c == ' ' || Refused(static_cast<unsigned char>(c));
    if (space) {
      if (!name.empty() && name.back() != ' ') name += ' ';
    } else {
      name += c;
    }
  }
  TrimEnds(&name);
  if (name.size() > kMostBytes) {
    size_t keep = kMostBytes;
    // Back to the start of a UTF-8 character: never keep half of one.
    while (keep > 0 && (static_cast<unsigned char>(name[keep]) & 0xC0) == 0x80) --keep;
    name.resize(keep);
    TrimEnds(&name);
  }
  if (name.empty()) return kUntitled;
  const size_t dot = name.find('.');
  if (DeviceName(std::string_view(name).substr(0, dot))) name.insert(dot == std::string::npos ? name.size() : dot, "_");
  return name;
}

}  // namespace bf6d
