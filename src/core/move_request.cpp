#include "core/move_request.h"

#include <cstring>

namespace bf6d {
namespace {

template <typename T>
void Put(std::vector<uint8_t>* bytes, size_t at, T value) {
  std::memcpy(bytes->data() + at, &value, sizeof(value));
}

void PutPoint(std::vector<uint8_t>* bytes, size_t at, const WalkPoint& point) {
  const float xyzw[4] = {point[0], point[1], point[2], 0.0f};
  std::memcpy(bytes->data() + at, xyzw, sizeof(xyzw));
}

}  // namespace

std::vector<uint8_t> PackMoveRequest(uint64_t at, const std::vector<WalkPoint>& points, int move_speed, float radius,
                                     float scale) {
  if (points.empty() || points.size() > kMostMovePoints) return {};
  const bool inline_point = points.size() == 1;
  std::vector<uint8_t> bytes(kMoveRequestSize + (inline_point ? 0 : points.size() * 16), 0);
  const uint64_t first = inline_point ? at + 0x40 : at + kMoveRequestSize;
  const uint64_t end = first + 16 * points.size();
  Put<uint64_t>(&bytes, 0x10, first);
  Put<uint64_t>(&bytes, 0x18, end);
  Put<uint64_t>(&bytes, 0x20, end);
  Put<uint64_t>(&bytes, 0x30, at + 0x40);
  if (inline_point) {
    PutPoint(&bytes, 0x40, points[0]);
  } else {
    for (size_t i = 0; i < points.size(); ++i) PutPoint(&bytes, kMoveRequestSize + 16 * i, points[i]);
  }
  Put<uint32_t>(&bytes, 0x50, 0);
  Put<uint64_t>(&bytes, 0x58, ~uint64_t{0});
  Put<int32_t>(&bytes, 0x60, -1);
  Put<int32_t>(&bytes, 0x64, -1);
  Put<float>(&bytes, 0x68, scale);
  Put<uint32_t>(&bytes, 0x6C, static_cast<uint32_t>(move_speed));
  Put<float>(&bytes, 0x70, radius);
  bytes[0x74] = 0;   // a new walk, not one after the one going
  bytes[0x76] = 1;
  bytes[0x79] = 1;
  return bytes;
}

MoveStatus MoveStatusOf(uint64_t value) {
  switch (value & 0xFF) {
    case 1:
      return MoveStatus::Waiting;
    case 2:
      return MoveStatus::Going;
    case 3:
      return MoveStatus::Over;
    case 4:
    case 5:
      return MoveStatus::NoPath;
    default:
      return MoveStatus::None;
  }
}

}  // namespace bf6d
