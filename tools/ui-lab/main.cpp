// BF6 Director UI lab: the editor interface in a window of its own, without the game.
//
//   bf6-ui-lab                                   open the editor on the sample film
//   bf6-ui-lab --shot out.png [--size 1920x1080] [--scale 1.0] [--state name]
//                             [--backdrop picture.png] [--hover x,y] [--click x,y]
//                             [--accent RRGGBB or a name]
//                                                render one frame off screen to a PNG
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
// hand), world, actor, browser (the animation
// browser in a folder with a clip chosen), browser-all, frozen, playing, palette, shortcuts,
// clean, collapsed, empty, toast, settings, settings-editor (Settings on its Editor page),
// save-as (the Save as dialog), recording (record mode: the picture and the take's timer). look-dof-opening, browser-opening and settings-opening catch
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
#include <map>
#include <string>
#include <vector>

#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"
#include "core/anim_names.h"
#include "core/chord_reader.h"
#include "core/film.h"
#include "core/keymap.h"
#include "core/settings_io.h"
#include "core/ui_layout.h"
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
  float scale = 0;         // 0: from the window size, as the plugin picks it
  bool hover = false;
  float hover_x = 0;
  float hover_y = 0;
  bool click = false;
  float click_x = 0;
  float click_y = 0;
  // --script "move 100,190; down; move 100,238; up; ctrl on; run unkey": what a person does with
  // the pointer and the keys before the shot, a step a frame. Steps: move x,y; down; up; ctrl
  // on|off; shift on|off; type <text>; enter; enter up; run <editor action>; wait.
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
};

Gpu g_gpu;
int g_resize_width = 0;
int g_resize_height = 0;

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
                              0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f,     // interface, canvas, ground, particles, sky, soldiers: as the director starts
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
  // The nearest soldier no other actor has: the lab's picture has them all in the middle.
  uint64_t SoldierInView(int item, std::string* name, std::string* error) const override {
    for (const ui::ActorInfo& soldier : soldiers_) {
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
  const Document* film_ = nullptr;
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
  // The catalog: the kinds a level makes, and a booth that is the lab's own picture.
  bool makes_ = false;
  ui::NewSoldierNow NewSoldierState() const override {
    ui::NewSoldierNow now;
    now.can = makes_;
    return now;
  }
  std::vector<ui::SoldierKind> SoldierKinds() const override {
    if (!makes_) return {};
    std::vector<ui::SoldierKind> kinds;
    const struct {
      const char* name;
      int in_film;
    } rows[] = {{"Enemy Assault", 2}, {"Squad Assault", 0}, {"Squad Recon", 1}, {"Squad Support", 0}};
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i) {
      ui::SoldierKind kind;
      kind.id = 0x3001 + i;
      kind.name = rows[i].name;
      kind.in_film = rows[i].in_film;
      kind.ready = i != 3;
      kinds.push_back(kind);
    }
    return kinds;
  }
  ui::BoothNow BoothState() const override {
    ui::BoothNow booth;
    booth.can = makes_;
    booth.open = booth_open_;
    booth.kind = booth_kind_;
    booth.standing = booth_kind_ != 0;
    booth.feet[0] = view_.position[0] - std::sin(view_.yaw) * 3.6f;
    booth.feet[1] = view_.position[1] - 1.15f;
    booth.feet[2] = view_.position[2] - std::cos(view_.yaw) * 3.6f;
    return booth;
  }
  bool OpenBooth(std::string*) override {
    booth_open_ = true;
    view_.pitch = -0.047f;
    view_.roll = 0;
    return true;
  }
  void ShowInBooth(uint64_t kind) override { booth_kind_ = kind; }
  void CloseBooth() override { booth_open_ = false; }
  bool booth_open_ = false;
  uint64_t booth_kind_ = 0;
  // A video being written, as the "video" state pretends.
  ui::VideoNow video_;
  ui::VideoNow VideoState() const override { return video_; }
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
  if (state == "world") editor->ShowPage(ui::DirectorUi::Page::World);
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
  if (state == "actor-mark") {
    // Actor 1 placed on a mark in front of the camera, Actor 2 in the level's hands beside him.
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
  if (state == "actor" || state == "actor-empty" || state == "actor-mark") editor->ShowPage(ui::DirectorUi::Page::Actor);
  if (state == "performance" || state == "performing") {
    // An actor with two performances on its track, the first picked; in "performing", he plays one.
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
  }
  if (state == "catalog" || state == "catalog-second") {
    host->makes_ = true;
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
    editor->OpenBrowser("3P/Weapons/Rifles", host->ClipEndingIn("A_3P_HK433_Stand_ReloadEmpty_01"));
  }
  if (state == "browser-all") {
    editor->ShowPage(ui::DirectorUi::Page::Actor);
    editor->OpenBrowser();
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
      settings.keys.Set("freeze", 0, pause);
      bf6d::Chord play;
      play.key = 0x74;
      settings.keys.Set("cinematic", 1, play);
      std::string ignored;
      host->SetSettings(settings, &ignored);
    }
    editor->OpenSettingsWindow(ui::DirectorUi::SettingsPage::Keys);
    if (state == "settings-capture") editor->CaptureKey("freeze", 0);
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

// The "-opening" states open their window one frame before the shot, which catches it as it pops
// out: depth of field's settings, the animation browser, Settings. False for any other state.
bool OpenLate(const std::string& state, LabHost* host, ui::DirectorUi* editor) {
  if (state == "look-dof-opening") {
    editor->OpenSettings(ui::Knob::LookDof);
  } else if (state == "browser-opening") {
    editor->OpenBrowser("3P/Weapons/Rifles", host->ClipEndingIn("A_3P_HK433_Stand_ReloadEmpty_01"));
  } else if (state == "settings-opening") {
    editor->OpenSettingsWindow(ui::DirectorUi::SettingsPage::Keys);
  } else {
    return false;
  }
  return true;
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
                 "usage: bf6-ui-lab [--shot out.png] [--size WxH] [--scale S] [--state name]\n"
                 "                  [--backdrop picture.png] [--hover x,y] [--click x,y]\n"
                 "                  [--script \"move x,y; down; up; ctrl on|off; shift on|off; type <text>; enter;\n"
                 "                             enter up; run <action>; wait\"]\n"
                 "                  [--accent RRGGBB or a name: amber lime cyan blue violet pink]\n"
                 "states: camera onkey eased update look look-dof look-settings look-grain world actor browser browser-all\n"
                 "        frozen window window-full window-resizing playing palette shortcuts clean collapsed empty toast\n"
                 "        settings settings-editor save-as label-off\n"
                 "        look-dof-opening browser-opening settings-opening\n");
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

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;   // the lab keeps no window state
  ImGui_ImplWin32_Init(hwnd);
  ImGui_ImplDX11_Init(g_gpu.device, g_gpu.context);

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
    input.connected = false;
    input.link = "Stand-in picture, not the game";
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
    set_scale(options.scale > 0 ? options.scale : EditorScale(AutoScale(width, height), host.interface_size()));
    ApplyState(options.state, &document, &host, &editor);
    // A few frames: scroll regions and popups take one to measure themselves. A script takes two
    // to begin with, one for each of its steps and three to come to rest.
    const bool scripted = !options.script.empty();
    constexpr int kWarmUp = 2;
    const int frames = scripted ? kWarmUp + static_cast<int>(options.script.size()) + 3 : 6;
    bool opened_late = false;
    bool script_failed = false;
    for (int i = 0; i < frames; ++i) {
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
        } else if (step == "ctrl on" || step == "ctrl off") {
          io.AddKeyEvent(ImGuiKey_ModCtrl, step == "ctrl on");
        } else if (step == "shift on" || step == "shift off") {
          io.AddKeyEvent(ImGuiKey_ModShift, step == "shift on");
        } else if (step.rfind("run ", 0) == 0) {
          run = step.substr(4);
        } else if (step.rfind("type ", 0) == 0) {
          io.AddInputCharactersUTF8(step.c_str() + 5);
        } else if (step == "enter" || step == "enter up") {
          io.AddKeyEvent(ImGuiKey_Enter, step == "enter");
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
          if (const Item* camera = document.selected(); camera && camera->kind == ItemKind::Camera) {
            for (size_t k = 0; k < camera->keys.size(); ++k) {
              keys += (k ? "," : "") + std::to_string(camera->keys[k]);
              const KeyEase ease = k < camera->views.size() ? camera->views[k].ease : KeyEase::Smooth;
              eases += std::string(k ? "," : "") + "\"" + KeyEaseName(ease) + "\"";
            }
          }
          for (size_t k = 0; k < editor.key_picks().frames.size(); ++k) {
            picked += (k ? "," : "") + std::to_string(editor.key_picks().frames[k]);
          }
          std::printf("{\"ok\":true,\"width\":%d,\"height\":%d,\"scale\":%.2f,\"state\":\"%s\",\"accent\":\"%s\","
                      "\"camera_label\":%s,\"interface_size\":%.2f,\"playhead\":%d,\"playing\":%s,\"frozen\":%s,"
                      "\"keys\":[%s],\"eases\":[%s],\"picked\":[%s],\"can_undo\":%s}\n",
                      options.width, options.height, static_cast<double>(scale), options.state.c_str(),
                      AccentText(kept.accent).c_str(), kept.camera_label ? "true" : "false",
                      static_cast<double>(kept.interface_size), document.playhead(),
                      document.playing() ? "true" : "false", host.Get(ui::Knob::WorldFrozen) > 0.5f ? "true" : "false",
                      keys.c_str(), eases.c_str(), picked.c_str(), document.CanUndo() ? "true" : "false");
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
    set_scale(options.scale > 0 ? options.scale : EditorScale(AutoScale(width, height), host.interface_size()));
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
