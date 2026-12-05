#pragma once

#include <cstdint>

#include "eqiva/motion.hpp"
#include "eqiva/types.hpp"

/**
 * @brief Whether the lock can currently see where its bolt is, and what to call it.
 *
 * The lock forgets its bolt position when it loses power - the cells come out and
 * the first reads answer `Unknown` (`statusRaw 75:01:00:00`) however many of them
 * are taken. It stays that way until the bolt has travelled **both** directions, and
 * then it names both ends again (measured at the door, 2026-12-05, BENCH 40). Nothing
 * on the wire says the cells were touched, so this is the nearest thing the board can
 * know: a lock that used to name a resting position, or that keeps refusing to name
 * one across reads taken while nobody asked it to move, is a lock that has lost its
 * reference.
 *
 * Why it is worth a flag of its own: an actuation against such a lock is not a
 * failure to be retried, it is a motion that cannot be confirmed. Without this name
 * the board wrote eight `COMMAND`s in one morning - four lock, four unlock, each one
 * preceded by a read that said `Unknown` - and each futile watch held the single BLE
 * worker for the full 60 s, which is what made the door look dead to the person
 * pressing it (PLAN 1U/2U).
 *
 * A pure function over one read, kept here so the cases answer to a host check
 * (`testEqivaCalibration`) rather than to a door test.
 */
namespace eqivaPolicy {

/** Why the flag is set. `None` means it is not set. */
enum class CalibrationReason : uint8_t {
  None = 0,
  /**
   * The board has seen this lock name a resting position and a later read - with no
   * command from us - refuses to. That is the power-loss signature: the position was
   * known and it went away by itself. One such read is enough.
   */
  PositionLost = 1,
  /**
   * Reads taken while nobody had asked the bolt to move kept answering `Unknown`, with
   * no earlier known position to lose. This is the case where the board was offline
   * for the cell change, so it never saw the position go. It takes
   * `kUnknownReadsToFlag` reads, because one `Unknown` on its own is also what a lock
   * says mid-motion.
   */
  UnknownReads = 2,
};

/** @return Token for logs and `/eqiva/status`; keep these stable, scripts match them. */
inline const char *calibrationReasonName(CalibrationReason reason) {
  switch (reason) {
    case CalibrationReason::PositionLost:
      return "position-lost";
    case CalibrationReason::UnknownReads:
      return "unknown-reads";
    case CalibrationReason::None:
    default:
      return "none";
  }
}

/**
 * @brief Reads in a row, none of them following a command from us, that must answer
 * `Unknown` before the flag is set without a known position to have lost.
 *
 * Three, not one: `Unknown` is also what the lock reports while the bolt is moving,
 * and a poll that happens to land mid-motion is not evidence about the cells.
 */
constexpr uint8_t kUnknownReadsToFlag = 3;

/**
 * @brief The calibration state, carried from one read to the next.
 *
 * Small and copyable on purpose: the worker keeps one of these, the host checks pass
 * one around by value.
 */
struct Calibration {
  /** The flag itself: this lock cannot currently name where its bolt is. */
  bool needed = false;
  /** Why it is set, or `None`. */
  CalibrationReason reason = CalibrationReason::None;
  /** Consecutive `Unknown` reads with no command from us in the session that made them. */
  uint8_t unknownReads = 0;
  /** Whether this lock has ever named a resting position since the board booted. */
  bool sawPosition = false;
};

/** What one finished session says about the bolt. */
struct CalibrationFacts {
  /** The session authenticated and got a status the board could decode. */
  bool statusValid = false;
  /** What the lock named. Meaningful only when `statusValid`. */
  eqiva::LockStatus status = eqiva::LockStatus::Unknown;
  /** This session wrote a `COMMAND`. Unknown is expected after a command and says nothing here. */
  bool commandSent = false;
};

/**
 * @brief The calibration state after one more session.
 *
 * Reading a resting position (`Locked`, `Unlocked`, `Opened`) clears the flag: the
 * lock sees its bolt again, which is exactly what a calibration sequence is meant to
 * end with. `Moving` says nothing and changes nothing, so a poll landing mid-motion
 * neither raises nor clears it. A session that wrote a `COMMAND` cannot raise it
 * either - asking for a motion is not evidence about the cells - but it does not
 * lower the count of command-free `Unknown` reads either, so a sequence of
 * command-free reads separated by commands still arrives at the flag.
 */
inline Calibration nextCalibration(const Calibration &current, const CalibrationFacts &facts) {
  if (!facts.statusValid) {
    return current;
  }
  if (eqiva::motion::isPosition(facts.status)) {
    return Calibration{.needed = false, .reason = CalibrationReason::None, .unknownReads = 0,
                       .sawPosition = true};
  }
  if (facts.status != eqiva::LockStatus::Unknown) {
    return current;
  }
  const uint8_t unknowns = facts.commandSent ? current.unknownReads
                                             : static_cast<uint8_t>(current.unknownReads + 1);
  if (facts.commandSent) {
    return Calibration{.needed = current.needed, .reason = current.reason, .unknownReads = unknowns,
                       .sawPosition = current.sawPosition};
  }
  if (current.sawPosition) {
    return Calibration{.needed = true, .reason = CalibrationReason::PositionLost, .unknownReads = unknowns,
                       .sawPosition = true};
  }
  if (unknowns >= kUnknownReadsToFlag) {
    return Calibration{.needed = true, .reason = CalibrationReason::UnknownReads, .unknownReads = unknowns,
                       .sawPosition = false};
  }
  return Calibration{.needed = false, .reason = CalibrationReason::None, .unknownReads = unknowns,
                     .sawPosition = false};
}

}  // namespace eqivaPolicy
