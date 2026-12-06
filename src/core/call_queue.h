#pragma once

// Hands a function call to a thread that only passes by now and then: a hooked point in the
// game's own update, where it is safe to call into the engine. The caller waits for the
// answer; the engine thread runs at most one waiting call each time it passes.

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>

namespace bf6d {

class CallQueue {
 public:
  struct Call {
    uint64_t function = 0;
    uint64_t args[4] = {};
  };

  enum class Outcome {
    Done,       // the call ran and returned
    TimedOut,   // nobody picked it up in time; it has been withdrawn and will not run
    Faulted,    // the call was started and broke
  };

  struct Result {
    Outcome outcome = Outcome::TimedOut;
    uint64_t value = 0;
    uint32_t fault = 0;
  };

  // Runs one call. Returns false and sets *fault when the call broke.
  using Invoker = std::function<bool(const Call& call, uint64_t* value, uint32_t* fault)>;

  // For the asking thread. Waits up to `timeout_ms` for the call to be picked up. A call
  // that was not picked up is withdrawn; one that has started is waited for to its end,
  // however long that takes.
  Result Submit(const Call& call, uint32_t timeout_ms);

  // For the engine thread, at its safe point. Runs the waiting call, if there is one.
  bool Drain(const Invoker& invoke);

 private:
  enum class Stage { Idle, Waiting, Running, Finished };

  std::mutex turn_;                  // one asking thread at a time
  std::mutex mutex_;
  std::condition_variable changed_;
  Stage stage_ = Stage::Idle;
  Call call_;
  Result result_;
};

}  // namespace bf6d
