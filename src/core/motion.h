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

}  // namespace bf6d
