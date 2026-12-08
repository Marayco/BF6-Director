#include "core/portrait_pack.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "check.h"
#include "core/portrait.h"

using namespace bf6d;

namespace {

constexpr size_t kPixels = static_cast<size_t>(kPortraitWidth) * kPortraitHeight;

void Put32(std::vector<uint8_t>* out, uint32_t value) {
  for (int i = 0; i < 4; ++i) out->push_back(static_cast<uint8_t>(value >> (8 * i)));
}

// The file as scripts/pack-portraits.ps1 writes it, byte for byte: "BF6DPORT", the version, how
// many, a picture's width and height, then each picture's name (its length first) and its pixels.
std::vector<uint8_t> Header(uint32_t count, uint32_t version = 1, uint32_t width = kPortraitWidth,
                            uint32_t height = kPortraitHeight) {
  std::vector<uint8_t> out = {'B', 'F', '6', 'D', 'P', 'O', 'R', 'T'};
  Put32(&out, version);
  Put32(&out, count);
  Put32(&out, width);
  Put32(&out, height);
  return out;
}

// One picture: every pixel (blue, green, red), but its first and its last, which are their own.
void Picture(std::vector<uint8_t>* out, const std::string& name, uint8_t blue, uint8_t green, uint8_t red) {
  Put32(out, static_cast<uint32_t>(name.size()));
  out->insert(out->end(), name.begin(), name.end());
  const size_t begin = out->size();
  for (size_t i = 0; i < kPixels; ++i) {
    out->push_back(blue);
    out->push_back(green);
    out->push_back(red);
  }
  (*out)[begin] = 7, (*out)[begin + 1] = 8, (*out)[begin + 2] = 9;
  (*out)[out->size() - 3] = 70, (*out)[out->size() - 2] = 80, (*out)[out->size() - 1] = 90;
}

void APackIsReadPictureByPicture() {
  std::vector<uint8_t> pack = Header(2);
  Picture(&pack, "PDAISC_Enemy_Recon_SP", 10, 20, 30);
  Picture(&pack, "PDAISC_Squad_Assault_M01", 40, 50, 60);
  std::vector<PackedPortrait> read;
  CHECK(ReadPortraitPack(pack.data(), pack.size(), &read));
  CHECK(read.size() == 2);
  if (read.size() != 2) return;
  CHECK(read[0].name == "PDAISC_Enemy_Recon_SP");
  CHECK(read[1].name == "PDAISC_Squad_Assault_M01");
  // The pixels are the pack's own, not copies: each picture's begin where its name ends.
  CHECK(read[0].pixels == pack.data() + 24 + 4 + 21);
  CHECK(read[1].pixels == read[0].pixels + kPixels * 3 + 4 + 24);
  CHECK(read[0].pixels[0] == 7 && read[0].pixels[3] == 10 && read[0].pixels[4] == 20 && read[0].pixels[5] == 30);
  CHECK(read[1].pixels[kPixels * 3 - 1] == 90 && read[1].pixels[kPixels * 3 - 4] == 60);
}

void APackOfNoneIsAPack() {
  const std::vector<uint8_t> pack = Header(0);
  std::vector<PackedPortrait> read = {PackedPortrait{}};
  CHECK(ReadPortraitPack(pack.data(), pack.size(), &read));
  CHECK(read.empty());
}

// Anything but a whole pack is refused, and nothing of it is kept: half a picture drawn on a card
// would be worse than the card's outline.
void WhatIsNotAWholePackIsRefused() {
  std::vector<PackedPortrait> read;
  const auto refused = [&read](const std::vector<uint8_t>& bytes) {
    read = {PackedPortrait{}};
    return !ReadPortraitPack(bytes.data(), bytes.size(), &read) && read.empty();
  };
  CHECK(!ReadPortraitPack(nullptr, 0, &read) && read.empty());
  CHECK(refused({}));
  CHECK(refused({'B', 'F', '6', 'D'}));

  std::vector<uint8_t> good = Header(1);
  Picture(&good, "PDAISC_Enemy_Recon_SP", 1, 2, 3);
  CHECK(!refused(good));

  std::vector<uint8_t> other = good;
  other[0] = 'X';                                    // not this kind of file
  CHECK(refused(other));
  std::vector<uint8_t> newer = Header(1, 2);         // a version this build does not know
  Picture(&newer, "PDAISC_Enemy_Recon_SP", 1, 2, 3);
  CHECK(refused(newer));
  std::vector<uint8_t> wide = Header(1, 1, kPortraitWidth + 1);   // pictures of another size
  Picture(&wide, "PDAISC_Enemy_Recon_SP", 1, 2, 3);
  CHECK(refused(wide));
  std::vector<uint8_t> tall = Header(1, 1, kPortraitWidth, kPortraitHeight - 1);
  Picture(&tall, "PDAISC_Enemy_Recon_SP", 1, 2, 3);
  CHECK(refused(tall));

  std::vector<uint8_t> cut = good;                   // the last picture is not all there
  cut.pop_back();
  CHECK(refused(cut));
  std::vector<uint8_t> more = good;                  // something follows the last picture
  more.push_back(0);
  CHECK(refused(more));
  std::vector<uint8_t> fewer = Header(2);            // it says two and holds one
  Picture(&fewer, "PDAISC_Enemy_Recon_SP", 1, 2, 3);
  CHECK(refused(fewer));

  std::vector<uint8_t> nameless = Header(1);         // a picture of nothing
  Picture(&nameless, "", 1, 2, 3);
  CHECK(refused(nameless));
  std::vector<uint8_t> long_name = Header(1);        // a name longer than the file
  Put32(&long_name, 0x7FFFFFFF);
  long_name.push_back('a');
  CHECK(refused(long_name));
  std::vector<uint8_t> huge = Header(0xFFFFFFFF);    // more pictures than any file holds
  CHECK(refused(huge));
}

// A cell of the sheet is red, green, blue and an opaque alpha (core/portrait.h MakePortrait); the
// pack keeps blue, green, red, as Windows hands a picture's pixels over.
void APackedPictureBecomesACellOfTheSheet() {
  std::vector<uint8_t> pack = Header(1);
  Picture(&pack, "PDAISC_Enemy_Recon_SP", 10, 20, 30);
  std::vector<PackedPortrait> read;
  CHECK(ReadPortraitPack(pack.data(), pack.size(), &read) && read.size() == 1);
  if (read.size() != 1) return;
  const std::vector<uint8_t> cell = PortraitPixels(read[0]);
  CHECK(cell.size() == kPixels * 4);
  if (cell.size() != kPixels * 4) return;
  CHECK(cell[0] == 9 && cell[1] == 8 && cell[2] == 7 && cell[3] == 255);
  CHECK(cell[4] == 30 && cell[5] == 20 && cell[6] == 10 && cell[7] == 255);
  CHECK(cell[kPixels * 4 - 4] == 90 && cell[kPixels * 4 - 3] == 80 && cell[kPixels * 4 - 2] == 70 &&
        cell[kPixels * 4 - 1] == 255);
  CHECK(PortraitPixels(PackedPortrait{}).empty());   // no picture, no cell
}

// A kind's picture goes by the last part of its kit's path: what the picture's file is called.
void AKitsPictureGoesByTheLastPartOfItsPath() {
  CHECK(PortraitName("Game/GlacierSP/Kits/Enemies/Assault/PDAISC_Enemy_Assault_SP_Build_Random") ==
        "PDAISC_Enemy_Assault_SP_Build_Random");
  CHECK(PortraitName("Test/TestData/SP/Kits/PDAISC_Squad_Recon_Testrange") == "PDAISC_Squad_Recon_Testrange");
  CHECK(PortraitName("PDAISC_Tertiary_NATO_Pilot") == "PDAISC_Tertiary_NATO_Pilot");
  CHECK(PortraitName("Game\\Kits\\PDAISC_Tertiary_Berkeley") == "PDAISC_Tertiary_Berkeley");
  CHECK(PortraitName("") == "");
  CHECK(PortraitName("Game/Kits/") == "");
}

// The pack's pictures take the sheet's first cells in their order. A kind is found by its kit's
// path, whatever the case of the file's name; a kind without a picture has none, and so has one
// whose picture has no cell left in the sheet.
void AKindFindsItsCellByItsKit() {
  std::vector<PackedPortrait> pack(3);
  pack[0].name = "PDAISC_Enemy_Recon_SP";
  pack[1].name = "pdaisc_squad_assault_m01";
  pack[2].name = "PDAISC_Tertiary_NATO_Pilot";
  CHECK(PackedCell(pack, "Game/GlacierSP/Kits/Enemies/Recon/PDAISC_Enemy_Recon_SP") == 0);
  CHECK(PackedCell(pack, "Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Assault_M01") == 1);
  CHECK(PackedCell(pack, "Game/GlacierSP/Kits/Tertiary/PDAISC_Tertiary_NATO_Pilot") == 2);
  CHECK(PackedCell(pack, "Game/GlacierSP/Kits/Tertiary/PDAISC_Tertiary_Berkeley") == -1);
  CHECK(PackedCell(pack, "Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Assault_M01_HeliCrash") == -1);
  CHECK(PackedCell(pack, "") == -1);
  CHECK(PackedCell({}, "Game/GlacierSP/Kits/Enemies/Recon/PDAISC_Enemy_Recon_SP") == -1);

  std::vector<PackedPortrait> many(static_cast<size_t>(kPortraitCells) + 2);
  for (size_t i = 0; i < many.size(); ++i) many[i].name = "Kit_" + std::to_string(i);
  CHECK(PackedCell(many, "Kits/Kit_0") == 0);
  CHECK(PackedCell(many, "Kits/Kit_" + std::to_string(kPortraitCells - 1)) == kPortraitCells - 1);
  CHECK(PackedCell(many, "Kits/Kit_" + std::to_string(kPortraitCells)) == -1);
}

// portrait_pack_tests --pack <file> <name> <x> <y> <red> <green> <blue>: whether this reader finds
// that colour at that pixel of that picture in a pack file. For tests/pack_portraits_tests.py,
// which packs pictures with the build's own script: the script and the reader are then checked
// against each other.
int CheckPackFile(int argc, char** argv) {
  if (argc != 9) {
    std::printf("usage: portrait_pack_tests --pack <file> <name> <x> <y> <red> <green> <blue>\n");
    return 2;
  }
  FILE* file = nullptr;
  if (fopen_s(&file, argv[2], "rb") != 0 || !file) {
    std::printf("FAIL cannot open %s\n", argv[2]);
    return 1;
  }
  std::vector<uint8_t> bytes;
  uint8_t block[65536];
  for (size_t n = 0; (n = std::fread(block, 1, sizeof(block), file)) > 0;) bytes.insert(bytes.end(), block, block + n);
  std::fclose(file);
  std::vector<PackedPortrait> pack;
  if (!ReadPortraitPack(bytes.data(), bytes.size(), &pack)) {
    std::printf("FAIL %s is not a pack\n", argv[2]);
    return 1;
  }
  const int cell = PackedCell(pack, argv[3]);
  if (cell < 0) {
    std::printf("FAIL no picture of %s among the pack's %zu\n", argv[3], pack.size());
    return 1;
  }
  const int x = std::atoi(argv[4]), y = std::atoi(argv[5]);
  if (x < 0 || x >= kPortraitWidth || y < 0 || y >= kPortraitHeight) {
    std::printf("FAIL no pixel (%d, %d) in a picture\n", x, y);
    return 1;
  }
  const std::vector<uint8_t> pixels = PortraitPixels(pack[static_cast<size_t>(cell)]);
  const uint8_t* at = &pixels[(static_cast<size_t>(y) * kPortraitWidth + static_cast<size_t>(x)) * 4];
  const int want[3] = {std::atoi(argv[6]), std::atoi(argv[7]), std::atoi(argv[8])};
  if (at[0] != want[0] || at[1] != want[1] || at[2] != want[2] || at[3] != 255) {
    std::printf("FAIL %s (%d, %d) is red %d green %d blue %d alpha %d, not %d %d %d\n", argv[3], x, y, at[0], at[1], at[2],
                at[3], want[0], want[1], want[2]);
    return 1;
  }
  std::printf("PASS %s (%d, %d) is red %d green %d blue %d\n", argv[3], x, y, at[0], at[1], at[2]);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::strcmp(argv[1], "--pack") == 0) return CheckPackFile(argc, argv);
  APackIsReadPictureByPicture();
  APackOfNoneIsAPack();
  WhatIsNotAWholePackIsRefused();
  APackedPictureBecomesACellOfTheSheet();
  AKitsPictureGoesByTheLastPartOfItsPath();
  AKindFindsItsCellByItsKit();
  return test::Finish("portrait_pack_tests");
}
