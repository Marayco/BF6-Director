#pragma once

// The catalog's pictures, made beforehand: one picture of each kind of soldier, taken once in the
// game (tools/portraits) and kept as a PNG in assets/portraits, named after the kit it shows. The
// build packs them into one file (scripts/pack-portraits.ps1) that goes into the plugin and the lab
// as a resource, so the cards of "Select your actor" have their pictures from the first time it
// opens.
//
// The pack, every number little-endian:
//   "BF6DPORT"                        8 bytes
//   version (1), count                2 x u32
//   width, height of one picture      2 x u32: core/portrait.h kPortraitWidth and kPortraitHeight
//   count times: name length (u32), the name, width x height pixels of 3 bytes each: blue, green,
//   red, rows top to bottom (as Windows hands a picture's pixels over)

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace bf6d {

inline constexpr wchar_t kPortraitPackResource[] = L"PORTRAITS";   // its name among the module's resources
inline constexpr wchar_t kVehiclePreviewPackResource[] = L"VEHICLE_PREVIEWS";

struct PackedPortrait {
  std::string name;                  // the last part of the path of the kit it shows
  const uint8_t* pixels = nullptr;   // the pack's own: blue, green, red, rows top to bottom
};

// The pictures of a pack, in its order. False, and none, for anything that is not a whole pack of
// this version with pictures of a cell's size. The pictures point into `data`.
bool ReadPortraitPack(const uint8_t* data, size_t size, std::vector<PackedPortrait>* out);
bool ReadPortraitPackSized(const uint8_t* data, size_t size, int width, int height, std::vector<PackedPortrait>* out);

// A picture as a cell of the sheet takes it (core/portrait.h MakePortrait): red, green, blue and
// an opaque alpha. Empty without a picture.
std::vector<uint8_t> PortraitPixels(const PackedPortrait& portrait);
std::vector<uint8_t> PortraitPixelsSized(const PackedPortrait& portrait, int width, int height);

// What a kit's picture is called: the last part of the kit's path.
std::string PortraitName(std::string_view kit);

// The sheet's cell that holds the picture of the kind with this kit: the pack's pictures take the
// sheet's first cells in their order. -1 for a kind without a picture, and for one whose picture
// the sheet has no cell for. Names are compared without regard to case.
int PackedCell(const std::vector<PackedPortrait>& pack, std::string_view kit);
int PackedCellSized(const std::vector<PackedPortrait>& pack, std::string_view kit, int max_cells);

}  // namespace bf6d
