#pragma once

// The actors' catalog, "Select your actor": each kind of soldier the level can make is shown
// standing in a booth (the camera a few steps in front of him, looking level at him), and gets a
// portrait, his head and shoulders cut from the game's own frame the first time he stands there.
//
// The portraits live side by side in one sheet (a texture the editor draws its cards from).

#include <cstdint>
#include <vector>

#include "core/film.h"

namespace bf6d {

constexpr int kPortraitWidth = 160;        // one portrait, in pixels
constexpr int kPortraitHeight = 200;
constexpr int kPortraitColumns = 6;        // the sheet's cells
constexpr int kPortraitRows = 5;
constexpr int kPortraitCells = kPortraitColumns * kPortraitRows;
constexpr int kPortraitSheetWidth = 1024;
constexpr int kPortraitSheetHeight = 1024;

// Landscape studio previews for the vehicle picker (4 x 7 = 28 cells in a 1024x1024 sheet).
constexpr int kVehiclePreviewWidth = 240;
constexpr int kVehiclePreviewHeight = 135;
constexpr int kVehiclePreviewColumns = 4;
constexpr int kVehiclePreviewRows = 7;
constexpr int kVehiclePreviewCells = kVehiclePreviewColumns * kVehiclePreviewRows;
constexpr int kVehiclePreviewSheetWidth = 1024;
constexpr int kVehiclePreviewSheetHeight = 1024;

// Where cell `cell` begins in the sheet, in pixels. False when there is no such cell.
bool PortraitCellOrigin(int cell, int* x, int* y);
// The cell in the sheet's texture coordinates, top left and bottom right.
bool PortraitCell(int cell, float uv0[2], float uv1[2]);
bool VehiclePreviewCellOrigin(int cell, int* x, int* y);
bool VehiclePreviewCell(int cell, float uv0[2], float uv1[2]);

// A portrait from a picture (`rgb`: 3 bytes a pixel, rows top to bottom): the part of it from
// (u0, v0) to (u1, v1), 0 to 1 across and down, scaled to a portrait's size as red, green, blue
// and an opaque alpha. A part that leaves the picture is cut to it. False without a picture or
// with a part that has no width or height.
bool MakePortrait(const uint8_t* rgb, uint32_t width, uint32_t height, float u0, float v0, float u1, float v1,
                  std::vector<uint8_t>* out);

// The booth's camera: this high over the soldier's feet, looking at his middle, with a long lens
// so that he stands straight.
constexpr float kBoothDistance = 3.6f;      // metres from him, along the ground
constexpr float kBoothCameraHeight = 1.15f;
constexpr float kBoothAim = 0.98f;          // the height over his feet it looks at
constexpr float kBoothFov = 38.0f;          // degrees, up and down

struct Booth {
  float camera[3] = {0, 0, 0};
  float yaw = 0;       // the fly camera's angles (core/fly_camera.h), radians
  float pitch = 0;
  float fov = kBoothFov;
  float heading = 0;   // the soldier's, so that he faces the camera (core/cast.h)
};
// The booth for a soldier whose feet are at `feet`: the camera stands `distance` metres from him
// on the side `toward` is on (where the director's camera was), so the booth looks the way the
// director did. With `toward` straight above or below him, on his +z side.
Booth BoothFor(const float feet[3], const float toward[3], float distance);

// The part of the picture seen through `view` that is his head and shoulders, in a portrait's
// shape: for MakePortrait. False when he is not in front of the camera.
bool PortraitFrame(const CameraView& view, float aspect, const float feet[3], float* u0, float* v0, float* u1,
                   float* v1);

}  // namespace bf6d
