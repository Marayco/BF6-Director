#include "core/game_build.h"

#include <cstring>

namespace bf6d {
namespace {

// Campaign executable (SP\bf6.exe), file version 1.0.387.51411, linked 2025-11-04.
constexpr KnownBuild kSupported[] = {
    {"1.0.387.51411", {1762248792u, 0x0B277000u}},
};

template <typename T>
bool ReadAt(const uint8_t* data, size_t size, size_t offset, T* out) {
  if (offset > size || size - offset < sizeof(T)) return false;
  std::memcpy(out, data + offset, sizeof(T));
  return true;
}

}  // namespace

const KnownBuild* MatchBuild(const ImageIdentity& identity) {
  for (const KnownBuild& build : kSupported) {
    if (build.identity.pe_timestamp == identity.pe_timestamp &&
        build.identity.size_of_image == identity.size_of_image) {
      return &build;
    }
  }
  return nullptr;
}

bool ReadImageIdentity(const uint8_t* header, size_t size, ImageIdentity* out) {
  if (!header || !out) return false;
  uint16_t mz = 0;
  uint32_t pe_offset = 0;
  if (!ReadAt(header, size, 0, &mz) || mz != 0x5A4D) return false;
  if (!ReadAt(header, size, 0x3C, &pe_offset)) return false;

  uint32_t signature = 0;
  if (!ReadAt(header, size, pe_offset, &signature) || signature != 0x00004550) return false;

  const size_t file_header = static_cast<size_t>(pe_offset) + 4;
  const size_t optional = file_header + 20;
  uint16_t magic = 0;
  ImageIdentity id;
  if (!ReadAt(header, size, file_header + 4, &id.pe_timestamp)) return false;
  if (!ReadAt(header, size, optional, &magic) || magic != 0x20B) return false;  // PE32+
  if (!ReadAt(header, size, optional + 56, &id.size_of_image)) return false;
  *out = id;
  return true;
}

}  // namespace bf6d
