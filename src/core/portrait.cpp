#include "core/portrait.h"

#include <algorithm>
#include <cmath>

#include "core/cast.h"

namespace bf6d {

bool PortraitCellOrigin(int cell, int* x, int* y) {
  if (cell < 0 || cell >= kPortraitCells) return false;
  *x = (cell % kPortraitColumns) * kPortraitWidth;
  *y = (cell / kPortraitColumns) * kPortraitHeight;
  return true;
}

bool PortraitCell(int cell, float uv0[2], float uv1[2]) {
  int x = 0, y = 0;
  if (!PortraitCellOrigin(cell, &x, &y)) return false;
  uv0[0] = static_cast<float>(x) / kPortraitSheetWidth;
  uv0[1] = static_cast<float>(y) / kPortraitSheetHeight;
  uv1[0] = static_cast<float>(x + kPortraitWidth) / kPortraitSheetWidth;
  uv1[1] = static_cast<float>(y + kPortraitHeight) / kPortraitSheetHeight;
  return true;
}

bool VehiclePreviewCellOrigin(int cell, int* x, int* y) {
  if (cell < 0 || cell >= kVehiclePreviewCells) return false;
  *x = (cell % kVehiclePreviewColumns) * kVehiclePreviewWidth;
  *y = (cell / kVehiclePreviewColumns) * kVehiclePreviewHeight;
  return true;
}

bool VehiclePreviewCell(int cell, float uv0[2], float uv1[2]) {
  int x = 0, y = 0;
  if (!VehiclePreviewCellOrigin(cell, &x, &y)) return false;
  uv0[0] = static_cast<float>(x) / kVehiclePreviewSheetWidth;
  uv0[1] = static_cast<float>(y) / kVehiclePreviewSheetHeight;
  uv1[0] = static_cast<float>(x + kVehiclePreviewWidth) / kVehiclePreviewSheetWidth;
  uv1[1] = static_cast<float>(y + kVehiclePreviewHeight) / kVehiclePreviewSheetHeight;
  return true;
}

bool MakePortrait(const uint8_t* rgb, uint32_t width, uint32_t height, float u0, float v0, float u1, float v1,
                  std::vector<uint8_t>* out) {
  if (!rgb || width == 0 || height == 0 || !out) return false;
  if (!std::isfinite(u0) || !std::isfinite(v0) || !std::isfinite(u1) || !std::isfinite(v1)) return false;
  u0 = std::max(0.0f, u0);
  v0 = std::max(0.0f, v0);
  u1 = std::min(1.0f, u1);
  v1 = std::min(1.0f, v1);
  if (u1 <= u0 || v1 <= v0) return false;
  const double left = static_cast<double>(u0) * width, top = static_cast<double>(v0) * height;
  const double wide = (static_cast<double>(u1) - u0) * width / kPortraitWidth;
  const double high = (static_cast<double>(v1) - v0) * height / kPortraitHeight;
  out->assign(static_cast<size_t>(kPortraitWidth) * kPortraitHeight * 4, 255);
  for (int y = 0; y < kPortraitHeight; ++y) {
    // The pixels of the picture this one covers: all of them averaged, one at least.
    const int y0 = std::min(static_cast<int>(height) - 1, static_cast<int>(top + y * high));
    const int y1 = std::max(y0 + 1, std::min(static_cast<int>(height), static_cast<int>(std::ceil(top + (y + 1) * high))));
    for (int x = 0; x < kPortraitWidth; ++x) {
      const int x0 = std::min(static_cast<int>(width) - 1, static_cast<int>(left + x * wide));
      const int x1 = std::max(x0 + 1, std::min(static_cast<int>(width), static_cast<int>(std::ceil(left + (x + 1) * wide))));
      uint32_t sum[3] = {0, 0, 0};
      for (int sy = y0; sy < y1; ++sy) {
        const uint8_t* row = rgb + (static_cast<size_t>(sy) * width + x0) * 3;
        for (int sx = x0; sx < x1; ++sx, row += 3) {
          sum[0] += row[0];
          sum[1] += row[1];
          sum[2] += row[2];
        }
      }
      const uint32_t count = static_cast<uint32_t>((y1 - y0) * (x1 - x0));
      uint8_t* p = &(*out)[(static_cast<size_t>(y) * kPortraitWidth + x) * 4];
      for (int c = 0; c < 3; ++c) p[c] = static_cast<uint8_t>((sum[c] + count / 2) / count);
    }
  }
  return true;
}

Booth BoothFor(const float feet[3], const float toward[3], float distance) {
  Booth booth;
  float dx = toward[0] - feet[0], dz = toward[2] - feet[2];
  const float flat = std::sqrt(dx * dx + dz * dz);
  if (flat < 1e-3f) {
    dx = 0;
    dz = 1;
  } else {
    dx /= flat;
    dz /= flat;
  }
  booth.camera[0] = feet[0] + dx * distance;
  booth.camera[1] = feet[1] + kBoothCameraHeight;
  booth.camera[2] = feet[2] + dz * distance;
  // The fly camera looks along (-sin yaw cos pitch, sin pitch, -cos yaw cos pitch).
  const float aim[3] = {feet[0] - booth.camera[0], feet[1] + kBoothAim - booth.camera[1], feet[2] - booth.camera[2]};
  const float along = std::sqrt(aim[0] * aim[0] + aim[2] * aim[2]);
  booth.yaw = std::atan2(-aim[0], -aim[2]);
  booth.pitch = std::atan2(aim[1], along);
  booth.fov = kBoothFov;
  booth.heading = FacingToward(feet, booth.camera);
  return booth;
}

bool PortraitFrame(const CameraView& view, float aspect, const float feet[3], float* u0, float* v0, float* u1,
                   float* v1) {
  if (!(aspect > 0)) return false;
  // From a little over his head down to his chest.
  const float top[3] = {feet[0], feet[1] + 1.93f, feet[2]};
  const float bottom[3] = {feet[0], feet[1] + 1.28f, feet[2]};
  float tu = 0, tv = 0, bu = 0, bv = 0;
  if (!PictureOf(view, aspect, top, &tu, &tv) || !PictureOf(view, aspect, bottom, &bu, &bv)) return false;
  if (bv <= tv) return false;
  const float high = bv - tv;
  const float wide = high * (static_cast<float>(kPortraitWidth) / kPortraitHeight) / aspect;
  const float middle = (tu + bu) * 0.5f;
  *u0 = middle - wide * 0.5f;
  *u1 = middle + wide * 0.5f;
  *v0 = tv;
  *v1 = bv;
  return true;
}

}  // namespace bf6d
