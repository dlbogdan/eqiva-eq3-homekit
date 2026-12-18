#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "EqivaStore.hpp"
#include "EqivaRequests.hpp"
#include "EqivaCalibration.hpp"
#include "EqivaFollowUp.hpp"
#include "EqivaPairingPolicy.hpp"
#include "EqivaSnapshotState.hpp"
#include "LockManager.hpp"
#include "app_event_loop.hpp"
#include "eqiva_ble/runner.hpp"

/**
 * @brief Serialises every EQIVA lock interaction and owns the state policy.
 *
 * One worker task runs every BLE session, so polls and commands can never
 * overlap and can never fight over the lock's single connection. Producers
 * (HomeKit, the bench HTTP API, the poll timer) only enqueue; a queued command
 * that is no longer fresh by the time the worker reaches it is dropped rather
 * than executed late, because a lock command that arrives minutes after the
 * user asked for it is worse than no command.
 *
 * State policy, in the terms the architecture brief requires:
 * - only a status the lock itself reported inside a completed session becomes
 *   the verified state, and only that is published to the lock event bus;
 * - a link failure leaves the last verified state standing and is reported as
 *   staleness in diagnostics, never as a mechanical fault or a jam;
 * - a credential that the lock rejected marks the state unverified: the lock is
 *   reported unknown until a session authenticates again.
 */
class EqivaController {
public:
  /** Redacted, UI-safe view of the controller: no key material. */
  struct Snapshot {
    bool registered = false;
    bool credentialConfirmed = false;
    bool pendingPairing = false;
    bool pairingInProgress = false;
    bool linkUp = false;
    std::array<uint8_t, 6> address{};
    /** Slot the lock assigned to this device; 255 until a session ran. */
    uint8_t userId = 255;

    /**
     * Last verified state as a LockManager::lockStates value, -1 = never observed.
     * Only values HomeKit's LockCurrentState accepts (0 unsecured, 1 secured,
     * 2 jammed, 3 unknown) ever appear here: the bolt being in motion is reported
     * by `inMotion`, never as UNLOCKING/LOCKING, which HAP reserves.
     */
    int verifiedState = -1;
    /** Age of the verified observation in ms; UINT32_MAX when never observed. */
    uint32_t verifiedAgeMs = UINT32_MAX;
    /** The lock reported the bolt travelling; no position change was observed. */
    bool inMotion = false;
    /**
     * Whether the lock's last status read flagged its battery as low. This is the
     * lock's own report, and the only battery fact this board has: there is no
     * percentage on the wire.
     */
    bool batteryLow = false;
    /**
     * A request the board is still working towards, as a LockManager::lockStates
     * value, or -1 for none. While this is set, the position in `verifiedState` is
     * deliberately not what the lock layer wants: that gap is what shows a HomeKit
     * controller the request is in flight.
     */
    int requestedTarget = -1;
    uint32_t requestSeq = 0;
    uint32_t lastFinishedRequest = 0;
    const char *lastRequestVerdict = "none";
    bool credentialSuspect = false;

    uint16_t pollIntervalSec = 0;
    bool persistentLink = false;
    /** eqiva::ble::CccdMode value: 0 = write the CCCD, 1 = leave it alone. */
    int cccdMode = 1;
    /** ms until the mid-motion follow-up read, 0 = none scheduled. */
    uint32_t followUpInMs = 0;
    /**
     * Whether that follow-up decides again (`true`: the request was never written, so
     * the next session reads and may still command the bolt) or only looks (`false`: a
     * command may already have reached the lock, so the next session must not repeat it).
     */
    bool followUpDecides = false;
    /** Whether lock-layer target-state broadcasts are allowed to move the bolt. */
    bool autoActuation = false;

    /** Last job, for the bench log and the diagnostics endpoint. */
    /** Trigger of the last job: 0 = reconcile, 1 = status read, 2 = pair. */
    int lastTrigger = -1;
    int lastStage = 0;
    int lastError = 0;
    /** The lock's own status code (0 unknown, 1 moving, 2 unlocked, 3 locked, 4 opened), -1 = no reading. */
    int lastLockStatus = -1;
    /**
     * @brief The first bytes of the decoded STATUS_INFO, as `XX:XX:XX:XX`.
     *
     * The status code is one nibble of one byte. When it says `Unknown` that may be the
     * lock's answer or our failure to name the value it used, and the only way to tell
     * the two apart is the bytes themselves - so they travel with the verdict.
     */
    std::string lastStatusRaw;
    /** Whether the last session wrote a COMMAND, as opposed to only reading. */
    bool lastCommandSent = false;
    /**
     * Whether the last session declined to write because its own read in that session
     * said the bolt already sat where the request would put it. `lastCommandSent:false`
     * alone cannot say this: it also covers a session that never got to decide.
     */
    bool lastWriteSkipped = false;
    /** Whether the lock reported the bolt MOVING during the last session. */
    bool lastMotionSeen = false;
    eqiva::ble::Timings timings{};
    uint32_t jobsRun = 0;
    uint32_t jobsFailed = 0;
    uint32_t jobsDropped = 0;
    /**
     * `COMMAND` writes and read-suppressed writes since boot, counted per session.
     * These are what make the 2U rule decidable from the bench: request the position
     * the bolt already holds and `writesSkipped` must move while `commandsSent` does
     * not; request the opposite one and `commandsSent` must move by exactly one.
     */
    uint32_t commandsSent = 0;
    uint32_t writesSkipped = 0;

    uint32_t heapInternalFree = 0;
    uint32_t heapInternalLargest = 0;
    uint32_t heapInternalLowWater = 0;
    uint32_t workerStackFreeBytes = 0;

    /**
     * Whether the NimBLE host is up. The host latches this off when it resets
     * (`onHostReset`) and nothing brings it back: `Runner::startHost()` runs once, at
     * `EqivaController::begin()`. So a host reset means every later session answers
     * `radio/radio-unavailable` until the board is restarted, and without this figure
     * that state is indistinguishable from a lock that is merely out of range.
     */
    bool bleHostUp = false;
    /**
     * Jobs sitting in the worker's queue right now (depth 8). A full queue is the one
     * reason an explicit request is refused at admission - `enqueueReconcile` sends
     * non-blocking - so "the Home app press never reached the lock" is only decidable
     * if the backlog is visible.
     */
    UBaseType_t jobQueueBacklog = 0;
    /**
     * Milliseconds since the worker last finished a job. With `pollIntervalSec` at 300
     * a healthy idle board is expected to show roughly that age; a figure far above it
     * while requests are being accepted means the worker is not running sessions at
     * all, which is a different fault from any stage/error pair.
     */
    uint32_t lastJobAgeMs = UINT32_MAX;

    /**
     * Whether the lock can currently name where its bolt is. See
     * `EqivaCalibration.hpp`: a lock that used to name a resting position, or that
     * keeps refusing to across reads taken while nobody asked it to move, has lost its
     * reference - in practice because the cells came out. Nothing on the wire says the
     * cells were touched, so this is the nearest thing the board can say, and it only
     * ends once the bolt has travelled both directions. Measured at the door
     * 2026-12-05, BENCH 40.
     */
    bool calibrationNeeded = false;
    /** `position-lost`, `unknown-reads` or `none`: why the flag is set. */
    std::string calibrationReason = "none";
    /** Consecutive command-free reads that answered `Unknown`. */
    uint8_t calibrationUnknownReads = 0;
  };

  enum class Trigger : uint8_t {
    /** Read the status and move the bolt only if it is not where it should be. */
    Reconcile,
    /** Read the status, publish what the lock says. */
    Status,
    Pair,
    /** Worker-owned erase of every stored lock record, ordered with pair/status. */
    Forget,
    /** Worker-owned apply of a persistent-link disable requested from HTTP. */
    LinkDrop,
  };

  enum class PairEnqueueResult : uint8_t {
    Queued,
    /** The card payload is invalid / has no usable address. */
    Rejected,
    /** A pair or forget is already queued/in progress (HTTP 409). */
    Busy,
    /** The address already has a pending/confirmed record; pass confirm:true. */
    NeedsConfirmation,
    /** Worker queue unavailable or full. */
    QueueFull,
  };

  EqivaController(EqivaStore &store, int8_t bleTxPowerDbm);
  EqivaController(const EqivaController &) = delete;
  EqivaController &operator=(const EqivaController &) = delete;

  /**
   * @brief Start the worker task and subscribe to the lock event bus.
   *
   * Succeeds even with no lock registered: registration has to be possible from
   * a blank device. Without a registration the worker simply idles.
   */
  bool begin();

  // --- Enqueue points. Safe from any task, never block on the radio. ---
  bool enqueueStatus();
  /**
   * @brief Read the lock and move the bolt if it is not at @p targetState.
   *
   * Only for requests that came from a named actor: the bench endpoint, a Home
   * app button, an NFC tag, MQTT. The lock layer's own target-state broadcasts -
   * the boot notification, which carries targetState=LOCKED, and the momentary
   * re-lock timer - go through enqueueStatus() instead, unless an owner has
   * turned Settings::autoActuation on.
   */
  bool enqueueReconcile(uint8_t targetState, LockManager::Source source, uint32_t *receipt = nullptr);
  bool registered() const;
  int requestedTarget() const { return m_requests.snapshot().target; }
  uint32_t bootId() const { return m_bootId; }
  /**
   * @brief Queue a Key Card registration.
   * @param cardKeyHex full Key Card payload recovered from the card.
   * @param name user name the lock should store for this device.
   * @param confirmed explicit server-side confirmation for re-registration of
   *        an address that already has a pending/confirmed record.
   */
  PairEnqueueResult enqueuePair(const std::string &cardKeyHex, const std::string &name, bool confirmed = false);

  /** 0 disables polling: commands only. */
  void setPollInterval(uint16_t seconds);
  uint16_t pollInterval() const;

  /**
   * @brief Allow or forbid the lock layer's own target-state broadcasts to move
   *        the bolt.
   *
   * Ships off. Those broadcasts include the boot notification, which carries
   * targetState=LOCKED, and the momentary-unlock re-lock timer, so obeying them
   * locks an unlocked door about twenty seconds after every board reset. While
   * off, such a broadcast only refreshes the published state. Persisted in NVS.
   */
  void setAutoActuation(bool enabled);
  bool autoActuation() const;

  /**
   * @brief Erase every stored lock record and credential from NVS.
   *
   * Runs on the BLE worker so it cannot race an in-flight pairing, command or
   * status session or a queued pairing. Any queued pair is cancelled and an
   * in-flight session is cooperatively aborted. Waits a bounded time for the
   * worker to execute the forget and returns its real outcome.
   */
  bool forgetLocks();

  /**
   * @brief Keep the BLE link open between jobs, persisted in NVS.
   *
   * Off by default. Enabling it speeds up repeated sessions (~0.2 s instead of
   * 1-5 s), but continuously drains the lock's batteries and blocks the vendor
   * phone app (or any other central) while this board holds the lock's single
   * connection. Disabling closes a held link at the next worker boundary.
   */
  void setPersistentConnection(bool persistent);

  /** Diagnostic mode: whether a session writes the notify CCCD (see eqiva::ble). */
  void setCccdMode(eqiva::ble::CccdMode mode);

  Snapshot snapshot() const;

  /** Verified state as a LockManager::lockStates value, or -1. */
  int verifiedLockState() const;

private:
  struct Job {
    Trigger trigger = Trigger::Status;
    uint8_t targetState = 255;
    LockManager::Source source = LockManager::INTERNAL;
    /** Uptime ms at enqueue; a job past its deadline is dropped. */
    uint32_t enqueuedAtMs = 0;
    /**
     * Sequence number of an actuation request, so a worker that finally gets to a
     * queued ask can tell whether the person has since asked for something else.
     * Status reads capture this generation when the worker starts them.
     */
    uint32_t seq = 0;
    /**
     * A second attempt at the same request, woken by the follow-up timer rather than
     * by a producer. It carries an existing `seq`, so it is not a new ask: it must not
     * restart the request's deadline, must not announce its target a second time, and
     * must not reset the follow-up budget the first attempt spent.
     */
    bool followUp = false;
    // Only used by Trigger::Pair, and only the already-validated card payload:
    // POD so a job can travel through a FreeRTOS queue without a heap item.
    std::array<uint8_t, 16> cardKey{};
    std::array<uint8_t, 6> address{};
    std::array<char, 16> serial{};
    std::array<char, 24> name{};
  };

  static void workerThunk(void *arg);
  void workerLoop();

  /** Returns false when the job must be dropped as stale. */
  bool fresh(Job &job);
  void handleJob(const Job &job);
  /** Worker-only body of forget (store erase, request/follow-up reset, events). */
  bool performForgetLocks();
  void applyResult(const Job &job, const eqiva::ble::Result &result);
  /**
   * @brief Publish the position the lock reported, as HomeKit understands it.
   * @param keepWanted true while a request is live: then only the current state
   *        moves. False makes the reported position both current and wanted.
   */
  void publishVerified(const eqiva::StatusInfo &status, bool keepWanted);

  /**
   * @brief Advance the calibration state from one finished session, and report the
   * edges. Sticky: it is raised by a lost or refused position and cleared only by a
   * read that names a resting one.
   */
  void updateCalibration(const eqiva::ble::Result &result);
  /**
   * @brief Close the request in flight and correct what the lock layer is told.
   *
   * A request that ended anywhere other than where it was asked for has to be
   * said out loud, or the Home app shows it as pending forever.
   */
  void finishRequest(uint32_t seq, const eqiva::ble::Result &result, const char *why);
  /**
   * @brief Arm the next look at the bolt, and say what that look is allowed to do.
   *
   * @param job the session that just finished: its `seq` is the request a re-attempt
   *        must carry on, and its `source` is who asked for it.
   * @param tries follow-ups already spent on this bolt's current motion.
   * @param owns_request whether that session is the one that settles the request.
   * @param next what @ref eqivaPolicy::nextStep decided: a read, or a fresh
   *        read-and-decide for the same request.
   * @param because how the session ended, for the log line.
   * @return true when a follow-up was scheduled.
   */
  bool scheduleFollowUp(const Job &job, uint8_t tries, bool owns_request, eqivaPolicy::Next next,
                        const char *because);
  /** Make the wanted state equal the position the lock reported. */
  void publishConsistentTarget(int position, const char *why);
  /**
   * @brief Report a change in the hardware's low-battery bit to HomeKit.
   *
   * Called on the edges only. The eqiva wire has one battery bit and no percentage,
   * so this reaches `StatusLowBattery` and deliberately nothing else.
   */
  void reportBatteryLow(bool low);
  void markCredentialSuspect(bool suspect);
  void refreshSnapshotRecord();

  static const char *TAG;
  /**
   * After an observation that leaves the bolt unresolved, look again this often.
   * Without it a command that ends while the bolt is still travelling leaves the
   * published state transitional until the next poll, which is minutes away.
   */
  static constexpr uint32_t kFollowUpDelayMs = 5000;
  /** Bound on those follow-ups, so a lock stuck moving cannot drive constant polling. */
  static constexpr uint8_t kFollowUpMaxTries = 6;
  /** HTTP waits at most this long for a queued forget to finish on the worker. */
  static constexpr uint32_t kForgetWaitMs = 15000;
  static constexpr UBaseType_t kWorkerPriority = 4;
  /**
   * Worker stack, in words: 3,072 words = 12,288 bytes.
   *
   * Was 4,096 words (16,384 B). docs/eqiva/BENCH.md "Memory" measured the
   * high-water mark at 11,476-12,796 B free across 43 samples spanning
   * registration, status reads, both actuations and a 62 s commanded-bolt watch:
   * the deepest path used 4,908 B, so 12,288 B leaves 7.4 KiB of never-touched
   * stack - 2.5x the measured peak. Task stacks are always internal RAM
   * (`portFREERTOS_HEAP_CAPS` in components/freertos/heap_idf.c), so the 4 KiB
   * this returns is heap the BLE session can use instead of failing to allocate.
   * The mark for every task, this one included, is now reported as
   * `taskStacks` on /eqiva/status; a further cut needs that number, not this one.
   */
  static constexpr uint32_t kWorkerStackWords = 3072;

  EqivaStore &m_store;
  const uint32_t m_bootId;
  const int8_t m_bleTxPowerDbm;
  eqiva::ble::Runner m_runner;
  QueueHandle_t m_queue = nullptr;
  TaskHandle_t m_task = nullptr;
  SemaphoreHandle_t m_forgetDone = nullptr;
  std::atomic<bool> m_forgetOutcome{false};
  eqivaPolicy::PairGate m_pairGate;
  AppEventLoop::SubscriptionHandle m_hw_action_event;

  std::atomic<int> m_verifiedState{-1};
  std::atomic<uint32_t> m_verifiedAtMs{0};
  /** The lock's own low-battery flag, from the last status read that carried one. */
  std::atomic<bool> m_batteryLow{false};
  EqivaRequests m_requests;
  std::atomic<bool> m_credentialSuspect{false};
  std::atomic<uint16_t> m_pollIntervalSec{0};
  /** See EqivaStore::Settings::autoActuation. Ships false. */
  std::atomic<bool> m_autoActuation{false};
  /** Uptime ms at which to look at the lock again after an unresolved observation, 0 = never. */
  std::atomic<uint32_t> m_followUpDueMs {0};
  /** Follow-ups already scheduled for the current motion, reset by a terminal read. */
  std::atomic<uint8_t> m_followUpTries {0};
  /**
   * The request that the pending follow-up must **decide again**, or 0 when that
   * follow-up is only a read. Set when a session ends with the request still unwritten
   * (the bolt was `MOVING`, or the lock would not name a position), so the next session
   * reads and commands if the bolt is now at rest and still misplaced. Consumed by the
   * worker when the follow-up fires.
   */
  std::atomic<uint32_t> m_followUpSeq {0};
  /** Who made the request that @ref m_followUpSeq points at, carried to the re-attempt. */
  std::atomic<int> m_followUpSource {LockManager::INTERNAL};
  /** Uptime ms at which the last job finished; the worker writes it, anyone may read it. */
  std::atomic<uint32_t> m_lastJobAtMs {0};
  /**
   * The calibration state. Written only by the worker, between jobs, so it needs no
   * lock; the three figures the network sees are mirrored into atomics next to it.
   */
  eqivaPolicy::Calibration m_calibration {};
  std::atomic<bool> m_calNeeded {false};
  std::atomic<int> m_calReason {0};
  std::atomic<uint8_t> m_calUnknownReads {0};

  eqivaRuntime::SnapshotState<Snapshot> m_last;
  uint32_t m_jobsRun = 0;
  uint32_t m_jobsFailed = 0;
  /** COMMAND writes and read-suppressed writes since boot; worker task only. */
  uint32_t m_commandsSent = 0;
  uint32_t m_writesSkipped = 0;
};
