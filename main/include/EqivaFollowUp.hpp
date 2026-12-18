#pragma once

#include <cstdint>

/**
 * @brief The one decision the EQIVA worker makes about what to do next with a bolt
 *        it has just looked at.
 *
 * Kept here, free of FreeRTOS and of the radio, for the same reason
 * `eqiva/motion.hpp` and `SetupFinish.hpp` are: it is a small rule with door-sized
 * consequences, and it has already been got wrong twice -
 *  - a request whose first read answered `MOVING` was closed with a verdict while
 *    no `COMMAND` had ever been written. The bolt had merely been travelling when
 *    the person asked; nobody ever asked it to move, and the answer recorded was
 *    "failed".
 *  - the follow-up that was supposed to fix that was a bare status read, so it
 *    could only ever report where the bolt had got to, never put it right.
 *
 * The two rules the cases below hold together, both from `docs/eqiva/PLAN.md` 2U:
 *  - **A write that may have been delivered is watched, never repeated.** A second
 *    `COMMAND` risks a second motion nobody asked for, so after one the only
 *    follow-up is a read.
 *  - **A request that has not been written is not finished.** `Moving` is a reason
 *    to wait, not a verdict: the worker reads again and decides again, inside the
 *    same request and its deadline.
 */
namespace eqivaPolicy {

enum class Next : uint8_t {
  /** Settle the request with whatever verdict the session produced. */
  Nothing,
  /** Read again, and only read: something may already have been written to the lock. */
  Read,
  /** Read again and decide again: nothing has been written for this request yet. */
  Reconcile,
};

/** The facts about one finished job that the decision uses. Nothing else may matter. */
struct Facts {
  /** This job carried the request that is still live, so this job settles it. */
  bool ownsRequest = false;
  /** Somebody is still asking for a position (HomeKit, MQTT, the bench page, NFC). */
  bool requestLive = false;
  /** The request's deadline passed while the session ran. */
  bool requestExpired = false;
  /** The session got as far as speaking to the lock. */
  bool reachedLock = false;
  /** The session's last report named a resting position: locked, unlocked, opened. */
  bool terminalRead = false;
  /** The session ended with the lock reporting the bolt travelling. */
  bool boltMoving = false;
  /**
   * A `COMMAND` was written for this request, whether or not it was obeyed.
   * On a follow-up read this is the request's remembered write state, not the
   * current session's (a read never sends a COMMAND). `EqivaRequests` carries
   * that bit across sessions so a mid-motion follow-up is watched, never asked
   * to write a second time.
   */
  bool commandSent = false;
  /** Follow-ups still available for this bolt's current motion. */
  uint8_t followUpsLeft = 0;
};

constexpr Next nextStep(const Facts &facts) {
  // A session that never reached the lock says nothing about the bolt, and a request
  // whose deadline has passed must stop being chased: both are closed, not retried.
  if (facts.requestExpired || !facts.reachedLock) {
    return Next::Nothing;
  }
  if (facts.ownsRequest) {
    // A resting position ends this request wherever it ended: watching is for a bolt
    // that is still travelling, and re-asking a bolt that has come to rest is how one
    // request becomes an unbounded loop of motions.
    if (facts.terminalRead || facts.followUpsLeft == 0) {
      return Next::Nothing;
    }
    // The kind of follow-up turns on exactly one fact: whether a command already
    // reached the lock. One that did is watched and never repeated - a second write
    // mid-motion risks a motion nobody asked for - and one that did not is a request
    // still waiting to be made.
    return facts.commandSent ? Next::Read : Next::Reconcile;
  }
  // A job that does not carry the request may keep watch on a bolt that is travelling,
  // and may never move it: it has no target to aim at, and it must not retire what
  // somebody else asked for.
  if (facts.requestLive || facts.terminalRead || !facts.boltMoving || facts.followUpsLeft == 0) {
    return Next::Nothing;
  }
  return Next::Read;
}

inline constexpr const char *nextName(Next next) {
  switch (next) {
    case Next::Read:
      return "read";
    case Next::Reconcile:
      return "re-decide";
    case Next::Nothing:
    default:
      return "none";
  }
}

}  // namespace eqivaPolicy
