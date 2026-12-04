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
    bool credentialSuspect = false;

    uint16_t pollIntervalSec = 0;
    bool persistentLink = false;
    /** eqiva::ble::CccdMode value: 0 = write the CCCD, 1 = leave it alone. */
    int cccdMode = 1;
    /** ms until the mid-motion follow-up read, 0 = none scheduled. */
    uint32_t followUpInMs = 0;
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
    /** Whether the lock reported the bolt MOVING during the last session. */
    bool lastMotionSeen = false;
    eqiva::ble::Timings timings{};
    uint32_t jobsRun = 0;
    uint32_t jobsFailed = 0;
    uint32_t jobsDropped = 0;

    uint32_t heapInternalFree = 0;
    uint32_t heapInternalLargest = 0;
    uint32_t heapInternalLowWater = 0;
    uint32_t workerStackFreeBytes = 0;
  };

  enum class Trigger : uint8_t {
    /** Read the status and move the bolt only if it is not where it should be. */
    Reconcile,
    /** Read the status, publish what the lock says. */
    Status,
    Pair,
  };

  explicit EqivaController(EqivaStore &store);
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
  bool enqueueReconcile(uint8_t targetState);
  /**
   * @brief Queue a Key Card registration.
   * @param cardKeyHex 32 hex characters recovered from the card.
   * @param name user name the lock should store for this device.
   */
  bool enqueuePair(const std::string &cardKeyHex, const std::string &name);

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
   * Needed on the bench: a registration interrupted by a board reset after the
   * pending credential was staged leaves a record that would otherwise steer
   * every later poll and command at a lock nobody paired.
   */
  bool forgetLocks();

  /** Diagnostic mode for the milestone-1 comparison runs. */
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
    /** Uptime ms at enqueue; a job past its deadline is dropped. */
    uint32_t enqueuedAtMs = 0;
    /**
     * Sequence number of an actuation request, so a worker that finally gets to a
     * queued ask can tell whether the person has since asked for something else.
     * Compare against m_reconcileSeq.
     */
    uint32_t seq = 0;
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
  bool fresh(const Job &job) const;
  void handleJob(const Job &job);
  void applyResult(const Job &job, const eqiva::ble::Result &result);
  /**
   * @brief Publish the position the lock reported, as HomeKit understands it.
   * @param keepWanted true while a request is live: then only the current state
   *        moves. False makes the reported position both current and wanted.
   */
  void publishVerified(const eqiva::StatusInfo &status, bool keepWanted);
  /**
   * @brief Close the request in flight and correct what the lock layer is told.
   *
   * A request that ended anywhere other than where it was asked for has to be
   * said out loud, or the Home app shows it as pending forever.
   */
  void finishRequest(const eqiva::ble::Result &result, const char *why);
  /** Close an outstanding request that nothing can any longer satisfy. */
  void abandonRequest(const char *why);
  /** Make the wanted state equal the position the lock reported. */
  void publishConsistentTarget(int position, const char *why);
  /**
   * @brief Report a change in the hardware's low-battery bit to HomeKit.
   *
   * Called on the edges only. The eqiva wire has one battery bit and no percentage,
   * so this reaches `StatusLowBattery` and deliberately nothing else.
   */
  void reportBatteryLow(bool low);
  /** True while a person's request is still being worked towards. */
  bool requestOutstanding() const;
  /** How long that request has been outstanding, in ms. */
  uint32_t elapsedSinceRequestMs() const;
  void markCredentialSuspect(bool suspect);
  void refreshSnapshotRecord();

  static const char *TAG;
  /**
   * After an observation that leaves the lock mid-motion, read again this often.
   * Without it a command that ends while the bolt is still travelling leaves the
   * published state transitional until the next poll, which is minutes away.
   */
  static constexpr uint32_t kFollowUpDelayMs = 5000;
  /** Bound on those follow-ups, so a lock stuck moving cannot drive constant polling. */
  static constexpr uint8_t kFollowUpMaxTries = 6;
  /**
   * How long a person's request stays live. A real actuation, from the request to
   * a terminal position the lock reports, costs one 5-8 s session plus the 5-15 s
   * the lock may take to start the motor plus the travel, and the follow-up reads
   * that adds up to; two minutes is that with room. Past it the board stops
   * chasing the bolt and corrects what HomeKit is shown instead, because a state
   * the accessory keeps promising is worse than one it admits it did not reach.
   */
  static constexpr uint32_t kRequestExpiryMs = 120000;
  static constexpr UBaseType_t kWorkerPriority = 4;
  static constexpr uint32_t kWorkerStackWords = 4096;

  EqivaStore &m_store;
  eqiva::ble::Runner m_runner;
  QueueHandle_t m_queue = nullptr;
  TaskHandle_t m_task = nullptr;
  SemaphoreHandle_t m_snapMutex = nullptr;
  AppEventLoop::SubscriptionHandle m_hw_action_event;

  std::atomic<int> m_verifiedState{-1};
  std::atomic<uint32_t> m_verifiedAtMs{0};
  /** The lock's own low-battery flag, from the last status read that carried one. */
  std::atomic<bool> m_batteryLow{false};
  /**
   * The state a person last asked for that has not been reached, or
   * LockManager::UNKNOWN for none. This is what a follow-up read is judged
   * against, and what expiring closes with a correction to HomeKit rather than a
   * silently pending request.
   */
  std::atomic<int> m_requestTarget{LockManager::UNKNOWN};
  /** Uptime ms at which that request was made; 0 when there is none. */
  std::atomic<uint32_t> m_requestAtMs{0};
  /**
   * True once the session carrying that request has run. Until it has, a read from
   * anywhere else (the 300 s poll, a boot read) cannot say whether the request
   * worked, and must not retire it.
   */
  std::atomic<bool> m_requestSessionRan{false};
  /** Bumped for every actuation request that reached the queue; see Job::seq. */
  std::atomic<uint32_t> m_reconcileSeq{0};
  std::atomic<bool> m_credentialSuspect{false};
  std::atomic<uint16_t> m_pollIntervalSec{0};
  /** See EqivaStore::Settings::autoActuation. Ships false. */
  std::atomic<bool> m_autoActuation{false};
  /** Uptime ms at which to read the lock again after a mid-motion observation, 0 = never. */
  std::atomic<uint32_t> m_followUpDueMs {0};
  /** Follow-ups already scheduled for the current motion, reset by a terminal read. */
  std::atomic<uint8_t> m_followUpTries {0};

  Snapshot m_last{};
  uint32_t m_jobsRun = 0;
  uint32_t m_jobsFailed = 0;
  uint32_t m_jobsDropped = 0;
};
