// Host tests for EqivaPairingPolicy (M8): pairing outcome disposition,
// duplicate-pair admission and the mutex-protected PairGate.

#include "EqivaPairingPolicy.hpp"

#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

using namespace eqivaPolicy;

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

PairDisposition disposition(bool ok, bool credentialsValid, eqiva::Stage stage, eqiva::ErrorCode error) {
  return pairDisposition({.ok = ok, .credentialsValid = credentialsValid, .stage = stage, .error = error});
}

void testDispositionTable() {
  // Success only when the lock answered with a usable credential.
  CHECK(disposition(true, true, eqiva::Stage::Close, eqiva::ErrorCode::None) == PairDisposition::Commit);
  CHECK(disposition(true, true, eqiva::Stage::None, eqiva::ErrorCode::None) == PairDisposition::Commit);
  CHECK(disposition(true, false, eqiva::Stage::Close, eqiva::ErrorCode::None) == PairDisposition::Discard);
  CHECK(disposition(false, true, eqiva::Stage::Close, eqiva::ErrorCode::None) == PairDisposition::Discard);

  // Explicit rejection proves no slot was taken even though the runner reports
  // it at Stage::Command.
  CHECK(disposition(false, false, eqiva::Stage::Command, eqiva::ErrorCode::PairingRejected) ==
        PairDisposition::Discard);
  CHECK(disposition(false, true, eqiva::Stage::Command, eqiva::ErrorCode::PairingRejected) ==
        PairDisposition::Discard);

  // Outcome unknown after the request could have reached the lock: keep pending.
  for (eqiva::ErrorCode error : {eqiva::ErrorCode::PairingModeExpired, eqiva::ErrorCode::Timeout,
                                 eqiva::ErrorCode::LinkLost, eqiva::ErrorCode::WriteFailed,
                                 eqiva::ErrorCode::AuthenticationFailed, eqiva::ErrorCode::SecurityReplay}) {
    CHECK(disposition(false, false, eqiva::Stage::Command, error) == PairDisposition::KeepPendingForRecovery);
  }

  // Everything else is a known failure that took no slot.
  for (eqiva::ErrorCode error : {eqiva::ErrorCode::InvalidArgument, eqiva::ErrorCode::Protocol,
                                 eqiva::ErrorCode::NoResources, eqiva::ErrorCode::NoFreeSlot,
                                 eqiva::ErrorCode::LocalAbort, eqiva::ErrorCode::BadCredential}) {
    CHECK(disposition(false, false, eqiva::Stage::Command, error) == PairDisposition::Discard);
  }
  for (eqiva::Stage stage : {eqiva::Stage::Radio, eqiva::Stage::Scan, eqiva::Stage::Connect,
                             eqiva::Stage::Discover, eqiva::Stage::Subscribe, eqiva::Stage::SessionInit,
                             eqiva::Stage::Write, eqiva::Stage::Response, eqiva::Stage::Close,
                             eqiva::Stage::Disconnect}) {
    CHECK(disposition(false, false, stage, eqiva::ErrorCode::Timeout) == PairDisposition::Discard);
    CHECK(disposition(false, false, stage, eqiva::ErrorCode::LinkLost) == PairDisposition::Discard);
  }
}

void testAdmissionTable() {
  auto admission = [](bool busy, bool existingRecord, bool confirmed) {
    return pairAdmission({.busy = busy, .existingRecord = existingRecord, .confirmed = confirmed});
  };
  // Idle unregistered slot: allow.
  CHECK(admission(false, false, false) == PairAdmission::Allow);
  CHECK(admission(false, false, true) == PairAdmission::Allow);
  // Busy wins over every other fact (queued/in-progress pair or forget).
  CHECK(admission(true, false, false) == PairAdmission::Busy);
  CHECK(admission(true, true, false) == PairAdmission::Busy);
  CHECK(admission(true, true, true) == PairAdmission::Busy);
  // Existing pending/confirmed record for the address requires confirmation.
  CHECK(admission(false, true, false) == PairAdmission::NeedsConfirmation);
  CHECK(admission(false, true, true) == PairAdmission::Allow);
}

void testGateLifecycle() {
  PairGate gate;
  CHECK(!gate.busy());
  CHECK(gate.tryQueue(false, false) == PairAdmission::Allow);
  CHECK(gate.busy());
  CHECK(gate.tryQueue(false, false) == PairAdmission::Busy);
  // Queued pair popped by worker: now in progress.
  CHECK(gate.beginPair());
  CHECK(gate.pairInProgress());
  CHECK(gate.tryQueue(false, true) == PairAdmission::Busy);
  gate.finishPair();
  CHECK(!gate.busy());

  // Existing record without/with confirmation.
  CHECK(gate.tryQueue(true, false) == PairAdmission::NeedsConfirmation);
  CHECK(!gate.busy());
  CHECK(gate.tryQueue(true, true) == PairAdmission::Allow);
  // Queue send failed after admission: reservation released.
  gate.cancelQueued();
  CHECK(!gate.busy());
  CHECK(gate.tryQueue(false, false) == PairAdmission::Allow);
  CHECK(gate.beginPair());
  // Forget request closes admission and cancels a queued pair.
  CHECK(gate.requestForget());
  CHECK(gate.forgetPending());
  CHECK(gate.tryQueue(false, true) == PairAdmission::Busy);
  CHECK(!gate.requestForget());
  gate.finishPair();
  gate.finishForget();
  CHECK(!gate.busy());

  // Queued pair cancelled before it starts.
  CHECK(gate.tryQueue(false, false) == PairAdmission::Allow);
  CHECK(gate.requestForget());
  CHECK(!gate.beginPair());
  CHECK(gate.tryQueue(false, false) == PairAdmission::Busy);
  gate.finishForget();
  CHECK(!gate.busy());
  CHECK(gate.tryQueue(false, false) == PairAdmission::Allow);
  CHECK(gate.beginPair());
  gate.finishPair();

  // Failed enqueue of forget reopens pairing admission.
  CHECK(gate.requestForget());
  gate.cancelForgetRequest();
  CHECK(!gate.busy());
  CHECK(gate.tryQueue(false, false) == PairAdmission::Allow);
  gate.cancelQueued();
}

void testConcurrentAdmission() {
  constexpr int kThreads = 8;
  constexpr int kIterations = 100;
  for (int iteration = 0; iteration < kIterations; ++iteration) {
    PairGate gate;
    std::atomic<int> ready{0};
    std::atomic<bool> go{false};
    std::atomic<int> allowed{0};
    std::atomic<int> busy{0};
    std::atomic<int> other{0};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int i = 0; i < kThreads; ++i) {
      threads.emplace_back([&]() {
        ++ready;
        while (!go.load()) {
          std::this_thread::yield();
        }
        switch (gate.tryQueue(false, false)) {
          case PairAdmission::Allow:
            ++allowed;
            break;
          case PairAdmission::Busy:
            ++busy;
            break;
          default:
            ++other;
            break;
        }
      });
    }
    while (ready.load() < kThreads) {
      std::this_thread::yield();
    }
    go.store(true);
    for (auto &thread : threads) {
      thread.join();
    }
    CHECK(allowed.load() == 1);
    CHECK(busy.load() == kThreads - 1);
    CHECK(other.load() == 0);
    CHECK(gate.busy());
    CHECK(gate.beginPair());
    gate.finishPair();
    CHECK(!gate.busy());
  }
}

}  // namespace

int main() {
  testDispositionTable();
  testAdmissionTable();
  testGateLifecycle();
  testConcurrentAdmission();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
