#pragma once

// The game's own calls into NVIDIA Streamline (DLSS), watched on their way through.
//
// The campaign executable does not import Streamline. At start-up it looks its entry points
// up by name and keeps them in a table in its .data section, and every call reads its slot of
// that table again (a call through memory). The tap puts functions of the plugin's into three
// of those slots, after checking that each holds exactly what sl.interposer.dll exports under
// that name, and puts the game's own back when it stops: one aligned 8-byte exchange each, no
// code patched anywhere. Each of the plugin's functions hands the call on unchanged; on the
// way it notes what the game tags (the depth of the frame above all, which the white studio
// keys on) and the camera the game describes to Streamline.
//
// The addresses are those of build 1.0.387.51411; the tap is refused in any other.

#include <cstdint>
#include <string>

namespace bf6d::sl_tap {

// A resource the game tagged, as it tagged it.
struct Tag {
  void* resource = nullptr;    // ID3D12Resource*; holds a reference of its own (see TakeDepth)
  uint32_t type = 0;           // Streamline buffer type: 0 depth, 1 motion vectors, ...
  uint32_t state = 0;          // D3D12_RESOURCE_STATES it is in, as the game says
  uint32_t lifecycle = 0;      // 0 valid only now, 1 valid until present, 2 valid until evaluate
  uint32_t extent[4] = {};     // top, left, width, height of the part in use
  bool with_list = false;      // the game handed a command list with it
  uint32_t frame = 0;          // the game's frame index (Streamline's frame token)
  // From the resource itself (the game leaves these out of the tag).
  uint64_t width = 0;
  uint32_t height = 0;
  uint32_t format = 0;         // DXGI_FORMAT
  uint64_t tagged_at = 0;      // GetTickCount64 when it was tagged
};

// The camera as the game describes it to Streamline for a frame.
struct Camera {
  bool valid = false;
  float view_to_clip[16] = {}; // row-major, as Streamline's float4x4
  float position[3] = {};
  float forward[3] = {};
  float up[3] = {};
  float right[3] = {};
  float near_plane = 0;
  float far_plane = 0;
  float fov = 0;               // vertical, radians
  float aspect = 0;
  int depth_inverted = 2;      // 0 no, 1 yes, 2 not said
  uint32_t frame = 0;
  uint64_t at = 0;             // GetTickCount64 when the game handed it over
};

struct State {
  bool supported = false;      // the build the slots are known for
  bool on = false;
  std::string problem;
  double seconds = 0;          // since it went on
  uint64_t tag_calls = 0;
  uint64_t tags = 0;
  uint64_t constants = 0;
  uint64_t evaluations = 0;
  uint64_t by_type[64] = {};   // tags seen, by buffer type
  uint64_t evaluated[8] = {};  // evaluations, by feature (0 DLSS)
  Tag depth;                   // the last depth tagged (resource left out)
  Camera camera;               // the last camera described
};

void Init(bool supported_build);
// Puts the plugin's functions into the game's table. Refused when the table does not hold
// Streamline's own entry points.
bool Start(std::string* error);
// Puts the game's own back and waits for calls still inside the plugin's functions. False
// when one may still be inside: the plugin must then stay mapped.
bool Stop();
State Get();

// The camera the game last drew a frame with, if it came within `max_age_ms` and the tap is on.
// The game draws with the camera of two of its ticks before (measured live 2026-12-08: 5 to 22 cm
// behind the free camera's newest pose while it moved), so what is drawn over its picture is placed
// with this one.
bool DrawnCamera(Camera* out, uint64_t max_age_ms);

// The depth last tagged, with a reference of the caller's own on its resource (to Release),
// if it was tagged within `max_age_ms`. False when there is none.
bool TakeDepth(Tag* out, Camera* camera, uint64_t max_age_ms);

}  // namespace bf6d::sl_tap
