#pragma once

// The plugin's last words (core/last_words.h): when its own C runtime ends the process through
// abort (std::terminate's default: an exception nobody caught, a std::thread let go while still
// joinable, a lock its own thread already held), the log says so and gives the stack, each frame as
// module+offset, before the process goes. Without them the game or the stand-in just vanished (the
// gate of 2026-12-09: twice 0xC0000409 at abort, and no word of where from).
//
// The plugin has a C runtime of its own (static), so only aborts in its own code come here.

namespace bf6d::last_words {

// Puts the plugin's handler of SIGABRT in (the C runtime's SIGABRT handler is the whole process's).
void Install();
// Puts back what was there before.
void Uninstall();

// For the offline tests only (refused in the game by the command): ends the process the way the
// gate's stand-ins died, through std::terminate (a std::thread let go while joinable) or abort.
[[noreturn]] void DieForTest(bool terminate);

}  // namespace bf6d::last_words
