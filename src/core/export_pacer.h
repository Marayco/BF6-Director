#pragma once

// How fast the world runs while a video is exported.
//
// A video frame is placed, waited for, read and written; the world runs meanwhile, slowed, so that
// from one frame to the next it moves on by one frame of the video. How long a frame takes is not
// known beforehand: at 2x detail it took 0.27 s where the plan said 0.12 (2026-12-18), and a world
// slowed for the plan ran 2.2 times too fast in the video. ExportPacer steers the world's scale from
// what the frames really took: it keeps how much of the world's time has been given since the first
// frame, and asks for the scale that brings the world to where the next frame wants it, in the time
// the frames have been taking.

namespace bf6d {

class ExportPacer {
 public:
  // `per_frame`: the world's seconds (at scale 1) a frame of the video stands for; `planned`: the
  // wall seconds a frame was planned to take.
  ExportPacer(double per_frame, double planned);

  // The scale to run the world at from now, frame `index` being placed `now` wall seconds after the
  // first one was.
  double Next(int index, double now);

  // The world's seconds given so far (at scale 1), and the seconds a frame takes now (smoothed).
  double given() const { return given_; }
  double frame_seconds() const { return each_; }

 private:
  double per_ = 0;
  double nominal_ = 0;
  double each_ = 0;
  double given_ = 0;
  double last_scale_ = 0;
  double last_now_ = 0;
  bool started_ = false;
};

}  // namespace bf6d
