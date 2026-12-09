#pragma once

// The person's settings as a file (Documents\BF6 Director\settings.json): the keys they chose
// (Settings > Keys) and the editor's own (Settings > Editor). JSON, so it can be read and mended
// by hand.

#include <cstdint>
#include <string>
#include <string_view>

#include "core/accent.h"
#include "core/export_settings.h"
#include "core/keymap.h"
#include "core/pose_shelf.h"
#include "core/still_settings.h"

namespace bf6d {

// The size of the editor as a share of the size it takes by itself at the window's size. The
// choices in Settings go from 0.75 to 1.5; a number of one's own may be anything in this range.
// Not above 1.5: larger, the page tabs' words do not fit their boxes in a small window
// (tests/ui_layout_tests.cpp TestPageTabsFitAtAnySize).
constexpr float kInterfaceSizeLeast = 0.5f;
constexpr float kInterfaceSizeMost = 1.5f;

struct Settings {
  Keymap keys;
  float interface_size = 1.0f;
  bool camera_label = true;   // the camera's name and lens in the corner of the picture
  bool motion = true;         // the editor's small motions: pages, tabs, switches, menus, windows opening
  uint32_t accent = kDefaultAccent;   // 0xRRGGBB: the colour of where you are (core/accent.h)
  // R: the picked actors turn with the mouse at once until R again; false, R makes a drag turn them.
  bool turn_follows_mouse = true;
  // "Select your actor": the soldier chosen also stands in the game's picture, in front of the
  // camera, before he is placed (the eye in its window). Off: the cards' pictures are enough.
  bool catalog_preview = false;
  // The Actor page's Perform section is unfolded; folded, only its title (and Stop) is there.
  bool perform_open = true;
  // The last choices of File > Export video (core/export_settings.h), "export" in the file.
  ExportSettings video;
  // And of File > Export still (core/still_settings.h), "still" in the file.
  StillSettings still;
  // The animation browser's shelf: poses kept under a name, starred clips, the clips used last
  // (core/pose_shelf.h), "shelf" in the file. The person's, whatever film is open.
  Shelf shelf;
};

// The editor's scale: the one it takes by itself at the window's size (core/ui_layout.h
// AutoScale) times the person's editor size (brought into its range), to the hundredth so that
// a size of one's own is kept to the percent, and never below 0.6 (words still read) or above
// 2.5.
float EditorScale(float automatic, float interface_size);

// The editor's size as a person types it: a percentage, with or without its sign ("87", "87%"),
// to the percent and brought into the range. False, with *size untouched, for what is no number.
bool InterfaceSizeFromText(std::string_view text, float* size);
// And as it is shown: the percentage's digits.
std::string InterfaceSizeText(float size);

// The text of settings.json.
std::string SettingsToText(const Settings& settings);

// Reads such a text into `settings`. False, with a reason a person can act on in *error, when
// it is not one; *settings is untouched then. What the text does not say stays as it was: a
// binding it does not name, or names with a key that cannot be read or given to it, keeps its
// keys; an action it does not know is passed over.
bool SettingsFromText(std::string_view text, Settings* settings, std::string* error);

}  // namespace bf6d
