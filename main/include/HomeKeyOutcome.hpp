/**
 * @brief Whether a finalized HomeKey authentication outcome can be used.
 *
 * Header-only and free of ESP-IDF/DDK types so the firmware and the host test
 * (test/host/src/tests.cpp: testHomeKeyOutcomeUsable) share the same decision.
 * A Finalize() result is only a success when the flow completed *and* both
 * credential copies are present: a concurrent unpair/erase can leave the
 * state at Done while the issuer/endpoint vanished from the store.
 */
#pragma once

namespace homekey {

constexpr bool outcomeUsable(bool done, bool hasIssuer, bool hasEndpoint) {
  return done && hasIssuer && hasEndpoint;
}

}  // namespace homekey
