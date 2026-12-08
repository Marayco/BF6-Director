// The game's move request as the walker builds it: every byte where requestMove and its copy read
// it. A wrong layout faults in the game's code, so the layout is held here.

#include "core/move_request.h"

#include <cstdint>
#include <cstring>
#include <vector>

#include "check.h"

using namespace bf6d;

namespace {

uint64_t Q(const std::vector<uint8_t>& b, size_t at) {
  uint64_t v = 0;
  std::memcpy(&v, b.data() + at, 8);
  return v;
}
uint32_t U(const std::vector<uint8_t>& b, size_t at) {
  uint32_t v = 0;
  std::memcpy(&v, b.data() + at, 4);
  return v;
}
int32_t I(const std::vector<uint8_t>& b, size_t at) {
  int32_t v = 0;
  std::memcpy(&v, b.data() + at, 4);
  return v;
}
float F(const std::vector<uint8_t>& b, size_t at) {
  float v = 0;
  std::memcpy(&v, b.data() + at, 4);
  return v;
}

constexpr uint64_t kAt = 0x2A0000000;

void TheScalarsAreTheGamesOwnDefaults() {
  const std::vector<uint8_t> b = PackMoveRequest(kAt, {{1.5f, 2.0f, -3.25f}}, 4, 0.5f, 1.0f);
  CHECK(b.size() == kMoveRequestSize);
  CHECK(Q(b, 0x00) == 0 && Q(b, 0x08) == 0);   // no shared object
  CHECK(U(b, 0x50) == 0 && U(b, 0x54) == 0);
  CHECK(Q(b, 0x58) == ~uint64_t{0});
  CHECK(I(b, 0x60) == -1 && I(b, 0x64) == -1);
  CHECK(F(b, 0x68) == 1.0f);                    // the speed's scale
  CHECK(U(b, 0x6C) == 4);                       // DesiredMoveSpeed: Run
  CHECK(F(b, 0x70) == 0.5f);                    // the arrival radius
  CHECK(b[0x74] == 0 && b[0x75] == 0 && b[0x76] == 1 && b[0x77] == 0 && b[0x78] == 0 && b[0x79] == 1);
  for (size_t i = 0x7A; i < 0x80; ++i) CHECK(b[i] == 0);
}

void OnePointGoesInTheRequestsOwnRoom() {
  const std::vector<uint8_t> b = PackMoveRequest(kAt, {{1.5f, 2.0f, -3.25f}}, 3, 0.5f, 1.0f);
  CHECK(Q(b, 0x10) == kAt + 0x40);   // begin
  CHECK(Q(b, 0x18) == kAt + 0x50);   // end
  CHECK(Q(b, 0x20) == kAt + 0x50);   // the end of its room
  CHECK(Q(b, 0x28) == 0);
  CHECK(Q(b, 0x30) == kAt + 0x40);   // the inline room
  CHECK(F(b, 0x40) == 1.5f && F(b, 0x44) == 2.0f && F(b, 0x48) == -3.25f && F(b, 0x4C) == 0.0f);
  CHECK(U(b, 0x6C) == 3);
}

void MorePointsFollowTheRequest() {
  const std::vector<uint8_t> b = PackMoveRequest(kAt, {{1, 0, 0}, {2, 0, 1}, {3, 1, 2}}, 3, 0.5f, 1.0f);
  CHECK(b.size() == kMoveRequestSize + 3 * 16);
  CHECK(Q(b, 0x10) == kAt + 0x80 && Q(b, 0x18) == kAt + 0x80 + 48 && Q(b, 0x20) == kAt + 0x80 + 48);
  CHECK(Q(b, 0x30) == kAt + 0x40);
  for (size_t i = 0x40; i < 0x50; ++i) CHECK(b[i] == 0);
  CHECK(F(b, 0x80) == 1 && F(b, 0x90) == 2 && F(b, 0x94) == 0 && F(b, 0x98) == 1 && F(b, 0x9C) == 0);
  CHECK(F(b, 0xA0) == 3 && F(b, 0xA4) == 1 && F(b, 0xA8) == 2 && F(b, 0xAC) == 0);
}

void NoPointsNoRequest() {
  // requestMove refuses an empty path (begin == end); nothing is built for one.
  CHECK(PackMoveRequest(kAt, {}, 3, 0.5f, 1.0f).empty());
  CHECK(PackMoveRequest(kAt, std::vector<WalkPoint>(kMostMovePoints + 1, WalkPoint{1, 0, 0}), 3, 0.5f, 1.0f).empty());
}

void TheStatusLowByte() {
  CHECK(MoveStatusOf(0x12345602) == MoveStatus::Going);
  CHECK(MoveStatusOf(1) == MoveStatus::Waiting);
  CHECK(MoveStatusOf(3) == MoveStatus::Over);
  // 4 unreachable and 5 a path it could not follow: no path for him there (status 4 where the
  // actors stood, off the navmesh, measured 2026-12-08). The film glides him instead.
  CHECK(MoveStatusOf(4) == MoveStatus::NoPath && MoveStatusOf(0x7705) == MoveStatus::NoPath);
  CHECK(MoveStatusOf(0xFFFFFF00) == MoveStatus::None);
  CHECK(MoveStatusOf(9) == MoveStatus::None);
}

}  // namespace

int main() {
  TheScalarsAreTheGamesOwnDefaults();
  OnePointGoesInTheRequestsOwnRoom();
  MorePointsFollowTheRequest();
  NoPointsNoRequest();
  TheStatusLowByte();
  return test::Finish("move_request_tests");
}
