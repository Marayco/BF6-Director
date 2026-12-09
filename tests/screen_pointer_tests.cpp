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

constexpr uint32_t kLeft = 1u;
constexpr uint32_t kRight = 2u;

// Regression: behind another window the editor heard nothing, so the click that brought the game
// forward was lost and a second one was needed.
void TestBehindAnotherWindowThePointerOverTheGameIsHeard() {
  PointerGate gate;
  const PointerGate::Heard over = gate.Frame(false, true, 0);
  CHECK(over.pointer);    // the title bar and the sides light up under it
  CHECK(!over.keys);      // the keyboard is another window's
  CHECK(over.buttons == 0);
  const PointerGate::Heard pressed = gate.Frame(false, true, kLeft);
  CHECK(pressed.pointer);
  CHECK(pressed.buttons == kLeft);   // the first click is the editor's: a drag of the bar begins
}

void TestBehindAnotherWindowThePointerElsewhereIsNotHeard() {
  PointerGate gate;
  const PointerGate::Heard away = gate.Frame(false, false, kLeft);
  CHECK(!away.pointer);
  CHECK(!away.keys);
  CHECK(away.buttons == 0);   // a click in another app is not the editor's (it used to close its menus)
}

void TestInFrontEverythingIsHeardAsBefore() {
  PointerGate gate;
  const PointerGate::Heard front = gate.Frame(true, false, 0);   // outside the window too: a drag that leaves goes on
  CHECK(front.pointer);
  CHECK(front.keys);
  CHECK(gate.Frame(true, true, kRight).buttons == kRight);
}

void TestAButtonPressedElsewhereIsUpUntilLetGo() {
  PointerGate gate;
  gate.Frame(false, false, kLeft);                       // pressed over another app
  const PointerGate::Heard arrived = gate.Frame(false, true, kLeft);   // and dragged onto the game, still held
  CHECK(arrived.pointer);
  CHECK(arrived.buttons == 0);                           // not a click of the editor's
  CHECK(gate.Frame(false, true, kLeft).buttons == 0);
  CHECK(gate.Frame(false, true, 0).buttons == 0);        // let go
  CHECK(gate.Frame(false, true, kLeft).buttons == kLeft);   // the next press is the editor's
}

void TestAPressOfTheEditorsKeepsThePointerUntilLetGo() {
  // A side pressed behind another window and dragged outward: the cursor leaves the window, and the
  // resize goes on until the button comes up, as a window that captured the mouse would have it.
  PointerGate gate;
  gate.Frame(false, true, 0);
  CHECK(gate.Frame(false, true, kLeft).buttons == kLeft);
  const PointerGate::Heard outside = gate.Frame(false, false, kLeft);
  CHECK(outside.pointer);
  CHECK(outside.buttons == kLeft);
  CHECK(!outside.keys);
  const PointerGate::Heard let_go = gate.Frame(false, false, 0);
  CHECK(!let_go.pointer);
  CHECK(let_go.buttons == 0);
}

void TestAwayForgetsTheEditorsButtons() {
  // Flying the camera, or the editor hidden: everything held then counts as pressed elsewhere.
  PointerGate gate;
  CHECK(gate.Frame(true, true, kLeft).buttons == kLeft);
  gate.Away(kLeft | kRight);
  const PointerGate::Heard back = gate.Frame(true, true, kLeft | kRight);
  CHECK(back.pointer);
  CHECK(back.buttons == 0);
  CHECK(gate.Frame(true, true, kLeft).buttons == 0);    // the right let go, the left still held from before
  CHECK(gate.Frame(true, true, 0).buttons == 0);
  CHECK(gate.Frame(true, true, kRight).buttons == kRight);
}

// A frame of the editor in front of everything, as the overlay sees it.
PointerGate::Moment InFront(uint64_t showing, uint32_t down) {
  PointerGate::Moment now;
  now.showing = showing;
  now.in_front = true;
  now.down = down;
  return now;
}

// Regression (review 2026-12-09): while a take recorded, the gate heard nothing, so the button the
// person fired with in first person became the editor's on the first frame after the take: a click
// at the cursor that nobody made. Every frame drawn goes through Hear, a take's too, and a take's
// frame is Away. (The first version of this test drove Away and Frame by hand and could not fail.)
void TestAButtonHeldThroughATakeIsNotTheEditorsAfter() {
  PointerGate gate;
  PointerGate::Moment now = InFront(1, 0);
  CHECK(gate.Hear(now).pointer);
  now.taking = true;                     // Record: first person, only the timer is drawn
  CHECK(!gate.Hear(now).pointer);
  now.down = kLeft;                      // the person fires
  const PointerGate::Heard firing = gate.Hear(now);
  CHECK(!firing.pointer);
  CHECK(!firing.keys);
  CHECK(firing.buttons == 0);
  CHECK(gate.Hear(now).buttons == 0);
  now.taking = false;                    // the take stopped by its key, still firing
  const PointerGate::Heard after = gate.Hear(now);
  CHECK(after.pointer);
  CHECK(after.buttons == 0);
  now.down = 0;
  CHECK(gate.Hear(now).buttons == 0);
  now.down = kLeft;
  CHECK(gate.Hear(now).buttons == kLeft);   // the next press is the editor's
}

// The press that started a take (Record in the top bar) and is still held when it ends is not the
// editor's either: Dear ImGui was told every button was up through the take, so held again after it
// would be a fresh click.
void TestAnEditorsPressHeldIntoATakeIsNotItsAfter() {
  PointerGate gate;
  PointerGate::Moment now = InFront(1, kLeft);
  gate.Hear(InFront(1, 0));
  CHECK(gate.Hear(now).buttons == kLeft);   // the click on Record
  now.taking = true;
  CHECK(gate.Hear(now).buttons == 0);
  now.taking = false;
  CHECK(gate.Hear(now).buttons == 0);
}

// Regression (review 2026-12-09): the overlay told the gate of a new showing by a call of its own, and
// no test would have seen it go missing. Hear tells it: the first frame of a showing is Away.
void TestHearTellsTheGateOfANewShowing() {
  PointerGate gate;
  CHECK(gate.Hear(InFront(1, kRight)).buttons == 0);   // the first frame of all, a button already held
  CHECK(gate.Hear(InFront(1, 0)).buttons == 0);
  CHECK(gate.Hear(InFront(1, kRight)).buttons == kRight);   // the editor's press, then it is hidden
  const PointerGate::Heard shown = gate.Hear(InFront(2, kLeft | kRight));   // shown again, both held
  CHECK(shown.pointer);
  CHECK(shown.buttons == 0);
  CHECK(gate.Hear(InFront(2, kLeft)).buttons == 0);
  CHECK(gate.Hear(InFront(2, 0)).buttons == 0);
  CHECK(gate.Hear(InFront(2, kLeft)).buttons == kLeft);
}

// While the right button flies the camera, or the cursor cannot be found, the editor hears nothing, and
// what is held then is not its own after.
void TestHearAFlightOrNoCursorIsAway() {
  PointerGate gate;
  PointerGate::Moment now = InFront(1, 0);
  CHECK(gate.Hear(now).pointer);
  now.steering = true;
  now.down = kRight;
  CHECK(!gate.Hear(now).pointer);
  now.down = kRight | kLeft;             // a left press while flying
  CHECK(gate.Hear(now).buttons == 0);
  now.steering = false;
  now.down = kLeft;                      // the flight ends, the left still held
  const PointerGate::Heard landed = gate.Hear(now);
  CHECK(landed.pointer);
  CHECK(landed.buttons == 0);
  now.down = 0;
  CHECK(gate.Hear(now).buttons == 0);
  now.cursor = false;
  now.down = kLeft;
  const PointerGate::Heard lost = gate.Hear(now);
  CHECK(!lost.pointer);
  CHECK(lost.buttons == 0);
  now.cursor = true;
  CHECK(gate.Hear(now).buttons == 0);    // pressed while the cursor was lost
  now.down = 0;
  gate.Hear(now);
  now.down = kLeft;
  CHECK(gate.Hear(now).buttons == kLeft);
}

// With nothing in the way Hear is Frame: behind another window the pointer over the game is heard and
// the keys are not.
void TestHearBehindAnotherWindowIsFrame() {
  PointerGate gate;
  PointerGate::Moment now;
  now.showing = 1;
  now.over_host = true;
  const PointerGate::Heard over = gate.Hear(now);
  CHECK(over.pointer);
  CHECK(!over.keys);
  now.down = kLeft;
  CHECK(gate.Hear(now).buttons == kLeft);
  now.over_host = false;
  now.down = 0;
  CHECK(!gate.Hear(now).pointer);
}

// Regression (review 2026-12-09): while the editor is hidden no frame of it is drawn and the gate hears
// nothing. Shown again with a button held, that button is somebody else's press, not a click of the
// editor's; a press it already had before it was hidden is let go of too.
void TestShownAgainWhatIsHeldIsNotTheEditors() {
  PointerGate gate;
  gate.Showing(1, 0);
  CHECK(gate.Frame(true, true, kRight).buttons == kRight);   // the editor's press, then it is hidden
  gate.Showing(2, kLeft | kRight);                           // shown again, both held
  const PointerGate::Heard shown = gate.Frame(true, true, kLeft | kRight);
  CHECK(shown.pointer);
  CHECK(shown.buttons == 0);
  gate.Showing(2, 0);                                        // the same showing: nothing new
  CHECK(gate.Frame(true, true, 0).buttons == 0);
  gate.Showing(2, kLeft);
  CHECK(gate.Frame(true, true, kLeft).buttons == kLeft);
  // The first frame of all is a showing too: a button held when the editor first comes is not its.
  PointerGate first;
  first.Showing(1, kLeft);
  CHECK(first.Frame(true, true, kLeft).buttons == 0);
}

}  // namespace

int main() {
  TestAWindowThePictureSizeKeepsTheCursorWhereItIs();
  TestALargerPictureStretchesTheCursorAcrossIt();
  TestEachDirectionIsScaledOnItsOwn();
  TestACursorOutsideTheWindowLandsOutsideThePicture();
  TestNoWindowOrNoPictureGivesNoPointer();
  TestBehindAnotherWindowThePointerOverTheGameIsHeard();
  TestBehindAnotherWindowThePointerElsewhereIsNotHeard();
  TestInFrontEverythingIsHeardAsBefore();
  TestAButtonPressedElsewhereIsUpUntilLetGo();
  TestAPressOfTheEditorsKeepsThePointerUntilLetGo();
  TestAwayForgetsTheEditorsButtons();
  TestAButtonHeldThroughATakeIsNotTheEditorsAfter();
  TestAnEditorsPressHeldIntoATakeIsNotItsAfter();
  TestShownAgainWhatIsHeldIsNotTheEditors();
  TestHearTellsTheGateOfANewShowing();
  TestHearAFlightOrNoCursorIsAway();
  TestHearBehindAnotherWindowIsFrame();
  return test::Finish("screen_pointer_tests");
}
