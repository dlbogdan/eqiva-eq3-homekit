#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string_view>

#include "eqiva/session.hpp"
#include "eqiva/types.hpp"

namespace eqiva {
namespace ble {

/** Bluetooth address of a registered lock, as recovered from its Key Card. */
struct Address {
  std::array<uint8_t, 6> bytes{};
};

/**
 * @brief Time budget for one lock session.
 *
 * Every stage has its own budget so a failure names the stage it happened in.
 * `actionMs` bounds the whole actuation phase, which is where a motor can take
 * seconds while the lock keeps its connection.
 */
struct Budget {
  /**
   * Budget for the single GAP connect procedure that listens for the lock's
   * advertisement and initiates the link. Measured on a real lock: a separate
   * scan followed by a connect made the second stage wait for another slow
   * advertisement interval (1-6 s on top of the scan). One procedure uses the
   * first advertisement to connect, and this budget also covers the lock's
   * post-session quiet spell when it skips advertising for several seconds.
   */
  uint16_t connectMs = 12000;
  uint16_t discoverMs = 5000;
  uint16_t subscribeMs = 3000;
  uint16_t initMs = 6000;
  /** Silence between two fragments of one message. */
  uint16_t fragmentAckMs = 2000;
  /**
   * Silence between two whole messages, during the exchange that precedes the
   * action. Deliberately short: on this lock silence is normal (it volunteers no
   * status while the motor runs), so callers treat one expiry as "ask again",
   * never as a failure - see driveAction().
   */
  uint16_t messageMs = 6000;
  /** How long to keep observing after a status request that only asks. */
  uint16_t statusMs = 12000;
  /**
   * Silence to wait for between two status polls inside the observation loop.
   * Short on purpose: the lock answers a STATUS_REQUEST in about 15 ms when it
   * has something to say, so a long wait only delays noticing the bolt reach a
   * terminal position - the 7.5 s "action" figures in docs/eqiva/BENCH.md
   * include one 6 s messageMs slice that was pure waiting.
   */
  uint16_t pollSliceMs = 1500;
  /**
   * How long to keep observing after starting the motor. Measured on a real
   * lock: the bolt may not begin moving for 5-15 s after COMMAND, so the whole
   * cycle needs more than the 25 s an earlier build allowed, and more than the
   * few seconds an earlier build spent before declaring the lock had refused.
   */
  uint16_t actionMs = 60000;
  /**
   * How long after a COMMAND the motor may still be about to start. Measured
   * 5-15 s on a real lock, so this is generous at 20 s. Inside this window a
   * report of the position the bolt was already in is not a verdict - it is what
   * the lock says before it has begun. See `eqiva/motion.hpp`.
   */
  uint16_t motionStartMs = 20000;
  uint16_t disconnectMs = 3000;
};

/** Measured per-stage durations in milliseconds; 0 means the stage did not run. */
struct Timings {
  static constexpr int16_t kRssiUnknown = -32768;

  uint32_t scanMs = 0;
  uint32_t connectMs = 0;
  uint32_t discoverMs = 0;
  uint32_t subscribeMs = 0;
  uint32_t initMs = 0;
  uint32_t actionMs = 0;
  uint32_t closeMs = 0;
  uint32_t totalMs = 0;
  /** Characteristic-value fragments received during this session. */
  uint16_t notifyFragments = 0;
  /** BLE RSSI of the lock during the session. */
  int16_t rssi = kRssiUnknown;
  /** Wi-Fi RSSI at job start, reported alongside BLE to correlate coex effects. */
  int16_t wifiRssi = kRssiUnknown;
};

/**
 * @brief What one session is asked to do on the lock.
 *
 * `Lock` and `Unlock` are **requests, not blind commands**: the session reads the
 * bolt's position first, inside the same connection, and sends the COMMAND only
 * when that read says the bolt is not where it is being asked to go. Reading in
 * a session of its own was measured to cost another 5-8 s and to begin with a
 * scan for a lock that stopped advertising because we had just been connected to
 * it, which is how a request turned into `scan/peer-not-found`.
 */
enum class Action : uint8_t {
  Status,
  Lock,
  Unlock,
  /** Key Card registration; leaves the new credential in the result. */
  Pair,
};

const char *actionName(Action action);

/**
 * @brief How a session enables characteristic notifications.
 *
 * Diagnostic switch, because the lock's answer to a CCCD write was measured and
 * is not what a normal peripheral does: a GATT Write Request to the client
 * config descriptor of the notify characteristic is answered
 * ATT_INSUFFICIENT_AUTHEN, and the link is then dropped with HCI reason 0x0e
 * (connection rejected for security reasons). Measured on 2026-12-02 with the
 * write skipped: the lock sends its replies as plain ATT Handle Notifications
 * anyway - five of them in one registration, each a single 16-byte fragment -
 * and the registration completed. So Skip is the default and Write remains
 * selectable for other lock models.
 */
enum class CccdMode : uint8_t {
  /** Write 0x0001 to the CCCD; if refused, continue anyway. */
  Write,
  /** Never touch the CCCD. Default: measured to be what the lock accepts. */
  Skip,
};

const char *cccdModeName(CccdMode mode);

/**
 * @brief Outcome of one lock session.
 *
 * `statusValid` is only true when the lock reported that status inside this
 * session; a failed session never carries a stale status as if it were an
 * observation.
 *
 * `commandSent` and `motionSeen` separate the three things an actuation can be,
 * which `stage`/`error` alone cannot: the bolt was never asked to move (the read
 * said it was already there), it was asked and the lock never reported motion,
 * and it was asked, the lock reported motion, and that motion ended somewhere
 * else. Those need different fixes - a wrong policy, a lock that will not
 * actuate, and a lock that actuates into the wrong position.
 */
struct Result {
  Stage stage = Stage::None;
  ErrorCode error = ErrorCode::None;
  Timings timings{};
  StatusInfo status{};
  bool statusValid = false;
  /** A COMMAND was written to the lock during this session. */
  bool commandSent = false;
  /**
   * @brief A COMMAND was **not** written because a read inside this same session
   *        proved the bolt already sat where the request would put it.
   *
   * Nothing sets this any more. The command session stopped reading before it
   * moved (2026-12-05: an unanswered status question cost the door six seconds,
   * twice, before the motor was told to turn), so no session decides to skip a
   * write and `counters.writesSkipped` is expected to stay at zero. The field and
   * its counter stay live on purpose: "not one motor command more than asked" is
   * only assertable if the session can say which writes it did not send, and any
   * future skip decision has to report through here rather than leave
   * `commandSent:false` to be read as that.
   */
  bool writeSkippedForRead = false;
  /** The lock reported MOVING at some point during this session. */
  bool motionSeen = false;
  Credentials credentials{};
  bool credentialsValid = false;

  bool ok() const {
    return error == ErrorCode::None;
  }
};

/**
 * @brief NimBLE central that runs complete EQIVA sessions on the calling task.
 *
 * One instance per process: the lock supports a single concurrent connection,
 * so a second runner could only fight the first for it. The NimBLE host task
 * only records link transitions and copies received characteristic values into
 * a queue; the session state machine and every protocol decision run on the
 * task that called run().
 *
 * Rules the milestone-1 bench depends on:
 * - the GATT connection is released at the end of every job unless persistent
 *   mode was requested for a comparison run;
 * - the slot counts as free only after a GAP disconnect event, and a job that
 *   cannot observe that event reports it instead of assuming success;
 * - received fragments are matched to the connection they arrived on, so a
 *   late reply from a dying link cannot complete a later job.
 */
class Runner {
public:
  Runner();
  ~Runner();

  Runner(const Runner &) = delete;
  Runner &operator=(const Runner &) = delete;

  /**
   * @brief Brings up the NimBLE host once per boot and applies @p txPowerDbm.
   *
   * @param txPowerDbm BLE transmit power in dBm, already snapped to a level the
   *        compiled chip supports (main/include/BleTxPower.hpp). Applied to
   *        ESP_BLE_PWR_TYPE_DEFAULT so scans and connections use it.
   */
  static bool startHost(int txPowerDbm);
  static bool hostStarted();

  /**
   * Run one session. Blocks the calling task; must not be called from a
   * HomeKit, NFC or MQTT callback.
   *
   * @param cardKey and @p userName are only used by Action::Pair.
   * @param newUserKey is also Pair-only: pass the key the caller has already
   *        persisted as a pending credential, so the pairing that gets written
   *        to NVS and the pairing that goes over the air are the same key. When
   *        null a fresh key is generated, which cannot be recovered after a
   *        reset and is therefore only for throwaway bench runs.
   */
  Result run(const Address &address, Action action, const Credentials &credentials, const Budget &budget,
             const AesKey *cardKey = nullptr, std::string_view userName = {}, const AesKey *newUserKey = nullptr);

  /**
   * @brief Cooperatively abort the job currently running (and any queued job
   *        that starts before clearAbort()).
   *
   * Thread-safe. The session checks the flag between waits/writes and returns
   * ErrorCode::LocalAbort without sending further fragments. Used by forget so
   * a long pairing/command session does not block the wipe for its whole budget.
   */
  void requestAbort();
  void clearAbort();

  /** Diagnostic mode: keep the link between jobs to measure the difference. */
  void setPersistentConnection(bool persistent);
  bool persistentConnection() const;

  /** Diagnostic mode: whether a session writes the notify characteristic's CCCD. */
  void setCccdMode(CccdMode mode);
  CccdMode cccdMode() const;

  /** True when a link and its subscription are still usable. */
  bool linkUp() const;

  /**
   * @brief Worker-only: close a link after setPersistentConnection(false).
   *
   * setPersistentConnection() only records the request so the HTTP task never
   * touches the NimBLE link; the EQIVA worker calls this at job boundaries.
   */
  void processPendingLinkDrop();

  /**
   * @brief Worker-only: drop any held connection immediately.
   *
   * Used by forget so a persistent link to the forgotten lock is closed even
   * when no later session will run, and so a subsequent pairing cannot reuse
   * the old lock's connection.
   */
  void dropHeldLink();

private:
  class Impl;
  std::unique_ptr<Impl> m_impl;
};

}  // namespace ble
}  // namespace eqiva
