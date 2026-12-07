#include <cstdint>
#include <string>

#include "check.h"
#include "core/accent.h"

using namespace bf6d;

namespace {

bool Near(double a, double b) { return a > b - 0.01 && a < b + 0.01; }

// Amber, as the editor has always been, unless the person chooses another (Settings > Editor).
void TestAmberIsTheDefault() {
  CHECK(kDefaultAccent == 0xFFB224u);
  CHECK(kAccentChoiceCount == 6);
  CHECK(kAccentChoices[0].rgb == kDefaultAccent);
  CHECK(std::string(kAccentChoices[0].name) == "Amber");
}

void TestAnAccentIsWrittenAsHex() {
  CHECK(AccentText(0xFFB224) == "#FFB224");
  CHECK(AccentText(0x0000FF) == "#0000FF");
  CHECK(AccentText(0x3cd3d3) == "#3CD3D3");
  CHECK(AccentText(0xFF123456) == "#123456");   // only the colour; nothing above it
}

// As settings.json keeps it, as the custom field takes it and as `keys accent` is given it.
void TestAnAccentIsReadAsHexOrByName() {
  uint32_t rgb = 0;
  CHECK(ParseAccent("#FFB224", &rgb) && rgb == 0xFFB224);
  CHECK(ParseAccent("3cd3d3", &rgb) && rgb == 0x3CD3D3);
  CHECK(ParseAccent("  #6CB6FF ", &rgb) && rgb == 0x6CB6FF);
  CHECK(ParseAccent("blue", &rgb) && rgb == 0x6CB6FF);
  CHECK(ParseAccent("Violet", &rgb) && rgb == 0xBF9BFF);
  CHECK(ParseAccent("AMBER", &rgb) && rgb == kDefaultAccent);
  rgb = 0x123456;
  for (const char* bad : {"", " ", "#", "#FFB22", "#FFB2245", "#GGGGGG", "FF B224", "0xFFB224", "crimson", "##FFB224",
                          "#FFB224#", "-FFB224", "+FFB224"}) {
    CHECK(!ParseAccent(bad, &rgb));
  }
  CHECK(rgb == 0x123456);   // what it could not read leaves it as it was
}

void TestEveryChoiceHasItsName() {
  for (int i = 0; i < kAccentChoiceCount; ++i) {
    const char* name = AccentName(kAccentChoices[i].rgb);
    CHECK(name != nullptr && std::string(name) == kAccentChoices[i].name);
    uint32_t rgb = 0;
    CHECK(ParseAccent(kAccentChoices[i].name, &rgb) && rgb == kAccentChoices[i].rgb);
  }
  CHECK(AccentName(0x123456) == nullptr);   // a colour of the person's own
}

// The contrast of two colours as WCAG 2 measures it, 1 to 21.
void TestContrast() {
  CHECK(Near(Contrast(0xFFFFFF, 0x000000), 21.0));
  CHECK(Near(Contrast(0x000000, 0xFFFFFF), 21.0));
  CHECK(Near(Contrast(0x777777, 0x777777), 1.0));
  CHECK(Near(Contrast(0x767676, 0xFFFFFF), 4.54));   // the grey WCAG's own examples give
  CHECK(Near(Contrast(0xFFB224, 0x505050), 4.47));   // amber on the raised face of a chosen tab
}

// The colours offered all read on the editor's surfaces and keep clear of the colours that
// already mean something: the red of recording and removal, the green of go and done.
void TestEveryChoiceFits() {
  for (int i = 0; i < kAccentChoiceCount; ++i) CHECK(FitOf(kAccentChoices[i].rgb) == AccentFit::Fine);
}

void TestWhatDoesNotFit() {
  CHECK(FitOf(0xECECEC) == AccentFit::LikeGrey);     // the editor's own text
  CHECK(FitOf(0xC9D1DC) == AccentFit::LikeGrey);     // a bluish silver
  CHECK(FitOf(0x000000) == AccentFit::LikeGrey);
  CHECK(FitOf(0xE5484D) == AccentFit::LikeRecord);   // the record red itself
  CHECK(FitOf(0xFF4655) == AccentFit::LikeRecord);
  CHECK(FitOf(0xFF7F6A) == AccentFit::LikeRecord);   // coral
  CHECK(FitOf(0x46C37B) == AccentFit::LikeGo);       // the go green itself
  CHECK(FitOf(0x4FE0A0) == AccentFit::LikeGo);       // mint
  CHECK(FitOf(0x4F8FE8) == AccentFit::Dark);         // a deep blue: 2.5:1 on a chosen tab
  CHECK(FitOf(0x203060) == AccentFit::Dark);
  CHECK(FitOf(0x0000FF) == AccentFit::Dark);
  CHECK(FitOf(0xFFFF00) == AccentFit::Fine);         // bright and far from both
}

// The button Enter presses in a dialog is filled with the accent a little darker. Its letters
// stay white, as they have always been on amber, unless the fill is too light for them.
void TestTheButtonEnterPresses() {
  CHECK(AccentFill(0xFFB224) == 0xC98D1Cu);
  CHECK(LettersOn(AccentFill(0xFFB224)) == 0xFFFFFFu);
  CHECK(LettersOn(AccentFill(0xB5E655)) == 0x141414u);   // lime: too light for white
  CHECK(LettersOn(0xFFFFFF) == 0x141414u);
  CHECK(LettersOn(0x000000) == 0xFFFFFFu);
  for (int i = 0; i < kAccentChoiceCount; ++i) {
    const uint32_t fill = AccentFill(kAccentChoices[i].rgb);
    CHECK(Contrast(LettersOn(fill), fill) >= 2.8);
  }
}

}  // namespace

int main() {
  TestAmberIsTheDefault();
  TestAnAccentIsWrittenAsHex();
  TestAnAccentIsReadAsHexOrByName();
  TestEveryChoiceHasItsName();
  TestContrast();
  TestEveryChoiceFits();
  TestWhatDoesNotFit();
  TestTheButtonEnterPresses();
  return test::Finish("accent_tests");
}
