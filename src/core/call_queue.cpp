#include "core/call_queue.h"

#include <chrono>

namespace bf6d {

CallQueue::Result CallQueue::Submit(const Call& call, uint32_t timeout_ms) {
  std::lock_guard<std::mutex> turn(turn_);
  std::unique_lock<std::mutex> lock(mutex_);
  call_ = call;
  result_ = Result{};
  stage_ = Stage::Waiting;

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  changed_.wait_until(lock, deadline, [this] { return stage_ != Stage::Waiting; });
  if (stage_ == Stage::Waiting) {
    // Never picked up: withdraw it, so a late safe point finds nothing to run.
    stage_ = Stage::Idle;
    return Result{};
  }
  // Picked up: it is running on the engine thread now, or has finished.
  changed_.wait(lock, [this] { return stage_ == Stage::Finished; });
  stage_ = Stage::Idle;
  return result_;
}

bool CallQueue::Drain(const Invoker& invoke) {
  Call call;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stage_ != Stage::Waiting) return false;
    stage_ = Stage::Running;
    call = call_;
  }
  changed_.notify_all();

  // Run it without holding the lock: the call may take a while, and may itself reach a
  // safe point again.
  Result result;
  uint64_t value = 0;
  uint32_t fault = 0;
  if (invoke(call, &value, &fault)) {
    result.outcome = Outcome::Done;
    result.value = value;
  } else {
    result.outcome = Outcome::Faulted;
    result.fault = fault;
  }

  {
    std::lock_guard<std::mutex> lock(mutex_);
    result_ = result;
    stage_ = Stage::Finished;
  }
  changed_.notify_all();
  return true;
}

}  // namespace bf6d
