#pragma once

// The director in the game: the film being made, the editor that shows it, and what plays it.
//
// The film is one timeline with cameras and their keys (core/film.h). The camera in use
// flies through its keys (core/camera_track.h) whenever the playhead moves: scrubbed in the
// editor, or played. The flight's own thread moves a playing film on, one step at a time,
// so the camera moves as smoothly as it is flown.
//
// The editor (ui/director_ui.h) is drawn on the thread that presents the game's frames. Its
// Look and World pages change the game's settings directly; the game's own values are kept
// and put back when the free camera is left and when the plugin goes.
//
// Every function here may be called from any thread.

#include <cstdint>
#include <string>
#include <vector>

#include "ui/director_ui.h"

namespace bf6d::director {

void Init(bool supported_build);
// Puts the game's own settings back and stops playing the camera. Call after the flight
// and the interface have stopped.
void Shutdown();
// The game's own settings back, as when the free camera is left.
void RestoreLook();
// A flight has started: the camera starts where it is, and its lens is the game's own.
void FlightStarted();

// One frame of the editor, inside a Dear ImGui frame on the presenting thread.
struct FrameArgs {
  float width = 0;
  float height = 0;
  float scale = 1.0f;
  float dt = 0;
  ImTextureID picture = nullptr;
  float picture_aspect = 16.0f / 9.0f;
};
void Frame(const ui::Fonts& fonts, const FrameArgs& args);
// True while a text field of the editor has the keyboard: letters are letters then.
bool Typing();
// The editor asked for the camera to be flown again (its Fly button). Read once.
bool TakeFlyRequest();
// Where the editor showed the game's picture last, in the picture's pixels.
void Monitor(float* x, float* y, float* w, float* h);

// The director's keys while flying.
bool KeyHere(std::string* error);     // middle mouse: key the camera at the playhead, then move on
bool UnkeyLast(std::string* error);   // L: take the camera's last key away
bool PlayFromStart(std::string* error);
void Stop();
// N: the world stops and goes, and a playing film waits for it.
void HoldWithWorld(bool frozen);

// For commands and tests.
struct State {
  int fps = 0;
  int length = 0;              // frames
  int playhead = 0;
  double time = 0;             // frames, with the part of one played
  bool playing = false;
  bool held = false;
  int camera = 0;              // id of the camera in use
  std::string camera_name;
  int cameras = 0;
  std::vector<int> keys;       // of the camera in use
};
State Get();
bool SetPlayhead(int frame, std::string* error);
bool Play(std::string* error);
bool Unkey(int frame, std::string* error);
bool MoveKey(int from, int to, std::string* error);
bool SetLength(int frames, std::string* error);
void Clear();

// The values the editor's pages show, by name ("fov", "brightness", "hud"...).
struct KnobState {
  std::string name;
  bool reached = false;   // the editor shows it
  float value = 0;
  bool changed = false;   // differs from the game's own because of the plugin
};
std::vector<KnobState> Knobs();
bool SetKnob(const std::string& name, float value, std::string* error);
bool ResetKnob(const std::string& name, std::string* error);

}  // namespace bf6d::director
