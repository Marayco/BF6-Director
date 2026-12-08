#include "core/image_file.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <wincodec.h>

#include <cstdio>
#include <utility>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

namespace bf6d {
namespace {

template <typename T>
void Release(T*& object) {
  if (object) {
    object->Release();
    object = nullptr;
  }
}

std::string Failure(const char* what, HRESULT code) {
  char text[160];
  std::snprintf(text, sizeof(text), "%s (0x%08lX)", what, static_cast<unsigned long>(code));
  return text;
}

// COM on this thread for as long as the object lives, unless the thread has it its own way.
class Com {
 public:
  Com() : started_(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
  ~Com() {
    if (started_) CoUninitialize();
  }

 private:
  bool started_;
};

IWICImagingFactory* Factory(std::string* error) {
  IWICImagingFactory* factory = nullptr;
  const HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
  if (FAILED(hr)) {
    *error = Failure("Windows' imaging did not start", hr);
    return nullptr;
  }
  return factory;
}

}  // namespace

bool WritePngFile(const std::wstring& path, const uint8_t* rgb, uint32_t width, uint32_t height, uint32_t stride,
                  std::string* error) {
  if (!rgb || !width || !height || stride < width) {
    *error = "no picture to write";
    return false;
  }
  Com com;
  IWICImagingFactory* factory = Factory(error);
  if (!factory) return false;
  IWICStream* stream = nullptr;
  IWICBitmapEncoder* encoder = nullptr;
  IWICBitmapFrameEncode* frame = nullptr;
  IPropertyBag2* options = nullptr;
  HRESULT hr = factory->CreateStream(&stream);
  if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
  if (FAILED(hr)) {
    *error = Failure("the file could not be made", hr);
  } else {
    hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, &options);
    if (SUCCEEDED(hr)) hr = frame->Initialize(options);
    if (SUCCEEDED(hr)) hr = frame->SetSize(width, height);
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
    if (SUCCEEDED(hr) && !IsEqualGUID(format, GUID_WICPixelFormat24bppBGR)) hr = E_FAIL;
    if (SUCCEEDED(hr)) {
      // WIC takes blue, green, red: a row at a time, turned around.
      std::vector<uint8_t> row(static_cast<size_t>(width) * 3);
      for (uint32_t y = 0; y < height && SUCCEEDED(hr); ++y) {
        const uint8_t* from = rgb + static_cast<size_t>(y) * stride * 3;
        for (uint32_t x = 0; x < width; ++x) {
          row[x * 3] = from[x * 3 + 2];
          row[x * 3 + 1] = from[x * 3 + 1];
          row[x * 3 + 2] = from[x * 3];
        }
        hr = frame->WritePixels(1, width * 3, static_cast<UINT>(row.size()), row.data());
      }
    }
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    if (FAILED(hr)) *error = Failure("the picture could not be written", hr);
  }
  Release(options);
  Release(frame);
  Release(encoder);
  Release(stream);
  Release(factory);
  if (FAILED(hr)) DeleteFileW(path.c_str());
  return SUCCEEDED(hr);
}

bool ReadImageFile(const std::wstring& path, uint32_t* width, uint32_t* height, std::vector<uint8_t>* rgb,
                   std::string* error) {
  Com com;
  IWICImagingFactory* factory = Factory(error);
  if (!factory) return false;
  IWICBitmapDecoder* decoder = nullptr;
  IWICBitmapFrameDecode* frame = nullptr;
  IWICFormatConverter* converter = nullptr;
  HRESULT hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                                  &decoder);
  if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
  if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(&converter);
  if (SUCCEEDED(hr)) {
    hr = converter->Initialize(frame, GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0,
                               WICBitmapPaletteTypeCustom);
  }
  UINT w = 0, h = 0;
  if (SUCCEEDED(hr)) hr = converter->GetSize(&w, &h);
  if (SUCCEEDED(hr)) {
    rgb->resize(static_cast<size_t>(w) * h * 3);
    hr = converter->CopyPixels(nullptr, w * 3, static_cast<UINT>(rgb->size()), rgb->data());
  }
  if (SUCCEEDED(hr)) {
    for (size_t i = 0; i + 2 < rgb->size(); i += 3) std::swap((*rgb)[i], (*rgb)[i + 2]);
    *width = w;
    *height = h;
  } else {
    *error = Failure("the picture could not be read", hr);
  }
  Release(converter);
  Release(frame);
  Release(decoder);
  Release(factory);
  return SUCCEEDED(hr);
}

}  // namespace bf6d
