#include "core/portrait_pack.h"

#include <cstring>

#include "core/portrait.h"

namespace bf6d {
namespace {

constexpr char kMagic[] = {'B', 'F', '6', 'D', 'P', 'O', 'R', 'T'};
constexpr uint32_t kVersion = 1;
constexpr size_t kHeader = sizeof(kMagic) + 4 * 4;
constexpr size_t kLongestName = 255;

uint32_t U32(const uint8_t* at) {
  return static_cast<uint32_t>(at[0]) | static_cast<uint32_t>(at[1]) << 8 | static_cast<uint32_t>(at[2]) << 16 |
         static_cast<uint32_t>(at[3]) << 24;
}

char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool SameName(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (Lower(a[i]) != Lower(b[i])) return false;
  }
  return true;
}

}  // namespace

bool ReadPortraitPackSized(const uint8_t* data, size_t size, int expected_width, int expected_height,
                           std::vector<PackedPortrait>* out) {
  out->clear();
  if (!data || size < kHeader || expected_width <= 0 || expected_height <= 0 ||
      std::memcmp(data, kMagic, sizeof(kMagic)) != 0) {
    return false;
  }
  const uint8_t* at = data + sizeof(kMagic);
  const uint32_t version = U32(at), count = U32(at + 4), width = U32(at + 8), height = U32(at + 12);
  if (version != kVersion || width != static_cast<uint32_t>(expected_width) ||
      height != static_cast<uint32_t>(expected_height)) {
    return false;
  }
  const size_t picture_bytes = static_cast<size_t>(expected_width) * static_cast<size_t>(expected_height) * 3;
  // No file holds more pictures than it has bytes for: a count that says so is not believed.
  if (count > (size - kHeader) / (4 + 1 + picture_bytes)) return false;
  std::vector<PackedPortrait> read;
  read.reserve(count);
  size_t offset = kHeader;
  for (uint32_t i = 0; i < count; ++i) {
    if (size - offset < 4) return false;
    const size_t length = U32(data + offset);
    offset += 4;
    if (length == 0 || length > kLongestName || size - offset < length) return false;
    PackedPortrait portrait;
    portrait.name.assign(reinterpret_cast<const char*>(data + offset), length);
    offset += length;
    if (size - offset < picture_bytes) return false;
    portrait.pixels = data + offset;
    offset += picture_bytes;
    read.push_back(std::move(portrait));
  }
  if (offset != size) return false;
  *out = std::move(read);
  return true;
}

bool ReadPortraitPack(const uint8_t* data, size_t size, std::vector<PackedPortrait>* out) {
  return ReadPortraitPackSized(data, size, kPortraitWidth, kPortraitHeight, out);
}

std::vector<uint8_t> PortraitPixelsSized(const PackedPortrait& portrait, int width, int height) {
  std::vector<uint8_t> out;
  if (!portrait.pixels || width <= 0 || height <= 0) return out;
  const size_t pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
  out.resize(pixels * 4);
  for (size_t i = 0; i < pixels; ++i) {
    out[i * 4] = portrait.pixels[i * 3 + 2];
    out[i * 4 + 1] = portrait.pixels[i * 3 + 1];
    out[i * 4 + 2] = portrait.pixels[i * 3];
    out[i * 4 + 3] = 255;
  }
  return out;
}

std::vector<uint8_t> PortraitPixels(const PackedPortrait& portrait) {
  return PortraitPixelsSized(portrait, kPortraitWidth, kPortraitHeight);
}

std::string PortraitName(std::string_view kit) {
  const size_t slash = kit.find_last_of("/\\");
  return std::string(slash == std::string_view::npos ? kit : kit.substr(slash + 1));
}

int PackedCellSized(const std::vector<PackedPortrait>& pack, std::string_view kit, int max_cells) {
  const std::string name = PortraitName(kit);
  if (name.empty() || max_cells <= 0) return -1;
  for (size_t i = 0; i < pack.size() && i < static_cast<size_t>(max_cells); ++i) {
    if (SameName(pack[i].name, name)) return static_cast<int>(i);
  }
  return -1;
}

int PackedCell(const std::vector<PackedPortrait>& pack, std::string_view kit) {
  return PackedCellSized(pack, kit, kPortraitCells);
}

}  // namespace bf6d
