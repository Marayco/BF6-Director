#include "core/png_writer.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "check.h"

#define CHECK_EQ(a, b) CHECK((a) == (b))

using bf6d::Crc32;
using bf6d::EncodePng;

namespace {

uint32_t Big32(const std::vector<uint8_t>& b, size_t at) {
  return (static_cast<uint32_t>(b[at]) << 24) | (static_cast<uint32_t>(b[at + 1]) << 16) |
         (static_cast<uint32_t>(b[at + 2]) << 8) | static_cast<uint32_t>(b[at + 3]);
}

struct Chunk {
  std::string type;
  std::vector<uint8_t> data;
  bool crc_ok = false;
};

// Splits a PNG into its chunks, checking each one's CRC.
bool Chunks(const std::vector<uint8_t>& png, std::vector<Chunk>* out) {
  static const uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  if (png.size() < 8 || std::memcmp(png.data(), kSignature, 8) != 0) return false;
  size_t at = 8;
  while (at + 12 <= png.size()) {
    const uint32_t length = Big32(png, at);
    if (at + 12 + length > png.size()) return false;
    Chunk chunk;
    chunk.type.assign(reinterpret_cast<const char*>(png.data() + at + 4), 4);
    chunk.data.assign(png.begin() + static_cast<long>(at + 8), png.begin() + static_cast<long>(at + 8 + length));
    const uint32_t stored = Big32(png, at + 8 + length);
    chunk.crc_ok = Crc32(png.data() + at + 4, 4 + length) == stored;
    out->push_back(chunk);
    at += 12 + length;
  }
  return at == png.size();
}

// Reads back a zlib stream made of stored (uncompressed) deflate blocks.
bool Inflate(const std::vector<uint8_t>& z, std::vector<uint8_t>* out) {
  if (z.size() < 6 || ((z[0] << 8) | z[1]) % 31 != 0 || (z[0] & 0x0F) != 8) return false;
  size_t at = 2;
  bool last = false;
  while (!last) {
    if (at + 5 > z.size()) return false;
    last = (z[at] & 1) != 0;
    if ((z[at] >> 1) != 0) return false;   // stored blocks only
    const uint16_t length = static_cast<uint16_t>(z[at + 1] | (z[at + 2] << 8));
    const uint16_t inverse = static_cast<uint16_t>(z[at + 3] | (z[at + 4] << 8));
    if (static_cast<uint16_t>(~length) != inverse) return false;
    at += 5;
    if (at + length > z.size()) return false;
    out->insert(out->end(), z.begin() + static_cast<long>(at), z.begin() + static_cast<long>(at + length));
    at += length;
  }
  if (at + 4 != z.size()) return false;
  uint32_t a = 1;
  uint32_t b = 0;
  for (uint8_t byte : *out) {
    a = (a + byte) % 65521;
    b = (b + a) % 65521;
  }
  return Big32(z, at) == ((b << 16) | a);
}

void TestCrcOfKnownText() {
  const char* text = "123456789";
  CHECK_EQ(Crc32(reinterpret_cast<const uint8_t*>(text), 9), 0xCBF43926u);
  // The CRC every PNG's IEND chunk carries.
  CHECK_EQ(Crc32(reinterpret_cast<const uint8_t*>("IEND"), 4), 0xAE426082u);
}

void TestSmallPictureRoundTrips() {
  const uint32_t width = 3;
  const uint32_t height = 2;
  std::vector<uint8_t> rgb;
  for (uint32_t i = 0; i < width * height * 3; ++i) rgb.push_back(static_cast<uint8_t>(i * 13));
  const std::vector<uint8_t> png = EncodePng(width, height, rgb);
  std::vector<Chunk> chunks;
  CHECK(Chunks(png, &chunks));
  CHECK_EQ(chunks.size(), size_t{3});
  if (chunks.size() != 3) return;
  CHECK_EQ(chunks[0].type, std::string("IHDR"));
  CHECK_EQ(chunks[1].type, std::string("IDAT"));
  CHECK_EQ(chunks[2].type, std::string("IEND"));
  for (const Chunk& chunk : chunks) CHECK(chunk.crc_ok);
  CHECK_EQ(chunks[0].data.size(), size_t{13});
  CHECK_EQ(Big32(chunks[0].data, 0), width);
  CHECK_EQ(Big32(chunks[0].data, 4), height);
  CHECK_EQ(chunks[0].data[8], uint8_t{8});    // bits per channel
  CHECK_EQ(chunks[0].data[9], uint8_t{2});    // truecolour
  CHECK_EQ(chunks[0].data[12], uint8_t{0});   // not interlaced
  std::vector<uint8_t> raw;
  CHECK(Inflate(chunks[1].data, &raw));
  CHECK_EQ(raw.size(), size_t{height * (1 + width * 3)});
  if (raw.size() != height * (1 + width * 3)) return;
  for (uint32_t y = 0; y < height; ++y) {
    CHECK_EQ(raw[y * (1 + width * 3)], uint8_t{0});   // no filter
    for (uint32_t i = 0; i < width * 3; ++i) {
      CHECK_EQ(raw[y * (1 + width * 3) + 1 + i], rgb[y * width * 3 + i]);
    }
  }
}

// A picture larger than one stored block (65535 bytes) still round-trips.
void TestLargePictureSpansBlocks() {
  const uint32_t width = 300;
  const uint32_t height = 120;
  std::vector<uint8_t> rgb(static_cast<size_t>(width) * height * 3);
  for (size_t i = 0; i < rgb.size(); ++i) rgb[i] = static_cast<uint8_t>((i * 7) ^ (i >> 5));
  const std::vector<uint8_t> png = EncodePng(width, height, rgb);
  std::vector<Chunk> chunks;
  CHECK(Chunks(png, &chunks));
  if (chunks.size() < 2) return;
  std::vector<uint8_t> raw;
  CHECK(Inflate(chunks[1].data, &raw));
  CHECK_EQ(raw.size(), size_t{height * (1 + width * 3)});
  bool same = raw.size() == height * (1 + width * 3);
  for (uint32_t y = 0; same && y < height; ++y) {
    same = std::memcmp(raw.data() + y * (1 + width * 3) + 1, rgb.data() + y * width * 3, width * 3) == 0;
  }
  CHECK(same);
}

void TestWrongSizeGivesNothing() {
  CHECK(EncodePng(2, 2, std::vector<uint8_t>(5)).empty());
  CHECK(EncodePng(0, 2, std::vector<uint8_t>()).empty());
}

}  // namespace

int main() {
  TestCrcOfKnownText();
  TestSmallPictureRoundTrips();
  TestLargePictureSpansBlocks();
  TestWrongSizeGivesNothing();
  return test::Finish("png_writer_tests");
}
