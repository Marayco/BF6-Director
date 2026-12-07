#pragma once

// The editor's pointer in the game: the system cursor, carried from the game window's client
// area onto the picture the editor is drawn on. The two can differ in size (a picture made
// at one resolution and shown in a window of another), so the pointer goes as far across the
// picture as the cursor goes across the window.

#include <cstdint>

namespace bf6d {

struct PicturePoint {
  float x = 0;   // pixels of the picture, from its top left
  float y = 0;
};

// The cursor at `x`, `y` in client pixels of a window `client_width` x `client_height`, on a
// picture `picture_width` x `picture_height`. False, and `out` untouched, when the window or
// the picture has no size. A cursor outside the window lands outside the picture: it is not
// held at the edge, so the editor sees it leave (and a drag that leaves the window goes on).
bool ClientToPicture(int x, int y, int client_width, int client_height, uint32_t picture_width,
                     uint32_t picture_height, PicturePoint* out);

}  // namespace bf6d
