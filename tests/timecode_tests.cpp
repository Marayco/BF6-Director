#include "check.h"
#include "core/timecode.h"

using namespace bf6d;

namespace {

void TestFormat() {
  CHECK(FormatTimecode(0, 24) == "00:00:00:00");
  CHECK(FormatTimecode(23, 24) == "00:00:00:23");
  CHECK(FormatTimecode(24, 24) == "00:00:01:00");
  CHECK(FormatTimecode(24 * 61 + 5, 24) == "00:01:01:05");
  CHECK(FormatTimecode(60 * 60 * 30 + 29, 30) == "01:00:00:29");
  CHECK(FormatTimecode(-25, 24) == "-00:00:01:01");
  // A frame rate that makes no sense must not divide by zero.
  CHECK(FormatTimecode(10, 0) == "00:00:00:10");
}

void TestParse() {
  int64_t frame = -1;
  CHECK(ParseTimecode("48", 24, &frame) && frame == 48);
  CHECK(ParseTimecode("2:00", 24, &frame) && frame == 48);
  CHECK(ParseTimecode("1:02:03", 24, &frame) && frame == (62 * 24) + 3);
  CHECK(ParseTimecode("01:00:00:00", 24, &frame) && frame == 3600 * 24);
  CHECK(ParseTimecode(" 00:00:01:12 ", 24, &frame) && frame == 36);
  CHECK(ParseTimecode("2.5", 24, &frame) && frame == 60);     // seconds
  CHECK(ParseTimecode("0.04", 24, &frame) && frame == 1);     // rounds to the nearest frame

  frame = 777;
  CHECK(!ParseTimecode("", 24, &frame));
  CHECK(!ParseTimecode("abc", 24, &frame));
  CHECK(!ParseTimecode("1::2", 24, &frame));
  CHECK(!ParseTimecode("1:2:3:4:5", 24, &frame));
  CHECK(!ParseTimecode("00:00:01:24", 24, &frame));   // frame field must be below the rate
  CHECK(!ParseTimecode("00:61:00:00", 24, &frame));   // minutes and seconds stay below 60
  CHECK(!ParseTimecode("-5", 24, &frame));
  CHECK(frame == 777);                                 // untouched on failure
}

void TestRoundTrip() {
  for (const int fps : {24, 25, 30, 60}) {
    for (const int64_t frame : {int64_t{0}, int64_t{1}, int64_t{999}, int64_t{86399}, int64_t{1234567}}) {
      int64_t back = -1;
      CHECK(ParseTimecode(FormatTimecode(frame, fps), fps, &back) && back == frame);
    }
  }
}

void TestSevenSegment() {
  // bit 0 top, 1 top right, 2 bottom right, 3 bottom, 4 bottom left, 5 top left, 6 middle
  CHECK(SevenSegment('0') == 0b0111111);
  CHECK(SevenSegment('1') == 0b0000110);
  CHECK(SevenSegment('2') == 0b1011011);
  CHECK(SevenSegment('7') == 0b0000111);
  CHECK(SevenSegment('8') == 0b1111111);
  CHECK(SevenSegment('9') == 0b1101111);
  CHECK(SevenSegment('-') == 0b1000000);
  CHECK(SevenSegment(':') == 0);
  CHECK(SevenSegment('x') == 0);
}

}  // namespace

int main() {
  TestFormat();
  TestParse();
  TestRoundTrip();
  TestSevenSegment();
  return test::Finish("timecode_tests");
}
