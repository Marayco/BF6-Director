#pragma once

// The probe layer: generic, engine-agnostic commands served over the pipe. They read and
// write memory through xHook's fault-contained helpers, so a bad address is an error reply
// and never a crash in the host.

#include <windows.h>

#include <string>

#include "core/game_build.h"
#include "xhook/core/target.hpp"

namespace bf6d {

inline constexpr char kPluginVersion[] = "0.12.0";

struct Context {
  HMODULE self{nullptr};
  DWORD pid{0};
  xhook::target::ModuleInfo exe;
  const KnownBuild* build{nullptr};  // nullptr: not the supported executable
};

// Runs one command line and returns the one-line JSON reply. Sets *unload when the plugin
// has been asked to leave the process.
std::string Execute(const Context& context, const std::string& line, bool* unload);

}  // namespace bf6d
