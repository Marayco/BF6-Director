#pragma once

// Names for the files the editor saves.

#include <string>
#include <string_view>

namespace bf6d {

// A film's title made into a name Windows takes for a file (the extension comes after it):
// characters Windows refuses in a name become spaces, runs of spaces one, and the ends lose
// their spaces and dots; a device name (CON, NUL, COM1...) gets a mark after it; at most 120
// bytes, never cut inside a UTF-8 character. "Untitled film" when nothing is left.
std::string SafeFileName(std::string_view title);

}  // namespace bf6d
