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
#include <memory>
#include <string>
#include <vector>

namespace bf6d::overlay {

// How long a part of the editor's work takes (Cost, below), in milliseconds.
struct Timing {
  double average_ms = 0;     // over about the last second; 0 when it did not run in that time
  double worst_ms = 0;       // the longest in about the last second
  double last_ms = 0;        // the last time it ran, however long ago
  uint64_t runs = 0;         // since the plugin came
};

struct State {
  bool hooked = false;       // the host's present calls pass through the plugin
  bool bound = false;        // a swap chain has been seen and can be drawn on
  bool visible = false;
  bool recording = false;    // record mode: only the take's timer is drawn
  uint64_t presents = 0;     // frames presented since the detour went in
  uint64_t frames = 0;       // frames the interface was drawn into
  uint64_t skipped = 0;      // frames it should have been drawn into and was not
  uint32_t editor_faults = 0;   // times the editor faulted and a new one was made (director::Frame)
  uint32_t editor_fault = 0;    // the last fault's code
  uintptr_t swap_chain = 0;
  uintptr_t queue = 0;       // the command queue it presents with, which the frames are drawn on
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t buffers = 0;
  uint32_t format = 0;       // DXGI_FORMAT of the picture
  uint32_t thread = 0;       // the thread that presented last
  uint32_t dpi = 0;          // the game's window's, as Windows gives it (96 at 100 percent)
  float ui_scale = 0;        // the editor's scale: the DPI's times the editor size, held to the room
  float monitor[4] = {};     // where the editor showed the game's picture: x, y, width, height
  // The editor's pointer in the last frame drawn: "mouse" (moved by the mouse's own
  // movement, while the free camera is on), "cursor" (the system cursor), "flying" (none:
  // the right mouse button flies the camera), "away" (none: the game is not in front).
  std::string pointer = "away";
  float pointer_at[2] = {};  // pixels of the picture
  std::string problem;       // why nothing is drawn, when something is in the way
  // What the editor's work costs on the game's threads, part by part (Cost, below).
  Timing frame;              // director::Frame: one frame of the editor
  Timing reads;              // of that, reading the game's values for the frame
  Timing render;             // ImGui::Render and the backend's RenderDrawData
  Timing tick_wait;          // the flight's tick taking the director's lock (it never waits)
  Timing scale;              // a new scale: the fonts and the device objects made again
  uint64_t ticks_skipped = 0;   // ticks that found that lock taken and left their time to the next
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
// Record mode: while on (and the interface is shown), only the take's timer is drawn, at the top
// right of the picture; the editor takes no input and the cursor is the game's.
void SetRecording(bool on);
uint64_t PresentCount();
State Get();

// The parts of the editor's work that are timed, for `ui state`.
enum class Cost {
  Frame,      // director::Frame, the reading of the game's values in it included
  Reads,      // the game's values read once for a frame: the settings, the flight, the world's time
  Render,     // ImGui::Render and the Direct3D 12 backend's RenderDrawData
  TickWait,   // the flight's tick taking the director's lock: it tries, and never waits
  Scale,      // a new scale of the interface: the fonts and the renderer's device objects made again
  Count,
};
// A moment to time from: QueryPerformanceCounter's count.
int64_t Now();
// `cost` ran from `since` (a Now) until now. From any thread, under any lock: it takes only a
// lock of its own.
void Took(Cost cost, int64_t since);
// The flight's tick found the director's lock taken and left its time to the next tick.
void TickSkipped();

// Measures the next frame the host presents. Puts the detour in if it is not yet; waits up
// to 3 s for a frame. Not to be called on the presenting thread. With `pixels`, the frame's
// pixels come back too (8 bits a channel: red, green, blue, rows top to bottom); with
// `with_editor`, the frame is taken after the editor has been drawn into it (when it is up).
bool Measure(Stats* out, std::string* error, std::vector<uint8_t>* pixels = nullptr, bool with_editor = false);
// The same with the game's frame at 16 bits a channel (red, green, blue, rows top to bottom): its
// own 10 bits each, widened (core/export_settings.h Widen10), none rounded away. For a still or a
// video's frames at their best.
bool MeasureDeep(Stats* out, std::string* error, std::vector<uint16_t>* rgb16);

// The depth of the frame, as the game tagged it for DLSS (plugin/sl_tap.h, which must be on),
// copied out on the presenting thread before the frame is presented.
struct DepthStats {
  uint32_t width = 0;          // of the part in use (the tag's extent)
  uint32_t height = 0;
  uint64_t resource_width = 0;
  uint32_t resource_height = 0;
  uint32_t format = 0;         // DXGI_FORMAT of the resource
  uint32_t state = 0;          // D3D12_RESOURCE_STATES, as tagged
  uint32_t lifecycle = 0;
  uint32_t frame = 0;
  float min = 0;               // raw values over the part in use
  float max = 0;
  float centre = 0;            // raw value of the middle pixel
  float zero_share = 0;        // of the pixels, the share exactly 0 and exactly 1: where nothing
  float one_share = 0;         // was drawn, depending on which way the depth runs
  float near_plane = 0;        // the camera, as the game gave it to Streamline
  float far_plane = 0;
  int inverted = 2;            // 0 no, 1 yes, 2 not said
  float centre_metres = -1;    // the middle pixel's distance along the view; -1 unknown
};

// Copies the depth of the next frame presented and measures it. With `pixels`, a picture of
// it (8 bits a channel, grey: near is light, far is dark, nothing drawn is black). Waits up
// to 3 s. Not to be called on the presenting thread.
bool MeasureDepth(DepthStats* out, std::string* error, std::vector<uint8_t>* pixels = nullptr);

// A soldier's portrait for the editor's catalog (core/portrait.h): one cell's pixels (kPortraitWidth
// by kPortraitHeight, red, green, blue, alpha). Kept here, and copied into the sheet the editor
// draws its cards from when a later frame is drawn, one cell a frame. From any thread. False for a
// cell there is none of, or pixels of another size.
bool SetPortrait(int cell, const std::vector<uint8_t>& rgba);
// The cell's portrait is in the sheet on the graphics card: the editor may draw it.
bool PortraitReady(int cell);
// How many cells have a portrait, and how many of them are in the sheet on the graphics card.
void Portraits(size_t* kept, size_t* uploaded);
// The pictures of the kinds of soldier that came inside the plugin's own file (its resource
// kPortraitPackResource; core/portrait_pack.h reads them): where their bytes are and how many,
// for as long as the plugin is loaded. False for a plugin built without them.
bool PackedPortraits(const uint8_t** data, size_t* size);

// Landscape studio previews for the vehicle picker (core/portrait.h kVehiclePreview*): mirrored
// from the soldier portrait sheet above, on its own GPU texture slot.
bool SetVehiclePreview(int cell, const std::vector<uint8_t>& rgba);
bool VehiclePreviewReady(int cell);
bool PackedVehiclePreviews(const uint8_t** data, size_t* size);

// Metadata paired with a zero-stall async GPU downscale + readback for the passive BC1 scrub cache.
struct ScrubCaptureMeta {
  uint64_t doc_serial = 0;
  uint64_t doc_revision = 0;
  int camera_id = 0;
  int frame = -1;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t dxgi_format = 0;
  uint64_t pass_id = 0;
  int sweep_from = -1;
};

using ScrubCaptureCallback = void (*)(const ScrubCaptureMeta& meta, std::vector<uint8_t>&& raw, size_t row_pitch);

// Registers the callback invoked on the presenting thread once a per-backbuffer GPU readback has
// already finished naturally on its fence (zero GPU stall). Pass nullptr before shutting down.
void SetScrubCaptureCallback(ScrubCaptureCallback cb);

// Passive BC1 (DXT1) scrub cache frame presented directly into the editor monitor via a dedicated
// DXGI_FORMAT_BC1_UNORM texture slot with per-backbuffer upload buffers (zero CPU decode, zero stalls).
void SetRamPreviewFrame(std::shared_ptr<const std::vector<uint8_t>> bc1, uint32_t width, uint32_t height, uint64_t tag);
void ClearRamPreviewFrame();

// Takes the detour out and lets go of everything. False when it could not be taken out
// cleanly: the plugin must then stay mapped.
bool Shutdown();

}  // namespace bf6d::overlay
