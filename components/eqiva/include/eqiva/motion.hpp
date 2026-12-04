#pragma once

#include <cstdint>

#include "eqiva/types.hpp"

namespace eqiva {

/**
 * @brief What one report of the bolt means for a command that was just sent.
 *
 * This is the whole of the actuation *decision*, kept separate and free of any
 * radio so it can be checked on the host. Every other part of the path - the
 * session that observes the bolt, the controller that publishes its position,
 * the HomeKit characteristic that shows it - has to agree with one answer, and
 * the two mistakes this prevents were both made by treating something merely
 * *consistent* with a request as *proof* of it:
 *
 *  - A COMMAND only starts the motor. Measured on a real lock (2026-12-02,
 *    `docs/eqiva/BENCH.md`) the bolt may not begin moving for 5-15 s, and the
 *    first STATUS_INFO after the command can name the position the bolt was in
 *    **before** it was asked to move. Taking that early terminal position as the
 *    verdict ends an unlock with "the lock ended in locked" - and, because that
 *    verdict was reached inside seconds, it looked like the lock refused rather
 *    than like we stopped listening too soon.
 *  - `OPENED` (wire value 4) is the lock's word for the door having been opened.
 *    It is not the word for the bolt being unlocked, so a read that answers
 *    `OPENED` is not evidence that a request to unlock can be skipped.
 *
 * The two directions are deliberately asymmetric, and the asymmetry is the
 * point: **deciding not to move the bolt needs certainty; deciding that a
 * command achieved its goal settles for the best evidence available.** An
 * unnecessary motion is a nuisance; an unlock that was silently skipped because
 * the lock said something ambiguous is a door that does not open.
 */
namespace motion {

/** True when the status names a resting position rather than motion. */
constexpr bool isPosition(LockStatus status) {
  return status == LockStatus::Locked || status == LockStatus::Unlocked || status == LockStatus::Opened;
}

/** The position @p command drives the bolt to; Unknown for a command with no position. */
constexpr LockStatus targetPosition(Command command) {
  switch (command) {
    case Command::Lock:
      return LockStatus::Locked;
    case Command::Unlock:
      return LockStatus::Unlocked;
    case Command::Open:
    default:
      return LockStatus::Unknown;
  }
}

/**
 * @brief True only when a fresh read proves the bolt already sits where @p command
 *        would put it. This is the test that decides whether to move it at all.
 *
 * Strict: `OPENED` never satisfies UNLOCK here, because a door that has been
 * opened says nothing about where the bolt is.
 */
constexpr bool alreadyAtTarget(Command command, LockStatus reported) {
  return reported == targetPosition(command);
}

/**
 * @brief True when a post-COMMAND report is consistent with the command having
 *        done its work.
 *
 * For UNLOCK this also accepts `OPENED`: the lock has moved away from a locked
 * bolt and the exact meaning of that word is not established (it is in
 * `docs/eqiva/PROTOCOL_NOTES.md` as an open item). Calling such a motion a
 * failure would tell the owner the unlock did not work while standing at a door
 * that just opened, so the state published from the same report is the one that
 * carries the ambiguity, and the verdict stays usable.
 */
constexpr bool reachedTarget(Command command, LockStatus reported) {
  if (reported == targetPosition(command)) {
    return true;
  }
  return command == Command::Unlock && reported == LockStatus::Opened;
}

/** What one observation during the post-command window means for the motion. */
enum class Verdict : uint8_t {
  KeepWaiting,    ///< not conclusive yet: keep asking the lock
  ReachedTarget,  ///< the bolt is where the command asked for
  MovedElsewhere, ///< motion happened and came to rest somewhere else
  NeverMoved,     ///< the bolt is still where the command found it, and it is too late for it to start
};

/**
 * @brief Judge one post-COMMAND report.
 *
 * @param command the command that was sent.
 * @param reported what the lock reports now.
 * @param before the position the same session read immediately before the command,
 *               Unknown when that read failed.
 * @param motionSeen true once the lock has reported MOVING during this window.
 * @param motorMayStillStart true while the lock can still be about to start the
 *               motor - the 5-15 s the real lock is measured to take.
 */
constexpr Verdict observe(Command command, LockStatus reported, LockStatus before, bool motionSeen,
                          bool motorMayStillStart) {
  const bool changed = reported != before && before != LockStatus::Unknown;
  const auto settle = [motionSeen, motorMayStillStart, changed]() {
    if (motionSeen) {
      // The lock reported motion and the bolt came to rest somewhere else.
      return Verdict::MovedElsewhere;
    }
    if (motorMayStillStart) {
      // Nothing yet proves the motor started. This is the report that used to end
      // an unlock as a refusal: the bolt sitting in the position it started from,
      // before the 5-15 s delay the real lock takes.
      return Verdict::KeepWaiting;
    }
    // Past the window in which the motor may still start. A position that has not
    // moved at all means the command did nothing; one that has moved without the
    // lock ever saying MOVING is still evidence the bolt travelled, so it is
    // reported as having ended in the wrong place rather than as never moving.
    return changed ? Verdict::MovedElsewhere : Verdict::NeverMoved;
  };

  if (reachedTarget(command, reported)) {
    // There is exactly one way for a report to count as the target without being
    // the target's own word: UNLOCK answered with OPENED. That is only evidence
    // when it is also a *change*. A lock that says OPENED before the command and
    // OPENED after it has said nothing, and calling that a successful unlock is
    // how a request comes to look done while the bolt never moved.
    if (reported == targetPosition(command) || changed) {
      return Verdict::ReachedTarget;
    }
    return settle();
  }
  if (reported == LockStatus::Moving) {
    return Verdict::KeepWaiting;
  }
  if (reported == LockStatus::Unknown) {
    // The lock cannot tell where the bolt is. That says nothing about the motion
    // in either direction, so the deadline, not this report, decides.
    return Verdict::KeepWaiting;
  }
  return settle();
}

/** Stable label for a verdict, for the one-line-per-session bench record. */
inline constexpr const char *verdictName(Verdict verdict) {
  switch (verdict) {
    case Verdict::ReachedTarget:
      return "reached";
    case Verdict::MovedElsewhere:
      return "moved-elsewhere";
    case Verdict::NeverMoved:
      return "never-moved";
    case Verdict::KeepWaiting:
    default:
      return "waiting";
  }
}

}  // namespace motion
}  // namespace eqiva
