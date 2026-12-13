#pragma once

namespace bf6d::log {
// Opt in by placing bf6director.log.trace beside the live DLL before startup.
// QPC timestamps share a clock with Windows Python time.perf_counter().
bool Tracing();
void Trace(const char* format, ...);
}  // namespace bf6d::log
