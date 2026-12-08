#include <initializer_list>

#include "check.h"
#include "core/flight_keys.h"

using namespace bf6d;

namespace {

constexpr int kSpace = 0x20, kShift = 0x10, kCtrl = 0x11, kAlt = 0x12, kUp = 0x26, kPlus = 0xBB, kMinus = 0xBD,
              kNumPlus = 0x6B, kNumMinus = 0x6D;

FlyInput Held(const Keymap& keys, std::initializer_list<int> held) {
  bool down[256] = {};
  for (const int key : held) down[key] = true;
  FlyInput input;
  ReadHeldKeys(HeldKeysOf(keys), down, &input);
  return input;
}

Chord Of(int key, bool ctrl = false, bool shift = false, bool alt = false) {
  Chord chord;
  chord.key = key;
  chord.ctrl = ctrl;
  chord.shift = shift;
  chord.alt = alt;
  return chord;
}

void TestTheDefaultKeysFly() {
  const Keymap keys;
  CHECK(Held(keys, {'W'}).forward == 1.0f);
  CHECK(Held(keys, {'S'}).forward == -1.0f);
  CHECK(Held(keys, {'W', 'S'}).forward == 0.0f);
  CHECK(Held(keys, {'D'}).right == 1.0f);
  CHECK(Held(keys, {'A'}).right == -1.0f);
  CHECK(Held(keys, {kSpace}).up == 1.0f);
  CHECK(Held(keys, {'E'}).up == 1.0f);
  CHECK(Held(keys, {kCtrl}).up == -1.0f);
  CHECK(Held(keys, {'Q'}).up == -1.0f);
  CHECK(Held(keys, {'C'}).roll == 1.0f);
  CHECK(Held(keys, {'Z'}).roll == -1.0f);
  CHECK(Held(keys, {kShift}).speed_scale == 4.0f);
  CHECK(Held(keys, {kAlt}).speed_scale == 0.25f);
  CHECK(Held(keys, {kShift, kAlt}).speed_scale == 1.0f);
  const FlyInput none = Held(keys, {});
  CHECK(none.forward == 0 && none.right == 0 && none.up == 0 && none.roll == 0 && none.speed_scale == 1.0f);
}

// The mouse's part of a step is the flight's own: reading the keys leaves it alone.
void TestTheMouseIsLeftAlone() {
  bool down[256] = {};
  FlyInput input;
  input.turn = 12;
  input.look_up = -3;
  ReadHeldKeys(HeldKeysOf(Keymap()), down, &input);
  CHECK(input.turn == 12 && input.look_up == -3);
}

void TestAMovedKeyFliesFromItsNewPlace() {
  Keymap keys;
  CHECK(keys.Set("fly-forward", 0, Of(kUp)));
  CHECK(Held(keys, {kUp}).forward == 1.0f);
  CHECK(Held(keys, {'W'}).forward == 0.0f);
  CHECK(keys.Set("fly-forward", 1, Of('W')));
  CHECK(Held(keys, {'W'}).forward == 1.0f);
  CHECK(Held(keys, {kUp}).forward == 1.0f);
  keys.Clear("fly-up", 0);
  keys.Clear("fly-up", 1);
  CHECK(Held(keys, {kSpace, 'E'}).up == 0.0f);
}

void TestTheFlightsPresses() {
  const Keymap keys;
  CHECK(FlightPressOf(keys, Of('R'), true, true) == FlightPress::Level);
  CHECK(FlightPressOf(keys, Of(kPlus), true, true) == FlightPress::Faster);
  CHECK(FlightPressOf(keys, Of(kNumPlus), true, true) == FlightPress::Faster);
  CHECK(FlightPressOf(keys, Of(kMinus), true, true) == FlightPress::Slower);
  CHECK(FlightPressOf(keys, Of(kNumMinus), true, true) == FlightPress::Slower);
  CHECK(FlightPressOf(keys, Of('W'), true, true) == FlightPress::None);
  // Ctrl held to fly down: plus still makes the flight faster.
  CHECK(FlightPressOf(keys, Of(kPlus, true), true, true) == FlightPress::Faster);
}

// Over the editor the flight's presses are not live; with the editor down they are.
void TestTheFlightsPressesWaitForTheFlight() {
  const Keymap keys;
  CHECK(FlightPressOf(keys, Of('R'), false, true) == FlightPress::None);
  CHECK(FlightPressOf(keys, Of('R'), false, false) == FlightPress::Level);
}

// Regression (2026-12-08): they counted only while the right button flew the camera. As in MGSV
// Director they change it whenever the free camera is on, over the editor too; a key the editor has
// of its own comes first.
void TestTheFlightsSpeedAnswersOverTheEditor() {
  Keymap keys;
  CHECK(FlightPressOf(keys, Of(kPlus), false, true) == FlightPress::Faster);
  CHECK(FlightPressOf(keys, Of(kNumPlus), false, true) == FlightPress::Faster);
  CHECK(FlightPressOf(keys, Of(kMinus), false, true) == FlightPress::Slower);
  CHECK(FlightPressOf(keys, Of(kNumMinus), false, true) == FlightPress::Slower);
  CHECK(FlightPressOf(keys, Of(kPlus, false, true), false, true) == FlightPress::Faster);   // + is Shift and =
  // Given to one of the editor's keys, minus is the editor's over it.
  CHECK(keys.Set("guides", 1, Of(kMinus)));
  CHECK(FlightPressOf(keys, Of(kMinus), false, true) == FlightPress::None);
  CHECK(FlightPressOf(keys, Of(kMinus), true, true) == FlightPress::Slower);
}

void TestAPressGivenToTheDirectorIsNotTheFlights() {
  Keymap keys;
  CHECK(keys.Set("freeze", 1, Of('R', true)));
  CHECK(FlightPressOf(keys, Of('R', true), true, true) == FlightPress::None);
  CHECK(FlightPressOf(keys, Of('R'), true, true) == FlightPress::Level);
}

}  // namespace

int main() {
  TestTheDefaultKeysFly();
  TestTheMouseIsLeftAlone();
  TestAMovedKeyFliesFromItsNewPlace();
  TestTheFlightsPresses();
  TestTheFlightsPressesWaitForTheFlight();
  TestTheFlightsSpeedAnswersOverTheEditor();
  TestAPressGivenToTheDirectorIsNotTheFlights();
  return test::Finish("flight_keys_tests");
}
