// Host tests for the DNS responder shutdown lifecycle (L2).
//
// Two levels, because the thing being prevented is a race:
//
//  1. the transition table itself: start, start-failure, stop, stop-again, the task
//     exiting on its own (the bind-failure path), and the wait bound expiring. The
//     assertions that matter are "free exactly once", "free only after the task's own
//     exit was observed" and "no path deletes or joins a task it does not own".
//  2. the protocol around the table, run on two threads with jittered timing, so the
//     stop caller and the exiting task really do race, and the check is that the
//     handle is never released while the task can still read it.
//
// What this does not cover: `dns_server.c`'s own `advance_lifecycle()` CAS wrapper and
// the lwIP socket loop. Those need the firmware (or QEMU): the wrapper is ten lines of
// compare-exchange over the table tested here, and the socket loop is what a stop
// request is waiting for. Covered by the firmware build plus the bench note in
// CODE_REVIEW_FIX_PLAN.md.

#include "dns_lifecycle.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <random>
#include <thread>

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(x) do { \
  ++g_checks; \
  if (!(x)) { \
    ++g_failures; \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
  } \
} while (0)

const char *stateName(dns_lifecycle_state_t s) {
  switch (s) {
  case DNS_LIFECYCLE_IDLE: return "IDLE";
  case DNS_LIFECYCLE_RUNNING: return "RUNNING";
  case DNS_LIFECYCLE_STOPPING: return "STOPPING";
  case DNS_LIFECYCLE_TASK_EXITED: return "TASK_EXITED";
  case DNS_LIFECYCLE_FREED: return "FREED";
  }
  return "?";
}

/** State assertion with the state names in the failure line: the state machine is the
 *  thing under test, so "3 != 4" would be a useless report. */
void checkState(dns_lifecycle_state_t actual, dns_lifecycle_state_t expected, int line) {
  ++g_checks;
  if (actual != expected) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s:%d: state is %s, expected %s\n", __FILE__, line,
                 stateName(actual), stateName(expected));
  }
}

#define CHECK_STATE(actual, expected) checkState((actual), (expected), __LINE__)

// ---- 1. the table -------------------------------------------------------------

/** Applies events to a state and counts what the caller was told to do. */
struct Runner {
  dns_lifecycle_state_t state = DNS_LIFECYCLE_IDLE;
  int signals = 0;
  int waits = 0;
  int semaphoreFrees = 0;
  int handleFrees = 0;
  int keepAlive = 0;

  unsigned step(dns_lifecycle_event_t event) {
    unsigned actions = DNS_ACTION_NONE;
    state = dns_lifecycle_next(state, event, &actions);
    if (actions & DNS_ACTION_SIGNAL_STOP) ++signals;
    if (actions & DNS_ACTION_WAIT_FOR_EXIT) ++waits;
    if (actions & DNS_ACTION_FREE_SEMAPHORE) ++semaphoreFrees;
    if (actions & DNS_ACTION_FREE_HANDLE) ++handleFrees;
    if (actions & DNS_ACTION_KEEP_HANDLE) ++keepAlive;
    return actions;
  }
};

void testStartOk() {
  Runner r;
  CHECK_STATE(r.state, DNS_LIFECYCLE_IDLE);
  CHECK(r.step(DNS_EVENT_TASK_CREATED) == DNS_ACTION_NONE);
  CHECK_STATE(r.state, DNS_LIFECYCLE_RUNNING);
  CHECK(r.handleFrees == 0);
}

/** `xTaskCreate` failed: the starter unwinds, and the handle never reaches a caller. */
void testStartFailureFreesOnce() {
  Runner r;
  const unsigned actions = r.step(DNS_EVENT_START_FAILED);
  CHECK(actions == (unsigned)(DNS_ACTION_FREE_SEMAPHORE | DNS_ACTION_FREE_HANDLE));
  CHECK_STATE(r.state, DNS_LIFECYCLE_FREED);
  CHECK(r.waits == 0);  // nothing ran, so there is nothing to wait for

  // Nothing else may ever free it again.
  r.step(DNS_EVENT_STOP_REQUESTED);
  r.step(DNS_EVENT_TASK_EXITED);
  r.step(DNS_EVENT_WAIT_SUCCEEDED);
  CHECK(r.handleFrees == 1);
  CHECK(r.semaphoreFrees == 1);
  CHECK_STATE(r.state, DNS_LIFECYCLE_FREED);
}

/** The ordinary path: ask, wait for the task's own signal, only then release. */
void testStopWaitsThenFrees() {
  Runner r;
  r.step(DNS_EVENT_TASK_CREATED);

  const unsigned ask = r.step(DNS_EVENT_STOP_REQUESTED);
  CHECK(ask == (unsigned)(DNS_ACTION_SIGNAL_STOP | DNS_ACTION_WAIT_FOR_EXIT));
  CHECK_STATE(r.state, DNS_LIFECYCLE_STOPPING);
  CHECK(r.handleFrees == 0);  // the free is not allowed at the moment of asking

  const unsigned done = r.step(DNS_EVENT_WAIT_SUCCEEDED);
  CHECK(done == (unsigned)(DNS_ACTION_FREE_SEMAPHORE | DNS_ACTION_FREE_HANDLE));
  CHECK_STATE(r.state, DNS_LIFECYCLE_FREED);
  CHECK(r.handleFrees == 1);
  CHECK(r.semaphoreFrees == 1);
}

/**
 * Stop called twice - the case the old code got wrong twice over: the second
 * `vTaskDelete` named a task that had already deleted itself, and when the create had
 * failed it named the caller. Here the second stop only re-asks.
 */
void testStopIsRetryableAndFreesOnce() {
  Runner r;
  r.step(DNS_EVENT_TASK_CREATED);
  r.step(DNS_EVENT_STOP_REQUESTED);
  const unsigned again = r.step(DNS_EVENT_STOP_REQUESTED);
  CHECK(again & DNS_ACTION_WAIT_FOR_EXIT);
  CHECK(!(again & (DNS_ACTION_FREE_HANDLE | DNS_ACTION_FREE_SEMAPHORE)));
  r.step(DNS_EVENT_STOP_REQUESTED);
  CHECK(r.handleFrees == 0);
  CHECK_STATE(r.state, DNS_LIFECYCLE_STOPPING);

  r.step(DNS_EVENT_WAIT_SUCCEEDED);
  CHECK(r.handleFrees == 1);
  r.step(DNS_EVENT_WAIT_SUCCEEDED);  // a stale second report
  r.step(DNS_EVENT_STOP_REQUESTED);
  CHECK(r.handleFrees == 1);
  CHECK(r.semaphoreFrees == 1);
  CHECK_STATE(r.state, DNS_LIFECYCLE_FREED);
}

/**
 * The wait bound expires - the responder is parked in `recvfrom` with no query
 * coming. Freeing here is the use-after-free that silenced the bench board, so the
 * table says keep the handle and let the caller retry.
 */
void testWaitTimeoutKeepsHandle() {
  Runner r;
  r.step(DNS_EVENT_TASK_CREATED);
  r.step(DNS_EVENT_STOP_REQUESTED);
  const unsigned timeout = r.step(DNS_EVENT_WAIT_TIMED_OUT);
  CHECK(timeout == (unsigned)DNS_ACTION_KEEP_HANDLE);
  CHECK_STATE(r.state, DNS_LIFECYCLE_STOPPING);
  CHECK(r.handleFrees == 0);
  CHECK(r.keepAlive == 1);

  // Retry, and this time the task reports out of its loop.
  CHECK(r.step(DNS_EVENT_STOP_REQUESTED) & DNS_ACTION_WAIT_FOR_EXIT);
  const unsigned exit = r.step(DNS_EVENT_TASK_EXITED);
  CHECK(exit == DNS_ACTION_NONE);            // the waiter still has to be woken
  CHECK_STATE(r.state, DNS_LIFECYCLE_STOPPING);  // not "freed" just because the task gave in
  r.step(DNS_EVENT_WAIT_SUCCEEDED);
  CHECK(r.handleFrees == 1);
  CHECK_STATE(r.state, DNS_LIFECYCLE_FREED);
}

/** The bind failed: the task left on its own, nobody asked it to. */
void testSelfExitThenStop() {
  Runner r;
  r.step(DNS_EVENT_TASK_CREATED);
  CHECK(r.step(DNS_EVENT_TASK_EXITED) == DNS_ACTION_NONE);
  CHECK_STATE(r.state, DNS_LIFECYCLE_TASK_EXITED);
  CHECK(r.handleFrees == 0);  // the caller still owns the handle

  // A stop afterwards is still safe: the signal was already given, so the wait
  // returns at once and the free happens in the WAIT_SUCCEEDED step.
  const unsigned ask = r.step(DNS_EVENT_STOP_REQUESTED);
  CHECK(ask == (unsigned)(DNS_ACTION_SIGNAL_STOP | DNS_ACTION_WAIT_FOR_EXIT));
  CHECK_STATE(r.state, DNS_LIFECYCLE_STOPPING);
  r.step(DNS_EVENT_WAIT_SUCCEEDED);
  CHECK(r.handleFrees == 1);

  // And a self-exit reported twice changes nothing.
  Runner again;
  again.step(DNS_EVENT_TASK_CREATED);
  again.step(DNS_EVENT_TASK_EXITED);
  again.step(DNS_EVENT_TASK_EXITED);
  CHECK_STATE(again.state, DNS_LIFECYCLE_TASK_EXITED);
  CHECK(again.handleFrees == 0);
}

/** A task exit racing a stop that is still waiting must not complete the free early. */
void testTaskExitDuringStopDoesNotFree() {
  Runner r;
  r.step(DNS_EVENT_TASK_CREATED);
  r.step(DNS_EVENT_STOP_REQUESTED);
  CHECK(r.step(DNS_EVENT_TASK_EXITED) == DNS_ACTION_NONE);
  CHECK_STATE(r.state, DNS_LIFECYCLE_STOPPING);
  CHECK(r.handleFrees == 0);
}

/**
 * The exit can also arrive before `start_dns_server()` has recorded the task - the
 * responder's socket setup can fail that fast. The exit is then a no-op (its signal is
 * what carries the information), the later TASK_CREATED still moves the machine to
 * RUNNING, and the first stop's wait returns at once because the signal is already
 * given. This is the ordering `start_dns_server()` relies on.
 */
void testExitBeforeStartIsRecorded() {
  Runner r;
  CHECK(r.step(DNS_EVENT_TASK_EXITED) == DNS_ACTION_NONE);
  CHECK_STATE(r.state, DNS_LIFECYCLE_IDLE);
  CHECK(r.step(DNS_EVENT_TASK_CREATED) == DNS_ACTION_NONE);
  CHECK_STATE(r.state, DNS_LIFECYCLE_RUNNING);
  CHECK(r.step(DNS_EVENT_STOP_REQUESTED) & DNS_ACTION_WAIT_FOR_EXIT);
  r.step(DNS_EVENT_WAIT_SUCCEEDED);
  CHECK(r.handleFrees == 1);
  CHECK_STATE(r.state, DNS_LIFECYCLE_FREED);
}

/**
 * The structural claim: releasing the handle is only ever asked for when either no
 * task ever ran (the start-failure unwind) or the task's exit was observed
 * (WAIT_SUCCEEDED). Any other pair must not free, and no transition may do anything
 * that looks like deleting or joining someone else's task.
 */
void testNoFreeWithoutObservedExit() {
  const dns_lifecycle_state_t states[] = {DNS_LIFECYCLE_IDLE, DNS_LIFECYCLE_RUNNING,
                                          DNS_LIFECYCLE_STOPPING, DNS_LIFECYCLE_TASK_EXITED,
                                          DNS_LIFECYCLE_FREED};
  const dns_lifecycle_event_t events[] = {DNS_EVENT_TASK_CREATED, DNS_EVENT_START_FAILED,
                                          DNS_EVENT_STOP_REQUESTED, DNS_EVENT_WAIT_SUCCEEDED,
                                          DNS_EVENT_WAIT_TIMED_OUT, DNS_EVENT_TASK_EXITED};
  for (const dns_lifecycle_state_t state : states) {
    for (const dns_lifecycle_event_t event : events) {
      unsigned actions = DNS_ACTION_NONE;
      const dns_lifecycle_state_t next = dns_lifecycle_next(state, event, &actions);
      const bool mayFree = (state == DNS_LIFECYCLE_IDLE && event == DNS_EVENT_START_FAILED) ||
                           (state == DNS_LIFECYCLE_STOPPING && event == DNS_EVENT_WAIT_SUCCEEDED);
      CHECK(((actions & DNS_ACTION_FREE_HANDLE) != 0) == mayFree);
      CHECK(((actions & DNS_ACTION_FREE_SEMAPHORE) != 0) == mayFree);
      // The action vocabulary has no "delete task" in it at all: that is the point.
      CHECK(actions == (unsigned)(actions & (DNS_ACTION_SIGNAL_STOP | DNS_ACTION_WAIT_FOR_EXIT |
                                             DNS_ACTION_FREE_SEMAPHORE | DNS_ACTION_FREE_HANDLE |
                                             DNS_ACTION_KEEP_HANDLE)));
      // A state is never left as a side effect of an event that does not belong to it.
      if (state == DNS_LIFECYCLE_FREED) CHECK_STATE(next, DNS_LIFECYCLE_FREED);
      if (state == DNS_LIFECYCLE_IDLE && event == DNS_EVENT_STOP_REQUESTED) {
        CHECK(actions == DNS_ACTION_NONE);
      }
    }
  }
}

// ---- 2. the protocol around the table ----------------------------------------

/** Binary semaphore stand-in for FreeRTOS' give / take-with-timeout. */
class BinarySignal {
public:
  void give() {
    std::lock_guard<std::mutex> lock(mutex_);
    given_ = true;
    condition_.notify_all();
  }

  bool take(int timeoutMs) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (condition_.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                            [this] { return given_; })) {
      given_ = false;
      return true;
    }
    return false;
  }

private:
  std::mutex mutex_;
  std::condition_variable condition_;
  bool given_ = false;
};

/** The handle, as both threads see it. Heap-allocated on purpose: a release the table
 *  is not supposed to allow becomes a real use-after-free that a sanitizer build
 *  catches, rather than something only the assertions can notice. */
struct Model {
  std::atomic_bool started{true};
  std::atomic<int> lifecycle{(int)DNS_LIFECYCLE_IDLE};
  BinarySignal exitSignal;
  // Given once the task is inside its loop, so the stop caller can block until then
  // instead of spinning: a `yield()` spin next to a saturated machine is its own
  // bottleneck (measured: this test burned 22 minutes of kernel time in `sched_yield`
  // while three `idf.py` builds were running).
  BinarySignal inLoop;
  // Set while the responder task may still read the handle.
  std::atomic_bool taskMayTouchHandle{false};
};

struct Outcome {
  int handleFrees = 0;
  int freesWhileTaskLive = 0;
  int taskExitEvents = 0;
};

void advance(Model &model, dns_lifecycle_event_t event, unsigned *actionsOut) {
  int expected = model.lifecycle.load();
  for (;;) {
    unsigned actions = DNS_ACTION_NONE;
    const int next = (int)dns_lifecycle_next((dns_lifecycle_state_t)expected, event, &actions);
    if (model.lifecycle.compare_exchange_strong(expected, next)) {
      if (actionsOut) *actionsOut = actions;
      return;
    }
  }
}

/**
 * One responder task: reads the handle while the run flag is set, reports its exit,
 * and touches the handle no more - the same rule `dns_server_task()` follows, where
 * the exit signal is the last read of the handle. Leaving the loop on its own covers
 * the bind-failure path.
 */
void runTask(Model *model, std::mt19937 &rng, Outcome &outcome) {
  model->taskMayTouchHandle.store(true);
  model->inLoop.give();
  // A random lifetime, so sometimes the task is still in its loop when the stop
  // caller's wait bound expires and sometimes it is already gone.
  const int iterations = 1 + (int)(rng() % 40U);
  int read = 0;
  // A do/while because that is what the responder does: it sits in `recvfrom` and only
  // looks at the run flag when the receive window closes, so the first pass happens
  // whether or not a stop request is already pending.
  do {
    // 0.1-2.1 ms per pass: straddles the stop caller's first wait bound, so some runs
    // are already gone by the time it looks and some are still inside the loop.
    std::this_thread::sleep_for(std::chrono::microseconds(100 + rng() % 2000U));
    ++read;
  } while (read < iterations && model->started.load());
  advance(*model, DNS_EVENT_TASK_EXITED, nullptr);
  ++outcome.taskExitEvents;
  model->taskMayTouchHandle.store(false);
  model->exitSignal.give();
  // Nothing here may read `model` again: a waiting stopper may release it at any
  // moment after the give.
}

void runStopper(Model *&model, std::mt19937 &rng, int waitMs, Outcome &outcome) {
  unsigned actions = DNS_ACTION_NONE;
  advance(*model, DNS_EVENT_STOP_REQUESTED, &actions);
  if (actions & DNS_ACTION_SIGNAL_STOP) model->started.store(false);
  if (!(actions & DNS_ACTION_WAIT_FOR_EXIT)) return;

  const bool arrived = model->exitSignal.take(waitMs);
  if (rng() % 8U) std::this_thread::sleep_for(std::chrono::microseconds(50 * (rng() % 8U)));
  advance(*model, arrived ? DNS_EVENT_WAIT_SUCCEEDED : DNS_EVENT_WAIT_TIMED_OUT, &actions);
  if (actions & DNS_ACTION_FREE_HANDLE) {
    if (model->taskMayTouchHandle.load()) ++outcome.freesWhileTaskLive;
    ++outcome.handleFrees;
    delete model;
    model = nullptr;
  }
}

void testRacingStopNeverFreesWhileTheTaskIsLive() {
  constexpr int kRuns = 120;
  std::mt19937 rng(20261217U);
  int timeouts = 0;
  int freed = 0;

  for (int run = 0; run < kRuns; ++run) {
    Model *model = new Model();
    Outcome outcome;
    advance(*model, DNS_EVENT_TASK_CREATED, nullptr);
    CHECK(model->lifecycle.load() == (int)DNS_LIFECYCLE_RUNNING);

    std::mt19937 taskRng(rng() + (unsigned)run), stopperRng(rng() + 7U * (unsigned)run);
    std::thread task([model, &taskRng, &outcome] { runTask(model, taskRng, outcome); });
    // Block until the task is really inside its loop, then stop it from this thread:
    // the race being tested is stop landing mid-loop, not after the task already left.
    // Bounded on purpose - a spin here serializes this test against whatever else the
    // machine is doing.
    CHECK(model->inLoop.take(2000));
    runStopper(model, stopperRng, 1, outcome);
    if (outcome.handleFrees == 0) ++timeouts;
    // Retries after a timed-out wait: neither may free twice, and once released there
    // is no handle left to ask about.
    for (int retry = 0; model != nullptr && retry < 5; ++retry) {
      runStopper(model, stopperRng, 100, outcome);
    }
    task.join();

    freed += outcome.handleFrees > 0 ? 1 : 0;
    CHECK(outcome.freesWhileTaskLive == 0);
    CHECK(outcome.handleFrees == 1);
    CHECK(outcome.taskExitEvents == 1);
    CHECK(model == nullptr);  // every run ends with the handle released
  }
  CHECK(freed == kRuns);
  // The jitter is only meaningful if the bounded wait actually expired sometimes.
  CHECK(timeouts > 0);
  std::printf("dns_lifecycle: %d racing runs, %d hit the wait bound, %d released the handle\n",
              kRuns, timeouts, freed);
}

}  // namespace

int main() {
  testStartOk();
  testStartFailureFreesOnce();
  testStopWaitsThenFrees();
  testStopIsRetryableAndFreesOnce();
  testWaitTimeoutKeepsHandle();
  testSelfExitThenStop();
  testTaskExitDuringStopDoesNotFree();
  testExitBeforeStartIsRecorded();
  testNoFreeWithoutObservedExit();
  testRacingStopNeverFreesWhileTheTaskIsLive();

  std::printf("dns_lifecycle_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
