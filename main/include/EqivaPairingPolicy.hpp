#pragma once

// Pure policy for EQIVA key-card pairing and forget serialization.
//
// Kept free of ESP-IDF and FreeRTOS types so the decision table and the pair
// gate are checked on the host (test/host/src/eqiva_pairing_policy_test.cpp).
// The controller still owns the queue, the radio and the credential store; this
// header only says what a finished pairing attempt means and whether a new one
// may be admitted.

#include <cstdint>
#include <mutex>

#include "eqiva/types.hpp"

namespace eqivaPolicy {

enum class PairDisposition : uint8_t {
  /** The lock accepted the credential and returned a usable user key: commit it. */
  Commit,
  /** The attempt is finished and no lock slot can have been taken: drop the pending record. */
  Discard,
  /**
   * The request may have reached the lock and its answer was lost. Keep the
   * pending credential so the next authenticated session can prove whether the
   * lock took it instead of burning another user slot on a retry.
   */
  KeepPendingForRecovery,
};

struct PairResultFacts {
  bool ok = false;
  bool credentialsValid = false;
  eqiva::Stage stage = eqiva::Stage::None;
  eqiva::ErrorCode error = eqiva::ErrorCode::None;
};

/** True for failures after the pairing request may have been written to the lock. */
inline constexpr bool pairOutcomeUnknown(eqiva::Stage stage, eqiva::ErrorCode error) {
  if (stage != eqiva::Stage::Command) {
    return false;
  }
  switch (error) {
    case eqiva::ErrorCode::PairingModeExpired:
    case eqiva::ErrorCode::Timeout:
    case eqiva::ErrorCode::LinkLost:
    case eqiva::ErrorCode::WriteFailed:
    case eqiva::ErrorCode::AuthenticationFailed:
    case eqiva::ErrorCode::SecurityReplay:
      return true;
    default:
      return false;
  }
}

inline constexpr PairDisposition pairDisposition(const PairResultFacts &facts) {
  if (facts.ok && facts.credentialsValid) {
    return PairDisposition::Commit;
  }
  // An explicit refusal is the one failure that proves no slot was taken, even
  // though the runner reports it at Stage::Command.
  if (facts.error == eqiva::ErrorCode::PairingRejected) {
    return PairDisposition::Discard;
  }
  if (pairOutcomeUnknown(facts.stage, facts.error)) {
    return PairDisposition::KeepPendingForRecovery;
  }
  return PairDisposition::Discard;
}

enum class PairAdmission : uint8_t {
  Allow,
  /** A pairing or forget is already queued/in progress: refuse with 409. */
  Busy,
  /** This address already has a pending or confirmed record: require confirm:true. */
  NeedsConfirmation,
};

struct PairAdmissionFacts {
  /** A pair is queued or in progress, or a forget is pending/in progress. */
  bool busy = false;
  /** The store already holds a pending or confirmed record for this address. */
  bool existingRecord = false;
  /** The caller passed an explicit server-side confirmation. */
  bool confirmed = false;
};

inline constexpr PairAdmission pairAdmission(const PairAdmissionFacts &facts) {
  if (facts.busy) {
    return PairAdmission::Busy;
  }
  if (facts.existingRecord && !facts.confirmed) {
    return PairAdmission::NeedsConfirmation;
  }
  return PairAdmission::Allow;
}

/**
 * @brief Serializes pair admission and completion plus forget ordering.
 *
 * Only one pairing may be queued or in progress at a time. A forget request
 * closes admission immediately and marks a pairing job that is still waiting
 * in the worker queue as cancelled; the worker drops that job before staging
 * anything or touching the radio. The pairing already in progress (if any) is
 * waited for or cooperatively aborted by the controller before forget runs.
 */
class PairGate {
public:
  PairAdmission tryQueue(bool existingRecord, bool confirmed) {
    std::lock_guard lock(mutex_);
    const PairAdmission verdict =
        pairAdmission({.busy = queued_ || inProgress_ || forgetPending_,
                       .existingRecord = existingRecord,
                       .confirmed = confirmed});
    if (verdict == PairAdmission::Allow) {
      queued_ = true;
    }
    return verdict;
  }

  /** The queue send failed after admission: release the reserved reservation. */
  void cancelQueued() {
    std::lock_guard lock(mutex_);
    queued_ = false;
  }

  /** Worker pops a Pair job. Returns false when a forget cancelled it while queued. */
  bool beginPair() {
    std::lock_guard lock(mutex_);
    queued_ = false;
    if (cancelQueued_ || forgetPending_) {
      return false;
    }
    inProgress_ = true;
    return true;
  }

  void finishPair() {
    std::lock_guard lock(mutex_);
    inProgress_ = false;
  }

  /**
   * Claim a forget request. Returns false when another forget is still pending
   * or in progress; the caller may wait for that one instead.
   */
  bool requestForget() {
    std::lock_guard lock(mutex_);
    if (forgetPending_) {
      return false;
    }
    forgetPending_ = true;
    cancelQueued_ = true;
    return true;
  }

  /** The forget job could not be queued: reopen pairing admission. */
  void cancelForgetRequest() {
    std::lock_guard lock(mutex_);
    forgetPending_ = false;
    cancelQueued_ = false;
  }

  void finishForget() {
    std::lock_guard lock(mutex_);
    forgetPending_ = false;
    cancelQueued_ = false;
  }

  bool busy() const {
    std::lock_guard lock(mutex_);
    return queued_ || inProgress_ || forgetPending_;
  }

  bool pairInProgress() const {
    std::lock_guard lock(mutex_);
    return inProgress_;
  }

  bool forgetPending() const {
    std::lock_guard lock(mutex_);
    return forgetPending_;
  }

private:
  mutable std::mutex mutex_;
  bool queued_ = false;
  bool inProgress_ = false;
  bool forgetPending_ = false;
  bool cancelQueued_ = false;
};

}  // namespace eqivaPolicy
