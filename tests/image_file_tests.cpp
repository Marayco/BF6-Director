#include "core/image_file.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "check.h"

using namespace bf6d;

namespace {

std::wstring TempFile(const wchar_t* name) {
  wchar_t folder[MAX_PATH];
  GetTempPathW(MAX_PATH, folder);
  return std::wstring(folder) + name;
}

uint64_t SizeOf(const std::wstring& path) {
  WIN32_FILE_ATTRIBUTE_DATA data{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
  return (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
}

// A frame of an export as a PNG: it reads back exactly as it went in (no loss), smaller than the
// picture is, and a row longer than the picture (the read frame's own) is read as wide as it.
void AFrameReadsBackExactly() {
  const uint32_t width = 37, height = 23, stride = 40;
  std::vector<uint8_t> rgb(static_cast<size_t>(stride) * height * 3, 0);
  for (uint32_t y = 0; y < height; ++y) {
    for (uint32_t x = 0; x < stride; ++x) {
      uint8_t* p = rgb.data() + (static_cast<size_t>(y) * stride + x) * 3;
      p[0] = static_cast<uint8_t>(x * 6);
      p[1] = static_cast<uint8_t>(y * 11);
      p[2] = static_cast<uint8_t>((x * 7 + y * 13) % 256);
      if (x >= width) p[0] = p[1] = p[2] = 255;   // past the picture: never written
    }
  }
  const std::wstring path = TempFile(L"bf6d-image-file-test.png");
  std::string error;
  const bool wrote = WritePngFile(path, rgb.data(), width, height, stride, &error);
  CHECK(wrote);
  if (!wrote) std::printf("  %s\n", error.c_str());
  uint32_t w = 0, h = 0;
  std::vector<uint8_t> back;
  const bool read = ReadImageFile(path, &w, &h, &back, &error);
  CHECK(read);
  CHECK(w == width && h == height);
  bool same = read && back.size() == static_cast<size_t>(width) * height * 3;
  for (uint32_t y = 0; same && y < height; ++y) {
    for (uint32_t x = 0; same && x < width * 3; ++x) {
      same = back[static_cast<size_t>(y) * width * 3 + x] == rgb[static_cast<size_t>(y) * stride * 3 + x];
    }
  }
  CHECK(same);
  DeleteFileW(path.c_str());

  // A smooth picture is compressed: far below its 3 bytes a pixel.
  const uint32_t big = 256;
  std::vector<uint8_t> smooth(static_cast<size_t>(big) * big * 3);
  for (uint32_t y = 0; y < big; ++y) {
    for (uint32_t x = 0; x < big; ++x) {
      uint8_t* p = smooth.data() + (static_cast<size_t>(y) * big + x) * 3;
      p[0] = static_cast<uint8_t>(x);
      p[1] = static_cast<uint8_t>(y);
      p[2] = 90;
    }
  }
  CHECK(WritePngFile(path, smooth.data(), big, big, big, &error));
  const uint64_t size = SizeOf(path);
  CHECK(size > 0 && size < static_cast<uint64_t>(big) * big * 3 / 4);
  DeleteFileW(path.c_str());
}

// The bit depth a PNG says it holds (IHDR: signature 8 bytes, length 4, "IHDR" 4, width 4, height 4).
int BitDepthOf(const std::wstring& path) {
  FILE* file = nullptr;
  if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || !file) return -1;
  uint8_t head[25] = {};
  const size_t read = std::fread(head, 1, sizeof(head), file);
  std::fclose(file);
  return read == sizeof(head) ? head[24] : -1;
}

// A still at 16 bits a channel: the file is a 16-bit PNG, and every value of every channel reads
// back exactly, the low bits too.
void ADeepPictureReadsBackExactly() {
  const uint32_t width = 29, height = 17, stride = 31;
  std::vector<uint16_t> rgb(static_cast<size_t>(stride) * height * 3, 0);
  for (uint32_t y = 0; y < height; ++y) {
    for (uint32_t x = 0; x < stride; ++x) {
      uint16_t* p = rgb.data() + (static_cast<size_t>(y) * stride + x) * 3;
      p[0] = static_cast<uint16_t>(x * 2251 + y * 7);
      p[1] = static_cast<uint16_t>(y * 3853 + 1);
      p[2] = static_cast<uint16_t>((x * 977 + y * 1361) ^ 0x5A5A);
      if (x >= width) p[0] = p[1] = p[2] = 65535;   // past the picture: never written
    }
  }
  const std::wstring path = TempFile(L"bf6d-image-file-deep.png");
  std::string error;
  const bool wrote = WritePng16File(path, rgb.data(), width, height, stride, &error);
  CHECK(wrote);
  if (!wrote) std::printf("  %s\n", error.c_str());
  CHECK(BitDepthOf(path) == 16);
  uint32_t w = 0, h = 0;
  std::vector<uint16_t> back;
  const bool read = ReadImageFile16(path, &w, &h, &back, &error);
  CHECK(read);
  CHECK(w == width && h == height);
  bool same = read && back.size() == static_cast<size_t>(width) * height * 3;
  for (uint32_t y = 0; same && y < height; ++y) {
    for (uint32_t x = 0; same && x < width * 3; ++x) {
      same = back[static_cast<size_t>(y) * width * 3 + x] == rgb[static_cast<size_t>(y) * stride * 3 + x];
    }
  }
  CHECK(same);
  DeleteFileW(path.c_str());

  // An 8-bit picture read at 16 bits: each value 257 times itself.
  const uint8_t small[6] = {0, 1, 128, 200, 254, 255};
  CHECK(WritePngFile(path, small, 2, 1, 2, &error));
  CHECK(BitDepthOf(path) == 8);
  CHECK(ReadImageFile16(path, &w, &h, &back, &error) && back.size() == 6);
  bool widened = back.size() == 6;
  for (size_t i = 0; widened && i < 6; ++i) widened = back[i] == small[i] * 257;
  CHECK(widened);
  DeleteFileW(path.c_str());
  CHECK(!WritePng16File(path, nullptr, 1, 1, 1, &error));
}

void BadRequestsAreRefused() {
  std::string error;
  const uint8_t pixel[3] = {1, 2, 3};
  CHECK(!WritePngFile(TempFile(L"bf6d-image-none.png"), nullptr, 1, 1, 1, &error));
  CHECK(!WritePngFile(TempFile(L"bf6d-image-none.png"), pixel, 2, 1, 1, &error));
  CHECK(!WritePngFile(L"Z:\\there\\is\\no\\such\\folder\\a.png", pixel, 1, 1, 1, &error) && !error.empty());
  uint32_t w = 0, h = 0;
  std::vector<uint8_t> rgb;
  CHECK(!ReadImageFile(TempFile(L"bf6d-image-there-is-no-such-file.png"), &w, &h, &rgb, &error));
}

}  // namespace

int main() {
  AFrameReadsBackExactly();
  ADeepPictureReadsBackExactly();
  BadRequestsAreRefused();
  return test::Finish("image_file_tests");
}
