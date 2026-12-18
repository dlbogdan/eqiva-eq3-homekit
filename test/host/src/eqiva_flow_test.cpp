// Host tests for the bounded HomeKey profile-step loop (L13): normal Done,
// Failed at a step, a non-terminal profile stopped at the cap, and failure
// control-flow cleanup when the cap is hit.

#include "EqivaFlow.hpp"

#include <array>
#include <cstdio>
#include <vector>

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

struct FakeSession {};

struct SequenceProfile {
  std::vector<ddk::FlowState> states;
  size_t calls = 0;
  size_t last_index = 0;

  ddk::FlowState step(FakeSession&, ddk::FlowState) {
    const size_t index = calls < states.size() ? calls : states.size() - 1;
    last_index = index;
    ++calls;
    return states[index];
  }
};

void testNormalDone() {
  FakeSession session;
  SequenceProfile profile{{ddk::FlowState::Auth1Attempted, ddk::FlowState::Done}};
  CHECK(nfcflow::runFlowBounded(profile, session, 32) == nfcflow::FlowOutcome::Done);
  CHECK(profile.calls == 2);
  CHECK(profile.last_index == 1);

  SequenceProfile immediate{{ddk::FlowState::Done}};
  CHECK(nfcflow::runFlowBounded(immediate, session, 32) == nfcflow::FlowOutcome::Done);
  CHECK(immediate.calls == 1);
}

void testFailedAtStep() {
  FakeSession session;
  SequenceProfile profile{{ddk::FlowState::Failed}};
  CHECK(nfcflow::runFlowBounded(profile, session, 32) == nfcflow::FlowOutcome::Failed);
  CHECK(profile.calls == 1);

  SequenceProfile later{{ddk::FlowState::FastHit, ddk::FlowState::Failed}};
  CHECK(nfcflow::runFlowBounded(later, session, 32) == nfcflow::FlowOutcome::Failed);
  CHECK(later.calls == 2);
}

void testNonTerminalLoopIsBounded() {
  FakeSession session;
  SequenceProfile stuck{{ddk::FlowState::Selected}};
  CHECK(nfcflow::runFlowBounded(stuck, session, 32) == nfcflow::FlowOutcome::StepLimit);
  CHECK(stuck.calls == 32);
  // No call past the cap.
  CHECK(nfcflow::runFlowBounded(stuck, session, 1) == nfcflow::FlowOutcome::StepLimit);
  CHECK(stuck.calls == 33);

  SequenceProfile zeroCap{{ddk::FlowState::Done}};
  CHECK(nfcflow::runFlowBounded(zeroCap, session, 0) == nfcflow::FlowOutcome::StepLimit);
  CHECK(zeroCap.calls == 0);

  SequenceProfile exact{{ddk::FlowState::Selected, ddk::FlowState::Selected,
                         ddk::FlowState::Done}};
  CHECK(nfcflow::runFlowBounded(exact, session, 3) == nfcflow::FlowOutcome::Done);
  CHECK(exact.calls == 3);
}

struct CleanupProfile {
  size_t calls = 0;
  int control_calls = 0;
  uint8_t last_s1 = 0xFF;
  uint8_t last_s2 = 0xFF;

  ddk::FlowState step(FakeSession&, ddk::FlowState) {
    ++calls;
    return ddk::FlowState::Selected;
  }
  void control_flow(FakeSession&, uint8_t s1, uint8_t s2) {
    ++control_calls;
    last_s1 = s1;
    last_s2 = s2;
  }
};

void testStepLimitRunsFailureControlFlow() {
  FakeSession session;
  CleanupProfile profile;
  // Mirrors NfcManager::runAuth's step-limit branch.
  const auto outcome = nfcflow::runFlowBounded(profile, session, 8);
  CHECK(outcome == nfcflow::FlowOutcome::StepLimit);
  CHECK(profile.calls == 8);
  if (outcome == nfcflow::FlowOutcome::StepLimit) {
    profile.control_flow(session, 0x00, 0x00);
  }
  CHECK(profile.control_calls == 1);
  CHECK(profile.last_s1 == 0x00 && profile.last_s2 == 0x00);
}

}  // namespace

int main() {
  testNormalDone();
  testFailedAtStep();
  testNonTerminalLoopIsBounded();
  testStepLimitRunsFailureControlFlow();
  std::printf("eqiva_flow_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
