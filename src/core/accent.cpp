#include "core/accent.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace bf6d {
namespace {

constexpr uint32_t kRecordRed = 0xE5484D;    // ui/ui_style.h color::kRecord
constexpr uint32_t kGoGreen = 0x46C37B;      // ui/ui_style.h color::kGo
constexpr uint32_t kChosenFace = 0x505050;   // the top of the raised face under a chosen tab
constexpr int kLeastChroma = 48;             // of 255: less, and a colour reads as a grey
constexpr double kNearHue = 20.0;            // degrees
constexpr double kLeastContrast = 3.0;       // WCAG 2's least for large text and for controls
constexpr double kWhiteLettersLeast = 2.8;
constexpr uint32_t kDarkLetters = 0x141414;  // ui/ui_style.h color::kInset

int Red(uint32_t rgb) { return static_cast<int>((rgb >> 16) & 255); }
int Green(uint32_t rgb) { return static_cast<int>((rgb >> 8) & 255); }
int Blue(uint32_t rgb) { return static_cast<int>(rgb & 255); }

double Linear(int channel) {
  const double c = channel / 255.0;
  return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

double Luminance(uint32_t rgb) {
  return 0.2126 * Linear(Red(rgb)) + 0.7152 * Linear(Green(rgb)) + 0.0722 * Linear(Blue(rgb));
}

int Chroma(uint32_t rgb) {
  return std::max({Red(rgb), Green(rgb), Blue(rgb)}) - std::min({Red(rgb), Green(rgb), Blue(rgb)});
}

// The hue in degrees, 0 to 360; 0 for a grey.
double Hue(uint32_t rgb) {
  const int r = Red(rgb);
  const int g = Green(rgb);
  const int b = Blue(rgb);
  const int high = std::max({r, g, b});
  const double chroma = static_cast<double>(Chroma(rgb));
  if (chroma == 0) return 0;
  double sixths = 0;
  if (high == r) {
    sixths = std::fmod((g - b) / chroma, 6.0);
  } else if (high == g) {
    sixths = (b - r) / chroma + 2.0;
  } else {
    sixths = (r - g) / chroma + 4.0;
  }
  const double degrees = sixths * 60.0;
  return degrees < 0 ? degrees + 360.0 : degrees;
}

double HuesApart(double a, double b) {
  const double d = std::fabs(a - b);
  return std::min(d, 360.0 - d);
}

bool SameName(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
  }
  return true;
}

int HexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

}  // namespace

std::string AccentText(uint32_t rgb) {
  char text[8];
  std::snprintf(text, sizeof(text), "#%06X", static_cast<unsigned>(rgb & 0xFFFFFFu));
  return text;
}

bool ParseAccent(std::string_view text, uint32_t* rgb) {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
  for (const AccentChoice& choice : kAccentChoices) {
    if (SameName(text, choice.name)) {
      *rgb = choice.rgb;
      return true;
    }
  }
  if (!text.empty() && text.front() == '#') text.remove_prefix(1);
  if (text.size() != 6) return false;
  uint32_t value = 0;
  for (const char c : text) {
    const int digit = HexDigit(c);
    if (digit < 0) return false;
    value = value * 16 + static_cast<uint32_t>(digit);
  }
  *rgb = value;
  return true;
}

const char* AccentName(uint32_t rgb) {
  for (const AccentChoice& choice : kAccentChoices) {
    if (choice.rgb == (rgb & 0xFFFFFFu)) return choice.name;
  }
  return nullptr;
}

double Contrast(uint32_t a, uint32_t b) {
  const double la = Luminance(a);
  const double lb = Luminance(b);
  return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

AccentFit FitOf(uint32_t rgb) {
  if (Chroma(rgb) < kLeastChroma) return AccentFit::LikeGrey;
  const double hue = Hue(rgb);
  if (HuesApart(hue, Hue(kRecordRed)) < kNearHue) return AccentFit::LikeRecord;
  if (HuesApart(hue, Hue(kGoGreen)) < kNearHue) return AccentFit::LikeGo;
  if (Contrast(rgb, kChosenFace) < kLeastContrast) return AccentFit::Dark;
  return AccentFit::Fine;
}

uint32_t AccentFill(uint32_t accent) {
  const auto darker = [](int channel) { return static_cast<uint32_t>(std::lround(channel * 0.79)); };
  return (darker(Red(accent)) << 16) | (darker(Green(accent)) << 8) | darker(Blue(accent));
}

uint32_t LettersOn(uint32_t fill) {
  return Contrast(0xFFFFFF, fill) >= kWhiteLettersLeast ? 0xFFFFFFu : kDarkLetters;
}

}  // namespace bf6d
