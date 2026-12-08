#pragma once

// A video file written frame by frame: H.264 in an MP4, encoded by Windows' own Media Foundation
// (on the processor: the game has the graphics card). Nothing here knows about the game.

#include <cstdint>
#include <string>
#include <vector>

namespace bf6d {

// Red, green and blue (8 bits each, rows top to bottom) as NV12, the layout the encoder takes: a
// plane of brightness, then the colour at half the size each way, its two parts side by side
// (BT.709, 16 to 235). `width` and `height` are even.
void RgbToNv12(const uint8_t* rgb, uint32_t width, uint32_t height, std::vector<uint8_t>* out);

// The bits a second a video of this size and rate is given: `quality` 0 (small file) to 2 (as
// clean as the encoder gets it); anything else counts as 1.
uint32_t VideoBitrate(uint32_t width, uint32_t height, uint32_t fps, int quality);

// How a video is encoded.
struct VideoOptions {
  uint32_t bits_per_second = 0;   // 0: VideoBitrate at quality 1
  // The graphics card's encoder when Windows offers one for this picture (it leaves the processor
  // to the game); the processor's when it does not, or when this is false.
  bool hardware = true;
  uint32_t keyframe_every = 0;    // frames from one whole picture to the next (an editor scrubs by them); 0: the encoder's own
};

class VideoWriter {
 public:
  VideoWriter();
  ~VideoWriter();
  VideoWriter(const VideoWriter&) = delete;
  VideoWriter& operator=(const VideoWriter&) = delete;

  // Starts a file. The encoder takes even sizes only: an odd width or height loses its last
  // column or row. Open, Write and Close are called on one thread.
  bool Open(const std::wstring& path, uint32_t width, uint32_t height, uint32_t fps, uint32_t bits_per_second,
            std::string* error);   // on the processor
  bool Open(const std::wstring& path, uint32_t width, uint32_t height, uint32_t fps, const VideoOptions& options,
            std::string* error);
  // The next frame: `rgb` is a picture of the size given to Open (8 bits a channel, rows top to
  // bottom, `stride_width` pixels to a row: the picture's own width, which may be the odd one).
  bool Write(const uint8_t* rgb, uint32_t stride_width, std::string* error);
  // Finishes the file. Without it the file cannot be played.
  bool Close(std::string* error);

  uint32_t width() const;
  uint32_t height() const;
  uint64_t frames() const;
  bool hardware() const;   // the open file goes through the graphics card's encoder

 private:
  struct Impl;
  Impl* impl_;
};

struct VideoInfo {
  uint32_t width = 0;
  uint32_t height = 0;
  double fps = 0;
  double seconds = 0;     // as the file says
  uint64_t frames = 0;    // counted by decoding every one
};
// Reads a video file back: what the tests and the `video info` command check an export with.
bool ReadVideoInfo(const std::wstring& path, VideoInfo* out, std::string* error);
// Frame `index` of a video file (0 the first), decoded: red, green, blue, rows top to bottom.
bool ReadVideoFrame(const std::wstring& path, uint64_t index, uint32_t* width, uint32_t* height,
                    std::vector<uint8_t>* rgb, std::string* error);

}  // namespace bf6d
