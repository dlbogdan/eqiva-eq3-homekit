#pragma once

#include <cstdint>

#include "eqiva/types.hpp"

namespace eqiva {

/**
 * @brief Why GAP refused to start a radio procedure.
 *
 * `ble_gap_disc()` and `ble_gap_connect()` answer with NimBLE host codes, and the
 * session has to make exactly two decisions from such an answer: whether starting
 * the procedure again can help, and what to tell the caller when it does not. Both
 * are decided here, away from the radio, so both can be checked on the host.
 *
 * The measured case this exists for, bench board 2026-12-06 21:42:45:
 *
 *   ble_gap_disc_ext_validate rc=15
 *   scan could not start
 *   00:1a:22:18:44:56 not seen within 10000 ms over 0 scan passes
 *   status 00:1a:22:18:44:56 -> scan/peer-not-found total=1517ms scan=13ms
 *
 * rc 15 is `BLE_HS_EBUSY`: a connection attempt cancelled one millisecond earlier
 * had not finished unwinding, so GAP refused to listen at all. What the owner is
 * told - "the lock was not there" - was a lie: the radio never listened, over 13 ms
 * and 0 passes of a 10 s budget. A hit-and-miss lock is what that reads like.
 */
enum class GapRefusal : uint8_t {
  None = 0,      ///< the procedure started
  Busy,          ///< another GAP procedure is still unwinding (BLE_HS_EBUSY)
  Already,       ///< this same procedure is already running (BLE_HS_EALREADY)
  Preempted,     ///< our procedure was preempted by the host/coex (BLE_HS_EPREEMPTED)
  TryAgain,      ///< a transient shortage of host resources (BLE_HS_EAGAIN)
  InvalidParams, ///< the parameters we passed are wrong (BLE_HS_EINVAL)
  Disabled,      ///< the host is not enabled (BLE_HS_EDISABLED)
  Other,         ///< anything else: not ours to classify
};

/** Stable label for a refusal, for the bench log. */
inline constexpr const char *gapRefusalName(GapRefusal refusal) {
  switch (refusal) {
    case GapRefusal::Busy:
      return "gap-busy";
    case GapRefusal::Already:
      return "gap-already";
    case GapRefusal::Preempted:
      return "preempted";
    case GapRefusal::TryAgain:
      return "try-again";
    case GapRefusal::InvalidParams:
      return "invalid-params";
    case GapRefusal::Disabled:
      return "host-disabled";
    case GapRefusal::Other:
    default:
      return "refused";
  }
}

/**
 * @brief True when asking GAP for the same procedure again can plausibly work.
 *
 * Only state that clears on its own counts: a procedure that is unwinding, one
 * already in flight, or a transient shortage. Wrong parameters and a disabled
 * host are our own broken setup - retrying those spends the scan budget on
 * something that cannot change, and the caller needs to hear about the setup
 * rather than about the lock.
 */
constexpr bool retryable(GapRefusal refusal) {
  switch (refusal) {
    case GapRefusal::Busy:
    case GapRefusal::Already:
    case GapRefusal::Preempted:
    case GapRefusal::TryAgain:
      return true;
    case GapRefusal::InvalidParams:
    case GapRefusal::Disabled:
    case GapRefusal::Other:
    case GapRefusal::None:
      return false;
  }
  return false;
}

/** How the discovery stage ended, as far as the caller is concerned. */
enum class ScanOutcome : uint8_t {
  Found,   ///< an advertisement for the registered peer was heard
  NotSeen, ///< the radio listened for the whole budget and heard nothing
  Refused, ///< the radio never listened; the stage says nothing about the peer
};

/**
 * @brief The failure a scan outcome must be reported as.
 *
 * This mapping is the whole reason `ScanOutcome` has three members instead of a
 * bool: `PeerNotFound` is a statement about the lock - it is not advertising, it
 * is switched off, another central holds it - and it is only true if the radio
 * actually listened. Reporting a refused scan as `PeerNotFound` sends the owner
 * to check the battery of a lock that was never asked anything, and it hides the
 * only useful fact, which is that our own GAP layer would not do the work.
 */
constexpr ErrorCode scanError(ScanOutcome outcome) {
  switch (outcome) {
    case ScanOutcome::Found:
      return ErrorCode::None;
    case ScanOutcome::NotSeen:
      return ErrorCode::PeerNotFound;
    case ScanOutcome::Refused:
      return ErrorCode::RadioUnavailable;
  }
  return ErrorCode::RadioUnavailable;
}

}  // namespace eqiva
