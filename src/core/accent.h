#pragma once

// The editor's accent (Settings > Editor > Accent): the one colour that says where you are, the
// page and option chosen, the playhead and its timecode. Amber unless the person chooses another
// (user, 2026-12-07: "make it possible to choose the projects color accent"). Colours here are
// 0xRRGGBB.

#include <cstdint>
#include <string>
#include <string_view>

namespace bf6d {

constexpr uint32_t kDefaultAccent = 0xFFB224;   // amber

struct AccentChoice {
  uint32_t rgb;
  const char* name;
};

// The accents Settings offers, amber first. Each reads on every surface the accent is drawn on
// (AccentFit::Fine) and keeps well clear of the red of recording and the green of go.
inline constexpr AccentChoice kAccentChoices[] = {
    {0xFFB224, "Amber"}, {0xB5E655, "Lime"}, {0x3CD3D3, "Cyan"},
    {0x6CB6FF, "Blue"},  {0xBF9BFF, "Violet"}, {0xFF8AC8, "Pink"},
};
constexpr int kAccentChoiceCount = static_cast<int>(sizeof(kAccentChoices) / sizeof(kAccentChoices[0]));

// "#RRGGBB", upper case.
std::string AccentText(uint32_t rgb);

// Reads "#RRGGBB" or "RRGGBB" (any case, spaces around it), or the name of a choice (any case).
// False when it is neither; *rgb is untouched then.
bool ParseAccent(std::string_view text, uint32_t* rgb);

// The name of the choice that is this colour, or null for a colour of the person's own.
const char* AccentName(uint32_t rgb);

// The contrast of two colours as WCAG 2 measures it: 1 (the same) to 21 (black on white).
double Contrast(uint32_t a, uint32_t b);

// How well a colour serves as the accent, the first thing wrong with it:
// LikeGrey  - next to no colour: the chosen tab would hardly stand out from the editor's greys.
// LikeRecord, LikeGo - its hue is near the red of recording and removal, or the green of go and
//             done (ui/ui_style.h), so the accent would be read as one of them.
// Dark      - under 3:1 on the raised face of a chosen tab (#505050), the lightest surface the
//             accent is written on.
enum class AccentFit { Fine, LikeGrey, LikeRecord, LikeGo, Dark };
AccentFit FitOf(uint32_t rgb);

// The fill of the button Enter presses in a dialog: the accent a little darker.
uint32_t AccentFill(uint32_t accent);

// The letters on a fill: white, as they have always been on amber's buttons, while they read on
// it at 2.8:1 or better (amber's, 2.9); near black on a fill too light for them.
uint32_t LettersOn(uint32_t fill);

}  // namespace bf6d
