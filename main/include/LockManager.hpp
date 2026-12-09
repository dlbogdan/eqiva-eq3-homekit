#pragma once
#include "config.hpp"
#include "esp_timer.h"
#include "app_event_loop.hpp"
class HardwareManager;
class ConfigManager;
class LockApplication;
class EqivaController;

namespace espConfig { struct misc_config_t; struct actions_config_t; };

/**
 * @class LockManager
 * @brief Manages the state and core logic of the lock mechanism.
 *
 * This class is the single source of truth for the lock's state (Locked, Unlocked, etc.).
 * It receives commands from various sources (HomeKit, MQTT, NFC) and orchestrates the
 * necessary actions, including controlling the physical hardware and managing timers.
 */
class LockManager {
public:
    /**
     * @enum Source
     * @brief Defines the origin of a lock command, allowing for different logic paths.
     * Not really used at the moment
     */
    enum Source {
        INTERNAL,
        HOMEKIT,
        NFC,
        MQTT,
        HTTP,
        BOOT,
    };

    /**
     * @enum lockStates
     * @brief The state vocabulary of the event bus and of the lock services.
     *
     * The first four values are exactly the values HAP defines for
     * LockCurrentState (0 unsecured, 1 secured, 2 jammed, 3 unknown) and the first
     * two are LockTargetState (0 unsecured, 1 secured). `UNLOCKING` and `LOCKING`
     * are **not** valid LockCurrentState values - HAP has no "in progress" value
     * for a lock, and represents an in-flight request by target != current.
     * HomeSpan logs "out of range... may cause device to become non-responsive" if
     * 4 or 5 is written to that characteristic. The eqiva path never produces them;
     * MqttManager uses them only as words in its own JSON status topic. `MAX` is
     * the "leave this half unchanged" sentinel of overrideState.
     */
    enum lockStates { UNLOCKED, LOCKED, JAMMED, UNKNOWN, UNLOCKING, LOCKING, MAX };

    /**
     * @brief Constructs the LockManager.
     * @param stateChanged Callback to notify of a state change
     * @param hardwareManager Reference to the manager that controls physical GPIOs.
     * @param configManager Reference to the application configuration manager.
     */
    LockManager(const espConfig::misc_config_t& miscConfig, const espConfig::actions_config_t& actionsConfig);
    /**
     * @brief Releases LockManager resources and unsubscribes its event handlers.
     *
     * Unsubscribes the manager's EventBus subscriber handles and cleans up the
     * momentary state timer if present. Unsubscribe calls are safe when handles
     * are null (no-op). If the timer exists, it is stopped if active and then
     * deleted.
     */
    ~LockManager() {
      if(momentaryStateTimer) {
        if(esp_timer_is_active(momentaryStateTimer)) {
          esp_timer_stop(momentaryStateTimer);
        }
        esp_timer_delete(momentaryStateTimer);
      }
    }

    /**
     * @brief Initializes the lock state to its default.
     */
    void begin();
    void setEqivaController(EqivaController *controller) { m_eqiva = controller; }
    bool requestTargetState(uint8_t state, Source source);

    /**
     * @brief Whether a GPIO lock output is still mid-transition.
     *
     * True while the momentary-state timer is armed, i.e. while an unlock is
     * pending its automatic revert. Anything that intends to restart the board
     * must not do so inside this window: the revert goes away with the timer and
     * the bolt is left where the reboot found it. Nothing here knows about the
     * EQIVA bolt - that is the controller's own `inMotion`, reported separately.
     */
    bool isActuating() const;

    // --- State Getters ---
    int getCurrentState() const;
    int getTargetState() const;
    int effectiveTarget(int reported) const;

    // --- Command Methods ---

    /**
     * @brief Sets the intended target state of the lock, triggering a physical action.
     * @param state The desired state (e.g., lockStates::LOCKED).
     * @param source The origin of the command.
     */
    void setTargetState(uint8_t state, Source source);

    /**
     * @brief Forces the manager's internal state to match an external report.
     * Useful for syncing with external state changes reported via MQTT or HomeKit.
     * @param state The new current state
     * @param tstate The new target state
     * @param source The origin of the override.
     */
    void overrideState(uint8_t cstate, uint8_t tstate, Source source);

    /**
     * @brief Record where the bolt physically is, and make that the wanted state too.
     *
     * For the one reporter that reads the real bolt: the eqiva lock. A position the
     * lock reported is not a request, so this publishes no hardware action at all -
     * it can never move the bolt - but unlike a current-state update it also retires
     * a wanted state that the hardware has proved unreachable. Without that second
     * half, a failed request leaves a HomeKit controller showing it as pending for
     * as long as the board is powered.
     *
     * @param currentState Position the lock reported, in lockStates values.
     * @param targetState Wanted state to record with it, normally the same.
     */
    void syncPosition(int currentState, int targetState);
private:
    EqivaController *m_eqiva = nullptr;
    const espConfig::misc_config_t& m_miscConfig;
    const espConfig::actions_config_t& m_actionsConfig;

    uint8_t m_currentState;
    uint8_t m_targetState;
    AppEventLoop::SubscriptionHandle m_override_state_event;
    AppEventLoop::SubscriptionHandle m_target_state_event;
    AppEventLoop::SubscriptionHandle m_update_state_event;
    AppEventLoop::SubscriptionHandle m_sync_state_event;
    AppEventLoop::SubscriptionHandle m_nfc_event;

    esp_timer_handle_t momentaryStateTimer = nullptr;

    static const char* TAG;
    static void handleTimer(void* instance);
    void stopMomentaryTimer();
    void startMomentaryTimerIfNeeded(Source source);
};
