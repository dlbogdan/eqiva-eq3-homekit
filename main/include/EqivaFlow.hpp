#pragma once

// Bounded profile-step loop for the HomeKey auth flow (L13). Kept as a small
// template so the host suite can drive it with fake profiles and prove a
// non-terminal profile cannot spin the NFC polling task forever.

#include <cstddef>

#include "ddk/session/AuthOutcome.h"

namespace nfcflow {

enum class FlowOutcome {
  Done,
  Failed,
  StepLimit,
};

/**
 * @brief Run `profile.step()` from Selected until Done/Failed or `maxSteps`.
 *
 * A profile that keeps returning a non-terminal state hits StepLimit after
 * exactly `maxSteps` calls; the caller owns the failure control-flow/cleanup.
 */
template <typename Profile, typename Session>
FlowOutcome runFlowBounded(Profile &profile, Session &session, size_t maxSteps) {
  ddk::FlowState state = ddk::FlowState::Selected;
  size_t steps = 0;
  while (state != ddk::FlowState::Done && state != ddk::FlowState::Failed) {
    if (steps >= maxSteps) {
      return FlowOutcome::StepLimit;
    }
    state = profile.step(session, state);
    ++steps;
  }
  return state == ddk::FlowState::Done ? FlowOutcome::Done : FlowOutcome::Failed;
}

}  // namespace nfcflow
