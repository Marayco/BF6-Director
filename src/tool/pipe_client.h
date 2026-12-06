#pragma once

// Client side of the plugin's command pipe.

#include <windows.h>

#include <string>

namespace bf6d::tool {

// Sends one request line to the plugin in process `pid` and returns its one-line reply.
// Fails when the pipe does not exist, stays busy, or no full reply arrives in `timeout_ms`.
bool PipeRequest(DWORD pid, const std::string& line, DWORD timeout_ms, std::string* reply,
                 std::string* error);

}  // namespace bf6d::tool
