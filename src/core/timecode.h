#pragma once

// Timecode for the editor: frames in, "HH:MM:SS:FF" out, and back.

#include <cstdint>
#include <string>
#include <string_view>

namespace bf6d {

// "HH:MM:SS:FF" at an integer frame rate. A negative frame gets a leading '-'.
std::string FormatTimecode(int64_t frame, int fps);

// What a person types into a timecode field: frames ("48"), "SS:FF", "MM:SS:FF",
// "HH:MM:SS:FF", or seconds with a decimal point ("2.5"). False, with *frame untouched, for
// anything else.
bool ParseTimecode(std::string_view text, int fps, int64_t* frame);

// The lit segments of a seven-segment digit: bit 0 top, 1 top right, 2 bottom right,
// 3 bottom, 4 bottom left, 5 top left, 6 middle. '-' lights the middle; other symbols none.
uint8_t SevenSegment(char symbol);

}  // namespace bf6d
