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

// What the editor hears of the pointer and the keyboard, frame by frame. While one of the host's
// windows is in front it hears both, wherever the cursor is, as before. Behind another window it
// hears the pointer over the host's own window where nothing covers it, as Windows gives a window
// behind others its hover and the click that brings it forward, and never the keys. A button
// pressed while the editor heard the pointer keeps it until let go, as a window that captured the
// mouse does (a side dragged outward goes on); one already held when the pointer came is somebody
// else's press, up for the editor until it is let go.
class PointerGate {
 public:
  struct Heard {
    bool pointer = false;    // the cursor moves and clicks the editor
    bool keys = false;       // the keyboard types into it
    uint32_t buttons = 0;    // the buttons it sees down, a bit each (1 left, 2 right, 4 middle, ...)
  };
  // What a frame of the editor knows of the pointer when it is drawn.
  struct Moment {
    uint64_t showing = 0;    // which showing of the editor it belongs to (Showing)
    bool taking = false;     // a take records: only its timer is drawn, the pointer is the game's
    bool steering = false;   // the right button flies the camera
    bool cursor = true;      // where the cursor is, is known (a window to draw on, and the system said)
    bool in_front = false;   // one of the host's windows is in front
    bool over_host = false;  // the cursor is over the host's window where nothing covers it
    uint32_t down = 0;       // the buttons the system has down
  };
  // Every frame drawn, a take's included, goes through here, and nothing else of the gate is called
  // for it: a button held through a take or a flight, or while the editor was hidden, is then not the
  // editor's after, until it is let go. A take's frame and a flight's hear nothing.
  Heard Hear(const Moment& now);
  // One frame: whether the host is in front, whether the cursor is over its window, and the buttons
  // the system has down.
  Heard Frame(bool in_front, bool over_host, uint32_t down);
  // The pointer is the flight's or nobody's this frame (the right button flies the camera, a take
  // records): what is held is not the editor's.
  void Away(uint32_t down);
  // Which showing of the editor a frame belongs to, before its Frame: `showing` counts up each time
  // the editor is shown. No frame of it is drawn while it is hidden, so the gate hears nothing then;
  // the first frame of a new showing is Away, and what is held then is not the editor's.
  void Showing(uint64_t showing, uint32_t down);

 private:
  uint32_t ours_ = 0;        // pressed while the editor heard the pointer, still held
  uint32_t elsewhere_ = 0;   // held since before it heard the pointer
  uint64_t showing_ = 0;     // the showing the last frame belonged to
};

}  // namespace bf6d
