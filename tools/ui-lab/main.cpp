// BF6 Director UI lab: the editor interface in a window of its own, without the game.
//
//   bf6-ui-lab                                   open the editor on the sample film
//   bf6-ui-lab --shot out.png [--size 1920x1080] [--scale 1.0] [--dpi 96] [--state name]
//                             [--backdrop picture.png] [--hover x,y] [--click x,y]
//                             [--accent RRGGBB or a name]
//                                                render one frame off screen to a PNG
//
// Without --scale the editor takes the scale the plugin gives it (core/settings_io.h
// EditorScaleFor): the screen's DPI, --dpi (96 is 100 percent in Display > Scale, 120 is 125, 144
// is 150), times the editor size, held to what the window holds. Open, the lab takes its window's
// own DPI.
//
// A script's move, down and up drag a panel's inner edge as a person does; the JSON printed
// after the shot says where the panels ended ("outliner_at" and kin), the sizes kept
// ("panel_sizes", in units) and the pointer's shape ("cursor").
//
// --accent draws the editor in that accent, as if chosen in Settings > Editor (core/accent.h):
// six hex digits (PowerShell takes a # for a comment, so it may be left out) or amber, lime,
// cyan, blue, violet, pink.
//
// --click presses and lets go of the left button at x,y before the shot, as a click on a menu's
// name would, so the menu it opens is in the picture.
//
// States for --shot: camera (default), onkey, update, look, look-dof (depth of field's own
// window open), look-settings (two effects' windows), look-grain (film grain's window, set by
// hand), world, world-level (the stand-in can take the level's twelve soldiers away),
// world-level-stay (three of them stay), world-level-refused (it takes no request now), actor,
// actor-mark (Actor 1 on a mark), actor-walk (and a walk of his), browser (the animation
// browser in a folder with a clip chosen), browser-all, browser-actor (and an actor it offers clips
// for), frozen, playing, palette, shortcuts,
// clean, collapsed, empty, toast, settings, settings-editor (Settings on its Editor page),
// save-as (the Save as dialog), recording (record mode: the picture and the take's timer), makes
// (the stand-in makes soldiers, as the game does), makes-busy (and is busy with soldiers of its
// own for its first frames), catalog (Select your actor, open), catalog-cast
// (with actors in the film and a kind that cannot be made), catalog-preview (the one chosen shown
// in the picture), lights (two of the level's lights in the film, the Light page on the first,
// keyed off where the playhead stands), lights-empty (the Light page with no light yet),
// light-picking (the level's lights marked in the picture to pick one), vehicles (two vehicles in
// the film, the Vehicle page on the first), vehicles-apart (the two farther apart, and the stand-in
// makes soldiers and has lights), vehicles-drag-turn (apart, and R switches a drag to turning, as
// Settings > Editor can have it), vehicle-walk (an actor on his mark and a tank beside where his
// walk goes), vehicle-picker (the Vehicles' picker open on the tanks), vehicle-picker-helis (on the
// helicopters), vehicle-picker-many (on eleven tanks, more than it shows at once), vehicle-drive (a
// tank with a drive of three points, the playhead partway along it), vehicle-drive-tool (the same, the
// drive tool drawing it another), vehicle-flight (a helicopter with a flight of three points 20 m up),
// vehicle-drive-lanes (a tank with one drive and a car with two, as bars on the timeline),
// vehicle-drive-clash (a tank whose drive runs into a helicopter standing in its way, past an actor
// on his mark), vehicle-gun (an M2 gun on its page: it has no drives), vehicle-placing (the M1 Abrams
// chosen: with
// `--script "wait; run place-vehicle; move x,y"` one is carried by the pointer), actor-cast (an actor
// of a kind on a mark, with two performances, and one of the level's soldiers), actor-menu (his own
// menu open), actor-time (Move in time open), keep-pose (Keep a pose open on his first performance),
// browser-shelf and browser-poses (the browser on the shelf's Favourites or Poses). look-dof-opening,
// browser-opening and settings-opening catch
// that window as it pops out, 30 ms after it opened.
//
// The picture is a stand-in (a drawn dawn street, or --backdrop). Nothing here talks to the
// game; the lab exists so the interface can be built, looked at and judged on its own.

#include <windows.h>

#include <d3d11.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"
#include "core/anim_names.h"
#include "core/cast.h"
#include "core/chord_reader.h"
#include "core/film.h"
#include "core/keymap.h"
#include "core/light_track.h"
#include "core/portrait.h"
#include "core/portrait_pack.h"
#include "core/protocol.h"
#include "core/settings_io.h"
#include "core/take.h"
#include "core/ui_layout.h"
#include "core/vehicle_kinds.h"
#include "core/walk_plan.h"
#include "imgui.h"
#include "ui/director_ui.h"
#include "ui/record_badge.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

namespace {

using namespace bf6d;

template <typename T>
void Release(T*& pointer) {
  if (pointer) pointer->Release();
  pointer = nullptr;
}

struct Options {
  std::wstring shot;
  std::wstring backdrop;
  std::string state = "camera";
  int width = 1920;
  int height = 1080;
  float scale = 0;         // 0: from the DPI and the window's size, as the plugin picks it
  unsigned dpi = kBaseDpi;   // --dpi: the screen's, for that scale
  bool hover = false;
  float hover_x = 0;
  float hover_y = 0;
  bool click = false;
  float click_x = 0;
  float click_y = 0;
  // --script "move 100,190; down; move 100,238; up; ctrl on; run unkey": what a person does with
  // the pointer and the keys before the shot, a step a frame. Steps: move x,y; down; up; wheel n;
  // ctrl on|off; shift on|off; alt on|off; type <text>; run <editor action>; wait; scale n (the editor's size
  // from the next frame on, as when the window or the size in Settings changes); and the keys
  // enter, esc, left, right, arrow-up and arrow-down, each pressed by its name and let go of by
  // "<name> up".
  std::vector<std::string> script;
  bool accent_given = false;
  uint32_t accent = 0;     // --accent: #RRGGBB, RRGGBB or a choice's name (core/accent.h)
};

struct Gpu {
  ID3D11Device* device = nullptr;
  ID3D11DeviceContext* context = nullptr;
  IDXGISwapChain* swap = nullptr;
  ID3D11RenderTargetView* target = nullptr;
  ID3D11Texture2D* offscreen = nullptr;
  ID3D11ShaderResourceView* picture = nullptr;
  float picture_aspect = 16.0f / 9.0f;
  ID3D11ShaderResourceView* portraits = nullptr;          // the sheet of the catalog's pictures; null with none
  ID3D11ShaderResourceView* vehicle_previews = nullptr;   // the sheet of the vehicles' previews; null with none
};

Gpu g_gpu;
int g_resize_width = 0;
int g_resize_height = 0;
// The pictures of the kinds of soldier that came with the lab (core/portrait_pack.h), as the
// plugin has them: they point into the lab's own resource.
std::vector<PackedPortrait> g_pack;
std::vector<PackedPortrait> g_vehicle_pack;

// --- the stand-in picture ------------------------------------------------------------------

// A street at dawn, drawn in code: sky, sun haze, two rows of buildings, a road.
std::vector<uint8_t> DrawStandIn(int width, int height) {
  std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
  const float horizon = 0.56f;
  uint32_t seed = 0x1234567u;
  const auto noise = [&seed] {
    seed = seed * 1664525u + 1013904223u;
    return static_cast<float>((seed >> 8) & 0xFFFF) / 65535.0f - 0.5f;
  };
  struct Block {
    float x0, x1, top;
  };
  std::vector<Block> blocks;
  for (int side = 0; side < 2; ++side) {
    float edge = side == 0 ? 0.0f : 1.0f;
    float top = 0.10f;
    for (int i = 0; i < 7; ++i) {
      const float w = 0.11f - 0.012f * static_cast<float>(i) + 0.02f * noise();
      const float next = side == 0 ? edge + w : edge - w;
      blocks.push_back({std::min(edge, next), std::max(edge, next), top + 0.05f * noise()});
      edge = next;
      top += (horizon - 0.04f - top) * 0.34f;
    }
  }
  for (int y = 0; y < height; ++y) {
    const float v = static_cast<float>(y) / static_cast<float>(height - 1);
    for (int x = 0; x < width; ++x) {
      const float u = static_cast<float>(x) / static_cast<float>(width - 1);
      float r, g, b;
      if (v < horizon) {
        const float t = v / horizon;
        r = 0.09f + (0.86f - 0.09f) * t * t;
        g = 0.13f + (0.56f - 0.13f) * t * t;
        b = 0.21f + (0.38f - 0.21f) * t;
        const float dx = u - 0.57f;
        const float dy = (v - horizon) * 1.6f;
        const float glow = std::exp(-(dx * dx + dy * dy) * 22.0f);
        r += 0.30f * glow;
        g += 0.20f * glow;
        b += 0.08f * glow;
      } else {
        const float t = (v - horizon) / (1.0f - horizon);
        const float road = std::fabs(u - 0.5f) < 0.05f + 0.42f * t ? 1.0f : 0.0f;
        r = (0.30f - 0.22f * t) * (0.72f + 0.28f * road);
        g = (0.24f - 0.17f * t) * (0.72f + 0.28f * road);
        b = (0.20f - 0.13f * t) * (0.72f + 0.28f * road);
        const float lane = std::fabs(u - 0.5f) < 0.004f + 0.012f * t && std::fmod(t * 9.0f + 0.2f, 1.0f) < 0.5f ? 0.10f : 0.0f;
        r += lane;
        g += lane * 0.9f;
        b += lane * 0.7f;
      }
      for (const Block& block : blocks) {
        if (u >= block.x0 && u <= block.x1 && v >= block.top && v < horizon + 0.012f) {
          const float depth = std::min(1.0f, std::fabs(u - 0.5f) * 2.2f);
          const float shade = 0.035f + 0.07f * (1.0f - depth);
          r = shade * 1.5f + 0.10f * (1.0f - depth);
          g = shade * 1.25f + 0.06f * (1.0f - depth);
          b = shade * 1.3f + 0.05f * (1.0f - depth);
        }
      }
      const float corner = 1.0f - 0.35f * ((u - 0.5f) * (u - 0.5f) + (v - 0.5f) * (v - 0.5f)) * 2.0f;
      const float grain = noise() * 0.018f;
      const auto pack = [&](float value) {
        const float out = std::max(0.0f, std::min(1.0f, value * corner + grain));
        return static_cast<uint8_t>(std::pow(out, 1.0f / 1.1f) * 255.0f + 0.5f);
      };
      uint8_t* p = &pixels[(static_cast<size_t>(y) * width + x) * 4];
      p[0] = pack(r);
      p[1] = pack(g);
      p[2] = pack(b);
      p[3] = 255;
    }
  }
  return pixels;
}

bool LoadImageFile(const std::wstring& path, std::vector<uint8_t>* pixels, int* width, int* height) {
  IWICImagingFactory* factory = nullptr;
  IWICBitmapDecoder* decoder = nullptr;
  IWICBitmapFrameDecode* frame = nullptr;
  IWICFormatConverter* converter = nullptr;
  bool ok = false;
  do {
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) break;
    if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder))) break;
    if (FAILED(decoder->GetFrame(0, &frame))) break;
    if (FAILED(factory->CreateFormatConverter(&converter))) break;
    if (FAILED(converter->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom))) {
      break;
    }
    UINT w = 0;
    UINT h = 0;
    if (FAILED(converter->GetSize(&w, &h)) || w == 0 || h == 0 || w > 16384 || h > 16384) break;
    pixels->resize(static_cast<size_t>(w) * h * 4);
    if (FAILED(converter->CopyPixels(nullptr, w * 4, static_cast<UINT>(pixels->size()), pixels->data()))) break;
    *width = static_cast<int>(w);
    *height = static_cast<int>(h);
    ok = true;
  } while (false);
  Release(converter);
  Release(frame);
  Release(decoder);
  Release(factory);
  return ok;
}

bool SavePng(const std::wstring& path, const uint8_t* bgra, int width, int height, int stride) {
  IWICImagingFactory* factory = nullptr;
  IWICStream* stream = nullptr;
  IWICBitmapEncoder* encoder = nullptr;
  IWICBitmapFrameEncode* frame = nullptr;
  bool ok = false;
  do {
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) break;
    if (FAILED(factory->CreateStream(&stream))) break;
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) break;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))) break;
    if (FAILED(encoder->Initialize(stream, WICBitmapEncoderNoCache))) break;
    if (FAILED(encoder->CreateNewFrame(&frame, nullptr))) break;
    if (FAILED(frame->Initialize(nullptr))) break;
    if (FAILED(frame->SetSize(static_cast<UINT>(width), static_cast<UINT>(height)))) break;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&format))) break;
    if (FAILED(frame->WritePixels(static_cast<UINT>(height), static_cast<UINT>(stride),
                                  static_cast<UINT>(stride) * static_cast<UINT>(height), const_cast<BYTE*>(bgra)))) {
      break;
    }
    if (FAILED(frame->Commit()) || FAILED(encoder->Commit())) break;
    ok = true;
  } while (false);
  Release(frame);
  Release(encoder);
  Release(stream);
  Release(factory);
  return ok;
}

bool CreatePicture(const Options& options) {
  std::vector<uint8_t> pixels;
  int width = 0;
  int height = 0;
  if (options.backdrop.empty() || !LoadImageFile(options.backdrop, &pixels, &width, &height)) {
    if (!options.backdrop.empty()) std::fprintf(stderr, "cannot read the backdrop; using the drawn stand-in\n");
    width = 1920;
    height = 1080;
    pixels = DrawStandIn(width, height);
  }
  D3D11_TEXTURE2D_DESC desc{};
  desc.Width = static_cast<UINT>(width);
  desc.Height = static_cast<UINT>(height);
  desc.MipLevels = 1;
  desc.ArraySize = 1;
  desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  desc.SampleDesc.Count = 1;
  desc.Usage = D3D11_USAGE_IMMUTABLE;
  desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  D3D11_SUBRESOURCE_DATA data{};
  data.pSysMem = pixels.data();
  data.SysMemPitch = static_cast<UINT>(width) * 4;
  ID3D11Texture2D* texture = nullptr;
  if (FAILED(g_gpu.device->CreateTexture2D(&desc, &data, &texture))) return false;
  const HRESULT hr = g_gpu.device->CreateShaderResourceView(texture, nullptr, &g_gpu.picture);
  texture->Release();
  g_gpu.picture_aspect = static_cast<float>(width) / static_cast<float>(height);
  return SUCCEEDED(hr);
}

// The catalog's pictures, from the pack the build put into the lab: each in its cell of one sheet,
// as the plugin's overlay keeps them. Without a pack the cards show a figure instead.
void CreatePortraits() {
  const HRSRC found = FindResourceW(nullptr, kPortraitPackResource, MAKEINTRESOURCEW(10));   // RT_RCDATA
  const HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
  const void* data = loaded ? LockResource(loaded) : nullptr;
  if (!data || !ReadPortraitPack(static_cast<const uint8_t*>(data), SizeofResource(nullptr, found), &g_pack)) return;
  if (g_pack.empty()) return;
  std::vector<uint8_t> sheet(static_cast<size_t>(kPortraitSheetWidth) * kPortraitSheetHeight * 4);
  for (size_t i = 0; i < g_pack.size() && i < static_cast<size_t>(kPortraitCells); ++i) {
    int x = 0;
    int y = 0;
    const std::vector<uint8_t> cell = PortraitPixels(g_pack[i]);
    if (cell.empty() || !PortraitCellOrigin(static_cast<int>(i), &x, &y)) continue;
    for (int row = 0; row < kPortraitHeight; ++row) {
      std::copy(cell.begin() + static_cast<ptrdiff_t>(row) * kPortraitWidth * 4,
                cell.begin() + static_cast<ptrdiff_t>(row + 1) * kPortraitWidth * 4,
                sheet.begin() + (static_cast<ptrdiff_t>(y + row) * kPortraitSheetWidth + x) * 4);
    }
  }
  D3D11_TEXTURE2D_DESC desc{};
  desc.Width = static_cast<UINT>(kPortraitSheetWidth);
  desc.Height = static_cast<UINT>(kPortraitSheetHeight);
  desc.MipLevels = 1;
  desc.ArraySize = 1;
  desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  desc.SampleDesc.Count = 1;
  desc.Usage = D3D11_USAGE_IMMUTABLE;
  desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  D3D11_SUBRESOURCE_DATA pixels{};
  pixels.pSysMem = sheet.data();
  pixels.SysMemPitch = static_cast<UINT>(kPortraitSheetWidth) * 4;
  ID3D11Texture2D* texture = nullptr;
  if (FAILED(g_gpu.device->CreateTexture2D(&desc, &pixels, &texture))) return;
  g_gpu.device->CreateShaderResourceView(texture, nullptr, &g_gpu.portraits);
  texture->Release();
}

void CreateVehiclePreviews() {
  const HRSRC found = FindResourceW(nullptr, kVehiclePreviewPackResource, MAKEINTRESOURCEW(10));   // RT_RCDATA
  const HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
  const void* data = loaded ? LockResource(loaded) : nullptr;
  if (!data || !ReadPortraitPackSized(static_cast<const uint8_t*>(data), SizeofResource(nullptr, found),
                                      kVehiclePreviewWidth, kVehiclePreviewHeight, &g_vehicle_pack)) {
    return;
  }
  if (g_vehicle_pack.empty()) return;
  std::vector<uint8_t> sheet(static_cast<size_t>(kVehiclePreviewSheetWidth) * kVehiclePreviewSheetHeight * 4);
  for (size_t i = 0; i < g_vehicle_pack.size() && i < static_cast<size_t>(kVehiclePreviewCells); ++i) {
    int x = 0, y = 0;
    const std::vector<uint8_t> cell = PortraitPixelsSized(g_vehicle_pack[i], kVehiclePreviewWidth, kVehiclePreviewHeight);
    if (cell.empty() || !VehiclePreviewCellOrigin(static_cast<int>(i), &x, &y)) continue;
    for (int row = 0; row < kVehiclePreviewHeight; ++row) {
      std::copy(cell.begin() + static_cast<ptrdiff_t>(row) * kVehiclePreviewWidth * 4,
                cell.begin() + static_cast<ptrdiff_t>(row + 1) * kVehiclePreviewWidth * 4,
                sheet.begin() + (static_cast<ptrdiff_t>(y + row) * kVehiclePreviewSheetWidth + x) * 4);
    }
  }
  D3D11_TEXTURE2D_DESC desc{};
  desc.Width = static_cast<UINT>(kVehiclePreviewSheetWidth);
  desc.Height = static_cast<UINT>(kVehiclePreviewSheetHeight);
  desc.MipLevels = 1;
  desc.ArraySize = 1;
  desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  desc.SampleDesc.Count = 1;
  desc.Usage = D3D11_USAGE_IMMUTABLE;
  desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  D3D11_SUBRESOURCE_DATA pixels{};
  pixels.pSysMem = sheet.data();
  pixels.SysMemPitch = static_cast<UINT>(kVehiclePreviewSheetWidth) * 4;
  ID3D11Texture2D* texture = nullptr;
  if (FAILED(g_gpu.device->CreateTexture2D(&desc, &pixels, &texture))) return;
  g_gpu.device->CreateShaderResourceView(texture, nullptr, &g_gpu.vehicle_previews);
  texture->Release();
}

// --- device ----------------------------------------------------------------------------------

bool CreateDevice(HWND hwnd, int width, int height, bool offscreen) {
  const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
  for (const D3D_DRIVER_TYPE driver : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
    HRESULT hr;
    if (offscreen) {
      hr = D3D11CreateDevice(nullptr, driver, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &g_gpu.device, nullptr, &g_gpu.context);
    } else {
      DXGI_SWAP_CHAIN_DESC desc{};
      desc.BufferCount = 2;
      desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
      desc.OutputWindow = hwnd;
      desc.SampleDesc.Count = 1;
      desc.Windowed = TRUE;
      desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
      hr = D3D11CreateDeviceAndSwapChain(nullptr, driver, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &desc, &g_gpu.swap,
                                         &g_gpu.device, nullptr, &g_gpu.context);
    }
    if (SUCCEEDED(hr)) break;
  }
  if (!g_gpu.device) return false;
  if (offscreen) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(g_gpu.device->CreateTexture2D(&desc, nullptr, &g_gpu.offscreen))) return false;
    return SUCCEEDED(g_gpu.device->CreateRenderTargetView(g_gpu.offscreen, nullptr, &g_gpu.target));
  }
  ID3D11Texture2D* back = nullptr;
  if (FAILED(g_gpu.swap->GetBuffer(0, IID_PPV_ARGS(&back)))) return false;
  const HRESULT hr = g_gpu.device->CreateRenderTargetView(back, nullptr, &g_gpu.target);
  back->Release();
  return SUCCEEDED(hr);
}

void ResizeSwapChain(int width, int height) {
  Release(g_gpu.target);
  g_gpu.swap->ResizeBuffers(0, static_cast<UINT>(width), static_cast<UINT>(height), DXGI_FORMAT_UNKNOWN, 0);
  ID3D11Texture2D* back = nullptr;
  if (SUCCEEDED(g_gpu.swap->GetBuffer(0, IID_PPV_ARGS(&back)))) {
    g_gpu.device->CreateRenderTargetView(back, nullptr, &g_gpu.target);
    back->Release();
  }
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  if (ImGui_ImplWin32_WndProcHandler(hwnd, message, wparam, lparam)) return 1;
  switch (message) {
    case WM_SIZE:
      if (wparam != SIZE_MINIMIZED) {
        g_resize_width = LOWORD(lparam);
        g_resize_height = HIWORD(lparam);
      }
      return 0;
    case WM_GETMINMAXINFO:
      reinterpret_cast<MINMAXINFO*>(lparam)->ptMinTrackSize = POINT{960, 600};
      return 0;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
    default:
      return DefWindowProcW(hwnd, message, wparam, lparam);
  }
}

// --- the editor ------------------------------------------------------------------------------

// Stands in for the game: every knob is there and keeps what it is given, and the camera
// sees from one fixed view.
class LabHost : public ui::Host {
 public:
  LabHost() {
    const float defaults[] = {55.0f, 0.0f, 6.0f,                      // fov, roll, fly speed
                              0.0f, 0.0f, 1.0f, 4.0f,                 // brightness, fade, sharpness, tone
                              0.0f, 0.0f, 0.0f,                       // exposure shift, fixed, exposure
                              1.0f, -1.0f, 1.0f, 1.0f, 1.0f,          // bloom and its amount, vignette and its, grain
                              -1.0f, -1.0f, 0.0f, 30.0f, 1.0f, 1.0f,  // grain amount, size, saturation, hue, moving, soft: the level's own
                              1.0f,                                   // lens
                              1.0f, 1.0f,                             // occlusion, reflections
                              0.0f, 12.0f, 0.5f,                      // depth of field
                              0.0f, 1.0f,                             // frozen, speed
                              0.0f, 0.0f, 1.0f, 1.0f, 1.0f,           // interface, canvas, ground, particles, sky
                              1.0f, 0.0f,                             // sun, night
                              0.0f,                                   // level soldiers: as the director starts
                              0.0f};                                  // the person's own soldier: hidden, as the director starts
    static_assert(sizeof(defaults) / sizeof(defaults[0]) == static_cast<size_t>(ui::Knob::Count), "one default a knob");
    for (size_t i = 0; i < kCount; ++i) defaults_[i] = values_[i] = defaults[i];
    view_.position[0] = 12.0f;
    view_.position[1] = 1.7f;
    view_.position[2] = -4.0f;
    // A few soldiers of a level, nearest the middle of the picture first: the director takes
    // them into the film as actors.
    const float distances[] = {6.8f, 9.1f, 12.4f, 15.7f, 33.0f};
    for (int i = 0; i < 5; ++i) {
      ui::ActorInfo soldier;
      soldier.id = 0x1001 + static_cast<uint64_t>(i);
      soldier.name = "Soldier " + std::to_string(i + 1);
      soldier.position[0] = -965.1f + static_cast<float>(i) * 2.0f;
      soldier.position[1] = 199.1f;
      soldier.position[2] = 174.5f + static_cast<float>(i);
      soldier.heading = 0.4f * static_cast<float>(i);
      soldier.distance = distances[i];
      soldiers_.push_back(soldier);
    }
    // Clips as a level lists them: made-up names in the shape of the game's paths
    // (Animations/<project>/Assets/...), and a few cinematics at 30 frames a second.
    const struct {
      const char* name;
      float frames;
      float fps;
    } clips[] = {
        {"Animations/Glacier/Assets/1P/Common/2HGadget/Loco/A_1P_2HGadget_Prone_Crawl_Right_01", 48, 60},
        {"Animations/Glacier/Assets/1P/Common/2HGadget/Loco/A_1P_2HGadget_Prone_Idle_01", 6, 60},
        {"Animations/Glacier/Assets/1P/Common/LMG/Loco/A_1P_LMG_Prone_Crawl_Bwd_01", 52, 60},
        {"Animations/Glacier/Assets/1P/Common/Pistol/Loco/A_1P_Pistol_Stand_Start_Sprint_01", 138, 60},
        {"Animations/Glacier/Assets/1P/Weapons/Rifles/HK433/A_1P_HK433_Stand_Reload_01", 150, 60},
        {"Animations/Glacier/Assets/3P/Idle/A_3P_Crouch_Idle_01", 120, 30},
        {"Animations/Glacier/Assets/3P/Idle/A_3P_Stand_Idle_01", 188, 30},
        {"Animations/Glacier/Assets/3P/Idle/A_3P_Stand_Idle_Relaxed_01", 240, 30},
        {"Animations/Glacier/Assets/3P/Locomotion/Crouch/A_3P_Crouch_Walk_Fwd_01", 36, 30},
        {"Animations/Glacier/Assets/3P/Locomotion/Stand/A_3P_Stand_Run_Fwd_01", 24, 30},
        {"Animations/Glacier/Assets/3P/Locomotion/Stand/A_3P_Stand_Sprint_Fwd_01", 20, 30},
        {"Animations/Glacier/Assets/3P/Locomotion/Stand/A_3P_Stand_Walk_Fwd_01", 32, 30},
        {"Animations/Glacier/Assets/3P/Traversal/Climb/A_3P_Climb_Ledge_01", 150, 30},
        {"Animations/Glacier/Assets/3P/Traversal/Vault/A_3P_Vault_High_01", 62, 30},
        {"Animations/Glacier/Assets/3P/Traversal/Vault/A_3P_Vault_Low_01", 45, 30},
        {"Animations/Glacier/Assets/3P/Gestures/A_3P_Gesture_Halt_01", 54, 30},
        {"Animations/Glacier/Assets/3P/Gestures/A_3P_Gesture_Point_01", 48, 30},
        {"Animations/Glacier/Assets/3P/Gestures/A_3P_Gesture_Wave_01", 70, 30},
        {"Animations/Glacier/Assets/3P/Weapons/Pistols/M17/A_3P_M17_Stand_Draw_01", 28, 30},
        {"Animations/Glacier/Assets/3P/Weapons/Pistols/M17/A_3P_M17_Stand_Reload_01", 64, 30},
        {"Animations/Glacier/Assets/3P/Weapons/Rifles/HK433/A_3P_HK433_Crouch_Reload_01", 92, 30},
        {"Animations/Glacier/Assets/3P/Weapons/Rifles/HK433/A_3P_HK433_Stand_Reload_01", 96, 30},
        {"Animations/Glacier/Assets/3P/Weapons/Rifles/HK433/A_3P_HK433_Stand_ReloadEmpty_01", 118.8f, 30},
        {"Animations/Glacier/Assets/3P/Weapons/Rifles/M4A1/A_3P_M4A1_Stand_Reload_01", 90, 30},
        {"Animations/Glacier/Assets/Campaign/Cinematics/m01/C_m01_Briefing_Commander_01", 1820, 30},
        {"Animations/Glacier/Assets/Campaign/Cinematics/m01/C_m01_Intro_Soldier_A_01", 960, 30},
        {"Animations/Glacier/Assets/Campaign/Cinematics/m01/C_m01_Intro_Soldier_B_01", 960, 30},
        {"Animations/Glacier/Assets/Campaign/Cinematics/m02/C_m02_Breach_Door_01", 410, 30},
        {"Animations/Kingston/Assets/Cinematic/RTC/Conquest/RTC_Insertion_01", 600, 30},
        {"Animations/Glacier/Assets/Vehicles/Air/Parachute/A_3P_Parachute_Deploy_01", 60, 30},
        {"Animations/Glacier/Assets/Vehicles/Air/Parachute/A_3P_Parachute_Idle_01", 188, 30},
        {"Animations/Glacier/Assets/Props/Door/A_Door_Open_Push_01", 0, 0},
    };
    for (size_t i = 0; i < sizeof(clips) / sizeof(clips[0]); ++i) {
      ui::AnimInfo clip;
      clip.id = 0x2000 + i;
      clip.name = clips[i].name;
      clip.frames = clips[i].frames;
      clip.fps = clips[i].fps;
      clip.sixtieths = clips[i].fps > 0 ? static_cast<int>(std::lround(clips[i].frames / clips[i].fps * 60.0f)) : 0;
      clip.loaded = clips[i].fps > 0;
      // What each is made for, as the game's rigs go: the soldier's body (rig kSoldierRig, the whole
      // body kWholeBody), his upper body under a weapon, first-person arms, and props and vehicles.
      const std::string name = clips[i].name;
      const bool arms = name.find("/1P/") != std::string::npos;
      const bool other = name.find("/Vehicles/") != std::string::npos || name.find("/Props/") != std::string::npos;
      clip.rig = arms ? kArmsRig : other ? kPropRig : kSoldierRig;
      clip.dofs = name.find("/Weapons/") != std::string::npos ? kUpperBody : kWholeBody;
      clips_.push_back(clip);
    }
    std::sort(clips_.begin(), clips_.end(), [](const ui::AnimInfo& a, const ui::AnimInfo& b) { return a.name < b.name; });
  }
  bool Has(ui::Knob) const override { return true; }
  float Get(ui::Knob knob) const override { return values_[Index(knob)]; }
  void Set(ui::Knob knob, float value) override { values_[Index(knob)] = value; }
  void Reset(ui::Knob knob) override { values_[Index(knob)] = defaults_[Index(knob)]; }
  // The clip whose name ends in `end`, for staging a picture; 0 if none does.
  uint64_t ClipEndingIn(const std::string& end) const {
    for (const ui::AnimInfo& clip : clips_) {
      if (clip.name.size() >= end.size() && clip.name.compare(clip.name.size() - end.size(), end.size(), end) == 0) return clip.id;
    }
    return 0;
  }
  // The film's actors and their soldiers, as the plugin gives them: an actor the film hides is
  // not drawn.
  std::vector<ui::ActorInfo> Actors() const override {
    std::vector<ui::ActorInfo> out;
    if (!film_) return out;
    for (const Item& item : film_->shot().items) {
      const auto lease = leases_.find(item.id);
      if (item.kind != ItemKind::Actor || lease == leases_.end()) continue;
      for (const ui::ActorInfo& soldier : soldiers_) {
        if (soldier.id != lease->second) continue;
        ui::ActorInfo actor = soldier;
        actor.item = item.id;
        actor.visible = !item.hidden;
        out.push_back(actor);
      }
    }
    return out;
  }
  // The nearest soldier of the level no other actor has: the lab's picture has them all in the
  // middle. Not one made for the film: he waits out of the picture until he is given again.
  uint64_t SoldierInView(int item, std::string* name, std::string* error) const override {
    for (const ui::ActorInfo& soldier : soldiers_) {
      if (soldier.made) continue;
      bool taken = false;
      for (const auto& [other, id] : leases_) taken = taken || (other != item && id == soldier.id && Exists(other));
      if (taken) continue;
      *name = soldier.name;
      return soldier.id;
    }
    *error = "No soldier of the level is free to take";
    return 0;
  }
  void GiveSoldier(int item, uint64_t soldier) override { leases_[item] = soldier; }
  // Recast as another kind: he has no soldier now, and the cast keeper (KeepCast) has one of his kind
  // made on his mark, as the plugin's does.
  void LetGoOfSoldier(int item) override { leases_.erase(item); }
  // A soldier of the `kind_index`th kind, made for the film and standing at `place` at once, as the
  // game's would be after its second or two: for a state that begins with him.
  uint64_t MadeNow(size_t kind_index, const float place[3]) {
    ui::ActorInfo soldier;
    soldier.made = true;
    soldier.id = 0x4001 + made_kinds_.size();
    soldier.name = "Soldier " + std::to_string(soldiers_.size() + 1);
    for (int i = 0; i < 3; ++i) soldier.position[i] = place[i];
    made_kinds_[soldier.id] = 0x3001 + kind_index;
    soldiers_.push_back(soldier);
    return soldier.id;
  }
  // Every soldier of the lab's level, with the actor that has him.
  std::vector<ui::SoldierChoice> Castable() const override {
    std::vector<ui::SoldierChoice> out;
    for (const ui::ActorInfo& soldier : soldiers_) {
      ui::SoldierChoice choice;
      choice.id = soldier.id;
      choice.name = soldier.name;
      choice.distance = soldier.distance;
      for (const auto& [item, id] : leases_) {
        if (id == soldier.id && Exists(item)) choice.actor = item;
      }
      out.push_back(choice);
    }
    return out;
  }
  // As the plugin's stage does, at once: each marked actor's soldier stands on its mark.
  void MarksChanged() override {
    if (!film_) return;
    for (const Item& item : film_->shot().items) {
      const auto lease = leases_.find(item.id);
      if (item.kind != ItemKind::Actor || !item.marked || lease == leases_.end()) continue;
      for (ui::ActorInfo& soldier : soldiers_) {
        if (soldier.id != lease->second) continue;
        for (int i = 0; i < 3; ++i) soldier.position[i] = item.position[i];
      }
    }
  }
  bool FrameActor(uint64_t id) override {
    for (const ui::ActorInfo& soldier : soldiers_) {
      if (soldier.id == id) return true;
    }
    return false;
  }
  bool FramePoint(const float point[3], float metres) override { return true; }
  // The level's lights, as the plugin finds them (plugin/lights.h): a few lamps and lights about the
  // stand-in street, some on and some off. A light of the film is held as its keys say at the playhead.
  bool lights_ = false;
  struct LabLight {
    uint64_t id;
    LightKind kind;
    float position[3];
    bool on;
  };
  std::vector<LabLight> lab_lights_ = {
      {0x2001, LightKind::Lamp, {-962.5f, 202.6f, 168.0f}, true},
      {0x2002, LightKind::Lamp, {-966.0f, 202.4f, 166.5f}, false},
      {0x2003, LightKind::Spot, {-960.0f, 203.1f, 165.0f}, true},
      {0x2004, LightKind::Sphere, {-967.5f, 200.4f, 170.0f}, true},
      {0x2005, LightKind::Panel, {-958.5f, 201.8f, 169.5f}, false},
      {0x2006, LightKind::Tube, {-964.0f, 203.4f, 162.0f}, true},
  };
  bool CanLight() const override { return lights_; }
  const Item* FilmLightItem(const LabLight& light) const {
    if (!film_) return nullptr;
    for (const Item& item : film_->shot().items) {
      if (item.kind != ItemKind::Light || item.light != light.kind) continue;
      const float dx = item.position[0] - light.position[0], dy = item.position[1] - light.position[1],
                  dz = item.position[2] - light.position[2];
      if (dx * dx + dy * dy + dz * dz < 0.25f * 0.25f) return &item;
    }
    return nullptr;
  }
  float FromCamera(const float* position) const {
    const float dx = position[0] - view_.position[0], dy = position[1] - view_.position[1],
                dz = position[2] - view_.position[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
  }
  // On as the film has it at the playhead, else as the level has it.
  bool LabLightOn(const LabLight& light) const {
    const Item* item = FilmLightItem(light);
    if (!item || item->hidden) return light.on;
    const int wanted = LightAt(*item, film_->playhead());
    return wanted == kLightAsTheLevelHasIt ? light.on : wanted == 1;
  }
  std::vector<ui::LightInfo> LevelLights(float metres, size_t most) const override {
    std::vector<ui::LightInfo> out;
    for (const LabLight& light : lab_lights_) {
      ui::LightInfo info;
      info.id = light.id;
      info.kind = light.kind;
      for (int i = 0; i < 3; ++i) info.position[i] = light.position[i];
      info.on = LabLightOn(light);
      info.distance = FromCamera(light.position);
      if (info.distance > metres) continue;
      const Item* item = FilmLightItem(light);
      info.item = item ? item->id : 0;
      out.push_back(info);
    }
    std::sort(out.begin(), out.end(), [](const ui::LightInfo& a, const ui::LightInfo& b) { return a.distance < b.distance; });
    if (out.size() > most) out.resize(most);
    return out;
  }
  ui::FilmLightNow FilmLight(int item_id) const override {
    ui::FilmLightNow out;
    out.looked = true;   // the stand-in knows its lights at once
    for (const LabLight& light : lab_lights_) {
      const Item* item = FilmLightItem(light);
      if (!item || item->id != item_id) continue;
      out.found = true;
      out.on = LabLightOn(light);
      out.held = !item->hidden && LightAt(*item, film_->playhead()) != kLightAsTheLevelHasIt;
      out.own = light.on;
      out.distance = FromCamera(light.position);
    }
    return out;
  }
  // The game's vehicles, as the plugin reads them from its catalog (plugin/vehicles.h): some of the
  // campaign's own, and the film's are made at once.
  bool vehicles_ = false;
  bool CanVehicle() const override { return vehicles_; }
  std::vector<VehicleKind> VehicleKinds() const override {
    static const char* const kPaths[] = {
        "CombatGround/Vehicle_Abrams_SP",          "CombatGround/Vehicle_Abrams_Team_SP",
        "CombatGround/Vehicle_Abrams_Enemy_SP",    "CombatGround/Vehicle_Abrams_Player_SP_M07_NoTurret",
        "CombatGround/Vehicle_Abrams_PersistentWreck_SP", "CombatGround/Vehicle_CV90_Enemy_SP",
        "CombatGround/Vehicle_Bradley_Team_SP",    "CombatGround/Vehicle_Leopard_Enemy_SP",
        "CombatGround/Vehicle_Gepard_Enemy_SP",    "CombatGround/Vehicle_AAV7A1_Team_SP",
        "CombatAir/Vehicle_AH64E_Team_SP",         "CombatAir/Vehicle_AH6M_Team_M05_Cine_SP",
        "TransportAir/Vehicle_UH60_Team_Prologue_SP", "TransportAir/Vehicle_UH60_Enemy_SP",
        "TransportAir/Vehicle_MH47_Team_SP",       "Planes/Vehicle_F16_Team_SP",
        "Planes/Vehicle_JAS39_Enemy_SP",           "TransportGround/Vehicle_Marauder_Enemy_SP_LightsOn",
        "TransportGround/Vehicle_QuadBike_Team_SP", "Exotics/Vehicle_TheBeast_MarineOne_SP",
        "TransportGround/Vehicle_Vector_Player_Exotic_CarChase_SP", "Stationary/Vehicle_BGM-71TOW_Squad_SP",
        "Stationary/Vehicle_M2MG_Enemy_SP",        "Stationary/Vehicle_GDF009_Enemy_SP",
        "Exotics/Vehicle_RHIB_SP",                 "Vehicle_Drone_SP",
    };
    // "vehicle-picker-many": five tanks more, eleven in all, more than the picker shows at once.
    static const char* const kMoreTanks[] = {
        "CombatGround/Vehicle_Cheetah_Enemy_SP", "CombatGround/Vehicle_T90_Enemy_SP", "CombatGround/Vehicle_BMP3_Enemy_SP",
        "CombatGround/Vehicle_Challenger_Team_SP", "CombatGround/Vehicle_M10Booker_Team_SP",
    };
    std::vector<const char*> paths(std::begin(kPaths), std::end(kPaths));
    if (more_tanks_) paths.insert(paths.end(), std::begin(kMoreTanks), std::end(kMoreTanks));
    std::vector<VehicleKind> out;
    uint32_t id = 0x3000;
    for (const char* path : paths) {
      VehicleKind kind;
      if (!ParseVehicleKind(std::string("Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/") + path, &kind)) continue;
      kind.id = ++id;
      kind.preview = PackedCellSized(g_vehicle_pack, kind.path, kVehiclePreviewCells);
      if (kind.preview < 0) kind.preview = PackedCellSized(g_vehicle_pack, kind.model, kVehiclePreviewCells);
      out.push_back(kind);
    }
    return out;
  }
  bool more_tanks_ = false;
  // The film's vehicles as the shot left them, and where each stands in the picture (the middle of its
  // ground, as x and y in pixels; -1 when it is not in front of the camera) and its row in the
  // outliner. With its drives (core/drive.h): each one's start, how many frames its bar lasts, its
  // speed (0: its kind's own), its points where they are and where they are in the picture; and where
  // its track (core/drive_plan.h, as this host bakes it) has it at the film's time, in the world and in
  // the picture, worked out here on their own so a test can hold the editor to them.
  std::string VehiclesJson(const ui::DirectorUi& editor) const {
    std::string out;
    if (!film_) return out;
    CameraView view;
    View(&view);
    const Rect monitor = editor.monitor();
    const auto screen = [&](const float world[3], float* x, float* y) {
      float u = 0, v = 0;
      *x = -1;
      *y = -1;
      if (monitor.w > 0 && monitor.h > 0 && PictureOf(view, monitor.w / monitor.h, world, &u, &v)) {
        *x = monitor.x + u * monitor.w;
        *y = monitor.y + v * monitor.h;
      }
    };
    const int fps = std::max(1, film_->film().fps);
    const std::shared_ptr<const DriveTracks> tracks = DriveTracksNow(*film_);
    for (const Item& item : film_->shot().items) {
      if (item.kind != ItemKind::Vehicle) continue;
      float x = -1, y = -1;
      screen(item.position, &x, &y);
      const Rect row = editor.vehicle_row(item.id);
      char text[640];
      std::snprintf(text, sizeof(text),
                    "%s{\"id\":%d,\"name\":\"%s\",\"x\":%.3f,\"y\":%.3f,\"z\":%.3f,\"heading\":%.3f,\"hidden\":%s,"
                    "\"at\":[%.1f,%.1f],\"row\":[%.1f,%.1f,%.1f,%.1f]",
                    out.empty() ? "" : ",", item.id, protocol::Escape(item.name).c_str(),
                    static_cast<double>(item.position[0]), static_cast<double>(item.position[1]),
                    static_cast<double>(item.position[2]), static_cast<double>(item.heading), item.hidden ? "true" : "false",
                    static_cast<double>(x), static_cast<double>(y), static_cast<double>(row.x), static_cast<double>(row.y),
                    static_cast<double>(row.w), static_cast<double>(row.h));
      out += text;
      out += ",\"icon\":" + std::to_string(static_cast<int>(ui::VehicleIcon(item.kit)));
      // Its drives.
      const std::vector<DriveBlock> blocks = DriveBlocks(item, fps);
      out += ",\"drives\":[";
      for (size_t d = 0; d < item.drives.size(); ++d) {
        const Drive& drive = item.drives[d];
        const DriveBlock block = d < blocks.size() ? blocks[d] : DriveBlock{};
        std::snprintf(text, sizeof(text),
                      "%s{\"start\":%d,\"frames\":%d,\"points\":%d,\"speed\":%.4f,\"curve\":%.3f,\"rolling_start\":%s,"
                      "\"rolling_end\":%s,\"metres\":%.3f,\"where\":[",
                      d ? "," : "", drive.start, block.frames, static_cast<int>(drive.points.size()),
                      static_cast<double>(drive.speed), static_cast<double>(drive.curve), drive.rolling_start ? "true" : "false",
                      drive.rolling_end ? "true" : "false", block.metres);
        out += text;
        std::string shown;
        for (size_t p = 0; p < drive.points.size(); ++p) {
          const WalkPoint& point = drive.points[p];
          std::snprintf(text, sizeof(text), "%s[%.3f,%.3f,%.3f]", p ? "," : "", static_cast<double>(point[0]),
                        static_cast<double>(point[1]), static_cast<double>(point[2]));
          out += text;
          float px = -1, py = -1;
          screen(point.data(), &px, &py);
          std::snprintf(text, sizeof(text), "%s[%.1f,%.1f]", p ? "," : "", static_cast<double>(px), static_cast<double>(py));
          shown += text;
        }
        out += "],\"at\":[" + shown + "]}";
      }
      out += "],\"cues\":[";
      for (size_t c = 0; c < item.cues.size(); ++c) out += (c ? "," : "") + std::to_string(item.cues[c].frame);
      out += "]";
      // Where its track has it now: the floor under it, as the mark is kept.
      float floor[3] = {item.position[0], item.position[1], item.position[2]};
      float heading = item.heading;
      bool tracked = false;
      if (tracks) {
        if (const std::shared_ptr<const DriveTrack> track = TrackOf(*tracks, item.id)) {
          const VehiclePose pose = TrackAt(*track, film_->time());
          floor[0] = pose.position[0];
          floor[1] = pose.position[1] - kVehicleRest;
          floor[2] = pose.position[2];
          heading = pose.heading * 180.0f / 3.14159265f;
          tracked = true;
        }
      }
      float tx = -1, ty = -1;
      screen(floor, &tx, &ty);
      std::snprintf(text, sizeof(text), ",\"tracked\":%s,\"track\":[%.3f,%.3f,%.3f],\"track_heading\":%.3f,\"track_at\":[%.1f,%.1f]}",
                    tracked ? "true" : "false", static_cast<double>(floor[0]), static_cast<double>(floor[1]),
                    static_cast<double>(floor[2]), static_cast<double>(heading), static_cast<double>(tx), static_cast<double>(ty));
      out += text;
    }
    return out;
  }
  // What the bake of the film's drives says: which vehicles stop where (and run into what), and which
  // actors one passes through.
  std::string DriveNotesJson() const {
    std::string clashes, warnings;
    if (film_) {
      if (const std::shared_ptr<const DriveTracks> tracks = DriveTracksNow(*film_)) {
        char text[160];
        for (const DriveClash& clash : tracks->clashes) {
          std::snprintf(text, sizeof(text), "%s{\"item\":%d,\"frame\":%d,\"blocker\":%d,\"still\":%s}", clashes.empty() ? "" : ",",
                        clash.item, clash.frame, clash.blocker, clash.still ? "true" : "false");
          clashes += text;
        }
        for (const DriveWarning& warning : tracks->warnings) {
          std::snprintf(text, sizeof(text), "%s{\"item\":%d,\"frame\":%d,\"actor\":%d}", warnings.empty() ? "" : ",",
                        warning.item, warning.frame, warning.actor);
          warnings += text;
        }
      }
    }
    return "\"clashes\":[" + clashes + "],\"drive_warnings\":[" + warnings + "]";
  }
  ui::FilmVehicleNow FilmVehicle(int item_id) const override {
    ui::FilmVehicleNow out;
    if (!film_) return out;
    for (const Item& item : film_->shot().items) {
      if (item.id != item_id || item.kind != ItemKind::Vehicle) continue;
      out.looked = true;
      out.made = !item.hidden;
      out.placed = out.made;
      for (int i = 0; i < 3; ++i) out.position[i] = item.position[i];
      out.distance = FromCamera(item.position);
    }
    return out;
  }
  Document* film_ = nullptr;
  ui::StageNow StageState() const override {
    ui::StageNow out;
    out.can = true;
    out.ready = true;
    return out;
  }
  std::vector<ui::StageCue> StageCues() const override {
    return {{"AISE_M01_0310_Squad_Run_to_GearUp_Crate_Idle_Dash", 3.17f, true},
            {"AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Back_01", 1.6f, false},
            {"AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_01", 1.5f, false},
            {"AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_R090_01", 1.8f, false},
            {"AS_Stand_Civilian_Giving_Orders_ExtState_Loop", 23.0f, true},
            {"AS_Stand_Civilian_Vignette_M01_Forklift_Loop_A", 33.0f, true},
            {"AS_Stand_Civilian_Vignette_M01_GivingOrders_B", 26.9f, true},
            {"AS_Stand_Civilain_Vignette_M01_TruckDiscussion_A", 29.2f, true}};
  }
  // The actor the lab pretends is performing (the Stop button shows for him).
  bool Performing(uint64_t id) const override { return id == performing_; }
  uint64_t performing_ = 0;
  // The catalog: the kinds of soldier a level makes, and a booth that is the lab's own picture.
  // The kinds are the Prologue's, by the names and the kits the game lists them with.
  bool makes_ = false;
  int busy_kind_ = -1;   // the kind whose place of the level is busy, for a picture of one; -1 none
  int busy_other_ = 0;   // frames the host is busy with soldiers of its own (it takes one away)
  // The weapons an actor can be given, as the game lists them in the Prologue (a few of each kind).
  std::vector<std::string> Weapons() const override {
    return {"Common/Hardware/Weapons/AssaultRifle/HK433/HK433_Ability", "Common/Hardware/weapons/AssaultRifle/G3A4/G3A4_Ability",
            "Common/Hardware/Weapons/AssaultRifle/SCARL/SCARL_Ability", "Common/Hardware/Weapons/Carbine/M4A1/M4A1_Ability",
            "Common/Hardware/weapons/Carbine/XM7/XM7_Ability",          "Common/Hardware/weapons/SMG/P90/P90_Ability",
            "Common/Hardware/Weapons/SMG/MP7A2/MP7A2_Ability",          "Common/Hardware/Weapons/MG/M250/M250_Ability",
            "Common/Hardware/Weapons/MG/M240L/M240L_Ability",           "Common/Hardware/Weapons/DMR/M39EMR/M39EMR_Ability",
            "Common/Hardware/Weapons/BoltAction/M2010ESR/M2010ESR_Ability", "Common/Hardware/weapons/shotgun/M1014/M1014_Ability",
            "Common/Hardware/Weapons/Secondary/M18/M18_Ability",         "Common/Hardware/weapons/Secondary/G22/G22_Ability",
            "Common/Hardware/Weapons/Melee/CombatKnife/Ability_Melee_CombatKnife"};
  }

  std::vector<ui::SoldierKind> SoldierKinds() const override {
    std::vector<ui::SoldierKind> kinds;
    if (!makes_) return kinds;
    static const struct {
      const char* name;
      const char* kit;
    } rows[] = {
        {"Enemy Assault", "Game/GlacierSP/Kits/Enemies/Assault/PDAISC_Enemy_Assault_SP_Build_Random"},
        {"Enemy Assault Flashlight", "Game/GlacierSP/Kits/Enemies/Assault/PDAISC_Enemy_Assault_SP_Build_Random_Flashlight"},
        {"Enemy Assault LowVis", "Game/GlacierSP/Kits/Enemies/Assault/PDAISC_Enemy_Assault_SP_Build_Random_LowVis"},
        {"Enemy Engineer", "Game/GlacierSP/Kits/Enemies/Engineer/PDAISC_Enemy_Engineer_SP"},
        {"Enemy Recon", "Game/GlacierSP/Kits/Enemies/Recon/PDAISC_Enemy_Recon_SP"},
        {"Friendlies Assault US", "Game/GlacierSP/Kits/Friendlies/US/PDAISC_Friendlies_Assault_US"},
        {"Friendlies Engineer US", "Game/GlacierSP/Kits/Friendlies/US/PDAISC_Friendlies_Engineer_US"},
        {"Friendlies Recon US", "Game/GlacierSP/Kits/Friendlies/US/PDAISC_Friendlies_Recon_US"},
        {"Squad Assault", "Test/TestData/SP/Kits/PDAISC_Squad_Assault_Testrange"},
        {"Squad Assault M01", "Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Assault_M01"},
        {"Squad Assault M01 HeliCrash", "Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Assault_M01_HeliCrash"},
        {"Squad Assault M09", "Game/GlacierSP/Kits/Mission09/PDAISC_Squad_Assault_M09"},
        {"Squad Engineer", "Test/TestData/SP/Kits/PDAISC_Squad_Engineer_Testrange"},
        {"Squad Recon", "Test/TestData/SP/Kits/PDAISC_Squad_Recon_Testrange"},
        {"Squad Recon M01", "Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Recon_M01"},
        {"Squad Recon M01 HeliCrash", "Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Recon_M01_HeliCrash"},
        {"Squad Support", "Test/TestData/SP/Kits/PDAISC_Squad_Support_Testrange"},
        {"Squad Support M01", "Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Support_M01"},
        {"Squad Support M01 HeliCrash", "Game/GlacierSP/Kits/Mission01/Gameplay/PDAISC_Squad_Support_M01_HeliCrash"},
        {"Tertiary Berkeley", "Game/GlacierSP/Kits/Tertiary/PDAISC_Tertiary_Berkeley"},
        {"Tertiary Jackson SniperLeader", "Game/GlacierSP/Kits/Tertiary/PDAISC_Tertiary_Jackson_SniperLeader"},
        {"Tertiary NATO Pilot", "Game/GlacierSP/Kits/Tertiary/PDAISC_Tertiary_NATO_Pilot"},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i) {
      ui::SoldierKind kind;
      kind.id = 0x3001 + i;
      kind.name = rows[i].name;
      kind.kit = rows[i].kit;
      kind.ready = static_cast<int>(i) != busy_kind_;
      kind.portrait = PackedCell(g_pack, kind.kit);
      // Of his kind in the film: its actors that keep this kit.
      if (film_) {
        for (const Item& item : film_->shot().items) kind.in_film += item.kind == ItemKind::Actor && item.kit == kind.kit ? 1 : 0;
      }
      kinds.push_back(kind);
    }
    return kinds;
  }
  // A new soldier takes a few frames to be there, as the game takes a second or two. One of his
  // kind made before that no actor has is given again, as the game's stage gives its spares.
  static constexpr int kArrival = 4;
  ui::NewSoldierNow NewSoldierState() const override {
    ui::NewSoldierNow now;
    now.can = makes_;
    now.busy = arriving_ > 0 || busy_other_ > 0;
    now.serial = made_serial_;
    now.soldier = last_made_;
    for (const ui::ActorInfo& soldier : soldiers_) {
      if (soldier.id == last_made_) now.name = soldier.name;
    }
    return now;
  }
  bool MakeSoldier(uint64_t kind, const float place[3], float heading, bool, std::string* error) override {
    if (!makes_) {
      *error = "No soldiers can be made here";
      return false;
    }
    if (arriving_ > 0 || busy_other_ > 0) {
      *error = "A soldier is being made or taken away: try again in a moment";
      return false;
    }
    coming_ = ui::ActorInfo();
    coming_.made = true;
    for (int i = 0; i < 3; ++i) coming_.position[i] = place[i];
    coming_.heading = heading;
    coming_kind_ = kind;
    coming_to_booth_ = false;
    arriving_ = kArrival;
    return true;
  }
  // The level's own soldiers, taken away on request as the game does it: a few frames later all
  // but `level_stays_` of them are gone.
  int level_soldiers_ = -1;   // how many the level has; -1: the stand-in cannot take them away
  int level_stays_ = 0;       // of them, those no request takes away
  int clears_ = 0;            // requests made
  ui::ClearNow ClearState() const override {
    ui::ClearNow now = cleared_;
    now.can = level_soldiers_ >= 0;
    now.busy = clearing_ > 0;
    now.calm_clears = calm_ ? 1 : 0;   // the stand-in's mission brings nobody: only the first
    return now;
  }
  bool clear_refused_ = false;   // the stand-in is at work on something else: it takes no request
  bool ClearLevel(std::string* error) override {
    if (level_soldiers_ < 0 || clearing_ > 0 || clear_refused_) {
      *error = "The game is at work on its soldiers: try again in a moment";
      return false;
    }
    ++clears_;
    clearing_ = kArrival;
    return true;
  }
  // The calm stage: on, the level's soldiers are taken away as ClearLevel does it (the stand-in's
  // mission brings no new ones).
  bool calm_ = false;
  bool CalmOn() const override { return calm_; }
  bool SetCalm(bool on, std::string* error) override {
    if (on && !ClearLevel(error)) return false;
    calm_ = on;
    return true;
  }
  // Once a frame: the soldier asked for is a frame nearer, and there on the last.
  void Tick() {
    if (busy_other_ > 0) --busy_other_;
    if (clearing_ > 0 && --clearing_ == 0) {
      const int stay = std::min(level_stays_, level_soldiers_);
      cleared_.taken = level_soldiers_ - stay;
      cleared_.left = stay;
      cleared_.note = stay > 0 ? "the level holds on to them" : "";
      ++cleared_.serial;
      level_soldiers_ = stay;
    }
    KeepCast();
    if (arriving_ == 0 || --arriving_ > 0) return;
    ++made_serial_;
    if (coming_to_booth_) booth_standing_ = booth_open_ && booth_kind_ == coming_kind_;
    for (ui::ActorInfo& soldier : soldiers_) {
      const auto kind = made_kinds_.find(soldier.id);
      if (kind == made_kinds_.end() || kind->second != coming_kind_ || Leased(soldier.id)) continue;
      for (int i = 0; i < 3; ++i) soldier.position[i] = coming_.position[i];
      soldier.heading = coming_.heading;
      last_made_ = soldier.id;
      GiveCast();
      return;
    }
    coming_.id = 0x4001 + made_kinds_.size();
    coming_.name = "Soldier " + std::to_string(soldiers_.size() + 1);
    made_kinds_[coming_.id] = coming_kind_;
    soldiers_.push_back(coming_);
    last_made_ = coming_.id;
    GiveCast();
  }
  // The plugin's cast keeper (director.cpp EnsureCast, core/cast.h), a soldier at a time: an actor of a
  // kind with a mark and no soldier gets one made on his mark; one whose made soldier is of another
  // kind (an undo of a recast) lets him go first.
  void KeepCast() {
    if (!film_ || !makes_ || arriving_ > 0 || busy_other_ > 0) return;
    const std::vector<ui::SoldierKind> kinds = SoldierKinds();
    const auto kind_of_kit = [&](const std::string& kit) {
      for (const ui::SoldierKind& kind : kinds) {
        if (kind.kit == kit) return kind.id;
      }
      return uint64_t{0};
    };
    for (const Item& item : film_->shot().items) {
      if (item.kind != ItemKind::Actor || item.kit.empty() || !item.marked) continue;
      const auto lease = leases_.find(item.id);
      if (lease != leases_.end()) {
        const auto made = made_kinds_.find(lease->second);
        std::string made_kit;
        for (const ui::SoldierKind& kind : kinds) {
          if (made != made_kinds_.end() && kind.id == made->second) made_kit = kind.kit;
        }
        if (!bf6d::LetGoOfSoldier(item.kit, made != made_kinds_.end(), made_kit)) continue;
        leases_.erase(lease);
      }
      const uint64_t kind = kind_of_kit(item.kit);
      if (kind == 0) continue;
      const float radians = item.faced ? item.heading * 3.14159265f / 180.0f : 0.0f;
      std::string error;
      if (MakeSoldier(kind, item.position, radians, true, &error)) casting_ = item.id;
      return;
    }
  }
  // The soldier the keeper asked for is there: he is the actor's, on his mark.
  void GiveCast() {
    if (casting_ == 0) return;
    if (Exists(casting_)) leases_[casting_] = last_made_;
    casting_ = 0;
    MarksChanged();
  }
  int casting_ = 0;   // the actor the keeper's soldier on his way is for; 0 none
  size_t made() const { return made_kinds_.size(); }
  // The film's actors as JSON, each with its soldier's name: for the line the lab prints.
  std::string ActorsJson() const {
    std::string out;
    if (!film_) return out;
    for (const Item& item : film_->shot().items) {
      if (item.kind != ItemKind::Actor) continue;
      std::string soldier;
      const auto lease = leases_.find(item.id);
      for (const ui::ActorInfo& one : soldiers_) {
        if (lease != leases_.end() && one.id == lease->second) soldier = one.name;
      }
      char row[768];
      std::snprintf(row, sizeof(row),
                    "%s{\"id\":%d,\"name\":\"%s\",\"kit\":\"%s\",\"weapon\":\"%s\",\"soldier\":\"%s\",\"marked\":%s,\"x\":%.3f,\"y\":%.3f,\"z\":%.3f,"
                    "\"faced\":%s,\"heading\":%.1f,\"hidden\":%s,\"clips\":[",
                    out.empty() ? "" : ",", item.id, item.name.c_str(), item.kit.c_str(), item.weapon.c_str(), soldier.c_str(), item.marked ? "true" : "false",
                    static_cast<double>(item.position[0]), static_cast<double>(item.position[1]),
                    static_cast<double>(item.position[2]), item.faced ? "true" : "false", static_cast<double>(item.heading),
                    item.hidden ? "true" : "false");
      out += row;
      // His performances on the timeline: what each plays, from which frame, for how many.
      for (size_t c = 0; c < item.clips.size(); ++c) {
        const Clip& clip = item.clips[c];
        char timing[128];
        std::snprintf(timing, sizeof(timing), ",\"speed\":%g,\"reverse\":%s,\"in\":%d,\"hold\":%s",
                      static_cast<double>(clip.speed), clip.reverse ? "true" : "false", clip.in, clip.hold ? "true" : "false");
        out += std::string(c ? "," : "") + "{\"label\":\"" + protocol::Escape(clip.label) + "\",\"start\":" +
               std::to_string(clip.start) + ",\"length\":" + std::to_string(clip.length) + timing + "}";
      }
      // His walks: where each starts, its gait, how many points and how many frames it lasts.
      out += "],\"walks\":[";
      const std::vector<WalkBlock> blocks = WalkBlocksOf(item, std::max(1, film_->film().fps), MeasuredGaits());
      for (size_t w = 0; w < item.walks.size() && w < blocks.size(); ++w) {
        char walk[160];
        std::snprintf(walk, sizeof(walk), "%s{\"start\":%d,\"gait\":\"%s\",\"points\":%d,\"frames\":%d,\"take\":\"%s\",\"gait_keys\":[",
                      w ? "," : "", item.walks[w].start, GaitName(item.walks[w].gait),
                      static_cast<int>(item.walks[w].points.size()), blocks[w].frames,
                      protocol::Escape(item.walks[w].name).c_str());
        out += walk;
        for (size_t k = 0; k < item.walks[w].gait_keys.size(); ++k) {
          char key[64];
          std::snprintf(key, sizeof(key), "%s{\"at\":%d,\"gait\":\"%s\"}", k ? "," : "", item.walks[w].gait_keys[k].at,
                        GaitName(item.walks[w].gait_keys[k].gait));
          out += key;
        }
        out += "]}";
      }
      out += "]}";
    }
    return out;
  }
  // The booth, as the game's: the one asked for takes as long to stand in it as any new soldier
  // (the host is busy meanwhile), and closing it puts the camera back.
  ui::BoothNow BoothState() const override {
    ui::BoothNow booth;
    booth.can = makes_;
    booth.open = booth_open_;
    booth.busy = booth_open_ && arriving_ > 0 && coming_to_booth_;
    booth.kind = booth_kind_;
    booth.standing = booth_open_ && booth_standing_;
    booth.feet[0] = view_.position[0] - std::sin(view_.yaw) * 3.6f;
    booth.feet[1] = view_.position[1] - 1.15f;
    booth.feet[2] = view_.position[2] - std::cos(view_.yaw) * 3.6f;
    return booth;
  }
  bool OpenBooth(std::string*) override {
    if (booth_open_) return true;
    booth_open_ = true;
    booth_back_ = view_;
    view_.pitch = -0.047f;
    view_.roll = 0;
    return true;
  }
  void ShowInBooth(uint64_t kind) override {
    if (!booth_open_ || arriving_ > 0) return;
    const ui::BoothNow booth = BoothState();
    booth_kind_ = kind;
    booth_standing_ = false;
    coming_ = ui::ActorInfo();
    coming_.made = true;
    for (int i = 0; i < 3; ++i) coming_.position[i] = booth.feet[i];
    coming_kind_ = kind;
    coming_to_booth_ = true;
    arriving_ = kArrival;
  }
  void CloseBooth() override {
    if (!booth_open_) return;
    booth_open_ = false;
    booth_kind_ = 0;
    booth_standing_ = false;
    view_ = booth_back_;
  }
  bool booth_open_ = false;
  uint64_t booth_kind_ = 0;
  bool booth_standing_ = false;
  CameraView booth_back_;                // the camera as it was when the booth opened
  // A video being written, as the "video" state pretends.
  ui::VideoNow video_;
  ui::VideoNow VideoState() const override { return video_; }
  // The lab's rigs: every soldier is of the one body.
  static constexpr uint64_t kSoldierRig = 0x7100, kArmsRig = 0x7200, kPropRig = 0x7300, kWholeBody = 0x8100, kUpperBody = 0x8200;
  ActorRig RigOf(uint64_t) const override { return ActorRig{{kSoldierRig}, {kWholeBody}}; }
  int ClipTravels(const std::string& path) const override {
    for (const char* word : {"_Walk_", "_Run_", "_Sprint_", "_Vault_", "_Climb_", "_Crawl_"}) {
      if (path.find(word) != std::string::npos) return 1;
    }
    return 0;
  }
  void StagePlayClip(uint64_t, const std::string& path) override { played_clip_ = path; }
  std::string played_clip_;
  ui::AnimListing Animations(const std::string& filter, size_t most) const override {
    ui::AnimListing out;
    out.can_read = true;
    out.read = true;
    out.total = clips_.size();
    for (const ui::AnimInfo& clip : clips_) {
      if (!ClipMatches(clip.name, filter)) continue;
      ++out.matching;
      if (out.shown.size() < most) out.shown.push_back(clip);
    }
    return out;
  }
  bool View(CameraView* view) const override {
    *view = view_;
    view->fov = values_[Index(ui::Knob::CameraFov)];
    return true;
  }
  bool CanFly() const override { return true; }
  bool CanRecord() const override { return true; }
  void Record() override { recorded_ = true; }
  // A take for an actor, as the game's would end: the person walked 3 m straight on from where he
  // stands, in two seconds, and it is his from the playhead (the plugin's director::AddActorTake).
  void RecordTake(int item) override {
    took_for_ = item;
    if (!film_) return;
    const Item* actor = nullptr;
    for (const Item& one : film_->shot().items) {
      if (one.id == item && one.kind == ItemKind::Actor) actor = &one;
    }
    if (!actor || !actor->marked) return;
    Walk take;
    take.start = film_->playhead();
    take.name = NextTakeName(film_->shot());
    for (int i = 0; i <= 4; ++i) {
      BodyKey key;
      key.seconds = 0.5f * static_cast<float>(i);
      key.place = {actor->position[0], actor->position[1], actor->position[2] - 0.75f * static_cast<float>(i)};
      take.take.push_back(key);
    }
    std::vector<Walk> walks = actor->walks;
    const int fps = std::max(1, film_->film().fps);
    PlaceWalk(&walks, take, MarkOf(*actor), MarkHeading(*actor), fps, MeasuredGaits());
    film_->EditItem(item, "Record a take")->walks = walks;
  }
  int took_for_ = 0;
  bool Recorded() const { return recorded_; }
  void Fly() override { fly_ = true; }
  // The game's window, as the "window" state pretends: the title bar's buttons are there, and
  // a corner is being dragged.
  bool HasWindow() const override { return window_; }
  ui::WindowNow WindowState() const override { return window_now_; }
  bool window_ = false;
  ui::WindowNow window_now_;

  // The person's settings, kept for the lab's run only (the plugin keeps them in a file).
  Settings GetSettings() const override { return settings_; }
  float interface_size() const { return settings_.interface_size; }
  uint64_t SettingsRevision() const override { return settings_revision_; }
  bool SetSettings(const Settings& settings, std::string*) override {
    settings_ = settings;
    ++settings_revision_;
    return true;
  }
  // Settings > Keys waiting for a key: read from the keyboard while the lab is in front, as the
  // plugin does while the game is. A wait not polled for a while starts again.
  bool PressedChord(bf6d::Chord* chord) override {
    const ULONGLONG now = GetTickCount64();
    if (now - last_poll_ > 400) reader_.Reset();
    last_poll_ = now;
    DWORD pid = 0;
    const HWND front = GetForegroundWindow();
    if (front) GetWindowThreadProcessId(front, &pid);
    if (pid != GetCurrentProcessId()) {
      reader_.Reset();
      return false;
    }
    bool down[256] = {};
    for (int key = 1; key < 256; ++key) down[key] = (GetAsyncKeyState(key) & 0x8000) != 0;
    return reader_.Feed(down, chord);
  }

  // The lab has nothing to fly: a request to fly shows the picture alone instead.
  bool TakeFly() {
    const bool fly = fly_;
    fly_ = false;
    return fly;
  }
  CameraView view_;

 private:
  static constexpr size_t kCount = static_cast<size_t>(ui::Knob::Count);
  static size_t Index(ui::Knob knob) { return static_cast<size_t>(knob); }
  bool Exists(int item) const {
    if (!film_) return false;
    for (const Item& one : film_->shot().items) {
      if (one.id == item && one.kind == ItemKind::Actor) return true;
    }
    return false;
  }
  // An actor of the film has this soldier.
  bool Leased(uint64_t soldier) const {
    for (const auto& [item, id] : leases_) {
      if (id == soldier && Exists(item)) return true;
    }
    return false;
  }
  int clearing_ = 0;                        // frames until the level's soldiers are gone; 0 with no request
  ui::ClearNow cleared_;                    // how the last request went
  int arriving_ = 0;                        // frames until the soldier asked for is there; 0 with none
  ui::ActorInfo coming_;                    // him, as he was asked for
  uint64_t coming_kind_ = 0;
  bool coming_to_booth_ = false;            // he was asked for by the booth, not for an actor
  uint64_t made_serial_ = 0;                // counts the soldiers that came
  uint64_t last_made_ = 0;                  // the one that came last
  std::map<uint64_t, uint64_t> made_kinds_; // each soldier made for the film -> his kind
  float values_[kCount] = {};
  float defaults_[kCount] = {};
  bool fly_ = false;
  bool recorded_ = false;
  std::vector<ui::ActorInfo> soldiers_;   // the level's, with no actor's item
  std::map<int, uint64_t> leases_;        // the film's actor item -> its soldier
  std::vector<ui::AnimInfo> clips_;
  Settings settings_;
  uint64_t settings_revision_ = 1;
  ChordReader reader_;
  ULONGLONG last_poll_ = 0;
};

// The game's film with a few keys on its camera and a second camera, as after some work.
void KeySample(Document* doc, LabHost* host) {
  const auto key = [&](int camera, int frame, float x, float yaw, float fov) {
    CameraView view;
    view.position[0] = x;
    view.position[1] = 1.6f + 0.1f * yaw;
    view.position[2] = -6.0f + x * 0.3f;
    view.yaw = yaw;
    view.pitch = -0.05f;
    view.fov = fov;
    doc->SetPlayhead(frame);
    doc->KeyCamera(camera, view);
  };
  const int first = doc->shot().items.front().id;
  key(first, 0, 0.0f, 0.0f, 55.0f);
  key(first, 150, 4.0f, 0.4f, 50.0f);
  key(first, 330, 9.0f, 0.9f, 42.0f);
  key(first, 540, 12.0f, 1.2f, 38.0f);
  const int second = doc->AddItem(ItemKind::Camera, "Camera 2");
  key(second, 60, -3.0f, -0.3f, 70.0f);
  key(second, 420, 2.0f, 0.2f, 65.0f);
  doc->Select(first);
  doc->EndGesture();
  host->view_ = *doc->KeyView(first, 150);
}

void ApplyState(const std::string& state, Document* doc, LabHost* host, ui::DirectorUi* editor) {
  if (state != "empty") KeySample(doc, host);
  doc->SetPlayhead(240);
  if (state == "update") {
    doc->SetPlayhead(150);
    host->view_.yaw += 0.2f;   // the camera has been flown since this key
  }
  if (state == "onkey") doc->SetPlayhead(150);
  if (state == "eased") {
    // The second key is come to and left at rest, the third holds its view until the fourth.
    const int camera = doc->selected_id();
    doc->SetKeyEase(camera, {150}, KeyEase::Ease);
    doc->SetKeyEase(camera, {330}, KeyEase::Hold);
    doc->EndGesture();
    doc->SetPlayhead(150);
  }
  if (state == "look") editor->ShowPage(ui::DirectorUi::Page::Look);
  if (state.rfind("world", 0) == 0) editor->ShowPage(ui::DirectorUi::Page::World);
  // "world-level": the stand-in can take the level's soldiers away, and the level has twelve.
  // "world-level-stay": three of them stay whatever is asked. "world-level-refused": it is at work
  // on something else and takes no request.
  if (state.rfind("world-level", 0) == 0) host->level_soldiers_ = 12;
  if (state == "world-level-stay") host->level_stays_ = 3;
  if (state == "world-level-refused") host->clear_refused_ = true;
  // "world-level-calm": the calm stage switched on before the editor's first frame, as a command does.
  if (state == "world-level-calm") {
    std::string error;
    host->SetCalm(true, &error);
  }
  if (state == "actor" || state == "actors") {
    // Two actors taken into the film, the second hidden on its page; the selection stays on the
    // camera, as adding one leaves it.
    const int selected = doc->selected_id();
    host->GiveSoldier(doc->AddItem(ItemKind::Actor, "Actor 1"), 0x1001);
    const int second = doc->AddItem(ItemKind::Actor, "Actor 2");
    host->GiveSoldier(second, 0x1002);
    doc->EditItem(second, "Hide actor")->hidden = true;
    doc->Select(selected);
    doc->EndGesture();
  }
  if (state == "actor-mark" || state == "actor-walk" || state == "actor-walk-keys" || state == "actor-walk-death") {
    // Actor 1 placed on a mark in front of the camera, Actor 2 in the level's hands beside him.
    // "actor-walk": and a walk of his from frame 110, the Actor page's Walk section with a row.
    const int selected = doc->selected_id();
    const int first = doc->AddItem(ItemKind::Actor, "Actor 1");
    host->GiveSoldier(first, 0x1001);
    const int second = doc->AddItem(ItemKind::Actor, "Actor 2");
    host->GiveSoldier(second, 0x1002);
    Item* placed = doc->EditItem(first, "Place actor");
    placed->position[0] = -964.0f;
    placed->position[1] = 199.1f;
    placed->position[2] = 171.0f;
    placed->marked = true;
    if (state == "actor-walk" || state == "actor-walk-keys" || state == "actor-walk-death") {
      Walk walk;
      walk.start = 110;
      walk.points = {{-960.0f, 199.1f, 168.0f}, {-952.0f, 199.1f, 166.0f}};
      // "actor-walk-keys": and a run keyed 90 frames into it.
      if (state == "actor-walk-keys" || state == "actor-walk-death") walk.gait_keys = {{90, Gait::Run}};
      placed->walks.push_back(walk);
      if (state == "actor-walk-death") {
        Clip death;
        death.start = 290;
        death.length = 85;
        death.label = "Animations/Deaths/A_3P_Stand_Death_Right_Explosion_02";
        placed->clips.push_back(death);
      }
      doc->SetPlayhead(200);   // 90 frames into it
    }
    doc->Select(selected);
    doc->EndGesture();
    host->MarksChanged();
    host->view_.position[0] = -963.0f;
    host->view_.position[1] = 200.9f;
    host->view_.position[2] = 177.0f;
    host->view_.yaw = 0.15f;
    host->view_.pitch = -0.12f;
    host->view_.roll = 0.0f;
  }
  if (state == "actor" || state == "actor-empty" || state == "actor-mark" || state == "actor-walk" || state == "actor-walk-keys" || state == "actor-walk-death") editor->ShowPage(ui::DirectorUi::Page::Actor);
  // Cameras that work with an actor (core/camera_rig.h), on the Camera page: Actor 1 on a mark ahead of
  // Camera 1's keys, Actor 2 without one. "camera-watch", "camera-follow", "camera-eyes": Camera 1 works
  // with Actor 1 so. "camera-rig-own": the actors are there, the camera is its own. "camera-rig-empty":
  // no actors in the film, the section dimmed.
  if (state.rfind("camera-", 0) == 0 && state != "camera-rig-empty") {
    const int camera = doc->selected_id();
    const int first = doc->AddItem(ItemKind::Actor, "Actor 1");
    host->GiveSoldier(first, 0x1001);
    const int second = doc->AddItem(ItemKind::Actor, "Actor 2");
    host->GiveSoldier(second, 0x1002);
    Item* placed = doc->EditItem(first, "Place actor");
    placed->position[0] = 6.0f;
    placed->position[1] = 0.0f;
    placed->position[2] = -12.0f;
    placed->marked = true;
    placed->faced = true;
    placed->heading = 20.0f;
    doc->Select(camera);
    doc->EndGesture();
    host->MarksChanged();
    const CameraRig rig = state == "camera-watch"    ? CameraRig::Watch
                          : state == "camera-follow" ? CameraRig::Follow
                          : state == "camera-eyes"   ? CameraRig::Eyes
                                                     : CameraRig::Own;
    PlanSource source;
    source.fps = doc->film().fps;
    if (rig != CameraRig::Own) SetCameraRig(doc, camera, rig, first, source);
  }
  if (state.rfind("camera-", 0) == 0) editor->ShowPage(ui::DirectorUi::Page::Camera);
  // "lights": two of the stand-in's lights in the film, the first keyed off and on again, the Light page
  // on it with the playhead where it is off. "light-picking": the Lights' + clicked, the level's lights
  // shown in the picture to pick from.
  if (state == "lights" || state == "light-picking" || state == "lights-empty") host->lights_ = true;
  if (state == "lights" || state == "light-picking") {
    const int selected = doc->selected_id();
    const int first = doc->AddItem(ItemKind::Light, "Light 1", "lab-lights", false);
    Item* lamp = doc->EditItem(first, "Add light", "lab-lights");
    lamp->light = LightKind::Lamp;
    for (int i = 0; i < 3; ++i) lamp->position[i] = host->lab_lights_[0].position[i];
    lamp->keys = {120, 300, 480};
    lamp->switches = {0, 1, 0};
    const int second = doc->AddItem(ItemKind::Light, "Light 2", "lab-lights", false);
    Item* spot = doc->EditItem(second, "Add light", "lab-lights");
    spot->light = LightKind::Spot;
    for (int i = 0; i < 3; ++i) spot->position[i] = host->lab_lights_[2].position[i];
    spot->keys = {60};
    spot->switches = {1};
    doc->EndGesture();
    // An actor as well: the timeline lists cameras, actors and lights in the outliner's order.
    host->GiveSoldier(doc->AddItem(ItemKind::Actor, "Actor 1"), 0x1001);
    doc->EndGesture();
    doc->Select(selected);
    doc->SetPlayhead(200);
    host->view_.position[0] = -963.0f;
    host->view_.position[1] = 200.9f;
    host->view_.position[2] = 177.0f;
    host->view_.yaw = 0.0f;
    host->view_.pitch = 0.08f;
    host->view_.roll = 0.0f;
    editor->RunAction("page-light");
  }
  if (state == "lights-empty") editor->RunAction("page-light");
  // "vehicles": a tank and a helicopter of the stand-in's in the film, the Vehicle page on the tank.
  // "vehicles-apart": the same with the helicopter farther off, the stand-in making soldiers and having
  // its lights. "vehicles-drag-turn": as "vehicles-apart", R switching a drag from moving to turning
  // (Settings > Editor).
  // "vehicle-picker" and "vehicle-picker-helis": the Vehicles' + clicked, on the tanks (the M1 Abrams
  // and its Enemy version chosen) or the helicopters; "vehicle-picker-many": on eleven tanks, the first
  // chosen. "vehicle-placing": a tank carried by the pointer. "vehicle-walk": Actor 1 on his mark, a
  // tank standing to his right ahead of the camera.
  if (state.rfind("vehicle", 0) == 0) {
    host->vehicles_ = true;
    host->view_.position[0] = -963.0f;
    host->view_.position[1] = 200.9f;
    host->view_.position[2] = 177.0f;
    host->view_.yaw = 0.0f;
    host->view_.pitch = -0.10f;
    host->view_.roll = 0.0f;
  }
  if (state == "vehicles" || state == "vehicles-drag-turn" || state == "vehicles-apart") {
    const int selected = doc->selected_id();
    const int first = doc->AddItem(ItemKind::Vehicle, "M1 Abrams", "lab-vehicles", false);
    Item* tank = doc->EditItem(first, "Add vehicle", "lab-vehicles");
    tank->kit = "Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/CombatGround/Vehicle_Abrams_Team_SP";
    tank->detail = "Team";
    tank->position[0] = -961.0f;
    tank->position[1] = 199.1f;
    tank->position[2] = 160.0f;
    tank->heading = 300.0f;
    const int second = doc->AddItem(ItemKind::Vehicle, "UH-60 Black Hawk", "lab-vehicles", false);
    Item* heli = doc->EditItem(second, "Add vehicle", "lab-vehicles");
    heli->kit = "Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/TransportAir/Vehicle_UH60_Enemy_SP";
    heli->detail = "Enemy";
    // Near the tank in "vehicles"; farther off in the others, out of the way of the tank turned any way.
    const bool apart = state != "vehicles";
    heli->position[0] = apart ? -985.0f : -972.0f;
    heli->position[1] = 199.1f;
    heli->position[2] = apart ? 140.0f : 150.0f;
    heli->heading = 30.0f;
    doc->EndGesture();
    doc->Select(selected);
    editor->RunAction("page-vehicle");
  }
  if (state == "vehicles-drag-turn") {
    Settings settings = host->GetSettings();
    settings.turn_follows_mouse = false;
    std::string ignored;
    host->SetSettings(settings, &ignored);
  }
  if (state == "vehicles-apart") {
    host->makes_ = true;
    host->lights_ = true;
  }
  if (state == "vehicle-walk") {
    // Actor 1 six metres ahead of the camera; the tank ten metres ahead and five to the right, its
    // length along the line of sight, clear of him.
    const int selected = doc->selected_id();
    const int actor = doc->AddItem(ItemKind::Actor, "Actor 1");
    host->GiveSoldier(actor, 0x1001);
    Item* placed = doc->EditItem(actor, "Place actor");
    placed->position[0] = -964.0f;
    placed->position[1] = 199.1f;
    placed->position[2] = 171.0f;
    placed->marked = true;
    const int tank_id = doc->AddItem(ItemKind::Vehicle, "M1 Abrams", "lab-vehicles", false);
    Item* tank = doc->EditItem(tank_id, "Add vehicle", "lab-vehicles");
    tank->kit = "Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/CombatGround/Vehicle_Abrams_Team_SP";
    tank->detail = "Team";
    tank->position[0] = -958.0f;
    tank->position[1] = 199.1f;
    tank->position[2] = 167.0f;
    tank->heading = 0.0f;
    doc->EndGesture();
    doc->Select(selected);
    host->MarksChanged();
    editor->ShowPage(ui::DirectorUi::Page::Actor);
  }
  // Vehicles with drives (core/drive.h). "vehicle-drive": an M1 Abrams seventeen metres ahead, its nose
  // away from the camera, with a drive of three points from frame 60 (29 m: too short for it to reach its
  // speed); the playhead at 340, between its first and second points. "vehicle-drive-tool": the same, the
  // drive tool on for it. "vehicle-flight": a UH-60 with a flight of three points twenty metres up, the
  // camera looking a little up. "vehicle-drive-lanes": the tank and a Marauder with two drives, the second
  // 91 m long. "vehicle-drive-clash": the tank's drive runs into a UH-60
  // standing across its way, past Actor 1 on his mark. "vehicle-gun": an M2 gun, which never moves.
  if (state == "vehicle-drive" || state == "vehicle-drive-tool" || state == "vehicle-flight" ||
      state == "vehicle-drive-lanes" || state == "vehicle-drive-clash" || state == "vehicle-reaction" || state == "vehicle-gun" || state == "vehicle-cue") {
    const int selected = doc->selected_id();
    const auto add = [&](const char* name, const char* path, float x, float z, float heading) {
      const int id = doc->AddItem(ItemKind::Vehicle, name, "lab-vehicles", false);
      Item* item = doc->EditItem(id, "Add vehicle", "lab-vehicles");
      item->kit = std::string("Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/") + path;
      VehicleKind kind;
      if (ParseVehicleKind(item->kit, &kind)) item->detail = kind.version;
      item->position[0] = x;
      item->position[1] = 199.1f;
      item->position[2] = z;
      item->heading = heading;
      return id;
    };
    const auto drive = [&](int id, int start, std::vector<WalkPoint> points) {
      Item* item = doc->EditItem(id, "Add vehicle", "lab-vehicles");
      Drive one = NewDrive(DriveTimingOf(item->kit));
      one.start = start;
      one.points = std::move(points);
      item->drives.push_back(std::move(one));
    };
    if (state == "vehicle-drive" || state == "vehicle-drive-tool" || state == "vehicle-drive-lanes" || state == "vehicle-cue") {
      const int tank = add("M1 Abrams", "CombatGround/Vehicle_Abrams_Team_SP", -961.0f, 160.0f, 0.0f);
      drive(tank, 60, {{-961.0f, 199.1f, 150.0f}, {-956.0f, 199.1f, 141.0f}, {-950.0f, 199.1f, 134.0f}});
      // "vehicle-cue": an explosion on its lane (core/vehicle_cue.h), and a second one later.
      if (state == "vehicle-cue") {
        Item* item = doc->EditItem(tank, "Add an explosion", "lab-vehicles");
        item->cues = {{260, VehicleCueKind::Explode}, {420, VehicleCueKind::Explode}};
      }
    }
    if (state == "vehicle-drive-lanes") {
      const int car = add("Marauder", "TransportGround/Vehicle_Marauder_Enemy_SP_LightsOn", -975.0f, 150.0f, 90.0f);
      drive(car, 30, {{-985.0f, 199.1f, 150.0f}, {-990.0f, 199.1f, 140.0f}});
      // Long enough (91 m) that a car gets up to its speed and past it: its bar's end changes how fast it goes.
      drive(car, 400, {{-995.0f, 199.1f, 130.0f}, {-1000.0f, 199.1f, 50.0f}});
    }
    if (state == "vehicle-flight") {
      const int heli = add("UH-60 Black Hawk", "TransportAir/Vehicle_UH60_Enemy_SP", -961.0f, 160.0f, 0.0f);
      drive(heli, 60, {{-961.0f, 219.1f, 135.0f}, {-952.0f, 219.1f, 120.0f}, {-940.0f, 219.1f, 118.0f}});
      host->view_.pitch = 0.10f;
    }
    if (state == "vehicle-drive-clash" || state == "vehicle-reaction") {
      const int tank = add("M1 Abrams", "CombatGround/Vehicle_Abrams_Team_SP", -961.0f, 165.0f, 0.0f);
      drive(tank, 30, {{-961.0f, 199.1f, 150.0f}, {-961.0f, 199.1f, 125.0f}});
      if (state != "vehicle-reaction") add("UH-60 Black Hawk", "TransportAir/Vehicle_UH60_Enemy_SP", -961.0f, 135.0f, 90.0f);
      doc->EndGesture();
      const int actor = doc->AddItem(ItemKind::Actor, "Actor 1");
      host->GiveSoldier(actor, 0x1001);
      Item* placed = doc->EditItem(actor, "Place actor");
      placed->position[0] = -961.0f;
      placed->position[1] = 199.1f;
      placed->position[2] = 154.0f;
      placed->marked = true;
      host->MarksChanged();
      doc->SetPlayhead(0);
    }
    if (state == "vehicle-gun") add("M2 Browning", "Stationary/Vehicle_M2MG_Enemy_SP", -961.0f, 165.0f, 0.0f);
    // The film as long as its drives and two seconds more, as the editor makes it when they are drawn.
    int end = doc->shot().length;
    for (const Item& item : doc->shot().items) {
      if (item.kind == ItemKind::Vehicle) end = std::max(end, DrivesEnd(DriveBlocks(item, std::max(1, doc->film().fps))) + 120);
    }
    if (end > doc->shot().length) doc->EditShot("Add vehicle", "lab-vehicles")->length = end;
    doc->EndGesture();
    doc->Select(selected);
    if (state == "vehicle-drive" || state == "vehicle-drive-tool" || state == "vehicle-cue") doc->SetPlayhead(340);
    editor->RunAction("page-vehicle");
    if (state == "vehicle-drive-tool") editor->RunAction("draw-drive");
  }
  if (state == "vehicle-picker-many") host->more_tanks_ = true;
  if (state == "vehicle-picker" || state == "vehicle-picker-helis" || state == "vehicle-picker-many") {
    editor->RunAction("add-vehicle");
    if (state == "vehicle-picker") editor->ChooseVehicle(0, 4, 1);   // tanks by title: the M1 Abrams, its Enemy version
    if (state == "vehicle-picker-helis") editor->ChooseVehicle(1, 0, 0);
    if (state == "vehicle-picker-many") editor->ChooseVehicle(0, 0, 0);
  }
  // "vehicle-placing": the M1 Abrams chosen; `--script "wait; run place-vehicle; move x,y"` then
  // carries one (the picture is only known once a frame has been drawn).
  if (state == "vehicle-placing") editor->ChooseVehicle(0, 4, 0);
  if (state == "light-picking") editor->RunAction("add-light");
  if (state == "performance" || state == "performing" || state == "performance-timing") {
    // An actor with two performances on its track; in "performing", he plays one; in
    // "performance-timing" the first is picked, and the Actor page shows its timing.
    const int selected = doc->selected_id();
    const int first = doc->AddItem(ItemKind::Actor, "Actor 1");
    host->GiveSoldier(first, 0x1001);
    Item* actor = doc->EditItem(first, "Add performance");
    actor->clips.push_back({90, 96, "AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_01"});
    actor->clips.push_back({260, 190, "AISE_M01_0310_Squad_Run_to_GearUp_Crate_Idle_Dash"});
    doc->Select(selected);
    doc->EndGesture();
    editor->RunAction("page-actor");
    if (state == "performing") host->performing_ = 0x1001;
    if (state == "performance-timing") editor->PickClip(first, 0);
  }
  // "actor-cast": Actor 1 played by a new soldier of a kind (Enemy Assault), on a mark in front of the
  // camera with two performances; Actor 2, a soldier of the level, beside him; the stand-in makes
  // soldiers, and the Actor page shows Actor 1. "actor-menu": and his own menu open in the middle of
  // the picture (ApplyLater; a right click on him opens it where it was). "actor-time": Move in time
  // open for him. "keep-pose": his first performance picked, the playhead in it, Keep a pose open.
  // "browser-shelf" and "browser-poses": the person's shelf (core/pose_shelf.h) with starred and recent
  // clips, one starred clip this level has not, and three poses: of a clip, of a level's cue, and of
  // the door's clip the level has not loaded (greyed, with why); the browser open on Favourites or Poses.
  const bool cast = state == "actor-cast" || state == "actor-menu" || state == "actor-time" || state == "keep-pose" ||
                    state == "browser-shelf" || state == "browser-poses";
  if (cast) {
    host->makes_ = true;
    const int selected = doc->selected_id();
    const int first = doc->AddItem(ItemKind::Actor, "Actor 1");
    const int second = doc->AddItem(ItemKind::Actor, "Actor 2");
    host->GiveSoldier(second, 0x1002);
    Item* aside = doc->EditItem(second, "Place actor");   // to the right of the picture, clear of Actor 1
    aside->position[0] = -961.2f;
    aside->position[1] = 199.1f;
    aside->position[2] = 172.0f;
    aside->marked = true;
    Item* placed = doc->EditItem(first, "Place actor");
    placed->position[0] = -964.0f;
    placed->position[1] = 199.1f;
    placed->position[2] = 171.0f;
    placed->marked = true;
    placed->kit = "Game/GlacierSP/Kits/Enemies/Assault/PDAISC_Enemy_Assault_SP_Build_Random";
    placed->clips.push_back({90, 96, "AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_01"});
    placed->clips.push_back({260, 190, "AISE_M01_0310_Squad_Run_to_GearUp_Crate_Idle_Dash"});
    host->GiveSoldier(first, host->MadeNow(0, placed->position));
    doc->Select(selected);
    doc->EndGesture();
    host->MarksChanged();
    host->view_.position[0] = -963.0f;
    host->view_.position[1] = 200.9f;
    host->view_.position[2] = 177.0f;
    host->view_.yaw = 0.15f;
    host->view_.pitch = -0.12f;
    host->view_.roll = 0.0f;
    editor->ShowPage(ui::DirectorUi::Page::Actor);
    if (state == "actor-time") editor->OpenActorTime(first);
    if (state == "keep-pose") {
      doc->SetPlayhead(120);
      editor->PickClip(first, 0);
      editor->OpenKeepPose();
    }
    if (state == "browser-shelf" || state == "browser-poses") {
      const std::string assets = "Animations/Glacier/Assets/";
      Settings settings = host->GetSettings();
      settings.shelf.favourites = {assets + "3P/Traversal/Vault/A_3P_Vault_High_01", assets + "3P/Gestures/A_3P_Gesture_Wave_01",
                                   assets + "3P/Gestures/A_3P_Gesture_Salute_01"};
      settings.shelf.recent = {assets + "3P/Gestures/A_3P_Gesture_Point_01", assets + "3P/Traversal/Vault/A_3P_Vault_Low_01",
                               assets + "3P/Idle/A_3P_Stand_Idle_01"};
      settings.shelf.poses = {{"Kneel and watch", assets + "3P/Idle/A_3P_Crouch_Idle_01", 30},
                              {"Braced", "AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Front_01", 45},
                              {"Door half open", assets + "Props/Door/A_Door_Open_Push_01", 20}};
      std::string ignored;
      host->SetSettings(settings, &ignored);
      editor->OpenBrowser();
      editor->ShowShelf(state == "browser-poses" ? 2 : 0);
    }
  }
  // "makes": the host makes soldiers, as the game does, and nothing is open yet. "makes-busy": it
  // is busy with soldiers of its own for the first frames, as the game is while it takes one away.
  if (state == "makes" || state == "makes-busy") host->makes_ = true;
  if (state == "makes-busy") host->busy_other_ = 8;
  if (state == "catalog" || state == "catalog-second" || state == "catalog-cast" || state == "catalog-preview") {
    host->makes_ = true;
    if (state == "catalog-cast") {
      // A film with three actors of two kinds already, and one kind the level cannot make just now:
      // the numbers in the cards' corners and the dimmed card.
      const int selected = doc->selected_id();
      const char* kits[] = {"Game/GlacierSP/Kits/Enemies/Assault/PDAISC_Enemy_Assault_SP_Build_Random",
                            "Game/GlacierSP/Kits/Enemies/Assault/PDAISC_Enemy_Assault_SP_Build_Random",
                            "Test/TestData/SP/Kits/PDAISC_Squad_Recon_Testrange"};
      for (int i = 0; i < 3; ++i) {
        const int actor = doc->AddItem(ItemKind::Actor, "Actor " + std::to_string(i + 1));
        doc->EditItem(actor, "Add actor")->kit = kits[i];
        host->GiveSoldier(actor, 0x1001 + static_cast<uint64_t>(i));
      }
      doc->Select(selected);
      doc->EndGesture();
      host->busy_kind_ = 11;
    }
    if (state == "catalog-preview") {
      // The one chosen is shown in the picture, as the eye of the catalog switches it.
      Settings settings = host->GetSettings();
      settings.catalog_preview = true;
      std::string ignored;
      host->SetSettings(settings, &ignored);
    }
    editor->RunAction("add-actor");
    if (state == "catalog-second") editor->RunAction("catalog-next");
  }
  if (state == "video") {
    host->video_.can = true;
    host->video_.busy = true;
    host->video_.frame = 212;
    host->video_.frames = 541;
  }
  if (state == "browser") {
    editor->ShowPage(ui::DirectorUi::Page::Actor);
    editor->OpenBrowser("3P/Traversal", host->ClipEndingIn("A_3P_Vault_High_01"));
  }
  if (state == "browser-all") {
    editor->ShowPage(ui::DirectorUi::Page::Actor);
    editor->OpenBrowser();
  }
  if (state == "browser-actor") {
    // An actor in the film, the browser open on a folder of clips that fit him, one chosen.
    const int selected = doc->selected_id();
    host->GiveSoldier(doc->AddItem(ItemKind::Actor, "Actor 1"), 0x1001);
    doc->Select(selected);
    doc->EndGesture();
    editor->ShowPage(ui::DirectorUi::Page::Actor);
    editor->OpenBrowser("3P/Traversal", host->ClipEndingIn("A_3P_Vault_High_01"));
  }
  if (state == "look-dof") {
    // Depth of field switched on and its window open beside the page, as from its row's button.
    editor->ShowPage(ui::DirectorUi::Page::Look);
    host->Set(ui::Knob::LookDof, 1.0f);
    editor->OpenSettings(ui::Knob::LookDof);
  }
  // The "-opening" states: the page their window is opened from. OpenLate opens the window.
  if (state == "look-dof-opening") {
    editor->ShowPage(ui::DirectorUi::Page::Look);
    host->Set(ui::Knob::LookDof, 1.0f);
  }
  if (state == "browser-opening") editor->ShowPage(ui::DirectorUi::Page::Actor);
  if (state == "look-settings") {
    // Two effects' windows open at once; bloom's was opened last, so it is in front.
    editor->ShowPage(ui::DirectorUi::Page::Look);
    host->Set(ui::Knob::LookExposureFixed, 1.0f);
    editor->OpenSettings(ui::Knob::LookExposureFixed);
    editor->OpenSettings(ui::Knob::LookBloom);
  }
  if (state == "look-grain") {
    // Film grain's window, its amount, size and colour set by hand.
    editor->ShowPage(ui::DirectorUi::Page::Look);
    host->Set(ui::Knob::LookGrainAmount, 6.0f);
    host->Set(ui::Knob::LookGrainSize, 1.5f);
    host->Set(ui::Knob::LookGrainSaturation, 40.0f);
    host->Set(ui::Knob::LookGrainHue, 200.0f);
    editor->OpenSettings(ui::Knob::LookGrain);
  }
  if (state == "frozen") {
    editor->ShowPage(ui::DirectorUi::Page::World);
    host->Set(ui::Knob::WorldFrozen, 1.0f);
  }
  if (state == "window-full") {
    // Full screen: the button between minimise and close takes the picture back into its window.
    host->window_ = true;
    host->window_now_.full_screen = true;
  }
  if (state == "window" || state == "window-resizing") {
    // In the game: the editor is the window, with its own buttons; the second state shows a
    // corner being dragged to 1600 x 900.
    host->window_ = true;
    if (state == "window-resizing") {
      host->window_now_.resizing = true;
      host->window_now_.resize_width = 1600;
      host->window_now_.resize_height = 900;
    }
  }
  if (state == "playing") {
    doc->SetPlayhead(60);
    doc->Play();
  }
  if (state == "palette") editor->OpenPalette("key");
  if (state == "shortcuts") editor->ShowShortcuts(true);
  if (state == "settings" || state == "settings-capture" || state == "settings-changed") {
    if (state == "settings-changed") {
      // P pauses in place of N, and F5 plays the cinematic as well as F3.
      Settings settings = host->GetSettings();
      bf6d::Chord pause;
      pause.key = 'P';
      settings.keys.Set("pause", 0, pause);
      bf6d::Chord play;
      play.key = 0x74;
      settings.keys.Set("cinematic", 1, play);
      std::string ignored;
      host->SetSettings(settings, &ignored);
    }
    editor->OpenSettingsWindow(ui::DirectorUi::SettingsPage::Keys);
    if (state == "settings-capture") editor->CaptureKey("pause", 0);
  }
  if (state == "settings-editor") editor->OpenSettingsWindow(ui::DirectorUi::SettingsPage::Editor);
  if (state == "save-as") editor->RunAction("save-film-as");   // its Save button is in the accent
  // The camera's label switched off from the View menu before the editor's first frame, as an
  // action asked for by command runs: the settings it changes start from the host's, so an
  // accent given with --accent stays.
  if (state == "label-off") editor->RunAction("camera-label");
  if (state == "clean") editor->panels().clean = true;
  if (state == "collapsed") {
    editor->panels().left = false;
    editor->panels().right = false;
    editor->panels().timeline = false;
  }
  if (state == "toast") {
    doc->SetPlayhead(150);
    editor->RunAction("unkey");
  }
}

// After the editor's first frame, which measured where the picture is: "actor-menu" opens the
// actor's own menu in the middle of it.
void ApplyLater(const std::string& state, ui::DirectorUi* editor) {
  if (state == "actor-menu") editor->RunAction("actor-menu");
}

// The "-opening" states open their window one frame before the shot, which catches it as it pops
// out: depth of field's settings, the animation browser, Settings. False for any other state.
bool OpenLate(const std::string& state, LabHost* host, ui::DirectorUi* editor) {
  if (state == "look-dof-opening") {
    editor->OpenSettings(ui::Knob::LookDof);
  } else if (state == "browser-opening") {
    editor->OpenBrowser("3P/Traversal", host->ClipEndingIn("A_3P_Vault_High_01"));
  } else if (state == "settings-opening") {
    editor->OpenSettingsWindow(ui::DirectorUi::SettingsPage::Keys);
  } else {
    return false;
  }
  return true;
}

// The pointer's shape the editor asked for in its last frame, by the names the plugin's `ui state`
// gives them (plugin/native_cursor.cpp).
const char* CursorName(ImGuiMouseCursor cursor) {
  switch (cursor) {
    case ImGuiMouseCursor_None: return "none";
    case ImGuiMouseCursor_Arrow: return "arrow";
    case ImGuiMouseCursor_TextInput: return "text";
    case ImGuiMouseCursor_ResizeAll: return "move";
    case ImGuiMouseCursor_ResizeNS: return "resize-ns";
    case ImGuiMouseCursor_ResizeEW: return "resize-ew";
    case ImGuiMouseCursor_ResizeNESW: return "resize-nesw";
    case ImGuiMouseCursor_ResizeNWSE: return "resize-nwse";
    case ImGuiMouseCursor_Hand: return "hand";
    case ImGuiMouseCursor_NotAllowed: return "not-allowed";
    default: return "other";
  }
}

bool ParseOptions(int argc, wchar_t** argv, Options* options) {
  for (int i = 1; i < argc; ++i) {
    const std::wstring arg = argv[i];
    const bool has_value = i + 1 < argc;
    if (arg == L"--shot" && has_value) {
      options->shot = argv[++i];
    } else if (arg == L"--backdrop" && has_value) {
      options->backdrop = argv[++i];
    } else if (arg == L"--state" && has_value) {
      options->state.clear();
      for (const wchar_t c : std::wstring(argv[++i])) options->state.push_back(c < 128 ? static_cast<char>(c) : '?');
    } else if (arg == L"--size" && has_value) {
      if (swscanf_s(argv[++i], L"%dx%d", &options->width, &options->height) != 2) return false;
    } else if (arg == L"--scale" && has_value) {
      options->scale = static_cast<float>(_wtof(argv[++i]));
    } else if (arg == L"--dpi" && has_value) {
      const int dpi = _wtoi(argv[++i]);
      if (dpi < 48 || dpi > 480) return false;
      options->dpi = static_cast<unsigned>(dpi);
    } else if (arg == L"--hover" && has_value) {
      if (swscanf_s(argv[++i], L"%f,%f", &options->hover_x, &options->hover_y) != 2) return false;
      options->hover = true;
    } else if (arg == L"--click" && has_value) {
      if (swscanf_s(argv[++i], L"%f,%f", &options->click_x, &options->click_y) != 2) return false;
      options->click = true;
    } else if (arg == L"--script" && has_value) {
      // Steps apart by ';', each without the blanks around it.
      std::string step;
      const auto end_step = [&] {
        const size_t first = step.find_first_not_of(' ');
        const size_t last = step.find_last_not_of(' ');
        if (first != std::string::npos) options->script.push_back(step.substr(first, last - first + 1));
        step.clear();
      };
      for (const wchar_t c : std::wstring(argv[++i])) {
        if (c == L';') {
          end_step();
        } else {
          step.push_back(c < 128 ? static_cast<char>(c) : '?');
        }
      }
      end_step();
    } else if (arg == L"--accent" && has_value) {
      std::string text;
      for (const wchar_t c : std::wstring(argv[++i])) text.push_back(c < 128 ? static_cast<char>(c) : '?');
      if (!ParseAccent(text, &options->accent)) return false;
      options->accent_given = true;
    } else {
      return false;
    }
  }
  return options->width >= 320 && options->height >= 240 && options->width <= 8192 && options->height <= 8192;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  Options options;
  if (!ParseOptions(argc, argv, &options)) {
    std::fprintf(stderr,
                 "usage: bf6-ui-lab [--shot out.png] [--size WxH] [--scale S] [--dpi 96|120|144|...] [--state name]\n"
                 "                  [--backdrop picture.png] [--hover x,y] [--click x,y]\n"
                 "                  [--script \"move x,y; down; up; wheel n; ctrl on|off; shift on|off; type <text>;\n"
                 "                             rdown; rup; run <action>; wait; scale n; key <letter or delete>;\n"
                 "                             and the keys enter esc left right arrow-up arrow-down, each\n"
                 "                             key let go of with ' up' after its name\"]\n"
                 "                  [--accent RRGGBB or a name: amber lime cyan blue violet pink]\n"
                 "states: camera onkey eased update look look-dof look-settings look-grain world world-level\n"
                 "        world-level-stay world-level-refused actor browser browser-all browser-actor\n"
                 "        frozen window window-full window-resizing playing palette shortcuts clean collapsed empty toast\n"
                 "        settings settings-editor save-as label-off\n"
                 "        makes makes-busy catalog catalog-second catalog-cast catalog-preview\n"
                 "        actor-cast actor-menu actor-time keep-pose browser-shelf browser-poses\n"
                 "        look-dof-opening browser-opening settings-opening\n"
                 "        camera-watch camera-follow camera-eyes camera-rig-own camera-rig-empty\n");
    return 2;
  }
  const bool offscreen = !options.shot.empty();
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;

  WNDCLASSEXW cls{};
  cls.cbSize = sizeof(cls);
  cls.style = CS_CLASSDC;
  cls.lpfnWndProc = WindowProc;
  cls.hInstance = GetModuleHandleW(nullptr);
  cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  cls.lpszClassName = L"Bf6DirectorUiLab";
  RegisterClassExW(&cls);
  RECT frame{0, 0, 1600, 900};
  AdjustWindowRect(&frame, WS_OVERLAPPEDWINDOW, FALSE);
  const HWND hwnd = CreateWindowExW(0, cls.lpszClassName, L"BF6 Director UI lab", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                                    CW_USEDEFAULT, frame.right - frame.left, frame.bottom - frame.top, nullptr, nullptr,
                                    cls.hInstance, nullptr);
  if (!hwnd) return 1;

  if (!CreateDevice(hwnd, options.width, options.height, offscreen) || !CreatePicture(options)) {
    std::fprintf(stderr, "cannot create the Direct3D 11 device\n");
    return 1;
  }
  CreatePortraits();
  CreateVehiclePreviews();

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;   // the lab keeps no window state
  ImGui_ImplWin32_Init(hwnd);
  ImGui_ImplDX11_Init(g_gpu.device, g_gpu.context);
  if (offscreen) {
    // A script's Ctrl+C in a text field copies to a clipboard of the lab's own, never the person's.
    static std::string clipboard;
    io.SetClipboardTextFn = [](void*, const char* text) { clipboard = text ? text : ""; };
    io.GetClipboardTextFn = [](void*) { return clipboard.c_str(); };
  }

  Document document(GameFilm());
  LabHost host;
  host.film_ = &document;
  if (options.accent_given) {
    // As if chosen in Settings > Editor before the lab started.
    Settings settings = host.GetSettings();
    settings.accent = options.accent;
    std::string ignored;
    host.SetSettings(settings, &ignored);
  }
  ui::DirectorUi editor(&document, &host);

  float scale = 0;
  ui::Fonts fonts;
  const auto set_scale = [&](float wanted) {
    if (wanted == scale) return;
    scale = wanted;
    ImGui_ImplDX11_InvalidateDeviceObjects();
    io.Fonts->Clear();
    fonts = ui::LoadFonts(io, scale);
    editor.SetFonts(fonts);
    ui::ApplyStyle(scale);
  };

  const auto draw = [&](float width, float height, float dt) {
    ui::FrameInput input;
    input.width = width;
    input.height = height;
    input.scale = scale;
    input.dt = dt;
    input.picture = static_cast<ImTextureID>(g_gpu.picture);
    // The game's frame has the shape of the game's window, so the stand-in takes the lab
    // window's: its middle, cut to that shape, never stretched.
    const float window_aspect = height > 0 ? width / height : 16.0f / 9.0f;
    input.picture_aspect = window_aspect;
    if (g_gpu.picture_aspect > window_aspect) {
      const float keep = window_aspect / g_gpu.picture_aspect;
      input.picture_uv0.x = (1.0f - keep) * 0.5f;
      input.picture_uv1.x = 1.0f - input.picture_uv0.x;
    } else if (g_gpu.picture_aspect > 0) {
      const float keep = g_gpu.picture_aspect / window_aspect;
      input.picture_uv0.y = (1.0f - keep) * 0.5f;
      input.picture_uv1.y = 1.0f - input.picture_uv0.y;
    }
    input.portraits = static_cast<ImTextureID>(g_gpu.portraits);
    input.vehicle_previews = static_cast<ImTextureID>(g_gpu.vehicle_previews);
    input.connected = false;
    input.link = "Stand-in picture, not the game";
    host.Tick();
    if (options.state == "recording") {
      // Record mode as the game shows it: the picture, and only the take's timer over it.
      ImGui::GetBackgroundDrawList()->AddImage(input.picture, ImVec2(0, 0), ImVec2(width, height), input.picture_uv0,
                                               input.picture_uv1);
      // The key that ends it, as Settings > Keys has it.
      ui::DrawRecordBadge(fonts, width, height, scale, 12.4, bf6d::ChordText(host.GetSettings().keys.Get("record")));
    } else {
      editor.Frame(input);
    }
    if (host.TakeFly()) editor.panels().clean = !editor.panels().clean;
    ImGui::Render();
    const float clear[4] = {0.047f, 0.047f, 0.047f, 1.0f};
    g_gpu.context->OMSetRenderTargets(1, &g_gpu.target, nullptr);
    g_gpu.context->ClearRenderTargetView(g_gpu.target, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
  };

  if (offscreen) {
    const float width = static_cast<float>(options.width);
    const float height = static_cast<float>(options.height);
    set_scale(options.scale > 0 ? options.scale : EditorScaleFor(options.dpi, host.interface_size(), width, height));
    ApplyState(options.state, &document, &host, &editor);
    // A few frames: scroll regions and popups take one to measure themselves. A script takes two
    // to begin with, one for each of its steps and three to come to rest.
    const bool scripted = !options.script.empty();
    constexpr int kWarmUp = 2;
    const int frames = scripted ? kWarmUp + static_cast<int>(options.script.size()) + 3 : 6;
    bool opened_late = false;
    bool script_failed = false;
    float next_scale = 0;   // a script's "scale": the editor's size from the frame after it on
    for (int i = 0; i < frames; ++i) {
      if (next_scale > 0) set_scale(next_scale);
      next_scale = 0;
      ImGui_ImplDX11_NewFrame();
      ImGui_ImplWin32_NewFrame();
      io.DisplaySize = ImVec2(width, height);
      // Long enough for a hovered control to show its tooltip; a script's steps are 50 ms apart,
      // so that two clicks of it are a double click.
      io.DeltaTime = scripted ? 0.05f : 0.1f;
      if (options.hover) io.AddMousePosEvent(options.hover_x, options.hover_y);
      if (options.click) {
        // Down in one frame and up in the next: a button acts on the release.
        io.AddMousePosEvent(options.click_x, options.click_y);
        if (i == 1) io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        if (i == 2) io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
      }
      std::string run;
      if (scripted && i >= kWarmUp && i < kWarmUp + static_cast<int>(options.script.size())) {
        const std::string& step = options.script[static_cast<size_t>(i - kWarmUp)];
        float x = 0, y = 0;
        if (sscanf_s(step.c_str(), "move %f,%f", &x, &y) == 2) {
          io.AddMousePosEvent(x, y);
        } else if (step == "down" || step == "up") {
          io.AddMouseButtonEvent(ImGuiMouseButton_Left, step == "down");
        } else if (step == "rdown" || step == "rup") {
          io.AddMouseButtonEvent(ImGuiMouseButton_Right, step == "rdown");
        } else if (step == "ctrl on" || step == "ctrl off") {
          io.AddKeyEvent(ImGuiKey_ModCtrl, step == "ctrl on");
        } else if (step == "shift on" || step == "shift off") {
          io.AddKeyEvent(ImGuiKey_ModShift, step == "shift on");
        } else if (step == "alt on" || step == "alt off") {
          io.AddKeyEvent(ImGuiKey_ModAlt, step == "alt on");
        } else if (step.rfind("run ", 0) == 0) {
          run = step.substr(4);
        } else if (step.rfind("type ", 0) == 0) {
          io.AddInputCharactersUTF8(step.c_str() + 5);
        } else if (step == "enter" || step == "enter up") {
          io.AddKeyEvent(ImGuiKey_Enter, step == "enter");
        } else if (step == "esc" || step == "esc up") {
          io.AddKeyEvent(ImGuiKey_Escape, step == "esc");
        } else if (step == "left" || step == "left up") {
          io.AddKeyEvent(ImGuiKey_LeftArrow, step == "left");
        } else if (step == "right" || step == "right up") {
          io.AddKeyEvent(ImGuiKey_RightArrow, step == "right");
        } else if (step == "arrow-up" || step == "arrow-up up") {
          io.AddKeyEvent(ImGuiKey_UpArrow, step == "arrow-up");
        } else if (step == "arrow-down" || step == "arrow-down up") {
          io.AddKeyEvent(ImGuiKey_DownArrow, step == "arrow-down");
        } else if (step.rfind("key ", 0) == 0) {
          // A key by its letter, delete or backspace: pressed, and let go of with " up" after it
          // ("key d", "key d up"); with "ctrl on" before it, Ctrl+D.
          std::string name = step.substr(4);
          const bool up = name.size() > 3 && name.compare(name.size() - 3, 3, " up") == 0;
          if (up) name.resize(name.size() - 3);
          ImGuiKey key = ImGuiKey_None;
          if (name.size() == 1 && name[0] >= 'a' && name[0] <= 'z') key = static_cast<ImGuiKey>(ImGuiKey_A + (name[0] - 'a'));
          if (name == "delete") key = ImGuiKey_Delete;
          if (name == "backspace") key = ImGuiKey_Backspace;
          if (key == ImGuiKey_None) {
            std::fprintf(stderr, "not a key of a script: %s\n", step.c_str());
            script_failed = true;
          } else {
            io.AddKeyEvent(key, !up);
          }
        } else if (sscanf_s(step.c_str(), "wheel %f", &x) == 1) {
          io.AddMouseWheelEvent(0, x);
        } else if (sscanf_s(step.c_str(), "scale %f", &x) == 1 && x >= 0.5f && x <= 2.5f) {
          next_scale = x;
        } else if (step != "wait") {
          std::fprintf(stderr, "not a step of a script: %s\n", step.c_str());
          script_failed = true;
        }
      }
      ImGui::NewFrame();
      // An action of the editor, as its key or its menu runs it.
      if (!run.empty() && !editor.RunAction(run)) {
        std::fprintf(stderr, "not an action of the editor: %s\n", run.c_str());
        script_failed = true;
      }
      if (i == 1) ApplyLater(options.state, &editor);
      // "page-change": the Look page is chosen one frame before the shot and caught on its way
      // in, 60 ms later: the page fading up and the tab's raised face between the two tabs.
      const bool page_change = options.state == "page-change";
      if (page_change && i == 4) editor.ShowPage(ui::DirectorUi::Page::Look);
      // The "-opening" states: the window opens one frame before the shot and is caught 30 ms
      // later, a sixth of the way through its opening: smaller and faint, growing.
      if (i == 4) opened_late = OpenLate(options.state, &host, &editor);
      // Half a second once, so that what moves has come to rest in the shot: at the end of a script.
      const float settle = scripted ? (i == frames - 1 ? 0.5f : 0.0f) : i == 3 ? 0.5f : 0.0f;
      draw(width, height, (page_change && i == 5) ? 0.06f : (opened_late && i == 5) ? 0.03f : settle);
    }
    if (script_failed) return 2;
    D3D11_TEXTURE2D_DESC desc{};
    g_gpu.offscreen->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* staging = nullptr;
    int result = 1;
    if (SUCCEEDED(g_gpu.device->CreateTexture2D(&desc, nullptr, &staging))) {
      g_gpu.context->CopyResource(staging, g_gpu.offscreen);
      D3D11_MAPPED_SUBRESOURCE mapped{};
      if (SUCCEEDED(g_gpu.context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
        std::vector<uint8_t> bgra(static_cast<size_t>(options.width) * options.height * 4);
        for (int y = 0; y < options.height; ++y) {
          const uint8_t* source = static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch;
          uint8_t* target = &bgra[static_cast<size_t>(y) * options.width * 4];
          for (int x = 0; x < options.width; ++x) {
            target[x * 4 + 0] = source[x * 4 + 2];
            target[x * 4 + 1] = source[x * 4 + 1];
            target[x * 4 + 2] = source[x * 4 + 0];
            target[x * 4 + 3] = 255;
          }
        }
        g_gpu.context->Unmap(staging, 0);
        if (SavePng(options.shot, bgra.data(), options.width, options.height, options.width * 4)) {
          // The settings as the host holds them after the shot, as the plugin's file would.
          const Settings kept = host.GetSettings();
          // The film as the shot left it: where the playhead is, the keys of the camera in use
          // with how each is come to, and which of them are picked.
          std::string keys, eases, picked;
          // And the actor it works with (core/camera_rig.h): how, whom, and how many of its keys are
          // marked with where he was.
          std::string rig = "own";
          int subject = 0;
          int anchored = 0;
          if (const Item* camera = document.selected(); camera && camera->kind == ItemKind::Camera) {
            for (size_t k = 0; k < camera->keys.size(); ++k) {
              keys += (k ? "," : "") + std::to_string(camera->keys[k]);
              const KeyEase ease = k < camera->views.size() ? camera->views[k].ease : KeyEase::Smooth;
              eases += std::string(k ? "," : "") + "\"" + KeyEaseName(ease) + "\"";
            }
            rig = CameraRigName(camera->rig);
            subject = camera->subject;
            for (const CameraView& view : camera->views) anchored += view.anchored ? 1 : 0;
          }
          for (size_t k = 0; k < editor.key_picks().frames.size(); ++k) {
            picked += (k ? "," : "") + std::to_string(editor.key_picks().frames[k]);
          }
          // And its actors, with what the editor and the stand-in for the game are doing about a
          // new one: the catalog, the booth, the soldiers made, what an undo and a redo would do.
          const auto flag = [](bool on) { return on ? "true" : "false"; };
          // Where things stood in the last frame, as x, y, width and height in pixels.
          const auto place = [](const Rect& r) {
            char text[96];
            std::snprintf(text, sizeof text, "[%.1f,%.1f,%.1f,%.1f]", static_cast<double>(r.x), static_cast<double>(r.y),
                          static_cast<double>(r.w), static_cast<double>(r.h));
            return std::string(text);
          };
          // The panels as the last frame laid them out, the sizes the person's drags kept (in units,
          // 0 for the layout's own), the DPI the scale came from and the pointer's shape.
          const Layout& laid = editor.layout();
          char sizes[96];
          std::snprintf(sizes, sizeof sizes, "[%.0f,%.0f,%.0f]", static_cast<double>(kept.panels.left),
                        static_cast<double>(kept.panels.right), static_cast<double>(kept.panels.timeline));
          const std::string panels = ",\"dpi\":" + std::to_string(options.dpi) + ",\"panel_sizes\":" + sizes +
                                     ",\"outliner_at\":" + place(laid.left) + ",\"properties_at\":" + place(laid.right) +
                                     ",\"timeline_at\":" + place(laid.timeline) + ",\"picture_at\":" + place(laid.picture) +
                                     ",\"top_at\":" + place(laid.top) + ",\"cursor\":\"" + CursorName(ImGui::GetMouseCursor()) +
                                     "\"";
          std::printf("{\"ok\":true,\"width\":%d,\"height\":%d,\"scale\":%.2f,\"state\":\"%s\",\"accent\":\"%s\","
                      "\"camera_label\":%s,\"interface_size\":%.2f,\"playhead\":%d,\"length\":%d,\"playing\":%s,\"cinematic\":%s,\"frozen\":%s,"
                      "\"keys\":[%s],\"eases\":[%s],\"picked\":[%s],\"can_undo\":%s,\"can_redo\":%s,"
                      "\"undo\":\"%s\",\"redo\":\"%s\",\"actors\":[%s],\"placing\":%s,\"catalog\":%s,\"chosen\":%d,"
                      "\"catalog_at\":%s,\"cards_at\":%s,\"chosen_at\":%s,\"status_at\":%s,"
                      "\"booth\":%s,\"made\":%d,\"catalog_preview\":%s,"
                      "\"clear_at\":%s,\"clears\":%d,\"level_soldiers\":%d,\"calm\":%s,\"monitor_at\":%s,\"said\":\"%s\",\"played\":\"%s\","
                      "\"clip_speed_at\":%s,\"clip_reverse_at\":%s,\"clip_in_at\":%s,\"clip_hold_at\":%s,\"clip_fit_at\":%s,"
                      "\"record_take_at\":%s,\"took_for\":%d,\"recorded\":%s,"
                      "\"perform_at\":%s,\"cues_at\":%s,\"perform_open\":%s,"
                      "\"vehicles\":[%s],\"shown_vehicle\":%d,\"vehicle_following\":%s,\"placing_vehicle\":%d,"
                      "\"vehicle_picker\":%s,\"vehicle_model\":%d,\"vehicle_models_at\":%s,\"vehicle_models_scroll\":%.1f,"
                      "\"rig\":\"%s\",\"subject\":%d,\"anchored\":%d,\"rig_mode_at\":%s,\"rig_actor_at\":%s,"
                      "\"rig_list_at\":%s%s,",
                      options.width, options.height, static_cast<double>(scale), options.state.c_str(),
                      AccentText(kept.accent).c_str(), kept.camera_label ? "true" : "false",
                      static_cast<double>(kept.interface_size), document.playhead(), document.shot().length,
                      flag(document.playing()), flag(document.cinematic()), flag(host.Get(ui::Knob::WorldFrozen) > 0.5f),
                      keys.c_str(), eases.c_str(), picked.c_str(), flag(document.CanUndo()), flag(document.CanRedo()),
                      document.UndoLabel().c_str(), document.RedoLabel().c_str(), host.ActorsJson().c_str(),
                      flag(editor.placing()), flag(editor.catalog_open()), editor.catalog_index(),
                      place(editor.catalog_rect()).c_str(), place(editor.catalog_cards()).c_str(),
                      place(editor.catalog_chosen()).c_str(), place(editor.layout().status).c_str(), flag(host.booth_open_),
                      static_cast<int>(host.made()), flag(kept.catalog_preview),
                      place(editor.clear_button()).c_str(), host.clears_, host.level_soldiers_, flag(host.calm_),
                      place(editor.monitor()).c_str(), protocol::Escape(editor.last_notice()).c_str(),
                      protocol::Escape(host.played_clip_).c_str(), place(editor.clip_timing().speed).c_str(),
                      place(editor.clip_timing().reverse).c_str(), place(editor.clip_timing().in).c_str(),
                      place(editor.clip_timing().hold).c_str(), place(editor.clip_timing().fit).c_str(),
                      place(editor.record_take_button()).c_str(), host.took_for_, flag(host.Recorded()),
                      place(editor.perform_title()).c_str(), place(editor.cue_list()).c_str(), flag(kept.perform_open),
                      host.VehiclesJson(editor).c_str(), editor.shown_vehicle(), flag(editor.vehicle_following()),
                      editor.placing_vehicle(), flag(editor.vehicle_picker_open()), editor.vehicle_model(),
                      place(editor.vehicle_models()).c_str(), static_cast<double>(editor.vehicle_models_scroll()),
                      rig.c_str(), subject, anchored, place(editor.rig_mode_well()).c_str(),
                      place(editor.rig_actor_box()).c_str(), place(editor.rig_actor_list()).c_str(), panels.c_str());
          // The actor's own menu and its small windows, the performances copied and the run picked, the
          // shelf as the settings keep it, and where the controls named in DirectorUi::boxes stood.
          const auto strings = [](const std::vector<std::string>& list) {
            std::string out;
            for (const std::string& one : list) out += (out.empty() ? "\"" : ",\"") + protocol::Escape(one) + "\"";
            return "[" + out + "]";
          };
          std::string poses;
          for (const Pose& pose : kept.shelf.poses) {
            poses += std::string(poses.empty() ? "" : ",") + "{\"name\":\"" + protocol::Escape(pose.name) + "\",\"clip\":\"" +
                     protocol::Escape(pose.clip) + "\",\"moment\":" + std::to_string(pose.moment) + "}";
          }
          std::string boxes;
          for (const auto& [name, rect] : editor.boxes()) {
            boxes += (boxes.empty() ? "\"" : ",\"") + protocol::Escape(name) + "\":" + place(rect);
          }
          // Where the last press on a vehicle took it on the ground.
          const float* grab = editor.vehicle_grab();
          std::printf("\"vehicle_grab\":[%.3f,%.3f,%.3f],", static_cast<double>(grab[0]), static_cast<double>(grab[1]),
                      static_cast<double>(grab[2]));
          // The drive tool's vehicle (0: off), the drive picked (its vehicle and its index; 0 and -1 for
          // none), and what the bake of the drives says.
          int picked_drive_item = 0, picked_drive = -1;
          if (!editor.PickedDrive(&picked_drive_item, &picked_drive)) {
            picked_drive_item = 0;
            picked_drive = -1;
          }
          std::printf("\"drive_tool\":%d,\"drive_picked\":[%d,%d],%s,", editor.DriveToolItem(), picked_drive_item, picked_drive,
                      host.DriveNotesJson().c_str());
          std::printf("\"actor_menu\":%d,\"actor_menu_at\":%s,\"copied\":%d,\"clip_run\":[%d,%d,%d],\"time_open\":%s,"
                      "\"keep_pose_open\":%s,\"keep_pose_at\":%s,\"shelf\":{\"poses\":[%s],\"favourites\":%s,\"recent\":%s},"
                      "\"shelf_at\":%s,\"first_pose_at\":%s,\"typing\":%s,\"browser_open\":%s,\"boxes\":{%s}}\n",
                      editor.actor_menu_item(), place(editor.actor_menu_rect()).c_str(),
                      static_cast<int>(editor.copied_performances()), editor.picked_clip_item(), editor.picked_clip_first(),
                      editor.picked_clip_last(), flag(editor.actor_time_open()), flag(editor.keep_pose_open()),
                      place(editor.clip_timing().keep_pose).c_str(), poses.c_str(), strings(kept.shelf.favourites).c_str(),
                      strings(kept.shelf.recent).c_str(), place(editor.shelf_rows()).c_str(),
                      place(editor.first_pose_row()).c_str(), flag(editor.typing()), flag(editor.browser_open()), boxes.c_str());
          result = 0;
        } else {
          std::printf("{\"ok\":false,\"error\":\"cannot write the PNG\"}\n");
        }
      }
      staging->Release();
    }
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    return result;
  }

  ShowWindow(hwnd, SW_SHOWDEFAULT);
  UpdateWindow(hwnd);
  bool running = true;
  while (running) {
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
      if (message.message == WM_QUIT) running = false;
    }
    if (!running) break;
    if (g_resize_width > 0 && g_resize_height > 0) {
      ResizeSwapChain(g_resize_width, g_resize_height);
      g_resize_width = 0;
      g_resize_height = 0;
    }
    RECT client{};
    GetClientRect(hwnd, &client);
    const float width = static_cast<float>(client.right - client.left);
    const float height = static_cast<float>(client.bottom - client.top);
    if (width < 1 || height < 1) {
      Sleep(50);
      continue;
    }
    set_scale(options.scale > 0 ? options.scale : EditorScaleFor(GetDpiForWindow(hwnd), host.interface_size(), width, height));
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    draw(width, height, io.DeltaTime);
    g_gpu.swap->Present(1, 0);
  }
  ImGui_ImplDX11_Shutdown();
  ImGui_ImplWin32_Shutdown();
  ImGui::DestroyContext();
  DestroyWindow(hwnd);
  return 0;
}
