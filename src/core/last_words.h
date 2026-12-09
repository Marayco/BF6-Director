#pragma once

// The plugin's last words: what it writes to its log when its own C runtime ends the process
// (abort, which std::terminate calls: an exception nobody caught, a std::thread let go while still
// joinable). The game, or the stand-in the tests run, dies at once after them, so they are the only
// account of where it happened. plugin/last_words.cpp catches the moment; this is how a frame of the
// stack is written.

#include <cstdint>
#include <string>

namespace bf6d {

// One frame of a stack as a log line: its number, the file name of the module that holds it and the
// offset in that module (which the linker's map file names: bf6director.map), or the bare address
// when no module holds it (`module_path` empty).
std::string StackFrameLine(int index, uintptr_t address, const std::string& module_path, uintptr_t module_base);

}  // namespace bf6d
