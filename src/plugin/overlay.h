#pragma once

// The editor's place in the host's picture.
//
// The host presents its frames through a DXGI swap chain on Direct3D 12. This finds the
// present call (in dxgi.dll, by making a swap chain of its own for a moment and reading
// where its present call is), routes it through the plugin, and draws Dear ImGui into each
// frame on its way out, on the host's own command queue.
//
// Nothing in the host's executable is patched: the detour sits in dxgi.dll, where there is
// free memory nearby for it (near the campaign executable there is none).
//
// Everything Dear ImGui is touched on one thread only, the one that presents.

#include <cstdint>
#include <string>

namespace bf6d::overlay {

struct State {
  bool hooked = false;       // the host's present calls pass through the plugin
  bool bound = false;        // a swap chain has been seen and can be drawn on
  bool visible = false;
  uint64_t presents = 0;     // frames presented since the detour went in
  uint64_t frames = 0;       // frames the interface was drawn into
  uint64_t skipped = 0;      // frames it should have been drawn into and was not
  uintptr_t swap_chain = 0;
  uintptr_t queue = 0;       // the command queue it presents with, which the frames are drawn on
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t buffers = 0;
  uint32_t format = 0;       // DXGI_FORMAT of the picture
  uint32_t thread = 0;       // the thread that presented last
  float monitor[4] = {};     // where the editor showed the game's picture: x, y, width, height
  std::string problem;       // why nothing is drawn, when something is in the way
};

// The game's frame as presented, before the interface is drawn over it.
struct Stats {
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t format = 0;       // DXGI_FORMAT
  float mean[3] = {};        // red, green, blue, 0 to 1, over every other pixel of every other row
  uint64_t samples = 0;
  // How much the picture differs from one pixel to the next to its right (brightness, 0 to
  // 1, averaged): film grain raises it, a blur lowers it.
  float detail = 0;
  // How much it differs, pixel by pixel, from the picture measured before (same scale), or
  // -1 when there was none of the same size: what a switch changed, wherever on the screen.
  float change = -1;
};

// Shows or hides the interface. The first time it is shown the present call is found and
// routed through the plugin; after that hiding only stops the drawing.
bool Show(bool visible, std::string* error);
State Get();

// Measures the next frame the host presents. Puts the detour in if it is not yet; waits up
// to 3 s for a frame. Not to be called on the presenting thread.
bool Measure(Stats* out, std::string* error);

// Takes the detour out and lets go of everything. False when it could not be taken out
// cleanly: the plugin must then stay mapped.
bool Shutdown();

}  // namespace bf6d::overlay
