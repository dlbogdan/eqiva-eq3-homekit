#include "EqivaController.hpp"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "LockManager.hpp"
#include "app_events.hpp"
#include "eqiva/key_card.hpp"
#include "eqiva/motion.hpp"
#include "eventStructs.hpp"

const char *EqivaController::TAG = "EqivaCtrl";

namespace {

constexpr size_t kQueueDepth = 8;

uint32_t uptimeMs() {
  return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

/**
 * @brief Map the lock's own status onto a value HomeKit accepts.
 *
 * The return is in `LockManager::lockStates` vocabulary, which for the four values
 * HomeKit's LockCurrentState allows (0 unsecured, 1 secured, 2 jammed, 3 unknown)
 * is the same vocabulary HomeSpan uses. It is deliberately not that enum as a
 * whole: HAP reserves values above 3, HomeSpan logs "out of range... may cause
 * device to become non-responsive" when one is pushed into the characteristic, and
 * a Home app handed UNLOCKING(4) shows nothing useful. HAP has no "in progress"
 * value for a lock on purpose - an in-flight request is carried by
 * `target != current` - so a MOVING report maps to -1 and publishes nothing at
 * all. The request the person made is what makes the Home app wait, and the last
 * position the lock really reported is what stays on screen until it does not.
 *
 * OPENED is published as unlocked. That is the asymmetry documented in
 * `eqiva/motion.hpp` showing up here: a read of OPENED is not proof enough to
 * *skip* a command, but it is the best evidence available about a bolt that is not
 * locked, and it is reported as such.
 */
int homeKitPosition(const eqiva::StatusInfo &status) {
  switch (status.status) {
    case eqiva::LockStatus::Locked:
      return LockManager::LOCKED;
    case eqiva::LockStatus::Unlocked:
    case eqiva::LockStatus::Opened:
      return LockManager::UNLOCKED;
    case eqiva::LockStatus::Moving:
      return -1;  // a motion, not a position: nothing to publish
    case eqiva::LockStatus::Unknown:
    default:
      return LockManager::UNKNOWN;
  }
}

bool actionableTarget(uint8_t targetState) {
  return targetState == LockManager::LOCKED || targetState == LockManager::UNLOCKED;
}

bool credentialRejected(eqiva::ErrorCode error) {
  switch (error) {
    case eqiva::ErrorCode::AuthenticationFailed:
    case eqiva::ErrorCode::SecurityReplay:
    case eqiva::ErrorCode::BadCredential:
      return true;
    default:
      return false;
  }
}

bool writeEventLockState(uint8_t currentState, uint8_t targetState, uint8_t source) {
  EventLockState s{.currentState = currentState, .targetState = targetState, .source = source};
  std::vector<uint8_t> payload;
  alpaca::serialize(s, payload);
  return AppEventLoop::publish(LOCK_EVENT, LOCK_UPDATE_STATE, payload.data(), payload.size()) == ESP_OK;
}

/** HomeSpan's lockStates enum as words, so a refusal to actuate can be named. */
const char *homeLockStateName(uint8_t state) {
  switch (state) {
    case LockManager::UNLOCKED:
      return "unlocked";
    case LockManager::LOCKED:
      return "locked";
    case LockManager::JAMMED:
      return "jammed";
    case LockManager::UNLOCKING:
      return "unlocking";
    case LockManager::LOCKING:
      return "locking";
    default:
      return "unknown";
  }
}

/** LockManager::Source as words. Who asked decides whether we may act. */
const char *lockSourceName(uint8_t source) {
  switch (source) {
    case LockManager::INTERNAL:
      return "the lock layer itself";
    case LockManager::HOMEKIT:
      return "HomeKit";
    case LockManager::NFC:
      return "an NFC tag";
    case LockManager::MQTT:
      return "MQTT";
    default:
      return "an unknown source";
  }
}

}  // namespace

EqivaController::EqivaController(EqivaStore &store) : m_store(store) {}

bool EqivaController::begin() {
  m_snapMutex = xSemaphoreCreateMutex();
  if (m_snapMutex == nullptr) {
    ESP_LOGE(TAG, "Failed to create snapshot mutex");
    return false;
  }
  m_queue = xQueueCreate(kQueueDepth, sizeof(Job));
  if (m_queue == nullptr) {
    ESP_LOGE(TAG, "Failed to create job queue");
    return false;
  }

  m_pollIntervalSec.store(m_store.settings().pollIntervalSec);
  m_autoActuation.store(m_store.settings().autoActuation != 0U);
  if (m_autoActuation.load()) {
    ESP_LOGW(TAG, "Auto-actuation is ENABLED: any target state may move the bolt, including "
                  "the one the lock layer publishes at boot");
  } else {
    ESP_LOGW(TAG, "Auto-actuation is OFF: a target state the lock layer produces by itself "
                  "(boot, momentary re-lock) only refreshes what we report; an explicit request "
                  "from HomeKit, an NFC tag or MQTT still actuates");
  }

  if (!eqiva::ble::Runner::startHost()) {
    // Registration and diagnostics stay useful without the radio, and the
    // failure is reported rather than retried behind the caller's back.
    ESP_LOGE(TAG, "NimBLE host did not start; lock sessions will report RadioUnavailable");
  }

  // Every consumer of a target-state change ends up here. Reading is always safe,
  // so a broadcast always buys a fresh read of the truth. Whether it may also move
  // the bolt depends on who asked. A person asked - a Home app button, an NFC tag,
  // an MQTT command - and the answer is yes. The lock layer asking on its own is
  // what auto-actuation gates: the boot notification carries targetState=LOCKED,
  // the momentary re-lock timer does the same, and this board restarts on every
  // flash, every serial-console open and any watchdog. LockManager used to stamp
  // every publish INTERNAL, which made those two cases indistinguishable from a
  // Home app press; it now carries the real origin, and so the gate can be here
  // instead of on everything.
  m_hw_action_event = AppEventLoop::subscribe(HW_EVENT, HW_ACTION, [&](const uint8_t *data, size_t size) {
    if (data == nullptr || size == 0) {
      return;
    }
    std::span<const uint8_t> payload(data, size);
    std::error_code ec;
    EventLockState s = alpaca::deserialize<EventLockState>(payload, ec);
    if (ec) {
      ESP_LOGE(TAG, "Failed to deserialize hardware action: %s", ec.message().c_str());
      return;
    }
    const bool asked_by_a_person = s.source != LockManager::INTERNAL;
    if (!asked_by_a_person && !m_autoActuation.load()) {
      ESP_LOGW(TAG, "%s asked for %s; auto-actuation is off, so this is a read, not a command",
               lockSourceName(s.source), homeLockStateName(s.targetState));
      enqueueStatus();
      return;
    }
    ESP_LOGI(TAG, "%s asked for %s: reconciling toward it (auto-actuation %s)",
             lockSourceName(s.source), homeLockStateName(s.targetState),
             m_autoActuation.load() ? "on" : "off");
    enqueueReconcile(s.targetState);
  });

  // The snapshot drives two things the bench reads: /eqiva/status and the poll
  // interval gate in workerLoop(). Without this, a board that has a credential
  // in NVS reports registered=false after every reboot and never polls, because
  // m_last is only ever refreshed by a pairing.
  refreshSnapshotRecord();

  if (xTaskCreate(workerThunk, "eqiva_ble", kWorkerStackWords * 4, this, kWorkerPriority, &m_task) != pdPASS) {
    ESP_LOGE(TAG, "Failed to create BLE worker task");
    m_task = nullptr;
    return false;
  }

  ESP_LOGI(TAG, "EQIVA controller started, poll interval %us", static_cast<unsigned>(m_pollIntervalSec.load()));
  return true;
}

void EqivaController::workerThunk(void *arg) {
  static_cast<EqivaController *>(arg)->workerLoop();
}

void EqivaController::workerLoop() {
  uint32_t lastJobAtMs = 0;
  while (true) {
    uint32_t waitMs = UINT32_MAX;
    const uint16_t interval = m_pollIntervalSec.load();
    if (interval != 0 && m_last.registered) {
      const uint32_t periodMs = static_cast<uint32_t>(interval) * 1000U;
      const uint32_t elapsed = uptimeMs() - lastJobAtMs;
      waitMs = periodMs > elapsed ? periodMs - elapsed : 1;
    }
    // A mid-motion follow-up outranks the poll tick: the point is to catch up
    // with a bolt that is moving now, not to wait for the next scheduled read.
    const uint32_t followUpAt = m_followUpDueMs.load();
    if (followUpAt != 0) {
      const uint32_t now = uptimeMs();
      const uint32_t untilFollowUp = followUpAt > now ? followUpAt - now : 1;
      waitMs = untilFollowUp < waitMs ? untilFollowUp : waitMs;
    }
    const TickType_t timeout = waitMs == UINT32_MAX ? portMAX_DELAY : pdMS_TO_TICKS(waitMs);

    Job job{};
    if (xQueueReceive(m_queue, &job, timeout) != pdTRUE) {
      // Poll tick, or the follow-up read scheduled after a mid-motion observation.
      job.trigger = Trigger::Status;
      job.enqueuedAtMs = uptimeMs();
      // Consumed here, not only in applyResult: a job that never reaches it (no
      // credential, a pairing failure) would otherwise leave a due time in the
      // past, and the wait below would then collapse to 1 ms forever.
      m_followUpDueMs.store(0);
    }

    if (!fresh(job)) {
      ++m_jobsDropped;
      ESP_LOGW(TAG, "Dropped %s request queued for %" PRIu32 " ms (%s)",
               job.trigger == Trigger::Reconcile ? "reconcile" : (job.trigger == Trigger::Pair ? "pair" : "status"),
               uptimeMs() - job.enqueuedAtMs,
               job.trigger == Trigger::Reconcile && job.seq != m_reconcileSeq.load() ? "superseded by a newer ask"
                                                                                     : "past its deadline");
      continue;
    }
    handleJob(job);
    // A job can change what is stored - a confirmed pairing, a discarded one -
    // so the record fields of the snapshot are refreshed with it. The heap and
    // stack figures in snapshot() are sampled per call; these belong to the lock.
    refreshSnapshotRecord();
    lastJobAtMs = uptimeMs();
  }
}

bool EqivaController::fresh(const Job &job) const {
  if (job.trigger == Trigger::Status) {
    return true;
  }
  // A request a person has since repeated is not late, it is superseded, and the
  // distinction decides which of the two asks the bolt obeys. A session runs 5-8 s
  // when the lock is advertising and up to a minute when the bolt has to be watched,
  // so a second tap while the first is in flight is normal - and dropping it because
  // it queued "too long ago" leaves the Home app showing the state that tap asked for
  // while the board never intends to reach it. The newest ask is the one that runs.
  if (job.trigger == Trigger::Reconcile && job.seq != m_reconcileSeq.load()) {
    return false;
  }
  return uptimeMs() - job.enqueuedAtMs <= kRequestExpiryMs;
}

namespace {

/** Locate a stored record by address; the store hands out copies, not indices. */
bool indexOfAddress(const EqivaStore &store, const std::array<uint8_t, 6> &address, size_t &indexOut) {
  const size_t count = store.lockCount();
  for (size_t index = 0; index < count; ++index) {
    EqivaStore::LockRecord record{};
    if (store.lock(index, record) && record.hasAddress() && record.address == address) {
      indexOut = index;
      return true;
    }
  }
  return false;
}

}  // namespace

void EqivaController::handleJob(const Job &job) {
  EqivaStore::LockRecord record{};
  eqiva::ble::Action action = eqiva::ble::Action::Status;
  eqiva::AesKey cardKey{};
  eqiva::AesKey newUserKey{};
  size_t slotIndex = 0;

  if (job.trigger == Trigger::Pair) {
    std::copy(job.cardKey.begin(), job.cardKey.end(), cardKey.begin());
    if (!eqiva::fillRandom(newUserKey.data(), newUserKey.size())) {
      ESP_LOGE(TAG, "No entropy available for the new user key; refusing to pair");
      return;
    }
    EqivaStore::LockRecord staged{};
    staged.address = job.address;
    staged.userKey = newUserKey;
    staged.userId = 255;  // the lock picks the slot and answers with its choice
    staged.flags =
        EqivaStore::LockRecord::HasAddress | EqivaStore::LockRecord::HasUserKey | EqivaStore::LockRecord::Pending;
    staged.serial = job.serial;
    staged.name = job.name;
    if (!m_store.stagePending(staged, slotIndex)) {
      ESP_LOGE(TAG, "Could not persist the pending credential; refusing to pair");
      return;
    }
    // Refresh now, not only at the end of the session: while the request is in
    // flight, /eqiva/status has to say that a pairing is pending, because that
    // is what tells an observer to read the state rather than pair again.
    xSemaphoreTake(m_snapMutex, portMAX_DELAY);
    m_last.pairingInProgress = true;
    xSemaphoreGive(m_snapMutex);
    refreshSnapshotRecord();
    record = staged;
    action = eqiva::ble::Action::Pair;
  } else {
    if (!m_store.primary(record)) {
      ESP_LOGW(TAG, "No lock registered; ignoring %s request",
               job.trigger == Trigger::Reconcile ? "reconcile" : "status");
      if (requestOutstanding()) {
        abandonRequest("no lock is registered");
      }
      return;
    }
    if (job.trigger == Trigger::Reconcile) {
      if (!actionableTarget(job.targetState)) {
        ESP_LOGD(TAG, "Target state %u is not an EQIVA actuation target", job.targetState);
        return;
      }
      action = job.targetState == LockManager::LOCKED ? eqiva::ble::Action::Lock : eqiva::ble::Action::Unlock;
      // A person asked for this, so remember the ask and not just the command:
      // the follow-up reads that a slow bolt forces are judged against this
      // request, and giving up on it is the moment the board corrects what
      // HomeKit is showing instead of leaving the Home app waiting forever.
      m_requestTarget.store(job.targetState);
      m_requestAtMs.store(uptimeMs());
      m_requestSessionRan.store(false);
    }
  }

  eqiva::ble::Address address;
  address.bytes = record.address;
  const eqiva::Credentials credentials = record.credentials();
  const std::string name = record.nameString();
  eqiva::ble::Budget budget;

  if (action == eqiva::ble::Action::Pair) {
    const eqiva::ble::Result result =
        m_runner.run(address, action, eqiva::Credentials{}, budget, &cardKey, name, &newUserKey);
    applyResult(job, result);
    bool committed = false;
    if (result.ok() && result.credentialsValid) {
      committed = m_store.commit(slotIndex, result.credentials, name);
      if (committed) {
        m_credentialSuspect.store(false);
      }
    } else if (result.stage == eqiva::Stage::Command) {
      // The request reached the lock, so the slot may already be taken. Keeping
      // the pending record lets the next authenticated session prove the key is
      // ours instead of burning another slot on a retry.
      ESP_LOGW(TAG, "Pairing outcome unknown after stage %s; keeping the pending credential to verify it later",
               eqiva::stageName(result.stage));
    } else {
      m_store.discard(slotIndex);
    }
    refreshSnapshotRecord();
    xSemaphoreTake(m_snapMutex, portMAX_DELAY);
    m_last.pairingInProgress = false;
    xSemaphoreGive(m_snapMutex);
    return;
  }

  // One session for the whole request. Inside the connection it already holds,
  // the session reads where the bolt is and only writes COMMAND when that read
  // says the bolt is not where it is being asked to go - see `eqiva::ble::Action`.
  // Reading in a session of its own cost another 5-8 s and began with a scan for
  // a lock that had stopped advertising because we were just connected to it, so
  // a person's request arrived as `scan/peer-not-found` after a good read.
  const eqiva::ble::Result result = m_runner.run(address, action, credentials, budget);
  applyResult(job, result);

  if (record.pending() && result.ok()) {
    // A session that authenticated with a pending credential proves the lock
    // accepted it: this is the recovery path after power loss mid-pairing.
    size_t index = 0;
    if (indexOfAddress(m_store, record.address, index)) {
      m_store.commit(index, credentials, name);
      ESP_LOGI(TAG, "Pending credential verified by an authenticated session; registration recovered");
      refreshSnapshotRecord();
    }
  }
}

void EqivaController::applyResult(const Job &job, const eqiva::ble::Result &result) {
  ++m_jobsRun;
  if (!result.ok()) {
    ++m_jobsFailed;
  }

  xSemaphoreTake(m_snapMutex, portMAX_DELAY);
  m_last.lastTrigger = static_cast<int>(job.trigger);
  m_last.lastStage = static_cast<int>(result.stage);
  m_last.lastError = static_cast<int>(result.error);
  m_last.timings = result.timings;
  m_last.linkUp = m_runner.linkUp();
  m_last.lastLockStatus = result.statusValid ? static_cast<int>(result.status.status) : -1;
  // The bytes the status word was decoded from. Kept because the word is a single
  // nibble, and a reading of `Unknown` is only evidence about the hardware once the
  // value that produced it is known.
  m_last.lastStatusRaw.clear();
  if (result.statusValid && result.status.rawLen > 0) {
    const size_t shown = std::min<size_t>(result.status.rawLen, 4);
    for (size_t i = 0; i < shown; ++i) {
      char hex[4];
      std::snprintf(hex, sizeof(hex), "%s%02X", i != 0 ? ":" : "", result.status.raw[i]);
      m_last.lastStatusRaw += hex;
    }
  }
  m_last.lastCommandSent = result.commandSent;
  m_last.lastMotionSeen = result.motionSeen;
  m_last.inMotion = result.statusValid && result.status.status == eqiva::LockStatus::Moving;
  m_last.jobsRun = m_jobsRun;
  m_last.jobsFailed = m_jobsFailed;
  m_last.jobsDropped = m_jobsDropped;
  xSemaphoreGive(m_snapMutex);

  if (credentialRejected(result.error)) {
    markCredentialSuspect(true);
    ESP_LOGE(TAG, "Lock rejected our credential (%s); the lock must be re-registered",
             eqiva::errorName(result.error));
  } else if (result.ok()) {
    markCredentialSuspect(false);
  }

  // What is published next depends on what is still being asked for, so that is
  // settled first. Two rules hold it together:
  //
  //  - While a request is live, a read changes only the *current* state. The gap
  //    between wanted and current is how HAP says a request is in flight, and
  //    closing it early tells a HomeKit controller the bolt got there.
  //  - When nothing is live, the position the lock reported is both: the bolt is
  //    where it is, and nobody is asking for anywhere else. That is what lets an
  //    auto-lock, a hand turn of the deadbolt, or a failed request move what the
  //    Home app shows instead of leaving it stranded.
  //
  // A request is owned by the job that carried it. A poll that happens to land
  // while an actuation is still queued says nothing about that actuation, so it
  // may update the current state but may never retire the request.
  const bool owns_request = job.trigger == Trigger::Reconcile;
  const bool request_live = requestOutstanding();
  const bool at_rest = result.statusValid && eqiva::motion::isPosition(result.status.status);
  const bool moving = result.statusValid && result.status.status == eqiva::LockStatus::Moving;
  const bool request_expired = request_live && elapsedSinceRequestMs() > kRequestExpiryMs;

  // A session that never reached the lock says nothing about the bolt, and
  // retrying it every few seconds against a lock that is asleep, out of range or
  // unpowered just spends the radio: measured, two such attempts back to back cost
  // 17.6 s each of scanning. Those are closed, not chased.
  const bool reached_lock = result.stage != eqiva::Stage::Radio && result.stage != eqiva::Stage::Scan &&
                            result.stage != eqiva::Stage::Connect && result.stage != eqiva::Stage::Local;
  const bool wants_follow_up =
      reached_lock && !request_expired && (moving || (owns_request && request_live && !at_rest));

  bool following_up = false;
  if (wants_follow_up) {
    const unsigned tries = m_followUpTries.load();
    if (tries < kFollowUpMaxTries) {
      m_followUpTries.store(static_cast<uint8_t>(tries + 1));
      m_followUpDueMs.store(uptimeMs() + kFollowUpDelayMs);
      following_up = true;
      ESP_LOGI(TAG, "bolt unresolved after %s; reading again in %" PRIu32 " ms (follow-up %u of %u)",
               moving ? "a mid-motion read" : eqiva::errorName(result.error), kFollowUpDelayMs, tries + 1,
               static_cast<unsigned>(kFollowUpMaxTries));
    } else {
      ESP_LOGW(TAG, "bolt still unresolved after %u follow-ups; reporting that instead of polling forever",
               static_cast<unsigned>(kFollowUpMaxTries));
    }
  }
  if (!following_up) {
    m_followUpTries.store(0);
    m_followUpDueMs.store(0);
  }

  // The follow-up is always a read, never a repeat of the command: a bolt that has
  // been asked once needs watching, not asking again, and a COMMAND issued
  // mid-motion risks a second motion nobody asked for.
  if (result.statusValid) {
    const bool lowNow = result.status.batteryLow;
    const bool wasLow = m_batteryLow.exchange(lowNow);
    if (lowNow) {
      ESP_LOGW(TAG, "lock reports a low battery");
    }
    // Kept for the diagnostics the lock layer is the only source of. Stored every
    // read, not only on the warning: the flag has to clear when the lock stops
    // claiming it, or a single low report would stay on the board forever.
    // HomeKit is told on the edges only: StatusLowBattery is a HAP characteristic with
    // EV permission, so every write is pushed to the paired controllers, and repeating
    // an unchanged flag every poll would notify the house of nothing.
    if (wasLow != lowNow) {
      reportBatteryLow(lowNow);
    }
    // The wanted state is kept only where this job cannot settle the request: while
    // a follow-up is coming, or for a read whose actuation has not run yet.
    const bool keeps_wanted =
        request_live && (following_up || (!owns_request && !m_requestSessionRan.load()));
    publishVerified(result.status, keeps_wanted);
  }

  if (!request_live) {
    return;
  }
  if (owns_request) {
    m_requestSessionRan.store(true);
    if (!following_up) {
      const char *why = request_expired   ? "the request went stale"
                        : result.ok()     ? "the session ended"
                        : reached_lock    ? eqiva::stageName(result.stage)
                                          : "the lock was not reached";
      finishRequest(result, why);
    }
    return;
  }

  // A read that is not the actuation itself. Once that session has run, this is how
  // the request is reported: the follow-up chain ends on a read, and the read that
  // ends it has to close the request, satisfied or not. Before it has run - a poll
  // that lands while somebody's request is still queued behind an ongoing session -
  // such a read says nothing about what the motor will do, so it may update the
  // current state but must not retire the request.
  if (!m_requestSessionRan.load() || following_up) {
    return;
  }
  finishRequest(result, "a follow-up read");
}

/**
 * @brief Tell HomeKit what the hardware said about its batteries.
 *
 * The eqiva wire carries one low-battery bit and no percentage
 * (`docs/eqiva/05-command-interface.md`: "Battery percentage: no, only Low Battery
 * bit"). So this feeds `StatusLowBattery` and stops there: inventing a `BatteryLevel`
 * number would put a figure in front of Home app that nobody measured.
 *
 * HomeKit is the only consumer that gets told, because it is the one surface with a
 * characteristic for this. Home Assistant hears the same flag on MQTT, from the lock
 * layer's snapshot, as a binary sensor.
 */
void EqivaController::reportBatteryLow(bool low) {
  ESP_LOGW(TAG, "battery flag %s -> HomeKit StatusLowBattery", low ? "went LOW" : "cleared");
  EventValueChanged s{
    .name = "batteryLow",
    .oldValue = low ? uint8_t{0} : uint8_t{1},
    .newValue = low ? uint8_t{1} : uint8_t{0},
  };
  std::vector<uint8_t> d;
  alpaca::serialize(s, d);
  HomekitEvent event{.type = HomekitEventType::BATTERY_LOW_REPORT, .data = d};
  std::vector<uint8_t> event_data;
  alpaca::serialize(event, event_data);
  if (AppEventLoop::publish(HK_EVENT, HK_INTERNAL_EVENT, event_data.data(), event_data.size()) != ESP_OK) {
    ESP_LOGW(TAG, "could not tell HomeKit about the batteries");
  }
}

/**
 * @brief Publish where the bolt is, in the only form HomeKit accepts.
 *
 * @param keepWanted true while a request is still live: then only the current
 *                   state moves and the wanted state is left where the person left
 *                   it. False means the position is also what is wanted.
 */
void EqivaController::publishVerified(const eqiva::StatusInfo &status, bool keepWanted) {
  const int position = homeKitPosition(status);
  m_verifiedAtMs.store(uptimeMs());

  if (position < 0) {
    // The lock says the bolt is travelling. There is nothing to publish: HAP has
    // no in-progress value for a lock, and the old mapping pushed
    // LockManager::UNLOCKING(4) and LOCKING(5) into LockCurrentState, a HAP
    // characteristic that allows 0-3. HomeSpan logs "out of range... may cause
    // device to become non-responsive" and sends the value anyway, and a Home app
    // handed 4 or 5 shows nothing useful. The last position the lock reported stays
    // on screen; the wanted state is what shows the request as pending.
    ESP_LOGI(TAG, "lock reports the bolt MOVING; the last verified position stays");
    return;
  }

  m_verifiedState.store(position);
  EventLockState s{};
  s.currentState = static_cast<uint8_t>(position);
  s.targetState = static_cast<uint8_t>(position);
  s.source = LockManager::INTERNAL;
  std::vector<uint8_t> payload;
  alpaca::serialize(s, payload);
  const int event = keepWanted ? LOCK_UPDATE_STATE : LOCK_SYNC_STATE;
  if (AppEventLoop::publish(LOCK_EVENT, event, payload.data(), payload.size()) != ESP_OK) {
    ESP_LOGW(TAG, "could not publish the bolt position (%s)", eqiva::statusName(status.status));
    return;
  }
  ESP_LOGI(TAG, "bolt reported %s -> HomeKit %s (%s)", eqiva::statusName(status.status),
           homeLockStateName(s.currentState), keepWanted ? "current only, a request is live" : "current and wanted");
}

/**
 * @brief Close the request that has not been satisfied, and correct what HomeKit is told.
 *
 * HomeSpan commits `LockTargetState` as soon as the service's `update()` returns
 * true, so a request this board cannot satisfy would otherwise leave the Home app
 * showing "unlocking" forever: the accessory promised it would get there and never
 * says it did not. This is the place that says it.
 *
 * A correction needs a position. When the session learned none, the last verified
 * position is used, because "the bolt is where we last saw it, and we are no longer
 * asking" is a truer statement than an unsatisfiable request standing open.
 */
void EqivaController::finishRequest(const eqiva::ble::Result &result, const char *why) {
  const int requested = m_requestTarget.exchange(LockManager::UNKNOWN);
  m_requestAtMs.store(0);
  m_requestSessionRan.store(false);
  if (requested == LockManager::UNKNOWN) {
    return;
  }

  int position = result.statusValid ? homeKitPosition(result.status) : LockManager::UNKNOWN;
  if (position < 0 || position == LockManager::UNKNOWN) {
    position = m_verifiedState.load();  // may still be -1: nothing was ever observed
  }
  if (position < 0) {
    ESP_LOGW(TAG, "request for %s closed with no position ever read (%s)", homeLockStateName(static_cast<uint8_t>(requested)),
             why);
    return;
  }
  if (position == requested) {
    ESP_LOGI(TAG, "request for %s satisfied: the bolt is %s", homeLockStateName(static_cast<uint8_t>(requested)),
             homeLockStateName(static_cast<uint8_t>(position)));
    return;
  }
  ESP_LOGW(TAG, "request for %s ends with the bolt %s (%s); the wanted state is corrected to match",
           homeLockStateName(static_cast<uint8_t>(requested)), homeLockStateName(static_cast<uint8_t>(position)), why);
  publishConsistentTarget(position, why);
}

void EqivaController::abandonRequest(const char *why) {
  const int requested = m_requestTarget.exchange(LockManager::UNKNOWN);
  m_requestAtMs.store(0);
  if (requested == LockManager::UNKNOWN) {
    return;
  }
  const int position = m_verifiedState.load();
  ESP_LOGW(TAG, "request for %s abandoned (%s)", homeLockStateName(static_cast<uint8_t>(requested)), why);
  if (position >= 0) {
    publishConsistentTarget(position, why);
  }
}

/**
 * @brief Make the wanted state equal the position the lock reported.
 *
 * The only route to a HomeKit **target** change that is not somebody's request. It
 * publishes LOCK_SYNC_STATE, which LockManager applies without publishing a
 * hardware action, so this can never be mistaken for an order to move the bolt,
 * and it can never come back to this worker as a command.
 */
void EqivaController::publishConsistentTarget(int position, const char *why) {
  if (position < 0) {
    return;  // nothing was ever observed: there is nothing to be consistent about
  }
  EventLockState s{};
  s.currentState = static_cast<uint8_t>(position);
  s.targetState = static_cast<uint8_t>(position);
  s.source = LockManager::INTERNAL;
  std::vector<uint8_t> payload;
  alpaca::serialize(s, payload);
  if (AppEventLoop::publish(LOCK_EVENT, LOCK_SYNC_STATE, payload.data(), payload.size()) != ESP_OK) {
    ESP_LOGW(TAG, "could not publish the bolt position (%s): the lock layer keeps its own idea", why);
    return;
  }
  ESP_LOGI(TAG, "bolt at %s; the lock layer is told that is also where it should be (%s)",
           homeLockStateName(static_cast<uint8_t>(position)), why);
}

void EqivaController::markCredentialSuspect(bool suspect) {
  m_credentialSuspect.store(suspect);
  if (suspect) {
    // A credential the lock will not authenticate makes every remembered
    // position worthless: report unknown instead of a state we cannot prove.
    m_verifiedState.store(LockManager::UNKNOWN);
    m_verifiedAtMs.store(uptimeMs());
    writeEventLockState(LockManager::UNKNOWN, LockManager::UNKNOWN, LockManager::INTERNAL);
  }
}

void EqivaController::refreshSnapshotRecord() {
  EqivaStore::LockRecord record{};
  xSemaphoreTake(m_snapMutex, portMAX_DELAY);
  const bool found = m_store.primary(record);
  m_last.registered = found;
  if (found) {
    m_last.address = record.address;
    m_last.userId = record.userId;
    m_last.credentialConfirmed = record.hasUserKey() && !record.pending();
    m_last.pendingPairing = record.pending();
  } else {
    // Nothing is registered: the pairing fields have to say so rather than
    // keep whatever the last confirmed or discarded record left behind.
    m_last.address = {};
    m_last.userId = 255;
    m_last.credentialConfirmed = false;
    m_last.pendingPairing = false;
  }
  m_last.pollIntervalSec = m_pollIntervalSec.load();
  m_last.persistentLink = m_runner.persistentConnection();
  m_last.cccdMode = static_cast<int>(m_runner.cccdMode());
  m_last.verifiedState = m_verifiedState.load();
  const uint32_t at = m_verifiedAtMs.load();
  m_last.verifiedAgeMs = at == 0 ? UINT32_MAX : uptimeMs() - at;
  m_last.requestedTarget = m_requestTarget.load();
  m_last.credentialSuspect = m_credentialSuspect.load();
  xSemaphoreGive(m_snapMutex);
}

bool EqivaController::requestOutstanding() const {
  return m_requestTarget.load() != LockManager::UNKNOWN;
}

uint32_t EqivaController::elapsedSinceRequestMs() const {
  const uint32_t at = m_requestAtMs.load();
  return at == 0 ? 0U : uptimeMs() - at;
}

EqivaController::Snapshot EqivaController::snapshot() const {
  Snapshot copy;
  xSemaphoreTake(m_snapMutex, portMAX_DELAY);
  copy = m_last;
  copy.verifiedState = m_verifiedState.load();
  copy.batteryLow = m_batteryLow.load();
  const uint32_t at = m_verifiedAtMs.load();
  copy.verifiedAgeMs = at == 0 ? UINT32_MAX : uptimeMs() - at;
  copy.requestedTarget = m_requestTarget.load();
  copy.credentialSuspect = m_credentialSuspect.load();
  copy.pollIntervalSec = m_pollIntervalSec.load();
  copy.autoActuation = m_autoActuation.load();
  copy.persistentLink = m_runner.persistentConnection();
  copy.cccdMode = static_cast<int>(m_runner.cccdMode());
  const uint32_t followUpAt = m_followUpDueMs.load();
  if (followUpAt != 0) {
    const uint32_t now = uptimeMs();
    copy.followUpInMs = followUpAt > now ? followUpAt - now : 1;
  }
  // Sampled here rather than at job end: the bench needs heap and stack
  // headroom from `/eqiva/status` before any BLE session has run, and
  // `internalLowWater` is a since-boot minimum, so it already records the
  // worst point of a session that has run.
  copy.heapInternalFree = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  copy.heapInternalLargest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  copy.heapInternalLowWater = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  if (m_task != nullptr) {
    // ESP-IDF reports the high-water mark in bytes, not words, and the worker
    // stack is kWorkerStackWords * 4 = 16,384 bytes: measured 11.6-11.9 KB free
    // through registration and both actuations, so about 71 % never touched.
    copy.workerStackFreeBytes = uxTaskGetStackHighWaterMark(m_task);
  }
  xSemaphoreGive(m_snapMutex);
  return copy;
}

int EqivaController::verifiedLockState() const {
  return m_verifiedState.load();
}

bool EqivaController::enqueueStatus() {
  if (m_queue == nullptr) {
    return false;
  }
  Job job{};
  job.trigger = Trigger::Status;
  job.enqueuedAtMs = uptimeMs();
  return xQueueSend(m_queue, &job, 0) == pdTRUE;
}

bool EqivaController::enqueueReconcile(uint8_t targetState) {
  if (m_queue == nullptr) {
    return false;
  }
  Job job{};
  job.trigger = Trigger::Reconcile;
  job.targetState = targetState;
  job.enqueuedAtMs = uptimeMs();
  // Claimed before the send, published only after it: a number handed out for a job
  // that never reached the queue would supersede the ask in front of it and leave
  // nothing to run. Two enqueues racing to the same number is the benign side of
  // that - both jobs then match, and the bolt is asked twice - while a number with
  // no job behind it is the unsafe side.
  job.seq = m_reconcileSeq.load() + 1;
  if (xQueueSend(m_queue, &job, 0) != pdTRUE) {
    return false;
  }
  m_reconcileSeq.store(job.seq);
  return true;
}

bool EqivaController::enqueuePair(const std::string &cardPayload, const std::string &name) {
  if (m_queue == nullptr) {
    return false;
  }
  const eqiva::KeyCardParseResult parsed = eqiva::parseKeyCard(cardPayload);
  if (!parsed.ok || !parsed.card.hasCardKey) {
    ESP_LOGW(TAG, "Key Card rejected: %s", parsed.error.empty() ? "no card key found" : parsed.error.c_str());
    return false;
  }
  if (!parsed.card.hasAddress) {
    // Registration by card key alone needs a discovery-and-confirm step, which
    // is deliberately not part of this path: silently pairing with whichever
    // lock answers would register against the wrong door.
    ESP_LOGW(TAG, "Key Card carries no address; cannot pair without confirming the lock");
    return false;
  }

  Job job{};
  job.trigger = Trigger::Pair;
  job.enqueuedAtMs = uptimeMs();
  job.cardKey = parsed.card.cardKey;
  job.address = parsed.card.address;
  std::memcpy(job.serial.data(), parsed.card.serial.data(),
              std::min(parsed.card.serial.size(), job.serial.size() - 1));
  std::memcpy(job.name.data(), name.data(), std::min(name.size(), job.name.size() - 1));

  ESP_LOGI(TAG, "Queuing registration for %s", eqiva::formatAddress(parsed.card.address).c_str());
  return xQueueSend(m_queue, &job, 0) == pdTRUE;
}

void EqivaController::setPollInterval(uint16_t seconds) {
  m_pollIntervalSec.store(seconds);
  EqivaStore::Settings settings = m_store.settings();
  settings.pollIntervalSec = seconds;
  if (!m_store.saveSettings(settings)) {
    ESP_LOGW(TAG, "Poll interval kept in RAM only; NVS write failed");
  }
  refreshSnapshotRecord();
  // The worker computes its wait from the interval in force when it started waiting, so
  // a shorter interval would otherwise take effect only once the older, longer wait
  // expires. Measured 2026-12-04: interval lowered from 300 s to 60 s at uptime 40 s,
  // first read at the new cadence at uptime 305 s - the page says the interval changed,
  // and for four and a half minutes nothing had. One queued status read wakes it, and
  // that read is the first of the new cadence. `0` means "read only when asked", so it
  // gets no wake.
  if (seconds != 0) {
    enqueueStatus();
  }
}

uint16_t EqivaController::pollInterval() const {
  return m_pollIntervalSec.load();
}

void EqivaController::setAutoActuation(bool enabled) {
  m_autoActuation.store(enabled);
  EqivaStore::Settings settings = m_store.settings();
  settings.autoActuation = enabled ? 1U : 0U;
  if (!m_store.saveSettings(settings)) {
    ESP_LOGW(TAG, "Auto-actuation kept in RAM only; NVS write failed");
  }
  // Loud, because this is the switch that decides whether the board moves the
  // bolt without anyone asking.
  ESP_LOGE(TAG, "Auto-actuation %s", enabled ? "ENABLED: lock-layer target states will now command the bolt"
                                             : "off: lock-layer target states are read-only");
  refreshSnapshotRecord();
}

bool EqivaController::autoActuation() const {
  return m_autoActuation.load();
}

bool EqivaController::forgetLocks() {
  const size_t attempted = m_store.lockCount();
  bool removed = true;
  // remove() compacts the store, so the records shift under a walking index:
  // clear slot 0 until the store reports empty instead.
  for (size_t attempt = 0; attempt < attempted + 1 && m_store.lockCount() > 0; ++attempt) {
    removed = m_store.remove(0) && removed;
  }
  m_credentialSuspect.store(false);
  // A request nobody can any longer satisfy would otherwise keep the lock layer,
  // and the Home app, waiting for a bolt this board holds no credential for.
  m_requestTarget.store(LockManager::UNKNOWN);
  m_requestAtMs.store(0);
  m_requestSessionRan.store(false);
  m_followUpTries.store(0);
  m_followUpDueMs.store(0);
  // Without a credential every remembered bolt position is worthless; report
  // unknown rather than the last state we proved for a lock we no longer hold.
  m_verifiedState.store(LockManager::UNKNOWN);
  m_verifiedAtMs.store(0);
  writeEventLockState(LockManager::UNKNOWN, LockManager::UNKNOWN, LockManager::INTERNAL);
  refreshSnapshotRecord();
  ESP_LOGW(TAG, "Forget requested: %zu record(s) held, %zu left after clearing NVS", attempted,
           m_store.lockCount());
  return removed && m_store.lockCount() == 0;
}

void EqivaController::setPersistentConnection(bool persistent) {
  m_runner.setPersistentConnection(persistent);
  refreshSnapshotRecord();
}

void EqivaController::setCccdMode(eqiva::ble::CccdMode mode) {
  m_runner.setCccdMode(mode);
  ESP_LOGI(TAG, "EQIVA CCCD mode set to %s", eqiva::ble::cccdModeName(mode));
  refreshSnapshotRecord();
}
