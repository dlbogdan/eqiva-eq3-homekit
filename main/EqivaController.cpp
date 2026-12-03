#include "EqivaController.hpp"

#include <algorithm>
#include <cinttypes>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "LockManager.hpp"
#include "app_events.hpp"
#include "eqiva/key_card.hpp"
#include "eventStructs.hpp"

const char *EqivaController::TAG = "EqivaCtrl";

namespace {

constexpr size_t kQueueDepth = 8;

uint32_t uptimeMs() {
  return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

/** Map the lock's own status onto the state vocabulary the event bus uses. */
int toLockState(const eqiva::StatusInfo &status, int requestedState) {
  switch (status.status) {
    case eqiva::LockStatus::Locked:
      return LockManager::LOCKED;
    case eqiva::LockStatus::Unlocked:
    case eqiva::LockStatus::Opened:
      return LockManager::UNLOCKED;
    case eqiva::LockStatus::Moving:
      // The lock says it is moving but not where to; the command we issued says
      // which way, otherwise this stays unknown rather than being guessed.
      return requestedState == LockManager::UNLOCKED ? LockManager::UNLOCKING
                                                    : (requestedState == LockManager::LOCKED ? LockManager::LOCKING
                                                                                             : LockManager::UNKNOWN);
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
    }

    if (!fresh(job)) {
      ++m_jobsDropped;
      ESP_LOGW(TAG, "Dropped stale %s request queued for %" PRIu32 " ms",
               job.trigger == Trigger::Reconcile ? "reconcile" : (job.trigger == Trigger::Pair ? "pair" : "status"),
               uptimeMs() - job.enqueuedAtMs);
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
  return uptimeMs() - job.enqueuedAtMs <= kCommandExpiryMs;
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
      return;
    }
    if (job.trigger == Trigger::Reconcile) {
      if (!actionableTarget(job.targetState)) {
        ESP_LOGD(TAG, "Target state %u is not an EQIVA actuation target", job.targetState);
        return;
      }
      action = job.targetState == LockManager::LOCKED ? eqiva::ble::Action::Lock : eqiva::ble::Action::Unlock;
    }
  }

  eqiva::ble::Address address;
  address.bytes = record.address;
  const eqiva::Credentials credentials = record.credentials();
  const std::string name = record.nameString();
  eqiva::ble::Budget budget;

  if (job.trigger == Trigger::Reconcile) {
    // Read first: the lock is the only source of truth about where the bolt is,
    // so a command is only issued once a fresh read says it is needed. The boot
    // notification and repeated requests therefore cost a read, not a motion.
    const eqiva::ble::Result read = m_runner.run(address, eqiva::ble::Action::Status, credentials, budget);
    applyResult(job, read);
    if (!read.ok()) {
      return;
    }
    if (toLockState(read.status, -1) == job.targetState) {
      ESP_LOGI(TAG, "Lock already reports the requested state; no command sent");
      return;
    }
    if (read.status.status == eqiva::LockStatus::Moving) {
      ESP_LOGI(TAG, "Lock is mid-motion; deferring to the next read");
      return;
    }
    m_requestedState.store(job.targetState);
  }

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
    refreshSnapshotRecord(committed && job.duringSetup);
    xSemaphoreTake(m_snapMutex, portMAX_DELAY);
    m_last.pairingInProgress = false;
    xSemaphoreGive(m_snapMutex);
    return;
  }

  m_requestedState.store(action == eqiva::ble::Action::Lock ? LockManager::LOCKED : LockManager::UNLOCKED);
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
  m_last.jobsRun = m_jobsRun;
  m_last.jobsFailed = m_jobsFailed;
  m_last.jobsDropped = m_jobsDropped;
  xSemaphoreGive(m_snapMutex);

  if (result.statusValid) {
    if (result.status.batteryLow) {
      ESP_LOGW(TAG, "Lock reports a low battery");
    }
    publishVerified(result.status);
  }

  if (credentialRejected(result.error)) {
    markCredentialSuspect(true);
    ESP_LOGE(TAG, "Lock rejected our credential (%s); the lock must be re-registered",
             eqiva::errorName(result.error));
  } else if (result.ok()) {
    markCredentialSuspect(false);
  }

  // A bolt that was still travelling when the session ended is the one case where
  // the next read must not wait for the poll interval: the published state is
  // transitional and the truth is a few seconds away. A command that ended
  // without a terminal position counts too, because the motor may have started
  // after the link went away and only a read says so. Bounded, so a lock that
  // reports motion forever cannot drive constant sessions.
  //
  // A session that never reached the lock is deliberately excluded. It says
  // nothing about the bolt, and retrying it every few seconds against a lock that
  // is asleep, out of range or unpowered just spends the radio: measured, two
  // such retries cost 17.6 s each of scanning back to back.
  const bool terminal = result.statusValid && (result.status.status == eqiva::LockStatus::Locked ||
                                               result.status.status == eqiva::LockStatus::Unlocked ||
                                               result.status.status == eqiva::LockStatus::Opened);
  const bool moving = result.statusValid && result.status.status == eqiva::LockStatus::Moving;
  const bool neverReachedLock = result.stage == eqiva::Stage::Radio || result.stage == eqiva::Stage::Scan ||
                                result.stage == eqiva::Stage::Connect || result.stage == eqiva::Stage::Local;
  const bool needsFollowUp = !neverReachedLock && (moving || (job.trigger == Trigger::Reconcile && !terminal));
  if (needsFollowUp) {
    const unsigned tries = m_followUpTries.load();
    if (tries < kFollowUpMaxTries) {
      m_followUpTries.store(static_cast<uint8_t>(tries + 1));
      m_followUpDueMs.store(uptimeMs() + kFollowUpDelayMs);
      ESP_LOGI(TAG, "Lock position unresolved after %s; reading again in %" PRIu32 " ms (follow-up %u of %u)",
               moving ? "a mid-motion read" : eqiva::errorName(result.error), kFollowUpDelayMs, tries + 1,
               static_cast<unsigned>(kFollowUpMaxTries));
    } else {
      m_followUpDueMs.store(0);
      ESP_LOGW(TAG, "Lock position still unresolved after %u follow-ups; reporting that instead of polling forever",
               static_cast<unsigned>(kFollowUpMaxTries));
    }
  } else {
    m_followUpTries.store(0);
    m_followUpDueMs.store(0);
  }
}

void EqivaController::publishVerified(const eqiva::StatusInfo &status) {
  const int state = toLockState(status, m_requestedState.load());
  m_verifiedState.store(state);
  m_verifiedAtMs.store(uptimeMs());
  writeEventLockState(static_cast<uint8_t>(state), static_cast<uint8_t>(state), LockManager::INTERNAL);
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

void EqivaController::refreshSnapshotRecord(bool setupPairingCompleted) {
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
  m_last.setupPairingCompleted =
      m_last.credentialConfirmed && (m_last.setupPairingCompleted || setupPairingCompleted);
  m_last.pollIntervalSec = m_pollIntervalSec.load();
  m_last.persistentLink = m_runner.persistentConnection();
  m_last.cccdMode = static_cast<int>(m_runner.cccdMode());
  m_last.verifiedState = m_verifiedState.load();
  const uint32_t at = m_verifiedAtMs.load();
  m_last.verifiedAgeMs = at == 0 ? UINT32_MAX : uptimeMs() - at;
  m_last.credentialSuspect = m_credentialSuspect.load();
  xSemaphoreGive(m_snapMutex);
}

EqivaController::Snapshot EqivaController::snapshot() const {
  Snapshot copy;
  xSemaphoreTake(m_snapMutex, portMAX_DELAY);
  copy = m_last;
  copy.verifiedState = m_verifiedState.load();
  const uint32_t at = m_verifiedAtMs.load();
  copy.verifiedAgeMs = at == 0 ? UINT32_MAX : uptimeMs() - at;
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
  return xQueueSend(m_queue, &job, 0) == pdTRUE;
}

bool EqivaController::enqueuePair(const std::string &cardPayload, const std::string &name, bool duringSetup) {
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
  job.duringSetup = duringSetup;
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
