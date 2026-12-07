#pragma once

// Table probes.
//
// A table probe watches the virtual functions of one object. The object is given a copy of
// its function table (xHook ShadowVTableHook) in which every entry leads through a small
// pass-through thunk, so each call through the table is counted, with the thread that made
// it, before it continues in the real function. No code is patched and no memory near the
// code is needed, which matters in a process that has reserved all of it (see
// docs/WORKFLOW.md).
//
// Like a probe on an address, a slot that the host calls by itself is a safe point: a call
// handed to it runs there, on the host's own thread.

#include <cstdint>
#include <string>
#include <vector>

#include "plugin/safe_point.h"

namespace bf6d::vtable_probe {

struct SlotInfo {
  uint32_t slot = 0;
  uintptr_t function = 0;   // what the slot really points at
  uint64_t hits = 0;
  uint32_t thread = 0;      // the thread of the last call through it
  uintptr_t redirect = 0;   // where the slot leads instead, when it has been pointed elsewhere
};

struct ProbeInfo {
  uintptr_t object = 0;
  uintptr_t table = 0;      // the object's own function table
  uint32_t slots = 0;       // how many entries are watched
  std::vector<SlotInfo> passed;   // the slots that have been called or redirected, in slot order
};

// Watches the first `slots` entries of the object's table. With 0, every entry up to the
// first one that does not point at code (at most 2048).
bool Add(uintptr_t object, uint32_t slots, std::string* error, uint32_t* watched);
bool Remove(uintptr_t object, std::string* error);
std::vector<ProbeInfo> List();
// True when a table probe is on `object` and the object still carries the probe's table.
bool Has(uintptr_t object);
// The object's own function table: the one a probe keeps aside while the object carries the
// probe's copy, else the first word of the object. 0 when that cannot be read.
uintptr_t TableOf(uintptr_t object);

// Points `slot` of a probed object at `function`: the host's calls through that slot run it
// instead, with the same arguments, and are no longer counted. The function must take and
// return what the slot's own does. A function of the plugin that is used this way holds an
// Inside for as long as it runs, so the plugin is not unloaded under it.
bool Redirect(uintptr_t object, uint32_t slot, uintptr_t function, std::string* error);
// Points the slot back at its own function, watched as before.
bool Restore(uintptr_t object, uint32_t slot, std::string* error);

// Marks a call as being inside the plugin for RemoveAll to wait for.
struct Inside {
  Inside();
  ~Inside();
  Inside(const Inside&) = delete;
  Inside& operator=(const Inside&) = delete;
};

// Gives every object its own table back. False when a call was still inside the plugin
// afterwards; the plugin must then stay mapped.
bool RemoveAll();

// Runs function(args[0..3]) the next time the host calls `slot` of `object`, on that thread.
safe_point::CallStatus Call(uintptr_t object, uint32_t slot, uintptr_t function, const uint64_t args[4],
                            uint32_t timeout_ms, uint64_t* value, uint32_t* fault, uint32_t* thread);

}  // namespace bf6d::vtable_probe
