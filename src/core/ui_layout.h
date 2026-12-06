#pragma once

// Where the editor's regions go. One function decides it for every window size, so the
// picture is never covered: panels are docked to the edges and the picture gets the rest.

namespace bf6d {

struct Rect {
  float x = 0;
  float y = 0;
  float w = 0;
  float h = 0;
  float right() const { return x + w; }
  float bottom() const { return y + h; }
};

struct PanelState {
  bool left = true;       // the outliner: cameras and their keys
  bool right = true;      // properties
  bool timeline = true;   // false leaves the transport strip only
  bool clean = false;     // nothing but the picture
};

struct Layout {
  float scale = 1.0f;
  Rect top;
  Rect left;
  Rect right;
  Rect timeline;
  Rect status;
  Rect picture;
};

// The interface scale for a window height: 1.0 at 1080 pixels, in steps of 0.05, never
// below 0.8 (still readable at 720p) or above 2.5.
float AutoScale(float window_height);

// Regions in whole pixels that tile the window exactly.
Layout ComputeLayout(float width, float height, float scale, const PanelState& panels);

// The largest rectangle of the given aspect ratio centred in `area`, in whole pixels.
Rect FitAspect(const Rect& area, float aspect);

}  // namespace bf6d
