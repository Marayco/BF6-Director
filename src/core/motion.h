#pragma once

// The editor's small motions (user, 2026-12-06: "tiny subtle smooth animations , like a smooth
// transfer when changing tabs"): a value that moves to where it is wanted over a short time,
// never past it, and the same at any frame rate.

namespace bf6d {

// `value` moved toward `target` for `dt` seconds, so that about 95% of the way is covered in
// `seconds`. It arrives exactly once within a thousandth of the way, or when the frame is long.
// No time to take (`seconds` <= 0), or a value or a time that cannot be read: the target. A
// negative `dt` moves nothing.
float Approach(float value, float target, float dt, float seconds);

// A share of the way from 0 to 1 shown so that it starts quick and settles (cubic).
float EaseOut(float t);

// A window of its own as it opens (user, 2026-12-07: "when i press the settings for stuff like
// DOF i want it to do a pop out animation"): it grows from nine tenths of its size to the whole
// of it about the point it comes out of, fading in as it does, quick at first and settling, in
// kOpenSeconds.
constexpr float kOpenSeconds = 0.18f;

struct Opening {
  float scale = 1;   // of its size
  float alpha = 1;   // 0 unseen, 1 solid
  bool done() const { return scale >= 1 && alpha >= 1; }   // it is open: drawn as it is
};

// How it looks `seconds` after it began to open; before it began, as it begins. From
// kOpenSeconds on it is open, scale and alpha exactly 1, and so for a time that cannot be read:
// a window is never left half shown.
Opening OpeningAt(float seconds);

// The time since it began to open, a frame of `dt` seconds later. A frame of no time, or of time
// running backwards, moves nothing; one whose length cannot be read opens it at once.
float OpeningTime(float seconds, float dt);

}  // namespace bf6d
