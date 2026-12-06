#include "check.h"
#include "core/director_keys.h"

using namespace bf6d;

namespace {

// Virtual-key codes, as Windows numbers them.
constexpr int kMiddleMouse = 0x04, kTab = 0x09, kLeft = 0x25, kRight = 0x27, kF2 = 0x71, kF3 = 0x72, kF4 = 0x73, kF7 = 0x76, kF8 = 0x77;

void TestNPausesAndUnpauses() { CHECK(DirectorActionForKey('N') == DirectorAction::TogglePause); }

void TestTheArrowsChangeTheSpeedOfTime() {
  CHECK(DirectorActionForKey(kLeft) == DirectorAction::Slower);
  CHECK(DirectorActionForKey(kRight) == DirectorAction::Faster);
}

void TestTheCameraPathKeys() {
  CHECK(DirectorActionForKey(kMiddleMouse) == DirectorAction::PlaceKey);
  CHECK(DirectorActionForKey('L') == DirectorAction::RemoveKey);
  CHECK(DirectorActionForKey(kF3) == DirectorAction::PlayPath);
  CHECK(DirectorActionForKey(kF4) == DirectorAction::StopPath);
}

void TestTheFreeCameraHasTwoKeys() {
  CHECK(DirectorActionForKey(kF8) == DirectorAction::ToggleFreeCamera);
  CHECK(DirectorActionForKey(kF2) == DirectorAction::ToggleFreeCamera);
}

void TestF7SwitchesWhoseEyesTheGameTakesForThePlayers() {
  CHECK(DirectorActionForKey(kF7) == DirectorAction::ToggleEyes);
}

void TestTabOpensAndClosesTheEditor() { CHECK(DirectorActionForKey(kTab) == DirectorAction::ToggleEditor); }

void TestTheFlightKeysAreNotDirectorKeys() {
  const int flight[] = {'W', 'A', 'S', 'D', 'E', 'Q', 'Z', 'C', 'R', 0x20 /* Space */, 0x11 /* Ctrl */,
                        0x10 /* Shift */, 0x12 /* Alt */, 0xBB /* plus */, 0xBD /* minus */};
  for (const int key : flight) CHECK(DirectorActionForKey(key) == DirectorAction::None);
  CHECK(DirectorActionForKey(0) == DirectorAction::None);
  CHECK(DirectorActionForKey(-1) == DirectorAction::None);
  CHECK(DirectorActionForKey(4096) == DirectorAction::None);
}

void TestEveryActionIsReachableFromTheListOfKeys() {
  // The watcher polls exactly these keys: each must lead somewhere, and each action must be
  // on at least one of them.
  bool seen[11] = {};
  for (int i = 0; i < kDirectorKeyCount; ++i) {
    const DirectorAction action = DirectorActionForKey(kDirectorKeys[i]);
    CHECK(action != DirectorAction::None);
    seen[static_cast<int>(action)] = true;
  }
  for (int action = 1; action < 11; ++action) CHECK(seen[action]);
}

}  // namespace

int main() {
  TestNPausesAndUnpauses();
  TestTheArrowsChangeTheSpeedOfTime();
  TestTheCameraPathKeys();
  TestTheFreeCameraHasTwoKeys();
  TestF7SwitchesWhoseEyesTheGameTakesForThePlayers();
  TestTabOpensAndClosesTheEditor();
  TestTheFlightKeysAreNotDirectorKeys();
  TestEveryActionIsReachableFromTheListOfKeys();
  return test::Finish("director_keys_tests");
}
