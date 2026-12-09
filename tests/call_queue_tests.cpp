#include <atomic>
#include <chrono>
#include <thread>

#include "check.h"
#include "core/call_queue.h"

using namespace bf6d;

namespace {

void Pause(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

void TestTheCallRunsOnTheThreadThatDrains() {
  // The whole point: the caller asks, the engine's own thread does the work at its safe point.
  CallQueue queue;
  std::atomic<bool> stop{false};
  std::thread::id drain_thread;
  std::thread::id ran_on;
  CallQueue::Call seen{};
  std::thread engine([&] {
    drain_thread = std::this_thread::get_id();
    while (!stop) {
      queue.Drain([&](const CallQueue::Call& call, uint64_t* value, uint32_t*) {
        ran_on = std::this_thread::get_id();
        seen = call;
        *value = call.args[0] + call.args[1];
        return true;
      });
      Pause(2);
    }
  });
  const CallQueue::Result result = queue.Submit({0x1234, {2, 40, 7, 9}}, 2000);
  stop = true;
  engine.join();
  CHECK(result.outcome == CallQueue::Outcome::Done);
  CHECK(result.value == 42);
  CHECK(ran_on == drain_thread);
  CHECK(ran_on != std::this_thread::get_id());
  CHECK(seen.function == 0x1234 && seen.args[2] == 7 && seen.args[3] == 9);
}

void TestNothingWaitingMeansNothingRuns() {
  CallQueue queue;
  int ran = 0;
  const bool drained = queue.Drain([&](const CallQueue::Call&, uint64_t*, uint32_t*) {
    ++ran;
    return true;
  });
  CHECK(!drained);
  CHECK(ran == 0);
}

void TestACallNobodyPickedUpIsWithdrawn() {
  // If the safe point never comes, the call must not fire minutes later when it finally does:
  // by then the caller has given up and the game may be somewhere else entirely.
  CallQueue queue;
  const CallQueue::Result result = queue.Submit({0x1, {}}, 30);
  CHECK(result.outcome == CallQueue::Outcome::TimedOut);
  int ran = 0;
  const bool drained = queue.Drain([&](const CallQueue::Call&, uint64_t*, uint32_t*) {
    ++ran;
    return true;
  });
  CHECK(!drained);
  CHECK(ran == 0);
}

void TestACallThatHasStartedIsWaitedFor() {
  // Once the engine thread is inside the call, the caller cannot walk away from it: the
  // answer is the call's own, even if it takes longer than the caller meant to wait.
  // The engine has the caller's whole wait to pick the call up (a busy machine kept it from
  // doing so within 40 ms: the gate of 2026-12-09 failed here), and the call lasts until well
  // after that wait is over, wherever in it the call began.
  constexpr uint32_t kWait = 1000;
  CallQueue queue;
  std::atomic<bool> stop{false};
  const auto asked = std::chrono::steady_clock::now();
  std::thread engine([&] {
    while (!stop) {
      queue.Drain([&](const CallQueue::Call&, uint64_t* value, uint32_t*) {
        std::this_thread::sleep_until(asked + std::chrono::milliseconds(kWait + 200));
        *value = 5;
        return true;
      });
      Pause(1);
    }
  });
  const CallQueue::Result result = queue.Submit({0x1, {}}, kWait);
  stop = true;
  engine.join();
  CHECK(result.outcome == CallQueue::Outcome::Done);
  CHECK(result.value == 5);
}

void TestAFaultIsReportedWithItsCode() {
  CallQueue queue;
  std::atomic<bool> stop{false};
  std::thread engine([&] {
    while (!stop) {
      queue.Drain([&](const CallQueue::Call&, uint64_t*, uint32_t* fault) {
        *fault = 0xC0000005;
        return false;
      });
      Pause(1);
    }
  });
  const CallQueue::Result result = queue.Submit({0x1, {}}, 2000);
  stop = true;
  engine.join();
  CHECK(result.outcome == CallQueue::Outcome::Faulted);
  CHECK(result.fault == 0xC0000005);
}

void TestCallsRunOneAfterAnother() {
  // Two callers at once: both are served, each gets its own answer.
  CallQueue queue;
  std::atomic<bool> stop{false};
  std::atomic<int> running{0};
  std::atomic<int> overlap{0};
  std::thread engine([&] {
    while (!stop) {
      queue.Drain([&](const CallQueue::Call& call, uint64_t* value, uint32_t*) {
        if (++running > 1) ++overlap;
        Pause(5);
        *value = call.args[0] * 10;
        --running;
        return true;
      });
      Pause(1);
    }
  });
  CallQueue::Result first{}, second{};
  std::thread a([&] { first = queue.Submit({0x1, {1}}, 2000); });
  std::thread b([&] { second = queue.Submit({0x1, {2}}, 2000); });
  a.join();
  b.join();
  stop = true;
  engine.join();
  CHECK(first.outcome == CallQueue::Outcome::Done && first.value == 10);
  CHECK(second.outcome == CallQueue::Outcome::Done && second.value == 20);
  CHECK(overlap == 0);
}

void TestTheQueueWorksAgainAfterATimeout() {
  CallQueue queue;
  CHECK(queue.Submit({0x1, {}}, 20).outcome == CallQueue::Outcome::TimedOut);
  std::atomic<bool> stop{false};
  std::thread engine([&] {
    while (!stop) {
      queue.Drain([&](const CallQueue::Call& call, uint64_t* value, uint32_t*) {
        *value = call.function;
        return true;
      });
      Pause(1);
    }
  });
  const CallQueue::Result result = queue.Submit({0x77, {}}, 2000);
  stop = true;
  engine.join();
  CHECK(result.outcome == CallQueue::Outcome::Done && result.value == 0x77);
}

}  // namespace

int main() {
  TestTheCallRunsOnTheThreadThatDrains();
  TestNothingWaitingMeansNothingRuns();
  TestACallNobodyPickedUpIsWithdrawn();
  TestACallThatHasStartedIsWaitedFor();
  TestAFaultIsReportedWithItsCode();
  TestCallsRunOneAfterAnother();
  TestTheQueueWorksAgainAfterATimeout();
  return test::Finish("call_queue_tests");
}
