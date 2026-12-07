#pragma once

// Where 8-byte values sit in the game's memory: every 8-byte aligned place in committed private
// read-write memory that holds one of up to 16 values. Given the function table (vtable) of a
// class, those places are the live objects of that class: the way to find the server's
// soldiers, the spawners and the timelines, which the engine lists nowhere we can reach.
//
// Only pages in the game's working set are read (QueryWorkingSetEx), so a scan never makes
// Windows bring back pages it had put aside; objects in use are in memory. It runs on a thread
// of its own at low priority. While it runs the values are kept in memory the scan skips, and
// the plugin keeps no other copy of them in binary, so a scan never finds the plugin itself.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bf6d::seek {

constexpr size_t kMaxValues = 16;
constexpr size_t kMaxHits = 4096;   // kept for each value

struct Status {
  bool scanning = false;
  bool done = false;                 // the last scan ran to its end
  float progress = 0;                // 0..1 while scanning
  uint64_t read_bytes = 0;           // of the game's memory, by the last scan
  double seconds = 0;                // the last scan took
  std::vector<std::string> values;   // the last scan's values, as they were asked for
  std::vector<size_t> counts;        // places found for each, at most kMaxHits
};

// Starts a scan for `values` (numbers, hex with 0x or decimal; not 0). False, with a reason,
// when a scan runs already or a value is not a number.
bool Start(const std::vector<std::string>& values, std::string* error);
Status Get();
// The places that held `value` in the last scan, at most `most` of them; `total` counts all
// kept. False when no finished scan looked for `value`.
bool Hits(const std::string& value, size_t most, std::vector<uintptr_t>* hits, size_t* total);
// Ends a running scan and waits for its thread; also at unload.
void Shutdown();

}  // namespace bf6d::seek
