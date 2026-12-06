#pragma once

// Named-pipe command server: \\.\pipe\bf6director-<pid>. One client at a time; each request
// is one line and each reply is one line.

#include <functional>
#include <string>

namespace bf6d {

// Handles one request line and returns the reply line. Sets *stop to end the server after
// the reply has been sent.
using LineHandler = std::function<std::string(const std::string& line, bool* stop)>;

// Serves clients until a handler sets *stop. Returns false if the pipe could not be created.
bool RunPipeServer(unsigned long pid, const LineHandler& handler);

}  // namespace bf6d
