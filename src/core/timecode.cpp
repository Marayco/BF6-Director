#include "core/timecode.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace bf6d {
namespace {

std::string_view Trim(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  return text;
}

bool ParseDigits(std::string_view text, int64_t* out) {
  if (text.empty() || text.size() > 9) return false;
  int64_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
    value = value * 10 + (c - '0');
  }
  *out = value;
  return true;
}

}  // namespace

std::string FormatTimecode(int64_t frame, int fps) {
  if (fps <= 0) fps = 24;
  const bool negative = frame < 0;
  if (negative) frame = -frame;
  const int64_t seconds = frame / fps;
  char text[48];
  std::snprintf(text, sizeof(text), "%s%02lld:%02lld:%02lld:%02lld", negative ? "-" : "",
                static_cast<long long>(seconds / 3600), static_cast<long long>((seconds / 60) % 60),
                static_cast<long long>(seconds % 60), static_cast<long long>(frame % fps));
  return text;
}

bool ParseTimecode(std::string_view text, int fps, int64_t* frame) {
  if (fps <= 0) fps = 24;
  text = Trim(text);
  if (text.empty()) return false;

  // Seconds with a decimal point.
  if (text.find('.') != std::string_view::npos) {
    const std::string copy(text);
    char* end = nullptr;
    const double seconds = std::strtod(copy.c_str(), &end);
    if (end != copy.c_str() + copy.size() || !(seconds >= 0.0) || seconds > 1.0e7) return false;
    *frame = static_cast<int64_t>(std::llround(seconds * fps));
    return true;
  }

  std::vector<int64_t> fields;
  size_t begin = 0;
  for (;;) {
    const size_t colon = text.find(':', begin);
    int64_t value = 0;
    if (!ParseDigits(text.substr(begin, colon == std::string_view::npos ? colon : colon - begin), &value)) {
      return false;
    }
    fields.push_back(value);
    if (colon == std::string_view::npos) break;
    begin = colon + 1;
  }
  if (fields.size() > 4) return false;
  if (fields.size() == 1) {  // a bare number is a frame count
    *frame = fields[0];
    return true;
  }

  // Right to left: frames, seconds, minutes, hours.
  const int64_t frames = fields[fields.size() - 1];
  const int64_t seconds = fields[fields.size() - 2];
  const int64_t minutes = fields.size() >= 3 ? fields[fields.size() - 3] : 0;
  const int64_t hours = fields.size() == 4 ? fields[0] : 0;
  if (frames >= fps) return false;
  // The leading field may run past 59 ("90:00" is ninety seconds); the ones behind it not.
  if (fields.size() >= 3 && seconds >= 60) return false;
  if (fields.size() == 4 && minutes >= 60) return false;
  *frame = ((hours * 60 + minutes) * 60 + seconds) * fps + frames;
  return true;
}

uint8_t SevenSegment(char symbol) {
  static const uint8_t digits[10] = {
      0b0111111, 0b0000110, 0b1011011, 0b1001111, 0b1100110,
      0b1101101, 0b1111101, 0b0000111, 0b1111111, 0b1101111,
  };
  if (symbol >= '0' && symbol <= '9') return digits[symbol - '0'];
  return symbol == '-' ? 0b1000000 : 0;
}

}  // namespace bf6d
