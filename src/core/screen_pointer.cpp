#include "core/screen_pointer.h"

namespace bf6d {

bool ClientToPicture(int x, int y, int client_width, int client_height, uint32_t picture_width,
                     uint32_t picture_height, PicturePoint* out) {
  if (client_width <= 0 || client_height <= 0 || picture_width == 0 || picture_height == 0) return false;
  out->x = static_cast<float>(x) * static_cast<float>(picture_width) / static_cast<float>(client_width);
  out->y = static_cast<float>(y) * static_cast<float>(picture_height) / static_cast<float>(client_height);
  return true;
}

}  // namespace bf6d
