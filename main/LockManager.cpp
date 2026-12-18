#include "esp_log.h"
#include "esp_timer.h"
#include "config.hpp"
#include "ConfigManager.hpp"
#include "HardwarePolicy.hpp"
#include "LockManager.hpp"
#include "EqivaController.hpp"
#include "HardwareManager.hpp"
#include "eventStructs.hpp"

const char* LockManager::TAG = "LockManager";

/**
 * @brief Initialize a LockManager with configuration and wire its event handlers.
 *
 * Sets initial current and target states to LOCKED, registers EventBus topics and
 * subscriptions for lock state updates and NFC events, and creates the momentary-state
 * timer used to revert temporary unlocks.
 *
 * @param configManager Source of snapshots for NFC behavior, momentary timeout, high-level lock
 *                      flags and which sources can trigger momentary unlocks.
 */
LockManager::LockManager(ConfigManager& configManager)
    : m_configManager(configManager),
      m_currentState(lockStates::LOCKED),
      m_targetState(lockStates::LOCKED)
{
  m_override_state_event = AppEventLoop::subscribe(LOCK_EVENT, LOCK_OVERRIDE_STATE, [&](const uint8_t* data, size_t size){
      if(size == 0 || data == nullptr) return;
      std::span<const uint8_t> payload(data, size);
      std::error_code ec;
      EventLockState s = alpaca::deserialize<EventLockState>(payload, ec);
      if(ec) { ESP_LOGE(TAG, "Failed to deserialize override state event: %s", ec.message().c_str()); return; }
      ESP_LOGD(TAG, "Received override state event: %d -> %d from source %d", s.currentState, s.targetState, s.source);
      overrideState(s.currentState, s.targetState, Source(s.source));
    });
  m_target_state_event = AppEventLoop::subscribe(LOCK_EVENT, LOCK_TARGET_STATE_CHANGED, [&](const uint8_t* data, size_t size){
      if(size == 0 || data == nullptr) return;
      std::span<const uint8_t> payload(data, size);
      std::error_code ec;
      EventLockState s = alpaca::deserialize<EventLockState>(payload, ec);
      if(ec) { ESP_LOGE(TAG, "Failed to deserialize target state event: %s", ec.message().c_str()); return; }
      ESP_LOGD(TAG, "Received target state event: %d -> %d", s.currentState, s.targetState);
      setTargetState(s.targetState, Source(s.source));
    });
  m_sync_state_event = AppEventLoop::subscribe(LOCK_EVENT, LOCK_SYNC_STATE, [&](const uint8_t* data, size_t size){
      if(size == 0 || data == nullptr) return;
      std::span<const uint8_t> payload(data, size);
      std::error_code ec;
      EventLockState s = alpaca::deserialize<EventLockState>(payload, ec);
      if(ec) { ESP_LOGE(TAG, "Failed to deserialize sync state event: %s", ec.message().c_str()); return; }
      ESP_LOGD(TAG, "Received bolt position: c:%d t:%d", s.currentState, s.targetState);
       syncPosition(s.currentState, effectiveTarget(s.targetState));
    });
  m_update_state_event = AppEventLoop::subscribe(LOCK_EVENT, LOCK_UPDATE_STATE, [&](const uint8_t* data, size_t size){
      if(size == 0 || data == nullptr) return;
      std::span<const uint8_t> payload(data, size);
      std::error_code ec;
      EventLockState s = alpaca::deserialize<EventLockState>(payload, ec);
      if(ec) { ESP_LOGE(TAG, "Failed to deserialize update state event: %s", ec.message().c_str()); return; }
      ESP_LOGD(TAG, "Received update state event: %d -> %d", s.currentState, s.targetState);
      m_currentState = s.currentState;
       s.targetState = effectiveTarget(m_targetState);
      s.source = LockManager::INTERNAL;
      std::array<uint8_t, sizeof(EventLockState)> d{};
      size_t d_len = alpaca::serialize(s, d);
      AppEventLoop::publish(LOCK_EVENT, LOCK_STATE_CHANGED, d.data(), d_len);
    });
  esp_timer_create_args_t momentaryStateTimer_arg = {
    .callback = handleTimer,
    .arg = this,
    .dispatch_method = ESP_TIMER_TASK,
    .name = "momentaryStateTimer",
    .skip_unhandled_events = false
  };
  esp_timer_create(&momentaryStateTimer_arg, &momentaryStateTimer);
}

/**
 * @brief Subscribes to NFC events and publishes the initial hardware action state.
 *
 * Begins NFC handling by subscribing to the NFC event topic so HomeKey tap events
 * can set or toggle the lock's target state according to configuration. Ignores
 * empty or invalid NFC payloads. After subscribing, publishes an EventLockState
 * describing the current and target states with source INTERNAL to the hardware
 * action topic.
 */
void LockManager::begin() {
  m_nfc_event = AppEventLoop::subscribe(NFC_EVENT, NFC_TAP_EVENT, [&](const uint8_t* data, size_t size){
      if(size == 0 || data == nullptr) return;
      std::span<const uint8_t> payload(data, size);
      std::error_code ec;
      NfcEvent nfc_event = alpaca::deserialize<NfcEvent>(payload, ec);
      if(ec) { ESP_LOGE(TAG, "Failed to deserialize NFC event: %s", ec.message().c_str()); return; }
      ESP_LOGD(TAG, "Received NFC event: %d", nfc_event.type);
      if(nfc_event.type == HOMEKEY_TAP) {
        ESP_LOGI(TAG, "Processing NFC tap request...");
        EventHKTap s = alpaca::deserialize<EventHKTap>(nfc_event.data, ec);
        if (!ec) {
          if (s.status) {
            const auto miscConfig = m_configManager.snapshot<espConfig::misc_config_t>();
            if (miscConfig.lockAlwaysUnlock) {
              requestTargetState(lockStates::UNLOCKED, Source::NFC);
            } else if (miscConfig.lockAlwaysLock) {
              requestTargetState(lockStates::LOCKED, Source::NFC);
            } else {
              int newState = (m_currentState == lockStates::LOCKED) ? lockStates::UNLOCKED : lockStates::LOCKED;
              requestTargetState(newState, Source::NFC);
            }
          }
        } else {
          ESP_LOGE(TAG, "Failed to deserialize HomeKey event: %s", ec.message().c_str());
          return;
        }
      }
    });
  EventLockState s{
    .currentState = static_cast<uint8_t>(m_currentState),
    .targetState = static_cast<uint8_t>(m_targetState),
    .source = LockManager::BOOT
  };
  std::array<uint8_t, sizeof(EventLockState)> d{};
  size_t d_len = alpaca::serialize(s, d);
  AppEventLoop::publish(HW_EVENT, HW_ACTION, d.data(), d_len);
}

/**
 * @brief Timer callback that sets the lock's target state to LOCKED with source INTERNAL.
 *
 * @param instance Pointer to the LockManager instance provided to the timer callback.
 */
void LockManager::handleTimer(void* instance){
  static_cast<LockManager*>(instance)->setTargetState(LOCKED, INTERNAL);
}

void LockManager::stopMomentaryTimer() {
    if (momentaryStateTimer && esp_timer_is_active(momentaryStateTimer)) {
        esp_timer_stop(momentaryStateTimer);
    }
}

bool LockManager::isActuating() const {
    return momentaryStateTimer && esp_timer_is_active(momentaryStateTimer);
}

void LockManager::startMomentaryTimerIfNeeded(Source source) {
    if (m_targetState != lockStates::UNLOCKED) {
        return;
    }
    const auto actionsConfig = m_configManager.snapshot<espConfig::actions_config_t>();
    // The momentary re-lock is a GPIO action feature: it exists to pulse an output back
    // to its resting level. With no action pin configured (`gpioActionPin` 255) no source
    // qualifies, which is the honest answer. The sentinel is checked explicitly instead
    // of OR-ing it with the flags, which an odd pin number could collide with. The
    // dummy-switch flag used to override exactly that and re-lock the *state* on a timer
    // with nothing behind it - and a board whose bolt is read from hardware must not move
    // a wanted state on a timer either.
    uint8_t sourceMask = 0;                                   
    switch (source) {
      case LockManager::HOMEKIT:
          sourceMask = static_cast<uint8_t>(gpioMomentaryStateStatus::M_HOME);
          break;
      case LockManager::NFC:
          sourceMask = static_cast<uint8_t>(gpioMomentaryStateStatus::M_HK);
          break;
      default:
          break;
    }
    const bool isMomentarySource = hardwarePolicy::momentaryActiveForSource(
        actionsConfig.gpioActionPin, actionsConfig.gpioActionMomentaryEnabled, sourceMask);

    if (isMomentarySource) {
        if (!momentaryStateTimer) {
            ESP_LOGE(TAG, "Cannot start momentary unlock timer: timer was not created.");
            return;
        }
        if (esp_timer_is_active(momentaryStateTimer)) {
            return;
        }
        ESP_LOGI(TAG,
                 "Starting momentary unlock timer for %d ms from source %d.",
                 actionsConfig.gpioActionMomentaryTimeout,
                 static_cast<int>(source));
        esp_err_t err = esp_timer_start_once(momentaryStateTimer, actionsConfig.gpioActionMomentaryTimeout * 1000);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to start momentary unlock timer: %s", esp_err_to_name(err));
        }
    }
}

/**
 * @brief Gets the current lock state.
 *
 * @return int Current lock state as an integer code (e.g., LOCKED or UNLOCKED).
 */

int LockManager::getCurrentState() const {
    return m_currentState;
}

/**
 * @brief Retrieves the manager's configured target lock state.
 *
 * @return int The target lock state (e.g., LOCKED or UNLOCKED).
 */
int LockManager::getTargetState() const {
    return m_targetState;
}

// A position event may still be in the event queue when a newer target is admitted.
int LockManager::effectiveTarget(int reported) const {
    const int pending = m_eqiva ? m_eqiva->requestedTarget() : -1;
    return pending >= 0 ? pending : reported;
}

bool LockManager::requestTargetState(uint8_t state, Source source) {
    // Who asked decides whether the bolt is asked to move. A HomeKit button, an MQTT
    // command and a HomeKey tap are all an explicit request from a named actor, so for
    // a lock whose bolt is measured each of them is admitted at the BLE layer; the bench
    // page is already there, calling the controller itself. Whether a GPIO follows the
    // lock state is a separate question, answered by `hkGpioControlledState` where the
    // action is published - it is not a test of whether a HomeKey tap may reach the
    // bolt, and gating the motor on a GPIO switch is the failure 2U names.
    const bool explicit_request = source == HOMEKIT || source == MQTT || source == NFC;
    if (explicit_request && m_eqiva && m_eqiva->registered()) {
        if (m_eqiva->enqueueReconcile(state, source)) return true;
        ESP_LOGW(TAG, "EQIVA refused target %u from source %d", state, static_cast<int>(source));
        return false;
    }

    // GPIO-only locks, and anything that is not an explicit request: unchanged, the
    // request travels as an event and `setTargetState` acts on it with its own rules.
    EventLockState event{.targetState = state, .source = static_cast<uint8_t>(source)};
    std::array<uint8_t, sizeof(EventLockState)> payload{};
    const size_t size = alpaca::serialize(event, payload);
    return AppEventLoop::publish(LOCK_EVENT, LOCK_TARGET_STATE_CHANGED, payload.data(), size) == ESP_OK;
}

/**
 * @brief Change the lock's target state, propagate the change, and trigger any momentary unlock timer.
 *
 * Updates the stored target state, stops any running momentary timer, and publishes the resulting
 * current/target state to the lock state topic. If hardware actions should be performed for the
 * given source, publishes a hardware action event as well.
 * When a target unlock is requested by a configured momentary source, starts the momentary timer.
 *
 * @param state Desired target lock state (use values from lockStates).
 * @param source Origin of the request which influences publishing behavior and momentary handling.
 */

void LockManager::setTargetState(uint8_t state, Source source) {
    if (source == HTTP) {
        // The bench API controls only the EQIVA bolt, never the GPIO or re-lock timer.
        syncPosition(m_currentState, effectiveTarget(state));
        return;
    }
    // "The cache already says that" is a fact about this board's memory, not about the
    // bolt. An explicit request is therefore recorded whatever the cached states say:
    // the key can have been turned since the last read, and the request still has to be
    // carried out. Nothing in the session skips a write any more either - the command
    // goes out before anything is asked of the lock, so a redundant motion is possible
    // and an unwanted one never. For a GPIO-only lock, where nothing measures the bolt,
    // the cache shortcut is the whole behaviour and stays exactly as it was.
    const bool measured = m_eqiva && m_eqiva->registered();
    const bool explicit_request = source == HOMEKIT || source == MQTT || source == NFC;
    const bool agrees_with_cache = state == m_targetState && m_currentState == m_targetState;
    if (agrees_with_cache && !(measured && explicit_request)) {
        ESP_LOGD(TAG, "Requested state is already the current state. No action taken.");
        return;
    }
    if (agrees_with_cache) {
        ESP_LOGI(TAG, "Cache already says %d and an explicit request asks for it anyway: recorded, and the command "
                      "goes to the lock whatever the cache holds",
                 state);
    }

    ESP_LOGI(TAG, "Setting target state to %d (c:%d,t:%d), from source %d", state, m_currentState, m_targetState, static_cast<int>(source));

    stopMomentaryTimer();

    m_targetState = state;

    EventLockState s{
      .currentState = m_currentState,
      .targetState = m_targetState,
      // Carry the real origin. A subscriber cannot tell a Home app button press
      // apart from the boot notification or the momentary re-lock timer unless
      // this says so, and stamping INTERNAL on everything forces anyone who
      // wants to act on human intent to act on machine intent too.
      .source = static_cast<uint8_t>(source)
    };
    std::array<uint8_t, sizeof(EventLockState)> d{};
    size_t d_len = alpaca::serialize(s, d);
    const bool publishHardwareAction =
        source != NFC ||
        m_configManager.snapshot<espConfig::actions_config_t>().hkGpioControlledState;
    if (publishHardwareAction) {
      AppEventLoop::publish(HW_EVENT, HW_ACTION, d.data(), d_len);
    }
    AppEventLoop::publish(LOCK_EVENT, LOCK_STATE_CHANGED, d.data(), d_len);

    startMomentaryTimerIfNeeded(source);
}

/**
 * @brief Record where the bolt physically is, and make that the wanted state too.
 *
 * The eqiva lock is the only thing in this project whose bolt position is read
 * from real hardware, and a read has two consequences here: what the lock is
 * showing has to change, and a wanted state the hardware has proved unreachable
 * has to stop being wanted. Publishing only the current state - as
 * LOCK_UPDATE_STATE does - leaves `target != current` standing, which is how HAP
 * represents a request in flight, so a HomeKit controller keeps showing a request
 * that already failed for as long as the board is powered.
 *
 * Unlike overrideState this publishes no HW_EVENT/HW_ACTION: a report of where the
 * bolt is must never be mistaken for an order to move it.
 */
void LockManager::syncPosition(int currentState, int targetState) {
    if (currentState == m_currentState && targetState == m_targetState) {
        return;  // the usual case: a poll that found nothing to correct
    }

    ESP_LOGI(TAG, "Bolt position %d -> %d recorded (was c:%d t:%d)", currentState, targetState, m_currentState, m_targetState);

    m_currentState = static_cast<uint8_t>(currentState);
    m_targetState = static_cast<uint8_t>(targetState);

    EventLockState s{
      .currentState = m_currentState,
      .targetState = m_targetState,
      // A position read is not human intent, and must not be treated as such by
      // anything that acts on intent.
      .source = LockManager::INTERNAL
    };
    std::array<uint8_t, sizeof(EventLockState)> d{};
    size_t d_len = alpaca::serialize(s, d);
    AppEventLoop::publish(LOCK_EVENT, LOCK_STATE_CHANGED, d.data(), d_len);
}

/**
 * @brief Apply an external override to the lock's current and/or target state and notify observers.
 *
 * If a provided state equals 255, that state is left unchanged. Stops any active momentary-state timer,
 * updates the internal current and target states, publishes the resulting state to "lock/action"
 * and "lock/stateChanged", and restarts momentary timing when the override requests an unlocked
 * state from a configured momentary source.
 *
 * @param c_state External current state to apply, or 255 to leave the current state unchanged.
 * @param t_state External target state to apply, or 255 to leave the target state unchanged.
 * @param source Origin of the override, used for momentary timer decisions.
 */
void LockManager::overrideState(uint8_t c_state, uint8_t t_state, Source source) {
    if (c_state == m_currentState && t_state == m_targetState) {
        stopMomentaryTimer();
        startMomentaryTimerIfNeeded(source);
        return;
    }

    ESP_LOGI(TAG, "External source %d reported new c_state: %d t_state: %d. Overriding internal state.", static_cast<int>(source), c_state, t_state);

    m_currentState = c_state != lockStates::MAX ? c_state : m_currentState;
    m_targetState = t_state != lockStates::MAX ? t_state : m_targetState;

    stopMomentaryTimer();
    EventLockState s{
      .currentState = static_cast<uint8_t>(m_currentState),
      .targetState = static_cast<uint8_t>(m_targetState),
      // The HomeKit override is its service constructor restoring characteristics.
      // A restored target must never replay an unlock admitted before reset.
      .source = source == HOMEKIT ? LockManager::BOOT : LockManager::INTERNAL
    };
    std::array<uint8_t, sizeof(EventLockState)> d{};
    size_t d_len = alpaca::serialize(s, d);
    AppEventLoop::publish(HW_EVENT, HW_ACTION, d.data(), d_len);
    AppEventLoop::publish(LOCK_EVENT, LOCK_STATE_CHANGED, d.data(), d_len);
    startMomentaryTimerIfNeeded(source);
}
