#pragma once

// Probes and safe points.
//
// A probe is a register-preserving hook (KinHook MidHook) on an address the host passes
// through by itself, normally the entry of a function its update calls every frame. It counts
// the passes, remembers which thread made the last one, and is a safe point: a call handed
// to it runs right there, on the host's own thread, instead of on the plugin's pipe thread
// where the engine would be mid-update on another thread.

#include <cstdint>
#include <string>
#include <vector>

namespace bf6d::safe_point {

struct ProbeInfo {
  uintptr_t address = 0;
  uint64_t hits = 0;
  uint32_t thread = 0;     // the thread of the last pass
  uint64_t rcx = 0;        // first two integer arguments of the last pass
  uint64_t rdx = 0;
};

bool Add(uintptr_t address, std::string* error);
bool Remove(uintptr_t address, std::string* error);
std::vector<ProbeInfo> List();

// Takes every probe out. False when one could not be taken out cleanly; the plugin must
// then stay mapped, because the host may still run through the plugin's callback.
bool RemoveAll();

enum class CallStatus { Done, NoProbe, TimedOut, Faulted };

// Calls function(args[0..3]) and contains a fault inside it: false and the exception code
// in *fault when the call broke.
bool GuardedCall(uint64_t function, const uint64_t* args, uint64_t* value, uint32_t* fault);

// True when `address` is in committed, executable memory.
bool IsCode(uintptr_t address);

// Runs function(args[0..3]) at the probe on `probe`, on the thread that passes it. A call
// that no pass picked up within `timeout_ms` is withdrawn and never runs.
CallStatus Call(uintptr_t probe, uintptr_t function, const uint64_t args[4], uint32_t timeout_ms,
                uint64_t* value, uint32_t* fault, uint32_t* thread);

}  // namespace bf6d::safe_point
