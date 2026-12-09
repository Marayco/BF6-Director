#include "core/screen_pointer.h"

namespace bf6d {

bool ClientToPicture(int x, int y, int client_width, int client_height, uint32_t picture_width,
                     uint32_t picture_height, PicturePoint* out) {
  if (client_width <= 0 || client_height <= 0 || picture_width == 0 || picture_height == 0) return false;
  out->x = static_cast<float>(x) * static_cast<float>(picture_width) / static_cast<float>(client_width);
  out->y = static_cast<float>(y) * static_cast<float>(picture_height) / static_cast<float>(client_height);
  return true;
}

PointerGate::Heard PointerGate::Hear(const Moment& now) {
  // A take's frame: what the person holds (firing in first person) is the game's. Its showing is
  // left for the first frame after the take, which is Away too if the editor was shown meanwhile.
  if (now.taking) {
    Away(now.down);
    return Heard();
  }
  Showing(now.showing, now.down);
  if (now.steering || !now.cursor) {
    Away(now.down);
    return Heard();
  }
  return Frame(now.in_front, now.over_host, now.down);
}

PointerGate::Heard PointerGate::Frame(bool in_front, bool over_host, uint32_t down) {
  // A button let go is nobody's any more.
  ours_ &= down;
  elsewhere_ &= down;
  Heard heard;
  heard.pointer = in_front || over_host || ours_ != 0;
  heard.keys = in_front;
  if (!heard.pointer) {
    elsewhere_ |= down;
    return heard;
  }
  // What goes down now that it hears the pointer is the editor's; what was held before is not.
  ours_ |= down & ~elsewhere_;
  heard.buttons = ours_;
  return heard;
}

void PointerGate::Away(uint32_t down) {
  ours_ = 0;
  elsewhere_ = down;
}

void PointerGate::Showing(uint64_t showing, uint32_t down) {
  if (showing == showing_) return;
  showing_ = showing;
  Away(down);
}

}  // namespace bf6d
