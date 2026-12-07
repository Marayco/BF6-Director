#pragma once

// A PNG file from a picture in memory, with nothing but the standard library: the image data
// goes into stored (uncompressed) deflate blocks, so the file is about as large as the
// picture, and any viewer reads it. Used to save the game's frames for looking at them.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace bf6d {

// The CRC-32 a PNG chunk carries (the one zip and Ethernet use).
uint32_t Crc32(const uint8_t* data, size_t size);

// `rgb` holds width * height pixels, three bytes each (red, green, blue), rows top to bottom.
// Empty when the sizes do not agree or the picture is empty.
std::vector<uint8_t> EncodePng(uint32_t width, uint32_t height, const std::vector<uint8_t>& rgb);

}  // namespace bf6d
