#include "EqivaController.hpp"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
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
    case LockManager::BOOT:
      return "boot restore";
    case LockManager::HOMEKIT:
      return "HomeKit";
    case LockManager::NFC:
      return "an NFC tag";
    case LockManager::MQTT:
      return "MQTT";
    case LockManager::HTTP:
      return "HTTP";
    default:
      return "an unknown source";
  }
}

}  // namespace

EqivaController::EqivaController(EqivaStore &store, int8_t bleTxPowerDbm)
    : m_store(store), m_bootId(esp_random()), m_bleTxPowerDbm(bleTxPowerDbm) {}

bool EqivaController::begin() {
  m_queue = xQueueCreate(kQueueDepth, sizeof(Job));
  if (m_queue == nullptr) {
    ESP_LOGE(TAG, "Failed to create job queue");
    return false;
  }
  m_forgetDone = xSemaphoreCreateBinary();
  if (m_forgetDone == nullptr) {
    ESP_LOGE(TAG, "Failed to create forget completion semaphore");
    return false;
  }

  const EqivaStore::Settings initialSettings = m_store.settings();
  m_pollIntervalSec.store(initialSettings.pollIntervalSec);
  m_autoActuation.store(initialSettings.autoActuation != 0U);
  m_runner.setPersistentConnection(initialSettings.persistentLink != 0U);
  if (initialSettings.persistentLink != 0U) {
    ESP_LOGW(TAG, "Persistent BLE link is ENABLED (saved setting): the lock's radio stays connected, "
                  "draining its batteries, and the phone app / other controllers cannot connect while this "
                  "board holds the link");
  }
  if (m_autoActuation.load()) {
    ESP_LOGW(TAG, "Auto-actuation is ENABLED: any target state may move the bolt, including "
                  "the one the lock layer publishes at boot");
  } else {
    ESP_LOGW(TAG, "Auto-actuation is OFF: a target state the lock layer produces by itself "
                  "(boot, momentary re-lock) only refreshes what we report; an explicit request "
                  "from HomeKit, an NFC tag or MQTT still actuates");
  }

  // Keep the shared radio and internal heap available for Wi-Fi provisioning
  // until an unregistered board actually has a pairing request.
  if (m_store.lockCount() != 0 && !eqiva::ble::Runner::startHost(m_bleTxPowerDbm)) {
    // Registration and diagnostics stay useful without the radio, and the
    // failure is reported rather than retried behind the caller's back.
    ESP_LOGE(TAG, "NimBLE host did not start; lock sessions will report RadioUnavailable");
  }

  // Only machine-generated hardware actions enter the BLE queue via this bus.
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
    // Explicit requests were admitted synchronously at their source. Their
    // later GPIO notification must never enqueue a second motor command.
    if (s.source != LockManager::INTERNAL && s.source != LockManager::BOOT) return;
    if (!m_autoActuation.load() || (s.source == LockManager::BOOT && s.targetState == LockManager::UNLOCKED)) {
      ESP_LOGI(TAG, "%s reported target %s; refreshing position only",
               lockSourceName(s.source), homeLockStateName(s.targetState));
      enqueueStatus();
      return;
    }
    ESP_LOGI(TAG, "%s asked for %s: reconciling toward it (auto-actuation %s)",
             lockSourceName(s.source), homeLockStateName(s.targetState),
             m_autoActuation.load() ? "on" : "off");
    if (!enqueueReconcile(s.targetState, LockManager::INTERNAL)) {
      ESP_LOGW(TAG, "Internal target refused");
    }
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
  while (true) {
    uint32_t waitMs = UINT32_MAX;
    const uint16_t interval = m_pollIntervalSec.load();
    const bool registered =
        m_last.read([](const Snapshot &last) { return last.registered; });
    if (interval != 0 && registered) {
      const uint32_t periodMs = static_cast<uint32_t>(interval) * 1000U;
      const uint32_t elapsed = uptimeMs() - m_lastJobAtMs.load();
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
      // Poll tick, or the follow-up scheduled after an unresolved observation.
      job.trigger = Trigger::Status;
      job.enqueuedAtMs = uptimeMs();
      // A request that was never written is not over: the follow-up re-decides it in
      // its own session instead of merely watching, because a bolt that was merely
      // travelling when the person asked still has to be asked once it is at rest.
      const uint32_t attempt = m_followUpSeq.exchange(0);
      if (attempt != 0) {
        const auto pending = m_requests.snapshot();
        if (pending.live(attempt) && pending.target >= 0) {
          job.trigger = Trigger::Reconcile;
          job.seq = attempt;
          job.targetState = static_cast<uint8_t>(pending.target);
          job.source = static_cast<LockManager::Source>(m_followUpSource.load());
          job.followUp = true;
          ESP_LOGI(TAG, "request #%" PRIu32 " still outstanding and never written: reading and deciding again",
                   attempt);
        }
      }
      // Consumed here, not only in applyResult: a job that never reaches it (no
      // credential, a pairing failure) would otherwise leave a due time in the
      // past, and the wait below would then collapse to 1 ms forever.
      m_followUpDueMs.store(0);
    }

    if (!fresh(job)) {
      if (job.trigger == Trigger::Pair) {
        // A stale pairing job is dropped before handleJob(); release the
        // admission reservation it still holds so later pairs are not blocked.
        m_pairGate.cancelQueued();
      }
      m_last.update([](Snapshot &last) { ++last.jobsDropped; });
      continue;
    }
    handleJob(job);
    // A job can change what is stored - a confirmed pairing, a discarded one -
    // so the record fields of the snapshot are refreshed with it. The heap and
    // stack figures in snapshot() are sampled per call; these belong to the lock.
    refreshSnapshotRecord();
    if (job.trigger == Trigger::Forget) {
      // Reopen pair admission only once the handler has run and the snapshot says
      // registered:false, then wake the HTTP waiter.
      m_runner.clearAbort();
      m_pairGate.finishForget();
      xSemaphoreGive(m_forgetDone);
    }
    m_lastJobAtMs.store(uptimeMs());
  }
}

bool EqivaController::fresh(Job &job) {
  if (job.trigger == Trigger::Forget || job.trigger == Trigger::LinkDrop) {
    return true;  // forget/link-drop wait for the worker and must never be dropped as stale
  }
  const auto request = m_requests.snapshot();
  const bool expired = request.expired(uptimeMs());
  if (expired) finishRequest(request.seq, {}, "request deadline");
  if (job.trigger != Trigger::Reconcile) {
    job.seq = request.seq;
    return job.trigger == Trigger::Status || uptimeMs() - job.enqueuedAtMs < EqivaRequests::expiryMs;
  }
  return request.live(job.seq) && !expired;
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

  if (job.trigger == Trigger::Forget) {
    m_forgetOutcome.store(performForgetLocks());
    return;
  }
  if (job.trigger == Trigger::LinkDrop) {
    m_runner.processPendingLinkDrop();
    return;
  }

  if (job.trigger == Trigger::Pair) {
    if (!m_pairGate.beginPair()) {
      ESP_LOGW(TAG, "Queued pairing cancelled by forget request");
      return;
    }
    struct PairGateGuard {
      eqivaPolicy::PairGate &gate;
      ~PairGateGuard() { gate.finishPair(); }
    } pair_guard{m_pairGate};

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
    m_last.update([](Snapshot &last) { last.pairingInProgress = true; });
    refreshSnapshotRecord();
    record = staged;
    action = eqiva::ble::Action::Pair;
  } else {
    if (!m_store.primary(record)) {
      ESP_LOGW(TAG, "No lock registered; ignoring %s request",
               job.trigger == Trigger::Reconcile ? "reconcile" : "status");
      if (job.trigger == Trigger::Reconcile || m_requests.snapshot().awaitingRead) {
        finishRequest(job.seq, {}, "no lock is registered");
      }
      return;
    }
    if (job.trigger == Trigger::Reconcile) {
      action = job.targetState == LockManager::LOCKED ? eqiva::ble::Action::Lock : eqiva::ble::Action::Unlock;
      // Only a fresh ask restarts the follow-up budget or re-announces the wanted
      // state. A re-decide belongs to the request that already announced it, and it
      // has to keep the budget the first attempt spent: without that, an unwritten
      // request buys a new run of sessions every attempt and only the 120 s deadline
      // bounds the radio.
      if (!job.followUp) {
        m_followUpTries.store(0);
        m_followUpDueMs.store(0);
        m_followUpSeq.store(0);
        if (job.source != LockManager::INTERNAL) {
          EventLockState event{.targetState = job.targetState, .source = static_cast<uint8_t>(job.source)};
          std::array<uint8_t, sizeof(EventLockState)> payload{};
          size_t size = alpaca::serialize(event, payload);
          AppEventLoop::publish(LOCK_EVENT, LOCK_TARGET_STATE_CHANGED, payload.data(), size);
        }
      }
    }
  }

  eqiva::ble::Address address;
  address.bytes = record.address;
  const eqiva::Credentials credentials = record.credentials();
  const std::string name = record.nameString();
  eqiva::ble::Budget budget;

  if (action == eqiva::ble::Action::Pair) {
    if (!eqiva::ble::Runner::hostStarted()) {
      eqiva::ble::Runner::startHost(m_bleTxPowerDbm);
    }
    const eqiva::ble::Result result =
        m_runner.run(address, action, eqiva::Credentials{}, budget, &cardKey, name, &newUserKey);
    applyResult(job, result);
    switch (eqivaPolicy::pairDisposition(
        {.ok = result.ok(),
         .credentialsValid = result.credentialsValid,
         .stage = result.stage,
         .error = result.error})) {
      case eqivaPolicy::PairDisposition::Commit:
        if (m_store.commit(slotIndex, result.credentials, name)) {
          m_credentialSuspect.store(false);
        } else {
          // The lock accepted the slot; keep the pending record so recovery can
          // still prove the key rather than dropping the only copy of it.
          ESP_LOGE(TAG, "Lock accepted pairing but storing the confirmed credential failed");
        }
        break;
      case eqivaPolicy::PairDisposition::KeepPendingForRecovery:
        // The request may have reached the lock, so the slot may already be taken.
        // Keeping the pending record lets the next authenticated session prove the
        // key is ours instead of burning another slot on a retry.
        ESP_LOGW(TAG, "Pairing outcome unknown after stage %s (%s); keeping the pending credential to verify it later",
                 eqiva::stageName(result.stage), eqiva::errorName(result.error));
        break;
      case eqivaPolicy::PairDisposition::Discard:
      default:
        if (result.error == eqiva::ErrorCode::PairingRejected) {
          ESP_LOGW(TAG, "Lock rejected the pairing; dropping the pending credential");
        }
        if (!m_store.discard(slotIndex)) {
          ESP_LOGE(TAG, "Could not discard the unconfirmed pairing record");
        }
        break;
    }
    refreshSnapshotRecord();
    m_last.update([](Snapshot &last) { last.pairingInProgress = false; });
    return;
  }

  // One session for the whole request. Inside the connection it already holds,
  // the session writes COMMAND straight away and then reads for the position that
  // command was meant to produce - see `eqiva::ble::Action`. It does not ask
  // where the bolt is first: that question costs up to 12 s when the lock is
  // quiet, and the answer was only ever used to decide not to move.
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

  m_last.update([&](Snapshot &last) {
    last.lastTrigger = static_cast<int>(job.trigger);
    last.lastStage = static_cast<int>(result.stage);
    last.lastError = static_cast<int>(result.error);
    last.timings = result.timings;
    last.linkUp = m_runner.linkUp();
    last.lastLockStatus = result.statusValid ? static_cast<int>(result.status.status) : -1;
    // The bytes the status word was decoded from. Kept because the word is a single
    // nibble, and a reading of `Unknown` is only evidence about the hardware once the
    // value that produced it is known.
    last.lastStatusRaw.clear();
    if (result.statusValid && result.status.rawLen > 0) {
      const size_t shown = std::min<size_t>(result.status.rawLen, 4);
      for (size_t i = 0; i < shown; ++i) {
        char hex[4];
        std::snprintf(hex, sizeof(hex), "%s%02X", i != 0 ? ":" : "", result.status.raw[i]);
        last.lastStatusRaw += hex;
      }
    }
    last.lastCommandSent = result.commandSent;
    last.lastWriteSkipped = result.writeSkippedForRead;
    // Counted per session, not per request: this is the pair of figures that makes
    // "exactly one motor command when needed, none when a fresh read already matches"
    // something a bench run can assert rather than listen for.
    if (result.commandSent) {
      ++m_commandsSent;
    }
    if (result.writeSkippedForRead) {
      ++m_writesSkipped;
    }
    last.lastMotionSeen = result.motionSeen;
    last.inMotion = result.statusValid && result.status.status == eqiva::LockStatus::Moving;
    last.jobsRun = m_jobsRun;
    last.jobsFailed = m_jobsFailed;
    last.commandsSent = m_commandsSent;
    last.writesSkipped = m_writesSkipped;
  });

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
  if (result.commandSent && job.trigger == Trigger::Reconcile) {
    // A follow-up read is a new session in which result.commandSent is false. Keep
    // the write attached to the request so the policy below watches it instead of
    // re-deciding and sending a second COMMAND (which the lock answers with its
    // redundant-command double beep).
    m_requests.markCommandWritten(job.seq);
  }
  const auto request = m_requests.snapshot();
  const bool owns_request = request.ownsResult(job.seq, job.trigger == Trigger::Reconcile,
                                               job.trigger == Trigger::Status);
  const bool at_rest = result.statusValid && eqiva::motion::isPosition(result.status.status);
  const bool moving = result.statusValid && result.status.status == eqiva::LockStatus::Moving;
  const bool request_expired = request.expired(uptimeMs());

  // A session that never reached the lock says nothing about the bolt, and
  // retrying it every few seconds against a lock that is asleep, out of range or
  // unpowered just spends the radio: measured, two such attempts back to back cost
  // 17.6 s each of scanning. Those are closed, not chased.
  const bool reached_lock = result.stage != eqiva::Stage::Radio && result.stage != eqiva::Stage::Scan &&
                            result.stage != eqiva::Stage::Connect && result.stage != eqiva::Stage::Local;
  const uint8_t tries = m_followUpTries.load();
  const eqivaPolicy::Facts facts{
    .ownsRequest = owns_request,
    .requestLive = request.target >= 0,
    .requestExpired = request_expired,
    .reachedLock = reached_lock,
    .terminalRead = at_rest,
    .boltMoving = moving,
    .commandSent = result.commandSent || request.commandWritten,
    .followUpsLeft = static_cast<uint8_t>(tries < kFollowUpMaxTries ? kFollowUpMaxTries - tries : 0),
  };
  const eqivaPolicy::Next next = eqivaPolicy::nextStep(facts);
  const bool following_up = scheduleFollowUp(job, tries, owns_request, next,
                                             moving ? "a mid-motion read" : eqiva::errorName(result.error));
  if (next == eqivaPolicy::Next::Nothing && (owns_request || request.target < 0)) {
    // Nothing else is being asked and this bolt is settled: a pending due time would
    // otherwise collapse the worker's wait to 1 ms forever. A pair job or an unrelated
    // read that neither carries a request nor found motion leaves this untouched.
    m_followUpTries.store(0);
    m_followUpDueMs.store(0);
    m_followUpSeq.store(0);
  }

  // A bolt that has been asked once is watched, never asked a second time: a COMMAND
  // issued mid-motion risks a motion nobody asked for. Only a session that never got
  // as far as writing is re-decided inside the same request, and that is now the whole
  // of it: since the command stopped being preceded by a read, a session that reaches
  // the lock writes whatever the bolt was doing.
  if (result.statusValid) {
    // First the question the read answers about the lock itself: can it see its bolt
    // at all? Everything else here assumes it can.
    updateCalibration(result);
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
    const bool keeps_wanted = request.target >= 0 && (following_up || !owns_request);
    publishVerified(result.status, keeps_wanted);
  }

  if (owns_request && !following_up) {
    finishRequest(job.seq, result, eqiva::errorName(result.error));
  }
}

/**
 * @brief Arm the next look at the bolt, and say what that look is allowed to do.
 *
 * Two kinds, decided by @ref eqivaPolicy::nextStep and named in the log so a bench run
 * can tell them apart:
 *  - **read** - something may already have reached the lock, so the worker only looks.
 *    This read is the follow-up that request was waiting for, so it may also settle it
 *    (`awaitRead`).
 *  - **re-decide** - nothing has been written for this request yet, so the next session
 *    reads and commands if the bolt is now at rest and still in the wrong place. It
 *    deliberately does *not* mark the request as awaiting a read: while a re-attempt is
 *    pending, a poll that happens to land must not retire the request as "failed" for a
 *    bolt nobody was ever asked to move.
 */
bool EqivaController::scheduleFollowUp(const Job &job, uint8_t tries, bool owns_request, eqivaPolicy::Next next,
                                       const char *because) {
  if (next == eqivaPolicy::Next::Nothing) {
    return false;
  }
  if (tries >= kFollowUpMaxTries) {
    ESP_LOGW(TAG, "bolt still unresolved after %u follow-ups; reporting that instead of polling forever",
             static_cast<unsigned>(kFollowUpMaxTries));
    return false;
  }
  const uint32_t seq = job.seq;
  m_followUpTries.store(static_cast<uint8_t>(tries + 1));
  m_followUpDueMs.store(uptimeMs() + kFollowUpDelayMs);
  if (next == eqivaPolicy::Next::Reconcile) {
    m_followUpSeq.store(seq);
    m_followUpSource.store(static_cast<int>(job.source));
  } else {
    m_followUpSeq.store(0);
    if (owns_request) {
      m_requests.awaitRead(seq);
    }
  }
  ESP_LOGI(TAG, "bolt unresolved after %s; %s in %" PRIu32 " ms (follow-up %u of %u)", because,
           eqivaPolicy::nextName(next), kFollowUpDelayMs, tries + 1, static_cast<unsigned>(kFollowUpMaxTries));
  return true;
}

/**
 * @brief Tell HomeKit what the hardware said about its batteries.
 *
 * The eqiva wire carries one low-battery bit and no percentage
 * (`docs/eqiva/PROTOCOL_NOTES.md`, "Wire facts used by the implementation"). So this
 * reports the edge for `StatusLowBattery`; HomeKitLock pairs it with a low
 * `BatteryLevel` while the bit is set so Home app shows a coherent reading.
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

void EqivaController::updateCalibration(const eqiva::ble::Result &result) {
  const eqivaPolicy::Calibration before = m_calibration;
  m_calibration = eqivaPolicy::nextCalibration(
      m_calibration, {.statusValid = true, .status = result.status.status, .commandSent = result.commandSent});
  m_calNeeded.store(m_calibration.needed);
  m_calReason.store(static_cast<int>(m_calibration.reason));
  m_calUnknownReads.store(m_calibration.unknownReads);

  if (before.needed == m_calibration.needed) {
    return;
  }
  // The edges are the news. Raised: the lock stopped naming its bolt, or never
  // started - on 2026-12-05 that state cost eight COMMANDs and six 60 s watches before
  // anybody had a name for it. Cleared: the bolt travelled and the lock named an end,
  // which is what a calibration sequence (one lock, one unlock) is meant to end with.
  if (m_calibration.needed) {
    ESP_LOGW(TAG, "the lock cannot name its bolt position (%s after %" PRIu8 " command-free read(s)); it has to "
                  "travel both directions before it knows again",
             eqivaPolicy::calibrationReasonName(m_calibration.reason), m_calibration.unknownReads);
  } else {
    ESP_LOGI(TAG, "the lock names its bolt position again; no calibration pending");
  }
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
void EqivaController::finishRequest(uint32_t seq, const eqiva::ble::Result &result, const char *why) {
  const auto request = m_requests.snapshot();
  if (!request.live(seq)) return;
  const bool verified = result.ok() && result.statusValid && homeKitPosition(result.status) == request.target;
  const char *verdict = request.expired(uptimeMs()) ? "expired" : verified ? "verified" : "failed";
  if (!m_requests.finish(seq, verdict)) return;
  ESP_LOGI(TAG, "Request #%" PRIu32 " for %s: %s (%s)", seq, homeLockStateName(request.target), verdict, why);
  if (!verified) publishConsistentTarget(m_verifiedState.load(), why);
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
  // Read the record before taking the snapshot lock: `primary()` may reach NVS,
  // and the worker uses that same lock for every job-counter update. The store
  // serialises its own state, so this copy is safe; what must not happen is the
  // worker waiting on a flash read started by an HTTP handler.
  EqivaStore::LockRecord record{};
  const bool found = m_store.primary(record);
  m_last.update([&](Snapshot &last) {
    last.registered = found;
    if (found) {
      last.address = record.address;
      last.userId = record.userId;
      last.credentialConfirmed = record.hasUserKey() && !record.pending();
      last.pendingPairing = record.pending();
    } else {
      // Nothing is registered: the pairing fields have to say so rather than
      // keep whatever the last confirmed or discarded record left behind.
      last.address = {};
      last.userId = 255;
      last.credentialConfirmed = false;
      last.pendingPairing = false;
    }
    last.pollIntervalSec = m_pollIntervalSec.load();
    last.persistentLink = m_runner.persistentConnection();
    last.cccdMode = static_cast<int>(m_runner.cccdMode());
    last.verifiedState = m_verifiedState.load();
    const uint32_t at = m_verifiedAtMs.load();
    last.verifiedAgeMs = at == 0 ? UINT32_MAX : uptimeMs() - at;
    last.credentialSuspect = m_credentialSuspect.load();
  });
}

bool EqivaController::registered() const {
  EqivaStore::LockRecord record{};
  return m_store.primary(record);
}

EqivaController::Snapshot EqivaController::snapshot() const {
  Snapshot copy = m_last.copy();
  copy.verifiedState = m_verifiedState.load();
  copy.batteryLow = m_batteryLow.load();
  const uint32_t at = m_verifiedAtMs.load();
  copy.verifiedAgeMs = at == 0 ? UINT32_MAX : uptimeMs() - at;
  const auto request = m_requests.snapshot();
  copy.requestedTarget = request.target;
  copy.requestSeq = request.seq;
  copy.lastFinishedRequest = request.lastFinished;
  copy.lastRequestVerdict = request.verdict;
  copy.credentialSuspect = m_credentialSuspect.load();
  copy.calibrationNeeded = m_calNeeded.load();
  copy.calibrationReason = eqivaPolicy::calibrationReasonName(
      static_cast<eqivaPolicy::CalibrationReason>(m_calReason.load()));
  copy.calibrationUnknownReads = m_calUnknownReads.load();
  copy.pollIntervalSec = m_pollIntervalSec.load();
  copy.autoActuation = m_autoActuation.load();
  copy.persistentLink = m_runner.persistentConnection();
  copy.cccdMode = static_cast<int>(m_runner.cccdMode());
  const uint32_t followUpAt = m_followUpDueMs.load();
  if (followUpAt != 0) {
    const uint32_t now = uptimeMs();
    copy.followUpInMs = followUpAt > now ? followUpAt - now : 1;
    copy.followUpDecides = m_followUpSeq.load() != 0;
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
    // stack is kWorkerStackWords * 4 = 12,288 bytes: the marks BENCH carries
    // (11,476-12,796 B free of the previous 16,384) are what that cut was made
    // from. `taskStacks` on /eqiva/status now reports the same figure for every
    // task, which is where the next one comes from.
    copy.workerStackFreeBytes = uxTaskGetStackHighWaterMark(m_task);
  }
  // The three figures that separate "the lock would not answer" from "this board
  // cannot ask": a NimBLE host that reset stays down for the rest of the boot, and
  // a full job queue refuses an explicit request at admission without ever logging
  // a session. Both were invisible on 2026-12-05 while a door sat unanswered.
  copy.bleHostUp = eqiva::ble::Runner::hostStarted();
  copy.lastJobAgeMs = uptimeMs() - m_lastJobAtMs.load();
  if (m_queue != nullptr) {
    copy.jobQueueBacklog = uxQueueMessagesWaiting(m_queue);
  }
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

bool EqivaController::enqueueReconcile(uint8_t targetState, LockManager::Source source, uint32_t *receipt) {
  if (m_task == nullptr || !actionableTarget(targetState)) {
    return false;
  }
  Job job{};
  job.trigger = Trigger::Reconcile;
  job.targetState = targetState;
  job.source = source;
  job.enqueuedAtMs = uptimeMs();
  const auto accepted = m_requests.admit(targetState, uptimeMs, [&](uint32_t seq) {
    job.seq = seq;
    return xQueueSend(m_queue, &job, 0) == pdTRUE;
  });
  if (!accepted.seq) return false;
  ESP_LOGI(TAG, "Accepted request #%" PRIu32 " for %s from %s", job.seq,
           homeLockStateName(targetState), lockSourceName(source));
  if (receipt) *receipt = job.seq;
  if (accepted.replaced) {
    ESP_LOGI(TAG, "Request #%" PRIu32 ": %s", accepted.replaced, accepted.replacedVerdict);
  }
  return true;
}

EqivaController::PairEnqueueResult EqivaController::enqueuePair(const std::string &cardPayload,
                                                                 const std::string &name, bool confirmed) {
  if (m_queue == nullptr) {
    return PairEnqueueResult::QueueFull;
  }
  const eqiva::KeyCardParseResult parsed = eqiva::parseKeyCard(cardPayload);
  if (!parsed.ok || !parsed.card.hasCardKey) {
    ESP_LOGW(TAG, "Key Card rejected: %s", parsed.error.empty() ? "no card key found" : parsed.error.c_str());
    return PairEnqueueResult::Rejected;
  }
  if (!parsed.card.hasAddress) {
    // Registration by card key alone needs a discovery-and-confirm step, which
    // is deliberately not part of this path: silently pairing with whichever
    // lock answers would register against the wrong door.
    ESP_LOGW(TAG, "Key Card carries no address; cannot pair without confirming the lock");
    return PairEnqueueResult::Rejected;
  }

  EqivaStore::LockRecord existing{};
  const bool existingRecord = m_store.findByAddress(parsed.card.address, existing);
  const eqivaPolicy::PairAdmission admission = m_pairGate.tryQueue(existingRecord, confirmed);
  if (admission == eqivaPolicy::PairAdmission::Busy) {
    ESP_LOGW(TAG, "Pairing refused: another pairing or forget is already active");
    return PairEnqueueResult::Busy;
  }
  if (admission == eqivaPolicy::PairAdmission::NeedsConfirmation) {
    ESP_LOGW(TAG, "Pairing refused: %s already has a stored record and confirm:true was not given",
             eqiva::formatAddress(parsed.card.address).c_str());
    return PairEnqueueResult::NeedsConfirmation;
  }

  Job job{};
  job.trigger = Trigger::Pair;
  job.enqueuedAtMs = uptimeMs();
  job.cardKey = parsed.card.cardKey;
  job.address = parsed.card.address;
  std::memcpy(job.serial.data(), parsed.card.serial.data(),
              std::min(parsed.card.serial.size(), job.serial.size() - 1));
  std::memcpy(job.name.data(), name.data(), std::min(name.size(), job.name.size() - 1));

  if (xQueueSend(m_queue, &job, 0) != pdTRUE) {
    m_pairGate.cancelQueued();
    ESP_LOGW(TAG, "Could not queue registration; worker queue full");
    return PairEnqueueResult::QueueFull;
  }
  ESP_LOGI(TAG, "Queuing registration for %s%s", eqiva::formatAddress(parsed.card.address).c_str(),
           confirmed ? " (confirmed re-registration)" : "");
  return PairEnqueueResult::Queued;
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
  if (m_queue == nullptr || m_task == nullptr || m_forgetDone == nullptr) {
    return false;
  }
  if (!m_pairGate.requestForget()) {
    ESP_LOGW(TAG, "Forget refused: another forget is already queued or in progress");
    return false;
  }
  // Drain a completion left behind by an earlier forget that timed out on the
  // HTTP side; the worker may have finished it after the waiter gave up.
  while (xSemaphoreTake(m_forgetDone, 0) == pdTRUE) {
  }
  // Stop whatever session is in flight (and any job that starts before the
  // forget reaches the worker) so the wipe cannot wait out a 60 s budget.
  m_runner.requestAbort();

  Job job{};
  job.trigger = Trigger::Forget;
  job.enqueuedAtMs = uptimeMs();
  if (xQueueSend(m_queue, &job, 0) != pdTRUE) {
    m_runner.clearAbort();
    m_pairGate.cancelForgetRequest();
    ESP_LOGE(TAG, "Could not queue forget request; worker queue full");
    return false;
  }
  ESP_LOGI(TAG, "Forget queued behind the active session");
  if (xSemaphoreTake(m_forgetDone, pdMS_TO_TICKS(kForgetWaitMs)) != pdTRUE) {
    ESP_LOGW(TAG, "Forget did not finish within %u ms; still queued behind the active session",
             static_cast<unsigned>(kForgetWaitMs));
    return false;
  }
  return m_forgetOutcome.load();
}

bool EqivaController::performForgetLocks() {
  // Drop any held persistent connection before forgetting the credential: the
  // forgotten lock must not stay connected (battery drain, vendor app blocked),
  // and a later pairing must not reuse this link for another lock address.
  m_runner.dropHeldLink();

  const size_t attempted = m_store.lockCount();
  bool removed = true;
  // remove() compacts the store, so the records shift under a walking index:
  // clear slot 0 until the store reports empty instead.
  for (size_t attempt = 0; attempt < attempted + 1 && m_store.lockCount() > 0; ++attempt) {
    removed = m_store.remove(0) && removed;
  }
  m_credentialSuspect.store(false);
  m_calibration = {};
  m_calNeeded.store(false);
  m_calReason.store(static_cast<int>(eqivaPolicy::CalibrationReason::None));
  m_calUnknownReads.store(0);
  m_batteryLow.store(false);
  // A request nobody can any longer satisfy would otherwise keep the lock layer,
  // and the Home app, waiting for a bolt this board holds no credential for.
  const auto request = m_requests.snapshot();
  if (m_requests.finish(request.seq, "failed")) {
    ESP_LOGW(TAG, "Request #%" PRIu32 " failed: registration forgotten", request.seq);
  }
  m_followUpTries.store(0);
  m_followUpDueMs.store(0);
  m_followUpSeq.store(0);
  // Without a credential every remembered bolt position is worthless; report
  // unknown rather than the last state we proved for a lock we no longer hold.
  m_verifiedState.store(LockManager::UNKNOWN);
  m_verifiedAtMs.store(0);
  writeEventLockState(LockManager::UNKNOWN, LockManager::UNKNOWN, LockManager::INTERNAL);
  refreshSnapshotRecord();
  const bool done = removed && m_store.lockCount() == 0;
  ESP_LOGW(TAG, "Forget finished: %zu record(s) held, %zu left after clearing NVS", attempted,
           m_store.lockCount());
  return done;
}

void EqivaController::setPersistentConnection(bool persistent) {
  EqivaStore::Settings settings = m_store.settings();
  const uint8_t wanted = persistent ? 1U : 0U;
  if (settings.persistentLink != wanted) {
    settings.persistentLink = wanted;
    if (!m_store.saveSettings(settings)) {
      ESP_LOGW(TAG, "Persistent link setting kept in RAM only; NVS write failed");
    }
  }
  if (persistent) {
    ESP_LOGW(TAG, "Persistent BLE link ENABLED: the lock's radio stays connected and drains its batteries; "
                  "the phone app and other controllers cannot connect while this board holds the link");
  } else {
    ESP_LOGI(TAG, "Persistent BLE link disabled; the held link will be closed at the next worker boundary");
  }
  m_runner.setPersistentConnection(persistent);
  if (!persistent && m_queue != nullptr) {
    // The HTTP task must not terminate the NimBLE link itself; wake the worker
    // with a benign job so it closes the persistent link at a job boundary.
    Job job{};
    job.trigger = Trigger::LinkDrop;
    job.enqueuedAtMs = uptimeMs();
    if (xQueueSend(m_queue, &job, 0) != pdTRUE) {
      ESP_LOGW(TAG, "Could not queue persistent-link teardown; it will apply before the next session");
    }
  }
  refreshSnapshotRecord();
}

void EqivaController::setCccdMode(eqiva::ble::CccdMode mode) {
  m_runner.setCccdMode(mode);
  ESP_LOGI(TAG, "EQIVA CCCD mode set to %s", eqiva::ble::cccdModeName(mode));
  refreshSnapshotRecord();
}
