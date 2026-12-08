#include "core/video_writer.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <codecapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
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

uint8_t Byte(float value) { return static_cast<uint8_t>(std::max(0.0f, std::min(255.0f, value + 0.5f))); }

// Media Foundation on this thread, for as long as the object lives.
class Session {
 public:
  Session() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    com_ = SUCCEEDED(com);   // a thread that already has COM its own way keeps it
    started_ = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
  }
  ~Session() {
    if (started_) MFShutdown();
    if (com_) CoUninitialize();
  }
  bool ok() const { return started_; }

 private:
  bool com_ = false;
  bool started_ = false;
};

bool VideoType(const GUID& subtype, uint32_t width, uint32_t height, uint32_t fps, IMFMediaType** out) {
  IMFMediaType* type = nullptr;
  if (FAILED(MFCreateMediaType(&type))) return false;
  const bool ok = SUCCEEDED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) &&
                  SUCCEEDED(type->SetGUID(MF_MT_SUBTYPE, subtype)) &&
                  SUCCEEDED(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive)) &&
                  SUCCEEDED(MFSetAttributeSize(type, MF_MT_FRAME_SIZE, width, height)) &&
                  SUCCEEDED(MFSetAttributeRatio(type, MF_MT_FRAME_RATE, fps, 1)) &&
                  SUCCEEDED(MFSetAttributeRatio(type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1)) &&
                  SUCCEEDED(type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709)) &&
                  SUCCEEDED(type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235));
  if (!ok) {
    type->Release();
    return false;
  }
  *out = type;
  return true;
}

}  // namespace

void RgbToNv12(const uint8_t* rgb, uint32_t width, uint32_t height, std::vector<uint8_t>* out) {
  const size_t luma = static_cast<size_t>(width) * height;
  out->resize(luma + luma / 2);
  uint8_t* y_plane = out->data();
  uint8_t* uv_plane = out->data() + luma;
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* from = rgb + static_cast<size_t>(y) * width * 3;
    uint8_t* to = y_plane + static_cast<size_t>(y) * width;
    for (uint32_t x = 0; x < width; ++x, from += 3) {
      to[x] = Byte(16.0f + 0.1826f * from[0] + 0.6142f * from[1] + 0.0620f * from[2]);
    }
  }
  for (uint32_t y = 0; y + 1 < height; y += 2) {
    const uint8_t* upper = rgb + static_cast<size_t>(y) * width * 3;
    const uint8_t* lower = upper + static_cast<size_t>(width) * 3;
    uint8_t* to = uv_plane + static_cast<size_t>(y / 2) * width;
    for (uint32_t x = 0; x + 1 < width; x += 2) {
      const uint8_t* a = upper + static_cast<size_t>(x) * 3;
      const uint8_t* b = lower + static_cast<size_t>(x) * 3;
      const float r = (a[0] + a[3] + b[0] + b[3]) * 0.25f;
      const float g = (a[1] + a[4] + b[1] + b[4]) * 0.25f;
      const float blue = (a[2] + a[5] + b[2] + b[5]) * 0.25f;
      to[x] = Byte(128.0f - 0.1006f * r - 0.3386f * g + 0.4392f * blue);
      to[x + 1] = Byte(128.0f + 0.4392f * r - 0.3989f * g - 0.0403f * blue);
    }
  }
}

uint32_t VideoBitrate(uint32_t width, uint32_t height, uint32_t fps, int quality) {
  // Bits for a pixel of a frame: what keeps film grain and fine ground from smearing at 1.
  const double per_pixel = quality == 0 ? 0.08 : quality == 2 ? 0.32 : 0.17;
  const double bits = static_cast<double>(width) * height * std::max<uint32_t>(1, fps) * per_pixel;
  return static_cast<uint32_t>(std::max(400000.0, std::min(bits, 120.0e6)));
}

struct VideoWriter::Impl {
  Session* session = nullptr;
  IMFSinkWriter* writer = nullptr;
  DWORD stream = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t fps = 0;
  uint64_t frames = 0;
  bool hardware = false;
  std::vector<uint8_t> packed;   // a frame without the odd column, when its picture has one
  std::vector<uint8_t> nv12;
};

VideoWriter::VideoWriter() : impl_(new Impl) {}

VideoWriter::~VideoWriter() {
  Release(impl_->writer);
  delete impl_->session;
  delete impl_;
}

uint32_t VideoWriter::width() const { return impl_->width; }
uint32_t VideoWriter::height() const { return impl_->height; }
uint64_t VideoWriter::frames() const { return impl_->frames; }

bool VideoWriter::hardware() const { return impl_->writer && impl_->hardware; }

bool VideoWriter::Open(const std::wstring& path, uint32_t width, uint32_t height, uint32_t fps, uint32_t bits_per_second,
                       std::string* error) {
  VideoOptions options;
  options.bits_per_second = bits_per_second;
  options.hardware = false;
  return Open(path, width, height, fps, options, error);
}

bool VideoWriter::Open(const std::wstring& path, uint32_t width, uint32_t height, uint32_t fps, const VideoOptions& options,
                       std::string* error) {
  if (impl_->writer) {
    *error = "a video is being written already";
    return false;
  }
  const uint32_t w = width & ~1u;
  const uint32_t h = height & ~1u;
  if (w < 16 || h < 16 || fps < 1 || fps > 240) {
    *error = "not a size or a rate a video can have";
    return false;
  }
  if (!impl_->session) impl_->session = new Session;
  if (!impl_->session->ok()) {
    *error = "Windows' Media Foundation did not start";
    return false;
  }
  const uint32_t bits = options.bits_per_second ? options.bits_per_second : VideoBitrate(w, h, fps, 1);
  // The graphics card's encoder first when it is wanted; the processor's when it is not there or
  // will not take this picture.
  IMFSinkWriter* writer = nullptr;
  bool hardware = false;
  for (const bool try_hardware : {true, false}) {
    if (try_hardware && !options.hardware) continue;
    IMFAttributes* attributes = nullptr;
    IMFAttributes* encoding = nullptr;
    IMFMediaType* out = nullptr;
    IMFMediaType* in = nullptr;
    HRESULT hr = MFCreateAttributes(&attributes, 1);
    if (SUCCEEDED(hr)) hr = attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, try_hardware ? TRUE : FALSE);
    if (SUCCEEDED(hr)) hr = MFCreateSinkWriterFromURL(path.c_str(), nullptr, attributes, &writer);
    if (FAILED(hr)) {
      Release(attributes);
      *error = Failure("the file could not be made", hr);
      writer = nullptr;
      continue;
    }
    bool ok = VideoType(MFVideoFormat_H264, w, h, fps, &out) && VideoType(MFVideoFormat_NV12, w, h, fps, &in);
    if (ok) {
      out->SetUINT32(MF_MT_AVG_BITRATE, bits);
      out->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
      hr = writer->AddStream(out, &impl_->stream);
      if (SUCCEEDED(hr) && options.keyframe_every && SUCCEEDED(MFCreateAttributes(&encoding, 1))) {
        encoding->SetUINT32(CODECAPI_AVEncMPVGOPSize, options.keyframe_every);
      }
      if (SUCCEEDED(hr)) hr = writer->SetInputMediaType(impl_->stream, in, encoding);
      if (SUCCEEDED(hr)) hr = writer->BeginWriting();
      ok = SUCCEEDED(hr);
      if (!ok) *error = Failure("Windows has no H.264 encoder for this picture", hr);
    } else {
      *error = "the video's format could not be described";
    }
    Release(out);
    Release(in);
    Release(encoding);
    Release(attributes);
    if (ok) {
      hardware = try_hardware;
      break;
    }
    Release(writer);
    DeleteFileW(path.c_str());
  }
  if (!writer) return false;
  error->clear();
  impl_->hardware = hardware;
  impl_->writer = writer;
  impl_->width = w;
  impl_->height = h;
  impl_->fps = fps;
  impl_->frames = 0;
  return true;
}

bool VideoWriter::Write(const uint8_t* rgb, uint32_t stride_width, std::string* error) {
  Impl& s = *impl_;
  if (!s.writer || !rgb || stride_width < s.width) {
    *error = "no video is being written";
    return false;
  }
  const uint8_t* picture = rgb;
  if (stride_width != s.width) {
    s.packed.resize(static_cast<size_t>(s.width) * s.height * 3);
    for (uint32_t y = 0; y < s.height; ++y) {
      std::memcpy(s.packed.data() + static_cast<size_t>(y) * s.width * 3, rgb + static_cast<size_t>(y) * stride_width * 3,
                  static_cast<size_t>(s.width) * 3);
    }
    picture = s.packed.data();
  }
  RgbToNv12(picture, s.width, s.height, &s.nv12);
  IMFMediaBuffer* buffer = nullptr;
  IMFSample* sample = nullptr;
  const DWORD size = static_cast<DWORD>(s.nv12.size());
  HRESULT hr = MFCreateMemoryBuffer(size, &buffer);
  if (SUCCEEDED(hr)) {
    BYTE* bytes = nullptr;
    hr = buffer->Lock(&bytes, nullptr, nullptr);
    if (SUCCEEDED(hr)) {
      std::memcpy(bytes, s.nv12.data(), size);
      buffer->Unlock();
      hr = buffer->SetCurrentLength(size);
    }
  }
  if (SUCCEEDED(hr)) hr = MFCreateSample(&sample);
  if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer);
  if (SUCCEEDED(hr)) {
    // In units of 100 ns, from the frame's number: no error adds up over a long film.
    const LONGLONG start = static_cast<LONGLONG>(s.frames * 10000000ull / s.fps);
    const LONGLONG next = static_cast<LONGLONG>((s.frames + 1) * 10000000ull / s.fps);
    sample->SetSampleTime(start);
    sample->SetSampleDuration(next - start);
    hr = s.writer->WriteSample(s.stream, sample);
  }
  Release(sample);
  Release(buffer);
  if (FAILED(hr)) {
    *error = Failure("a frame could not be encoded", hr);
    return false;
  }
  ++s.frames;
  return true;
}

bool VideoWriter::Close(std::string* error) {
  if (!impl_->writer) {
    *error = "no video is being written";
    return false;
  }
  const HRESULT hr = impl_->writer->Finalize();
  Release(impl_->writer);
  if (FAILED(hr)) {
    *error = Failure("the file could not be finished", hr);
    return false;
  }
  return true;
}

namespace {

// Opens a file for reading its picture as RGB32, whatever it is encoded as.
bool OpenReader(const std::wstring& path, IMFSourceReader** out, uint32_t* width, uint32_t* height, double* fps,
                std::string* error) {
  IMFAttributes* attributes = nullptr;
  IMFSourceReader* reader = nullptr;
  IMFMediaType* wanted = nullptr;
  IMFMediaType* current = nullptr;
  HRESULT hr = MFCreateAttributes(&attributes, 1);
  if (SUCCEEDED(hr)) hr = attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
  if (SUCCEEDED(hr)) hr = MFCreateSourceReaderFromURL(path.c_str(), attributes, &reader);
  if (SUCCEEDED(hr)) hr = MFCreateMediaType(&wanted);
  if (SUCCEEDED(hr)) hr = wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  if (SUCCEEDED(hr)) hr = wanted->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
  if (SUCCEEDED(hr)) hr = reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, wanted);
  if (SUCCEEDED(hr)) hr = reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &current);
  if (SUCCEEDED(hr)) {
    UINT32 w = 0, h = 0, rate = 0, per = 0;
    hr = MFGetAttributeSize(current, MF_MT_FRAME_SIZE, &w, &h);
    *width = w;
    *height = h;
    *fps = SUCCEEDED(MFGetAttributeRatio(current, MF_MT_FRAME_RATE, &rate, &per)) && per ? static_cast<double>(rate) / per : 0;
  }
  Release(current);
  Release(wanted);
  Release(attributes);
  if (FAILED(hr)) {
    Release(reader);
    *error = Failure("the video could not be opened", hr);
    return false;
  }
  *out = reader;
  return true;
}

// The next frame, or null at the end of the file (`ended`) or on an error.
IMFSample* NextFrame(IMFSourceReader* reader, bool* ended, std::string* error) {
  for (;;) {
    DWORD flags = 0;
    IMFSample* sample = nullptr;
    const HRESULT hr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags, nullptr,
                                          &sample);
    if (FAILED(hr)) {
      *error = Failure("a frame could not be decoded", hr);
      return nullptr;
    }
    if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
      Release(sample);
      *ended = true;
      return nullptr;
    }
    if (sample) return sample;
  }
}

// Bytes from one row of a decoded frame to the next (negative: the last row comes first). The
// reader's type says it; where it does not, or says less than the buffer can hold a picture
// with, the rows are taken as wide as the buffer's length allows.
ptrdiff_t RowStride(IMFSourceReader* reader, size_t width, size_t height, size_t length) {
  ptrdiff_t stride = 0;
  IMFMediaType* type = nullptr;
  if (SUCCEEDED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &type))) {
    UINT32 said = 0;
    if (SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &said))) stride = static_cast<INT32>(said);
  }
  Release(type);
  const size_t row = static_cast<size_t>(stride < 0 ? -stride : stride);
  if (row >= width * 4 && row * height <= length) return stride;
  if (!height) return 0;
  // Rows of whole blocks of sixteen pixels, when the buffer holds that many; else what divides.
  const size_t blocks = ((width + 15) & ~size_t{15}) * 4;
  if (blocks * height <= length) return static_cast<ptrdiff_t>(length == width * 4 * height ? width * 4 : blocks);
  return static_cast<ptrdiff_t>(length / height / 4 * 4);
}

}  // namespace

bool ReadVideoInfo(const std::wstring& path, VideoInfo* out, std::string* error) {
  Session session;
  if (!session.ok()) {
    *error = "Windows' Media Foundation did not start";
    return false;
  }
  IMFSourceReader* reader = nullptr;
  VideoInfo info;
  if (!OpenReader(path, &reader, &info.width, &info.height, &info.fps, error)) return false;
  PROPVARIANT duration;
  PropVariantInit(&duration);
  if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &duration)) &&
      duration.vt == VT_UI8) {
    info.seconds = static_cast<double>(duration.uhVal.QuadPart) / 1.0e7;
  }
  PropVariantClear(&duration);
  bool ended = false;
  bool ok = true;
  while (!ended) {
    IMFSample* sample = NextFrame(reader, &ended, error);
    if (!sample) {
      ok = ended;
      break;
    }
    ++info.frames;
    sample->Release();
  }
  Release(reader);
  if (ok) *out = info;
  return ok;
}

bool ReadVideoFrame(const std::wstring& path, uint64_t index, uint32_t* width, uint32_t* height, std::vector<uint8_t>* rgb,
                    std::string* error) {
  Session session;
  if (!session.ok()) {
    *error = "Windows' Media Foundation did not start";
    return false;
  }
  IMFSourceReader* reader = nullptr;
  double fps = 0;
  if (!OpenReader(path, &reader, width, height, &fps, error)) return false;
  bool ended = false;
  IMFSample* sample = nullptr;
  for (uint64_t i = 0; i <= index; ++i) {
    Release(sample);
    sample = NextFrame(reader, &ended, error);
    if (!sample) break;
  }
  bool ok = false;
  if (!sample) {
    if (ended) *error = "the video has no such frame";
  } else {
    IMFMediaBuffer* buffer = nullptr;
    if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer))) {
      const size_t w = *width, h = *height;
      IMF2DBuffer* planar = nullptr;
      BYTE* top = nullptr;
      LONG pitch = 0;
      BYTE* bytes = nullptr;
      DWORD length = 0;
      rgb->resize(w * h * 3);
      // The first row and the way to the next, when the buffer says; else rows of four bytes a
      // pixel from the top.
      if (SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&planar))) && SUCCEEDED(planar->Lock2D(&top, &pitch))) {
        for (size_t y = 0; y < h; ++y) {
          const BYTE* from = top + static_cast<ptrdiff_t>(y) * pitch;
          uint8_t* to = rgb->data() + y * w * 3;
          for (size_t x = 0; x < w; ++x, from += 4, to += 3) {
            to[0] = from[2];
            to[1] = from[1];
            to[2] = from[0];
          }
        }
        planar->Unlock2D();
        ok = true;
      } else if (SUCCEEDED(buffer->Lock(&bytes, nullptr, &length))) {
        // A plain buffer: its rows are as long as the decoder made them, which is wider than the
        // picture when the picture's width is not whole blocks (1550 comes as 1552).
        const ptrdiff_t stride = RowStride(reader, w, h, length);
        const size_t row = static_cast<size_t>(stride < 0 ? -stride : stride);
        if (row >= w * 4 && row * h <= length) {
          const BYTE* first = stride < 0 ? bytes + row * (h - 1) : bytes;
          for (size_t y = 0; y < h; ++y) {
            const BYTE* from = first + static_cast<ptrdiff_t>(y) * stride;
            uint8_t* to = rgb->data() + y * w * 3;
            for (size_t x = 0; x < w; ++x, from += 4, to += 3) {
              to[0] = from[2];
              to[1] = from[1];
              to[2] = from[0];
            }
          }
          ok = true;
        }
        buffer->Unlock();
      }
      Release(planar);
      Release(buffer);
    }
    if (!ok) *error = "the frame's picture could not be read";
  }
  Release(sample);
  Release(reader);
  return ok;
}

}  // namespace bf6d
