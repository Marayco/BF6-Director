// Build fingerprint: the plugin works on exactly one campaign executable and must refuse
// every other image.
//
// Optional argument: path to a local copy of the supported executable. When given and
// present, its real header must match. Without it that group is skipped.

#include "core/game_build.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "check.h"

using namespace bf6d;

namespace {

constexpr uint32_t kTimestamp = 1762248792;   // 2025-11-04
constexpr uint32_t kSizeOfImage = 0x0B277000;

// A minimal PE32+ header: DOS stub pointing at "PE\0\0", file header, optional header.
std::vector<uint8_t> MakeHeader(uint32_t timestamp, uint32_t size_of_image,
                                uint16_t optional_magic = 0x20B, uint32_t pe_offset = 0x80) {
  std::vector<uint8_t> h(pe_offset + 4 + 20 + 240, 0);
  h[0] = 'M';
  h[1] = 'Z';
  std::memcpy(&h[0x3C], &pe_offset, 4);
  std::memcpy(&h[pe_offset], "PE\0\0", 4);
  const uint16_t machine = 0x8664;
  std::memcpy(&h[pe_offset + 4], &machine, 2);
  std::memcpy(&h[pe_offset + 4 + 4], &timestamp, 4);
  const size_t opt = pe_offset + 4 + 20;
  std::memcpy(&h[opt], &optional_magic, 2);
  std::memcpy(&h[opt + 56], &size_of_image, 4);
  return h;
}

void MatchesOnlyTheSupportedBuild() {
  const KnownBuild* b = MatchBuild({kTimestamp, kSizeOfImage});
  CHECK(b != nullptr);
  CHECK(b != nullptr && std::strcmp(b->version, "1.0.387.51411") == 0);
  CHECK(MatchBuild({kTimestamp + 1, kSizeOfImage}) == nullptr);
  CHECK(MatchBuild({kTimestamp, kSizeOfImage + 0x1000}) == nullptr);
  CHECK(MatchBuild({0, 0}) == nullptr);
}

void ReadsIdentityFromAPeHeader() {
  const auto h = MakeHeader(kTimestamp, kSizeOfImage);
  ImageIdentity id;
  CHECK(ReadImageIdentity(h.data(), h.size(), &id));
  CHECK(id.pe_timestamp == kTimestamp);
  CHECK(id.size_of_image == kSizeOfImage);
  CHECK(MatchBuild(id) != nullptr);
}

void RejectsHeadersThatAreNotPe64() {
  ImageIdentity id;
  auto bad_mz = MakeHeader(kTimestamp, kSizeOfImage);
  bad_mz[0] = 'X';
  CHECK(!ReadImageIdentity(bad_mz.data(), bad_mz.size(), &id));

  auto bad_sig = MakeHeader(kTimestamp, kSizeOfImage);
  bad_sig[0x80] = 'Q';
  CHECK(!ReadImageIdentity(bad_sig.data(), bad_sig.size(), &id));

  const auto pe32 = MakeHeader(kTimestamp, kSizeOfImage, 0x10B);
  CHECK(!ReadImageIdentity(pe32.data(), pe32.size(), &id));
}

void RejectsTruncatedOrHostileHeaders() {
  ImageIdentity id;
  const auto h = MakeHeader(kTimestamp, kSizeOfImage);
  CHECK(!ReadImageIdentity(nullptr, 0, &id));
  CHECK(!ReadImageIdentity(h.data(), 0x3F, &id));           // no e_lfanew
  CHECK(!ReadImageIdentity(h.data(), 0x80 + 4 + 20, &id));  // optional header missing
  // e_lfanew pointing far outside the buffer must not be followed.
  const auto far = MakeHeader(kTimestamp, kSizeOfImage, 0x20B, 0x80);
  std::vector<uint8_t> hostile = far;
  const uint32_t wild = 0x7FFFFFF0;
  std::memcpy(&hostile[0x3C], &wild, 4);
  CHECK(!ReadImageIdentity(hostile.data(), hostile.size(), &id));
}

void LocalExecutableCopyMatches(const char* path) {
  std::FILE* f = nullptr;
  if (fopen_s(&f, path, "rb") != 0 || !f) {
    std::printf("SKIP local executable check: cannot open %s\n", path);
    return;
  }
  std::vector<uint8_t> header(0x1000);
  const size_t got = std::fread(header.data(), 1, header.size(), f);
  std::fclose(f);
  ImageIdentity id;
  CHECK(ReadImageIdentity(header.data(), got, &id));
  const KnownBuild* b = MatchBuild(id);
  CHECK(b != nullptr);
  CHECK(b != nullptr && std::strcmp(b->version, "1.0.387.51411") == 0);
}

}  // namespace

int main(int argc, char** argv) {
  MatchesOnlyTheSupportedBuild();
  ReadsIdentityFromAPeHeader();
  RejectsHeadersThatAreNotPe64();
  RejectsTruncatedOrHostileHeaders();
  if (argc > 1) {
    LocalExecutableCopyMatches(argv[1]);
  } else {
    std::printf("SKIP local executable check: no path given\n");
  }
  return test::Finish("game_build_tests");
}
