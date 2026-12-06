#include "tool/capture.h"

#include <objbase.h>
#include <wincodec.h>

#include <cstdint>
#include <vector>

namespace bf6d::tool {
namespace {

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

// A top-down 32-bit DIB selected into a memory DC.
struct Surface {
  HDC dc{nullptr};
  HBITMAP bitmap{nullptr};
  HGDIOBJ previous{nullptr};
  uint32_t* pixels{nullptr};
  int width{0};
  int height{0};

  bool Create(HDC reference, int w, int h) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    dc = CreateCompatibleDC(reference);
    bitmap = dc ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!bitmap) return false;
    previous = SelectObject(dc, bitmap);
    pixels = static_cast<uint32_t*>(bits);
    width = w;
    height = h;
    return true;
  }

  bool AllBlack() const {
    const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
    for (size_t i = 0; i < count; ++i) {
      if (pixels[i] & 0x00FFFFFF) return false;
    }
    return true;
  }

  ~Surface() {
    if (dc && previous) SelectObject(dc, previous);
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
  }
};

// True when the window, or another window of its process, is the one the user is working in.
bool InFront(HWND hwnd) {
  const HWND front = GetForegroundWindow();
  if (!front) return false;
  DWORD front_pid = 0;
  DWORD pid = 0;
  GetWindowThreadProcessId(front, &front_pid);
  GetWindowThreadProcessId(hwnd, &pid);
  return pid != 0 && front_pid == pid;
}

template <typename T>
void Release(T*& p) {
  if (p) {
    p->Release();
    p = nullptr;
  }
}

bool WritePng(const std::wstring& path, const Surface& surface, std::string* error) {
  const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  IWICImagingFactory* factory = nullptr;
  IWICStream* stream = nullptr;
  IWICBitmapEncoder* encoder = nullptr;
  IWICBitmapFrameEncode* frame = nullptr;
  WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
  const UINT stride = static_cast<UINT>(surface.width) * 4;
  const UINT size = stride * static_cast<UINT>(surface.height);

  HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory));
  if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream);
  if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
  if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
  if (SUCCEEDED(hr)) hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
  if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
  if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
  if (SUCCEEDED(hr)) hr = frame->SetSize(static_cast<UINT>(surface.width), static_cast<UINT>(surface.height));
  if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
  if (SUCCEEDED(hr) && !IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA)) hr = E_FAIL;
  if (SUCCEEDED(hr)) hr = frame->WritePixels(static_cast<UINT>(surface.height), stride, size,
                                             reinterpret_cast<BYTE*>(surface.pixels));
  if (SUCCEEDED(hr)) hr = frame->Commit();
  if (SUCCEEDED(hr)) hr = encoder->Commit();

  Release(frame);
  Release(encoder);
  Release(stream);
  Release(factory);
  if (SUCCEEDED(init)) CoUninitialize();
  if (FAILED(hr)) {
    char text[64];
    sprintf_s(text, "cannot write PNG (0x%08lX)", static_cast<unsigned long>(hr));
    *error = text;
    return false;
  }
  return true;
}

}  // namespace

bool CaptureWindowPng(HWND hwnd, const std::wstring& path, int max_width, bool force_screen,
                      CaptureResult* result, std::string* error) {
  RECT client{};
  if (!GetClientRect(hwnd, &client) || client.right <= 0 || client.bottom <= 0) {
    *error = "window has no client area (minimised?)";
    return false;
  }
  const int width = client.right;
  const int height = client.bottom;

  const HDC screen = GetDC(nullptr);
  Surface full;
  if (!full.Create(screen, width, height)) {
    ReleaseDC(nullptr, screen);
    *error = "cannot create a capture surface";
    return false;
  }

  // First ask the window to render itself, which works when it is covered by other windows.
  // Some swap chains return black for that; then copy what the desktop shows instead.
  bool from_screen = force_screen;
  if (!from_screen) {
    const BOOL printed = PrintWindow(hwnd, full.dc, PW_CLIENTONLY | PW_RENDERFULLCONTENT);
    if (!printed || full.AllBlack()) from_screen = true;
  }
  // The desktop shows whatever is in front. Unless that is this window, a copy of its
  // rectangle is a picture of something else the user has open, so it is not taken.
  if (from_screen && !InFront(hwnd)) {
    ReleaseDC(nullptr, screen);
    *error = force_screen ? "the window is not in front: a copy of the screen would show whatever covers it"
                          : "the window does not give its own picture and is not in front: a copy of the screen "
                            "would show whatever covers it. Bring the window to the front and try again";
    return false;
  }
  if (from_screen) {
    POINT origin{0, 0};
    ClientToScreen(hwnd, &origin);
    BitBlt(full.dc, 0, 0, width, height, screen, origin.x, origin.y, SRCCOPY | CAPTUREBLT);
  }

  bool ok = false;
  if (max_width > 0 && width > max_width) {
    const int scaled_height = static_cast<int>(static_cast<long long>(height) * max_width / width);
    Surface scaled;
    if (scaled.Create(screen, max_width, scaled_height > 0 ? scaled_height : 1)) {
      SetStretchBltMode(scaled.dc, HALFTONE);
      SetBrushOrgEx(scaled.dc, 0, 0, nullptr);
      StretchBlt(scaled.dc, 0, 0, scaled.width, scaled.height, full.dc, 0, 0, width, height, SRCCOPY);
      GdiFlush();
      const size_t count = static_cast<size_t>(scaled.width) * static_cast<size_t>(scaled.height);
      for (size_t i = 0; i < count; ++i) scaled.pixels[i] |= 0xFF000000;  // GDI leaves alpha at 0
      ok = WritePng(path, scaled, error);
      result->width = scaled.width;
      result->height = scaled.height;
    } else {
      *error = "cannot create a scaling surface";
    }
  } else {
    GdiFlush();
    const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
    for (size_t i = 0; i < count; ++i) full.pixels[i] |= 0xFF000000;
    ok = WritePng(path, full, error);
    result->width = width;
    result->height = height;
  }
  result->from_screen = from_screen;
  ReleaseDC(nullptr, screen);
  return ok;
}

}  // namespace bf6d::tool
