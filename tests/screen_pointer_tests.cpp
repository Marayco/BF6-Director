#include <cmath>

#include "check.h"
#include "core/screen_pointer.h"

using namespace bf6d;

namespace {

bool Near(float a, float b) { return std::fabs(a - b) < 1e-3f; }

void TestAWindowThePictureSizeKeepsTheCursorWhereItIs() {
  PicturePoint at;
  CHECK(ClientToPicture(640, 360, 1280, 720, 1280, 720, &at));
  CHECK(Near(at.x, 640));
  CHECK(Near(at.y, 360));
  CHECK(ClientToPicture(0, 0, 1280, 720, 1280, 720, &at));
  CHECK(Near(at.x, 0));
  CHECK(Near(at.y, 0));
}

void TestALargerPictureStretchesTheCursorAcrossIt() {
  // A 1920x1080 picture shown in a 1280x720 window.
  PicturePoint at;
  CHECK(ClientToPicture(640, 360, 1280, 720, 1920, 1080, &at));
  CHECK(Near(at.x, 960));
  CHECK(Near(at.y, 540));
  CHECK(ClientToPicture(1280, 720, 1280, 720, 1920, 1080, &at));
  CHECK(Near(at.x, 1920));
  CHECK(Near(at.y, 1080));
}

void TestEachDirectionIsScaledOnItsOwn() {
  // The window's shape differs from the picture's: across and down scale differently.
  PicturePoint at;
  CHECK(ClientToPicture(100, 100, 1000, 500, 2000, 500, &at));
  CHECK(Near(at.x, 200));
  CHECK(Near(at.y, 100));
}

void TestACursorOutsideTheWindowLandsOutsideThePicture() {
  PicturePoint at;
  CHECK(ClientToPicture(-50, 800, 1280, 720, 1920, 1080, &at));
  CHECK(Near(at.x, -75));
  CHECK(Near(at.y, 1200));
}

void TestNoWindowOrNoPictureGivesNoPointer() {
  PicturePoint at;
  at.x = 7;
  at.y = 9;
  CHECK(!ClientToPicture(10, 10, 0, 720, 1280, 720, &at));
  CHECK(!ClientToPicture(10, 10, 1280, 0, 1280, 720, &at));
  CHECK(!ClientToPicture(10, 10, -1280, 720, 1280, 720, &at));
  CHECK(!ClientToPicture(10, 10, 1280, 720, 0, 720, &at));
  CHECK(!ClientToPicture(10, 10, 1280, 720, 1280, 0, &at));
  CHECK(Near(at.x, 7));   // left as it was
  CHECK(Near(at.y, 9));
}

}  // namespace

int main() {
  TestAWindowThePictureSizeKeepsTheCursorWhereItIs();
  TestALargerPictureStretchesTheCursorAcrossIt();
  TestEachDirectionIsScaledOnItsOwn();
  TestACursorOutsideTheWindowLandsOutsideThePicture();
  TestNoWindowOrNoPictureGivesNoPointer();
  return test::Finish("screen_pointer_tests");
}
