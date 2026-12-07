#pragma once

// The person's settings (core/settings_io.h) for the plugin's threads: the keys they chose in
// Settings > Keys, read by the watcher of the director's keys, the flight and the overlay, and
// the editor's size. Read from Documents\BF6 Director\settings.json when the plugin starts and
// written there whenever they change. Every function may be called from any thread.

#include <cstdint>
#include <string>

#include "core/keymap.h"
#include "core/settings_io.h"

namespace bf6d::keys {

// Reads the settings file: the defaults when there is none, or when it cannot be read (the
// reason goes to the log, and the file is left as it is). Called when the plugin starts.
void Load();

Settings Get();
// Goes up whenever the settings change, so a thread can keep a copy and take a new one only
// then.
uint64_t Revision();
// The editor's size alone, without a copy of the keys: read on every frame.
float InterfaceSize();
// Takes the settings and writes the file. They are taken even when the file cannot be
// written; false then, with the reason.
bool Set(const Settings& settings, std::string* error);
// The settings file, and why it was not read at the start (empty when it was, or was not there).
std::string Path();
std::string LoadProblem();

// Whether a press belongs to the watcher of the director's keys over the editor (a Director
// binding): the overlay keeps those from the editor, so that one press does not do two things.
bool WatcherTakes(const Chord& pressed);

// Settings > Keys waiting for a new key, on the editor's thread: the chord made since the last
// call, read from the keyboard while the game is in front. While it is being called, and for a
// moment after, the director's keys rest (Capturing).
bool PollCapture(Chord* out);
bool Capturing();

}  // namespace bf6d::keys
