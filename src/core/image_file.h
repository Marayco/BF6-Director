#pragma once

// Pictures as compressed PNG files through Windows' own imaging (WIC): what a video exported as a
// sequence of frames is written as. A 1080p frame of the game comes out at a third to a half of
// core/png_writer's stored one. Nothing here knows the game.

#include <cstdint>
#include <string>
#include <vector>

namespace bf6d {

// Writes `rgb` (red, green, blue, 8 bits each, rows top to bottom, `stride` pixels to a row) as a
// PNG at `path`, replacing what is there. COM is started on the calling thread if it has none.
bool WritePngFile(const std::wstring& path, const uint8_t* rgb, uint32_t width, uint32_t height, uint32_t stride,
                  std::string* error);

// Reads any picture Windows can (a PNG among them) as red, green, blue, 8 bits each.
bool ReadImageFile(const std::wstring& path, uint32_t* width, uint32_t* height, std::vector<uint8_t>* rgb,
                   std::string* error);

}  // namespace bf6d
