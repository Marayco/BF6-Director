#include "check.h"
#include "core/window_frame.h"

using namespace bf6d;
namespace bits = bf6d::window_bits;

namespace {

// The game's window as read in the running campaign (2026-12-06): WS_OVERLAPPEDWINDOW,
// visible, clipping its siblings.
constexpr uint32_t kGameStyle = 0x14CF0000;
// What a window like it usually carries in its extended style: a taskbar button and the
// raised edge Windows gives every captioned window.
constexpr uint32_t kAppWindow = 0x00040000;
constexpr uint32_t kTopmost = 0x00000008;
constexpr uint32_t kGameEx = kAppWindow | bits::kExWindowEdge;

// A 1280x720 client at (100, 131) on the screen, in a frame of Windows 11 at 100 %: 8 pixels
// of invisible sizing border on three sides and 31 of caption on top.
constexpr PixelRect kClient{100, 131, 1380, 851};
constexpr PixelRect kWindow{92, 100, 1388, 859};

bool Same(PixelRect a, PixelRect b) {
  return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}
bool Same(FrameInsets a, FrameInsets b) {
  return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

// The game hung for good (2026-12-07) after two full-screen size changes 1.7 s apart: its
// drawing threads waited on an idle graphics card inside the driver. A size change waits until
// the game has caught up with the one before.
void TestTheFirstSizeChangeNeedsNoWait() {
  SizeSettle never{};
  CHECK(MaySizeAgain(never, 1000, false, 0));
}

void TestASizeChangeWaitsForTheGameToCatchUp() {
  const SizeSettle last{10000, 500};
  // Long enough after, but the picture is not the client's size yet, or too few frames came.
  CHECK(!MaySizeAgain(last, 10000 + kSettleLeastMs + 100, false, 900));
  CHECK(!MaySizeAgain(last, 10000 + kSettleLeastMs + 100, true, 500 + kSettlePresents - 1));
  CHECK(MaySizeAgain(last, 10000 + kSettleLeastMs + 100, true, 500 + kSettlePresents));
}

void TestASizeChangeWaitsAMomentEvenWhenTheGameCaughtUp() {
  const SizeSettle last{10000, 500};
  CHECK(!MaySizeAgain(last, 10000 + kSettleLeastMs - 1, true, 5000));
}

void TestASizeChangeGoesWhenTheGameNeverCatchesUp() {
  // Minimised or not presenting for another reason: the click is not held for ever.
  const SizeSettle last{10000, 500};
  CHECK(!MaySizeAgain(last, 10000 + kSettleMostMs - 1, false, 500));
  CHECK(MaySizeAgain(last, 10000 + kSettleMostMs, false, 500));
}

void TestTheGamesStyleLosesItsCaptionAndSizingBorder() {
  const WindowStyle out = Borderless({kGameStyle, kGameEx});
  CHECK((out.style & bits::kCaption) == 0);
  CHECK((out.style & bits::kBorder) == 0);
  CHECK((out.style & bits::kDlgFrame) == 0);
  CHECK((out.style & bits::kThickFrame) == 0);
  CHECK(out.style == 0x140A0000);
}

void TestMaximiseGoesBecauseItWouldResizeThePicture() {
  const WindowStyle out = Borderless({kGameStyle, kGameEx});
  CHECK((out.style & bits::kMaximizeBox) == 0);
}

void TestMinimiseAndTheWindowMenuStay() {
  // The taskbar minimises the window on a click only while it has a minimise box, and the
  // window menu (Alt+Space) keeps Move, Minimise and Close.
  const WindowStyle out = Borderless({kGameStyle, kGameEx});
  CHECK((out.style & bits::kMinimizeBox) != 0);
  CHECK((out.style & bits::kSysMenu) != 0);
}

void TestItStaysAnOverlappedWindowAndDoesNotBecomeAPopup() {
  const WindowStyle out = Borderless({kGameStyle, kGameEx});
  CHECK((out.style & bits::kPopup) == 0);
}

void TestStateBitsAreNotTouched() {
  const uint32_t state = bits::kVisible | bits::kMinimize | bits::kMaximize | bits::kClipSiblings | bits::kClipChildren;
  const WindowStyle out = Borderless({kGameStyle | state, kGameEx});
  CHECK((out.style & state) == state);
  const WindowStyle hidden = Borderless({kGameStyle & ~bits::kVisible, kGameEx});
  CHECK((hidden.style & bits::kVisible) == 0);
}

void TestEdgesComeOffTheExtendedStyleAndNothingElse() {
  const uint32_t edges = bits::kExDlgModalFrame | bits::kExWindowEdge | bits::kExClientEdge | bits::kExStaticEdge;
  const WindowStyle out = Borderless({kGameStyle, edges | kAppWindow | kTopmost});
  CHECK(out.ex == (kAppWindow | kTopmost));
}

void TestGoingBorderlessTwiceIsGoingOnce() {
  const WindowStyle once = Borderless({kGameStyle, kGameEx});
  const WindowStyle twice = Borderless(once);
  CHECK(once.style == twice.style);
  CHECK(once.ex == twice.ex);
}

void TestTheGamesWindowHasAFrameAndTheBorderlessOneHasNone() {
  CHECK(HasFrame({kGameStyle, kGameEx}));
  CHECK(!HasFrame(Borderless({kGameStyle, kGameEx})));
}

void TestEachFramingBitIsAFrameOnItsOwn() {
  CHECK(HasFrame({bits::kVisible | bits::kBorder, 0}));
  CHECK(HasFrame({bits::kVisible | bits::kDlgFrame, 0}));
  CHECK(HasFrame({bits::kVisible | bits::kThickFrame, 0}));
  CHECK(HasFrame({bits::kVisible, bits::kExClientEdge}));
  CHECK(HasFrame({bits::kVisible, bits::kExStaticEdge}));
  CHECK(HasFrame({bits::kVisible, bits::kExDlgModalFrame}));
}

void TestAWindowWithoutFramingBitsHasNoFrame() {
  // The game's own borderless full screen, for one: a popup and nothing else. The plugin
  // leaves such a window alone.
  CHECK(!HasFrame({bits::kPopup | bits::kVisible, kAppWindow}));
  CHECK(!HasFrame({bits::kVisible | bits::kSysMenu | bits::kMinimizeBox | bits::kMaximizeBox, 0}));
  // The raised edge alone draws nothing: Windows draws it on a caption or a sizing border.
  CHECK(!HasFrame({bits::kVisible, bits::kExWindowEdge}));
}

void TestRestoringPutsTheGamesStyleBackExactly() {
  const WindowStyle game{kGameStyle, kGameEx};
  const WindowStyle back = Restored(Borderless(game), game);
  CHECK(back.style == game.style);
  CHECK(back.ex == game.ex);
}

void TestRestoringKeepsTheWindowsStateAsItIsNow() {
  const WindowStyle game{kGameStyle, kGameEx};
  // Minimised while it had no frame: it stays minimised with its frame back.
  WindowStyle now = Borderless(game);
  now.style |= bits::kMinimize;
  CHECK((Restored(now, game).style & bits::kMinimize) != 0);
  // Minimised when the frame was taken, and no more: it does not minimise again.
  const WindowStyle minimised_then{kGameStyle | bits::kMinimize, kGameEx};
  CHECK((Restored(Borderless(game), minimised_then).style & bits::kMinimize) == 0);
  // Something the game changed since that has nothing to do with the frame stays changed.
  now = Borderless(game);
  now.style |= bits::kClipChildren;
  now.ex |= kTopmost;
  const WindowStyle back = Restored(now, game);
  CHECK((back.style & bits::kClipChildren) != 0);
  CHECK((back.ex & kTopmost) != 0);
  CHECK((back.style & bits::kCaption) == bits::kCaption);
}

void TestInsetsAreHowFarTheFrameStandsOutOfTheClient() {
  const FrameInsets insets = InsetsOf(kWindow, kClient);
  CHECK(Same(insets, FrameInsets{8, 31, 8, 8}));
}

void TestTheWindowAroundAClientIsTheClientWithItsInsets() {
  CHECK(Same(WindowAround(kClient, FrameInsets{8, 31, 8, 8}), kWindow));
}

void TestWithoutAFrameTheWindowIsTheClient() {
  const PixelRect window = WindowAround(kClient, FrameInsets{});
  CHECK(Same(window, kClient));
  CHECK(window.width() == 1280);
  CHECK(window.height() == 720);
}

void TestTheClientKeepsItsPlaceAndSizeThroughBorderlessAndBack() {
  const FrameInsets insets = InsetsOf(kWindow, kClient);
  const PixelRect borderless = WindowAround(kClient, FrameInsets{});
  CHECK(Same(borderless, kClient));
  // The frame comes back around the client where it is, so the window is where it was.
  CHECK(Same(WindowAround(borderless, insets), kWindow));
}

void TestAfterADragTheFrameComesBackAroundTheMovedClient() {
  const FrameInsets insets = InsetsOf(kWindow, kClient);
  const PixelRect moved{kClient.left - 300, kClient.top + 40, kClient.right - 300, kClient.bottom + 40};
  const PixelRect window = WindowAround(moved, insets);
  CHECK(Same(window, PixelRect{kWindow.left - 300, kWindow.top + 40, kWindow.right - 300, kWindow.bottom + 40}));
  CHECK(window.width() == kWindow.width());
}

void TestMeasuredInsetsAreUsedWhenTheyShowAFrame() {
  const FrameInsets measured{8, 31, 8, 8};
  const FrameInsets computed{9, 38, 9, 9};   // a different DPI's idea of the same frame
  CHECK(Same(RestoreInsets(measured, computed), measured));
}

void TestComputedInsetsStandInWhenTheFrameWasNeverDrawn() {
  // The game put its style back without asking Windows to draw the frame: its window still
  // measures as the bare client.
  const FrameInsets computed{8, 31, 8, 8};
  CHECK(Same(RestoreInsets(FrameInsets{}, computed), computed));
  CHECK(Same(RestoreInsets(FrameInsets{-2, 31, 8, 8}, computed), computed));
}

void TestACorrectClientNeedsNoCorrection() {
  CHECK(Same(CorrectedWindow(kWindow, kClient, kClient), kWindow));
}

void TestACorrectionMovesEachEdgeOfTheWindowByTheClientsError() {
  // Two pixels too small on the right and at the bottom, one too far left.
  const PixelRect now{kClient.left - 1, kClient.top, kClient.right - 2, kClient.bottom - 2};
  const PixelRect fixed = CorrectedWindow(kWindow, now, kClient);
  CHECK(Same(fixed, PixelRect{kWindow.left + 1, kWindow.top, kWindow.right + 2, kWindow.bottom + 2}));
}

void TestTheWindowFollowsTheCursor() {
  const PixelPoint at = DragPosition({100, 50}, {300, 60}, {350, 40});
  CHECK(at.x == 150);
  CHECK(at.y == 30);
}

void TestAPressWithoutMovementLeavesTheWindowWhereItIs() {
  const PixelPoint at = DragPosition({100, 50}, {300, 60}, {300, 60});
  CHECK(at.x == 100);
  CHECK(at.y == 50);
}

void TestDraggingWorksLeftOfAndAboveThePrimaryScreen() {
  const PixelPoint at = DragPosition({-1500, 100}, {-1400, 110}, {-1600, -200});
  CHECK(at.x == -1700);
  CHECK(at.y == -210);
}

void TestTheGrabbedPointStaysUnderTheCursor() {
  const PixelPoint window{40, 70};
  const PixelPoint press{612, 84};
  const PixelPoint cursors[] = {{0, 0}, {1919, 1079}, {-800, 300}, {613, 84}};
  for (const PixelPoint& now : cursors) {
    const PixelPoint at = DragPosition(window, press, now);
    CHECK(now.x - at.x == press.x - window.x);
    CHECK(now.y - at.y == press.y - window.y);
  }
}

// --- the picture's size -----------------------------------------------------------------

// The person's screens (2026-12-06): two of 1920x1080, the second left of the first; the
// taskbar takes the bottom 48 pixels of the first and the top two are kept free.
constexpr PixelRect kScreen{0, 0, 1920, 1080};
constexpr PixelRect kWork{0, 2, 1920, 1032};
constexpr PixelRect kLeftScreen{-1920, -47, 0, 1033};
// The game's picture as it was, without its frame: 1280x720 at (458, 168).
constexpr PixelRect kPicture{458, 168, 1738, 888};

bool SameSizes(const std::vector<PixelSize>& sizes, std::initializer_list<PixelSize> wanted) {
  if (sizes.size() != wanted.size()) return false;
  size_t i = 0;
  for (const PixelSize& size : wanted) {
    if (sizes[i].width != size.width || sizes[i].height != size.height) return false;
    ++i;
  }
  return true;
}

void TestTheSizesOfferedAreTheWidescreenOnesThatFitTheScreen() {
  CHECK(SameSizes(PictureSizes(kScreen), {{1280, 720}, {1600, 900}, {1920, 1080}}));
  CHECK(SameSizes(PictureSizes(PixelRect{0, 0, 2560, 1440}), {{1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}}));
  CHECK(SameSizes(PictureSizes(PixelRect{0, 0, 3840, 2160}),
                  {{1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3840, 2160}}));
  // A screen of another shape offers the ones that fit on it.
  CHECK(SameSizes(PictureSizes(PixelRect{0, 0, 3440, 1440}), {{1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}}));
  CHECK(SameSizes(PictureSizes(PixelRect{0, 0, 1366, 768}), {{1280, 720}}));
  CHECK(SameSizes(PictureSizes(kLeftScreen), {{1280, 720}, {1600, 900}, {1920, 1080}}));
}

void TestAScreenTooSmallForAnyOffersNone() {
  CHECK(PictureSizes(PixelRect{0, 0, 1024, 768}).empty());
  CHECK(PictureSizes(PixelRect{}).empty());
}

void TestALargerPictureGrowsAroundItsMiddle() {
  const PixelRect out = ResizedClient(kPicture, FrameInsets{}, 1600, 900, kScreen, kWork);
  CHECK(Same(out, PixelRect{298, 78, 1898, 978}));
  CHECK(out.width() == 1600);
  CHECK(out.height() == 900);
}

void TestASmallerPictureShrinksAroundItsMiddle() {
  const PixelRect from{298, 78, 1898, 978};
  CHECK(Same(ResizedClient(from, FrameInsets{}, 1280, 720, kScreen, kWork), kPicture));
}

void TestTheSameSizeStaysWhereItIs() {
  CHECK(Same(ResizedClient(kPicture, FrameInsets{}, 1280, 720, kScreen, kWork), kPicture));
}

void TestAGrownPictureIsMovedBackOntoTheWorkArea() {
  // Near the bottom right corner: grown around its middle it would reach past the screen's
  // right edge and under the taskbar.
  const PixelRect near_corner{600, 300, 1880, 1020};
  const PixelRect out = ResizedClient(near_corner, FrameInsets{}, 1600, 900, kScreen, kWork);
  CHECK(Same(out, PixelRect{320, 132, 1920, 1032}));
}

void TestThePictureAsLargeAsTheScreenCoversIt() {
  // Taller than the work area: it covers the taskbar, as a borderless full screen does.
  CHECK(Same(ResizedClient(kPicture, FrameInsets{}, 1920, 1080, kScreen, kWork), kScreen));
}

void TestTheFrameStaysOnTheScreenWithThePicture() {
  // With the game's frame on (the editor is down), the frame must fit on the work area too.
  const FrameInsets frame{8, 31, 8, 8};
  const PixelRect out = ResizedClient(kClient, frame, 1600, 900, kScreen, kWork);
  CHECK(Same(out, PixelRect{8, 41, 1608, 941}));
  const PixelRect window = WindowAround(out, frame);
  CHECK(window.left >= kWork.left && window.top >= kWork.top && window.right <= kWork.right &&
        window.bottom <= kWork.bottom);
}

void TestAPictureLargerThanTheScreenStartsAtItsCorner() {
  CHECK(Same(ResizedClient(kPicture, FrameInsets{}, 2560, 1440, kScreen, kWork), PixelRect{0, 0, 2560, 1440}));
  const PixelRect left{-1500, 100, -220, 820};
  CHECK(Same(ResizedClient(left, FrameInsets{}, 2560, 1440, kLeftScreen, kLeftScreen),
             PixelRect{-1920, -47, 640, 1393}));
}

void TestAPictureOnTheLeftScreenStaysOnIt() {
  const PixelRect left{-1500, 100, -220, 820};
  const PixelRect out = ResizedClient(left, FrameInsets{}, 1920, 1080, kLeftScreen, kLeftScreen);
  CHECK(Same(out, kLeftScreen));
}

// --- full screen ----------------------------------------------------------------------------

void TestFullScreenFillsTheWorkAreaAndLeavesTheTaskbarInView() {
  const FullScreenMove move = ToggledFullScreen(kPicture, FrameInsets{}, kScreen, kWork, PixelRect{});
  CHECK(move.entering);
  CHECK(Same(move.client, kWork));
  CHECK(move.client.bottom <= kWork.bottom);   // the taskbar's 48 pixels stay clear
}

void TestAPictureThatFillsTheWorkAreaIsFullScreen() {
  CHECK(FillsScreen(kWork, kScreen, kWork));
  CHECK(!FillsScreen(kPicture, kScreen, kWork));
  // One pixel short of it is a window that happens to be large.
  CHECK(!FillsScreen(PixelRect{0, 2, 1920, 1031}, kScreen, kWork));
}

void TestOneThatCoversTheWholeScreenIsFullScreenToo() {
  // The game's own full screen, or the editor's before 0.14.3: it goes back too, not further.
  CHECK(FillsScreen(kScreen, kScreen, kWork));
  const FullScreenMove move = ToggledFullScreen(kScreen, FrameInsets{}, kScreen, kWork, kPicture);
  CHECK(!move.entering);
  CHECK(Same(move.client, kPicture));
}

void TestFullScreenGoesBackToWhereAndAsLargeAsThePictureWas() {
  const FullScreenMove in = ToggledFullScreen(kPicture, FrameInsets{}, kScreen, kWork, PixelRect{});
  const FullScreenMove out = ToggledFullScreen(in.client, FrameInsets{}, kScreen, kWork, kPicture);
  CHECK(!out.entering);
  CHECK(Same(out.client, kPicture));
}

void TestWithNothingToGoBackToItIs1280x720AroundTheMiddle() {
  const FullScreenMove move = ToggledFullScreen(kWork, FrameInsets{}, kScreen, kWork, PixelRect{});
  CHECK(!move.entering);
  CHECK(Same(move.client, PixelRect{320, 157, 1600, 877}));
}

void TestATaskbarOnAnySideStaysInView() {
  const PixelRect left_bar{48, 0, 1920, 1080};
  const PixelRect top_bar{0, 48, 1920, 1080};
  CHECK(Same(ToggledFullScreen(kPicture, FrameInsets{}, kScreen, left_bar, PixelRect{}).client, left_bar));
  CHECK(Same(ToggledFullScreen(kPicture, FrameInsets{}, kScreen, top_bar, PixelRect{}).client, top_bar));
}

void TestWithoutATaskbarFullScreenCoversTheScreen() {
  // The left screen has none (its work area is the whole of it), and neither has a screen whose
  // taskbar hides itself.
  const PixelRect left{-1500, 100, -220, 820};
  const FullScreenMove move = ToggledFullScreen(left, FrameInsets{}, kLeftScreen, kLeftScreen, PixelRect{});
  CHECK(move.entering);
  CHECK(Same(move.client, kLeftScreen));
  CHECK(FillsScreen(kLeftScreen, kLeftScreen, kLeftScreen));
}

// --- resizing by the edges ----------------------------------------------------------------

using namespace window_edge;

void TestTheMiddleOfTheWindowIsNoEdge() {
  CHECK(EdgesAt(640, 360, 1280, 720, 6, 16) == 0);
  CHECK(EdgesAt(6, 360, 1280, 720, 6, 16) == 0);       // just inside the band
}

void TestEachSideHasItsBand() {
  CHECK(EdgesAt(0, 360, 1280, 720, 6, 16) == kLeft);
  CHECK(EdgesAt(5.5f, 360, 1280, 720, 6, 16) == kLeft);
  CHECK(EdgesAt(1279, 360, 1280, 720, 6, 16) == kRight);
  CHECK(EdgesAt(1274.5f, 360, 1280, 720, 6, 16) == kRight);
  CHECK(EdgesAt(640, 0, 1280, 720, 6, 16) == kTop);
  CHECK(EdgesAt(640, 719, 1280, 720, 6, 16) == kBottom);
}

void TestCornersReachAlongBothSides() {
  // A corner is easier to hit than the band: it reaches `corner` pixels along each side.
  CHECK(EdgesAt(0, 0, 1280, 720, 6, 16) == (kLeft | kTop));
  CHECK(EdgesAt(12, 2, 1280, 720, 6, 16) == (kLeft | kTop));
  CHECK(EdgesAt(2, 12, 1280, 720, 6, 16) == (kLeft | kTop));
  CHECK(EdgesAt(1279, 0, 1280, 720, 6, 16) == (kRight | kTop));
  CHECK(EdgesAt(0, 719, 1280, 720, 6, 16) == (kLeft | kBottom));
  CHECK(EdgesAt(1270, 716, 1280, 720, 6, 16) == (kRight | kBottom));
  CHECK(EdgesAt(20, 2, 1280, 720, 6, 16) == kTop);    // past the corner's reach
}

void TestOutsideTheWindowIsNoEdge() {
  CHECK(EdgesAt(-1, 360, 1280, 720, 6, 16) == 0);
  CHECK(EdgesAt(1280, 360, 1280, 720, 6, 16) == 0);
  CHECK(EdgesAt(640, 720, 1280, 720, 6, 16) == 0);
  CHECK(EdgesAt(0, 0, 0, 0, 6, 16) == 0);
}

void TestAPictureThatFillsItsScreenHasNoEdges() {
  // Like a maximised window: the pointer pushed into the screen's top right corner is on Close,
  // not on two sides to drag.
  CHECK(EdgesAt(1919, 0, 1920, 1030, 5, 18, true) == 0);
  CHECK(EdgesAt(0, 500, 1920, 1030, 5, 18, true) == 0);
  CHECK(EdgesAt(960, 1029, 1920, 1030, 5, 18, true) == 0);
  // The same points of a window that does not fill its screen are its sides.
  CHECK(EdgesAt(1919, 0, 1920, 1030, 5, 18, false) == (kRight | kTop));
  CHECK(EdgesAt(0, 500, 1920, 1030, 5, 18, false) == kLeft);
}

void TestDraggingTheRightEdgeWidensTheClient() {
  const PixelRect out = DraggedClient(kPicture, kRight, {1737, 500}, {1837, 540}, 960, 540);
  CHECK(Same(out, PixelRect{458, 168, 1838, 888}));
}

void TestDraggingTheLeftEdgeMovesItAndKeepsTheRight() {
  const PixelRect out = DraggedClient(kPicture, kLeft, {458, 500}, {358, 520}, 960, 540);
  CHECK(Same(out, PixelRect{358, 168, 1738, 888}));
}

void TestACornerMovesBothOfItsSides() {
  const PixelRect out = DraggedClient(kPicture, kRight | kBottom, {1737, 887}, {1897, 977}, 960, 540);
  CHECK(Same(out, PixelRect{458, 168, 1898, 978}));
  const PixelRect top_left = DraggedClient(kPicture, kLeft | kTop, {458, 168}, {300, 100}, 960, 540);
  CHECK(Same(top_left, PixelRect{300, 100, 1738, 888}));
}

void TestTheClientDoesNotShrinkBelowTheSmallest() {
  // The right edge dragged far to the left stops 960 pixels from the left one.
  CHECK(Same(DraggedClient(kPicture, kRight, {1737, 500}, {200, 500}, 960, 540), PixelRect{458, 168, 1418, 888}));
  // The top edge dragged far down stops 540 pixels above the bottom one.
  CHECK(Same(DraggedClient(kPicture, kTop, {900, 168}, {900, 2000}, 960, 540), PixelRect{458, 348, 1738, 888}));
  // The left edge dragged past the right one stops too.
  CHECK(Same(DraggedClient(kPicture, kLeft, {458, 500}, {3000, 500}, 960, 540), PixelRect{778, 168, 1738, 888}));
}

void TestNoEdgesLeavesTheClientAsItIs() {
  CHECK(Same(DraggedClient(kPicture, 0, {600, 400}, {900, 100}, 960, 540), kPicture));
}

}  // namespace

int main() {
  TestTheGamesStyleLosesItsCaptionAndSizingBorder();
  TestMaximiseGoesBecauseItWouldResizeThePicture();
  TestMinimiseAndTheWindowMenuStay();
  TestItStaysAnOverlappedWindowAndDoesNotBecomeAPopup();
  TestStateBitsAreNotTouched();
  TestEdgesComeOffTheExtendedStyleAndNothingElse();
  TestGoingBorderlessTwiceIsGoingOnce();
  TestTheGamesWindowHasAFrameAndTheBorderlessOneHasNone();
  TestEachFramingBitIsAFrameOnItsOwn();
  TestAWindowWithoutFramingBitsHasNoFrame();
  TestRestoringPutsTheGamesStyleBackExactly();
  TestRestoringKeepsTheWindowsStateAsItIsNow();
  TestInsetsAreHowFarTheFrameStandsOutOfTheClient();
  TestTheWindowAroundAClientIsTheClientWithItsInsets();
  TestWithoutAFrameTheWindowIsTheClient();
  TestTheClientKeepsItsPlaceAndSizeThroughBorderlessAndBack();
  TestAfterADragTheFrameComesBackAroundTheMovedClient();
  TestMeasuredInsetsAreUsedWhenTheyShowAFrame();
  TestComputedInsetsStandInWhenTheFrameWasNeverDrawn();
  TestACorrectClientNeedsNoCorrection();
  TestACorrectionMovesEachEdgeOfTheWindowByTheClientsError();
  TestTheWindowFollowsTheCursor();
  TestAPressWithoutMovementLeavesTheWindowWhereItIs();
  TestDraggingWorksLeftOfAndAboveThePrimaryScreen();
  TestTheGrabbedPointStaysUnderTheCursor();
  TestTheSizesOfferedAreTheWidescreenOnesThatFitTheScreen();
  TestAScreenTooSmallForAnyOffersNone();
  TestALargerPictureGrowsAroundItsMiddle();
  TestASmallerPictureShrinksAroundItsMiddle();
  TestTheSameSizeStaysWhereItIs();
  TestAGrownPictureIsMovedBackOntoTheWorkArea();
  TestThePictureAsLargeAsTheScreenCoversIt();
  TestTheFrameStaysOnTheScreenWithThePicture();
  TestAPictureLargerThanTheScreenStartsAtItsCorner();
  TestAPictureOnTheLeftScreenStaysOnIt();
  TestFullScreenFillsTheWorkAreaAndLeavesTheTaskbarInView();
  TestAPictureThatFillsTheWorkAreaIsFullScreen();
  TestOneThatCoversTheWholeScreenIsFullScreenToo();
  TestFullScreenGoesBackToWhereAndAsLargeAsThePictureWas();
  TestWithNothingToGoBackToItIs1280x720AroundTheMiddle();
  TestATaskbarOnAnySideStaysInView();
  TestWithoutATaskbarFullScreenCoversTheScreen();
  TestTheMiddleOfTheWindowIsNoEdge();
  TestEachSideHasItsBand();
  TestCornersReachAlongBothSides();
  TestOutsideTheWindowIsNoEdge();
  TestAPictureThatFillsItsScreenHasNoEdges();
  TestDraggingTheRightEdgeWidensTheClient();
  TestDraggingTheLeftEdgeMovesItAndKeepsTheRight();
  TestACornerMovesBothOfItsSides();
  TestTheClientDoesNotShrinkBelowTheSmallest();
  TestNoEdgesLeavesTheClientAsItIs();
  TestTheFirstSizeChangeNeedsNoWait();
  TestASizeChangeWaitsForTheGameToCatchUp();
  TestASizeChangeWaitsAMomentEvenWhenTheGameCaughtUp();
  TestASizeChangeGoesWhenTheGameNeverCatchesUp();
  return test::Finish("window_frame_tests");
}
