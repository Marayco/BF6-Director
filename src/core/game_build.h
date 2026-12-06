#pragma once

// Build fingerprint. BF6 Director is written against one campaign executable; every address
// and layout it uses belongs to that build, so anything else is refused before it is touched.

#include <cstddef>
#include <cstdint>

namespace bf6d {

struct ImageIdentity {
  uint32_t pe_timestamp{0};
  uint32_t size_of_image{0};
};

struct KnownBuild {
  const char* version;
  ImageIdentity identity;
};

// Returns the supported build that `identity` belongs to, or nullptr.
const KnownBuild* MatchBuild(const ImageIdentity& identity);

// Reads the identity from the first `size` bytes of a PE32+ image (a mapped module or the
// start of the file). Returns false for anything that is not a well-formed PE32+ header
// inside the buffer.
bool ReadImageIdentity(const uint8_t* header, size_t size, ImageIdentity* out);

}  // namespace bf6d
