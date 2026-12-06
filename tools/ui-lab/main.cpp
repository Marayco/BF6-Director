// BF6 Director UI lab: the editor interface in a window of its own, without the game.
//
//   bf6-ui-lab                                   open the editor on the sample film
//   bf6-ui-lab --shot out.png [--size 1920x1080] [--scale 1.0] [--state name]
//                             [--backdrop picture.png] [--hover x,y]
//                                                render one frame off screen to a PNG
//
// States for --shot: camera (default), onkey, update, look, world, frozen, playing, palette,
// shortcuts, clean, collapsed, empty, toast.
//
// The picture is a stand-in (a drawn dawn street, or --backdrop). Nothing here talks to the
// game; the lab exists so the interface can be built, looked at and judged on its own.

#include <windows.h>

#include <d3d11.h>
#include <wincodec.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"
#include "core/film.h"
#include "core/ui_layout.h"
#include "imgui.h"
#include "ui/director_ui.h"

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
  float scale = 0;         // 0: from the window height
  bool hover = false;
  float hover_x = 0;
  float hover_y = 0;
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
                              0.0f, 0.0f, 0.0f, 0.0f,                 // brightness, fade, exposure
                              1.0f, 1.0f, 1.0f,                       // bloom, vignette, grain
                              0.0f, 12.0f, 0.5f,                      // depth of field
                              0.0f, 1.0f};                            // frozen, speed
    static_assert(sizeof(defaults) / sizeof(defaults[0]) == static_cast<size_t>(ui::Knob::Count), "one default a knob");
    for (size_t i = 0; i < kCount; ++i) defaults_[i] = values_[i] = defaults[i];
    view_.position[0] = 12.0f;
    view_.position[1] = 1.7f;
    view_.position[2] = -4.0f;
  }
  bool Has(ui::Knob) const override { return true; }
  float Get(ui::Knob knob) const override { return values_[Index(knob)]; }
  void Set(ui::Knob knob, float value) override { values_[Index(knob)] = value; }
  void Reset(ui::Knob knob) override { values_[Index(knob)] = defaults_[Index(knob)]; }
  bool View(CameraView* view) const override {
    *view = view_;
    view->fov = values_[Index(ui::Knob::CameraFov)];
    return true;
  }
  bool CanFly() const override { return true; }
  void Fly() override { fly_ = true; }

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
  float values_[kCount] = {};
  float defaults_[kCount] = {};
  bool fly_ = false;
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
  if (state == "look") editor->ShowPage(ui::DirectorUi::Page::Look);
  if (state == "world") editor->ShowPage(ui::DirectorUi::Page::World);
  if (state == "frozen") {
    editor->ShowPage(ui::DirectorUi::Page::World);
    host->Set(ui::Knob::WorldFrozen, 1.0f);
  }
  if (state == "playing") {
    doc->SetPlayhead(60);
    doc->Play();
  }
  if (state == "palette") editor->OpenPalette("key");
  if (state == "shortcuts") editor->ShowShortcuts(true);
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
                 "                  [--backdrop picture.png] [--hover x,y]\n"
                 "states: camera onkey update look world frozen playing palette shortcuts clean collapsed empty toast\n");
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
  ui::DirectorUi editor(&document, &host);

  float scale = 0;
  const auto set_scale = [&](float wanted) {
    if (wanted == scale) return;
    scale = wanted;
    ImGui_ImplDX11_InvalidateDeviceObjects();
    io.Fonts->Clear();
    editor.SetFonts(ui::LoadFonts(io, scale));
    ui::ApplyStyle(scale);
  };

  const auto draw = [&](float width, float height, float dt) {
    ui::FrameInput input;
    input.width = width;
    input.height = height;
    input.scale = scale;
    input.dt = dt;
    input.picture = static_cast<ImTextureID>(g_gpu.picture);
    input.picture_aspect = g_gpu.picture_aspect;
    input.connected = false;
    input.link = "Stand-in picture, not the game";
    editor.Frame(input);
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
    set_scale(options.scale > 0 ? options.scale : AutoScale(height));
    ApplyState(options.state, &document, &host, &editor);
    // A few frames: scroll regions and popups take one to measure themselves.
    for (int i = 0; i < 6; ++i) {
      ImGui_ImplDX11_NewFrame();
      ImGui_ImplWin32_NewFrame();
      io.DisplaySize = ImVec2(width, height);
      io.DeltaTime = 0.1f;   // long enough for a hovered control to show its tooltip
      if (options.hover) io.AddMousePosEvent(options.hover_x, options.hover_y);
      ImGui::NewFrame();
      draw(width, height, i == 3 ? 0.5f : 0.0f);
    }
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
          std::printf("{\"ok\":true,\"width\":%d,\"height\":%d,\"scale\":%.2f,\"state\":\"%s\"}\n", options.width,
                      options.height, static_cast<double>(scale), options.state.c_str());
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
    set_scale(options.scale > 0 ? options.scale : AutoScale(height));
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
