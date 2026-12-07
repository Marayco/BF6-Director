#include "core/portrait.h"

#include <cmath>
#include <cstdint>
#include <vector>

#include "check.h"
#include "core/cast.h"

#define CHECK_EQ(a, b) CHECK((a) == (b))
#define CHECK_NEAR(a, b, e) CHECK(std::fabs((a) - (b)) <= (e))

using namespace bf6d;

namespace {

void CellsLieInsideTheSheetAndApart() {
  CHECK(kPortraitColumns * kPortraitWidth <= kPortraitSheetWidth);
  CHECK(kPortraitRows * kPortraitHeight <= kPortraitSheetHeight);
  CHECK_EQ(kPortraitCells, kPortraitColumns * kPortraitRows);
  int x = -1, y = -1;
  CHECK(PortraitCellOrigin(0, &x, &y));
  CHECK_EQ(x, 0);
  CHECK_EQ(y, 0);
  CHECK(PortraitCellOrigin(kPortraitColumns, &x, &y));
  CHECK_EQ(x, 0);
  CHECK_EQ(y, kPortraitHeight);
  CHECK(PortraitCellOrigin(kPortraitCells - 1, &x, &y));
  CHECK_EQ(x, (kPortraitColumns - 1) * kPortraitWidth);
  CHECK_EQ(y, (kPortraitRows - 1) * kPortraitHeight);
  CHECK(!PortraitCellOrigin(-1, &x, &y));
  CHECK(!PortraitCellOrigin(kPortraitCells, &x, &y));

  float uv0[2], uv1[2];
  CHECK(PortraitCell(1, uv0, uv1));
  CHECK_NEAR(uv0[0], static_cast<float>(kPortraitWidth) / kPortraitSheetWidth, 1e-6f);
  CHECK_NEAR(uv0[1], 0.0f, 1e-6f);
  CHECK_NEAR(uv1[0], 2.0f * kPortraitWidth / kPortraitSheetWidth, 1e-6f);
  CHECK_NEAR(uv1[1], static_cast<float>(kPortraitHeight) / kPortraitSheetHeight, 1e-6f);
  CHECK(!PortraitCell(kPortraitCells, uv0, uv1));
}

// A picture whose left half is red and right half blue, its top row green.
std::vector<uint8_t> TwoHalves(uint32_t width, uint32_t height) {
  std::vector<uint8_t> rgb(static_cast<size_t>(width) * height * 3, 0);
  for (uint32_t y = 0; y < height; ++y) {
    for (uint32_t x = 0; x < width; ++x) {
      uint8_t* p = &rgb[(static_cast<size_t>(y) * width + x) * 3];
      if (y == 0) {
        p[1] = 255;
      } else if (x < width / 2) {
        p[0] = 255;
      } else {
        p[2] = 255;
      }
    }
  }
  return rgb;
}

void APortraitIsThePartAskedForScaled() {
  const std::vector<uint8_t> rgb = TwoHalves(640, 400);
  std::vector<uint8_t> out;
  // The whole picture below its top row.
  CHECK(MakePortrait(rgb.data(), 640, 400, 0.0f, 0.01f, 1.0f, 1.0f, &out));
  CHECK_EQ(out.size(), static_cast<size_t>(kPortraitWidth) * kPortraitHeight * 4);
  const auto at = [&](int x, int y) { return &out[(static_cast<size_t>(y) * kPortraitWidth + x) * 4]; };
  CHECK_EQ(at(10, 100)[0], 255);                      // left: red
  CHECK_EQ(at(10, 100)[2], 0);
  CHECK_EQ(at(kPortraitWidth - 10, 100)[0], 0);       // right: blue
  CHECK_EQ(at(kPortraitWidth - 10, 100)[2], 255);
  CHECK_EQ(at(10, 100)[3], 255);                      // opaque
  CHECK_EQ(at(10, kPortraitHeight - 1)[0], 255);      // down to the last row

  // Only its left half: red all over.
  CHECK(MakePortrait(rgb.data(), 640, 400, 0.0f, 0.1f, 0.5f, 0.9f, &out));
  CHECK_EQ(at(kPortraitWidth - 1, 100)[0], 255);
  CHECK_EQ(at(kPortraitWidth - 1, 100)[2], 0);

  // A part smaller than the portrait is scaled up, not left empty.
  CHECK(MakePortrait(rgb.data(), 640, 400, 0.75f, 0.5f, 0.80f, 0.55f, &out));
  CHECK_EQ(at(0, 0)[2], 255);
  CHECK_EQ(at(kPortraitWidth - 1, kPortraitHeight - 1)[2], 255);
}

void APortraitIsRefusedWithoutAPicture() {
  const std::vector<uint8_t> rgb = TwoHalves(64, 64);
  std::vector<uint8_t> out;
  CHECK(!MakePortrait(nullptr, 64, 64, 0, 0, 1, 1, &out));
  CHECK(!MakePortrait(rgb.data(), 0, 64, 0, 0, 1, 1, &out));
  CHECK(!MakePortrait(rgb.data(), 64, 64, 0.5f, 0, 0.5f, 1, &out));   // no width
  CHECK(!MakePortrait(rgb.data(), 64, 64, 0, 0.8f, 1, 0.2f, &out));   // upside down
  // A part that leaves the picture is cut to it.
  CHECK(MakePortrait(rgb.data(), 64, 64, -0.5f, 0.1f, 0.4f, 1.5f, &out));
  CHECK_EQ(out[0], 255);
}

void TheBoothLooksAtTheSoldierFromWhereTheCameraWas() {
  const float feet[3] = {10, 5, 20};
  const float from[3] = {10, 30, 26};   // six metres along +z, far above
  const Booth booth = BoothFor(feet, from, 3.6f);
  // On the line towards where the camera was, at the booth's distance, at the height of a chest.
  CHECK_NEAR(booth.camera[0], 10.0f, 1e-4f);
  CHECK_NEAR(booth.camera[2], 23.6f, 1e-4f);
  CHECK_NEAR(booth.camera[1], 5.0f + kBoothCameraHeight, 1e-4f);
  CHECK_NEAR(booth.fov, kBoothFov, 1e-6f);
  // The soldier stands in the middle of its picture, the whole of him in it.
  CameraView view;
  for (int i = 0; i < 3; ++i) view.position[i] = booth.camera[i];
  view.yaw = booth.yaw;
  view.pitch = booth.pitch;
  view.fov = booth.fov;
  float u = 0, v = 0;
  const float head[3] = {10, 5 + 1.85f, 20};
  CHECK(PictureOf(view, 16.0f / 9.0f, feet, &u, &v));
  CHECK_NEAR(u, 0.5f, 1e-3f);
  CHECK(v > 0.7f && v < 0.97f);
  CHECK(PictureOf(view, 16.0f / 9.0f, head, &u, &v));
  CHECK_NEAR(u, 0.5f, 1e-3f);
  CHECK(v > 0.03f && v < 0.3f);
  // And he faces the camera.
  CHECK_NEAR(HeadingApart(booth.heading, FacingToward(feet, booth.camera)), 0.0f, 1e-4f);

  // A camera straight above him gives no direction: the booth still stands off from him.
  const float above[3] = {10, 40, 20};
  const Booth over = BoothFor(feet, above, 3.6f);
  const float dx = over.camera[0] - feet[0], dz = over.camera[2] - feet[2];
  CHECK_NEAR(std::sqrt(dx * dx + dz * dz), 3.6f, 1e-3f);
}

void ThePortraitFramesHisHeadAndShoulders() {
  const float feet[3] = {0, 0, 0};
  const float from[3] = {0, 0, 9};
  const Booth booth = BoothFor(feet, from, 3.6f);
  CameraView view;
  for (int i = 0; i < 3; ++i) view.position[i] = booth.camera[i];
  view.yaw = booth.yaw;
  view.pitch = booth.pitch;
  view.fov = booth.fov;
  const float aspect = 16.0f / 9.0f;
  float u0, v0, u1, v1;
  CHECK(PortraitFrame(view, aspect, feet, &u0, &v0, &u1, &v1));
  CHECK(u0 < 0.5f && u1 > 0.5f);
  CHECK_NEAR((u0 + u1) * 0.5f, 0.5f, 1e-3f);
  CHECK(v0 < v1);
  // The shape of a portrait, in pixels of the picture.
  const float wide = (u1 - u0) * aspect;
  const float high = v1 - v0;
  CHECK_NEAR(wide / high, static_cast<float>(kPortraitWidth) / kPortraitHeight, 1e-3f);
  // His eyes (1.62 m) are in it, his belt (1.0 m) is not.
  float u = 0, v = 0;
  const float eyes[3] = {0, 1.62f, 0};
  const float belt[3] = {0, 1.0f, 0};
  CHECK(PictureOf(view, aspect, eyes, &u, &v));
  CHECK(v > v0 && v < v1);
  CHECK(PictureOf(view, aspect, belt, &u, &v));
  CHECK(v > v1);
  // A soldier behind the camera has no portrait.
  const float behind[3] = {0, 0, 30};
  CHECK(!PortraitFrame(view, aspect, behind, &u0, &v0, &u1, &v1));
}

}  // namespace

int main() {
  CellsLieInsideTheSheetAndApart();
  APortraitIsThePartAskedForScaled();
  APortraitIsRefusedWithoutAPicture();
  TheBoothLooksAtTheSoldierFromWhereTheCameraWas();
  ThePortraitFramesHisHeadAndShoulders();
  return test::Finish("portrait_tests");
}
