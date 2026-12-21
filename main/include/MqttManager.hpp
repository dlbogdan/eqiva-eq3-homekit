#pragma once
#include "config.hpp"
#include "MqttStatusState.hpp"
#include "app_event_loop.hpp"
#include "eventStructs.hpp"
#include "mqtt_client.h"
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

class LockManager;
class JsonBuilder;
class ConfigManager;
class EqivaController;
namespace espConfig { struct mqttConfig_t; struct mqtt_ssl_t;}

/**
 * @class MqttManager
 * @brief Manages all MQTT client operations, including connection, discovery, and communication.
 *
 * This class handles the full lifecycle of the MQTT connection. It publishes device
 * state, reports events like NFC taps, and listens for commands from the MQTT broker
 * to control the lock.
 */
class MqttManager {
public:
    /**
     * @brief Constructs the MqttManager.
     * @param lockManager Reference to the core lock logic manager.
     * @param configManager Reference to the application configuration manager.
     */
     MqttManager(const ConfigManager& configManager, LockManager& lockManager);

     /**
      * @brief Destroys the MqttManager and cleans up resources.
      */
     ~MqttManager();

    /**
     * @brief Initializes and starts the MQTT client.
     * @return True if the client was started, false if the configuration was invalid.
     */
    bool begin(std::string deviceID);

    /**
     * @brief Checks if the MQTT client is currently connected.
     * @return True if connected, false otherwise.
     */
    bool isConnected() const;
    /**
     * @brief Publishes accepted since boot.
     *
     * Diagnostics only: QoS 0 publishes produce no event, so without a counter there is
     * no way on the board to tell a bridge that publishes every read from one that has
     * been quiet for hours.
     */
    uint32_t publishCount() const { return m_publishCount.load(std::memory_order_relaxed); }

    /**
     * @brief Gets the last MQTT error code.
     * @return The last error code (a copy; safe across tasks).
     */
    MqttErrorCode getLastErrorCode() const { return static_cast<MqttErrorCode>(m_status.errorCode()); }

    /**
     * @brief Gets the last MQTT error message.
     * @return A copy of the last error message; never a reference into live storage.
     */
    std::string getLastErrorMessage() const { return m_status.errorMessage(); }

    /**
     * @brief Snapshot of connection/error fields read under one lock.
     */
    MqttStatusState::Snapshot getStatusSnapshot() const { return m_status.snapshot(); }

    /**
     * @brief Stops the MQTT client and unsubscribes from all EventBus listeners.
     *
     * Performs a clean shutdown of the MQTT client by stopping and destroying it,
     * then removes all EventBus subscriptions registered by this instance.
     */
    void end();

    /**
     * @brief Temporarily stops the MQTT task while an OTA upload runs.
     *
     * On the classic board MQTT leaves too little default heap for the OTA task
     * and its receive buffer; stopping the task releases its stack and transport
     * resources. resumeAfterOta() restarts it without re-subscribing event
     * handlers. Returns true when the client was actually paused.
     */
    bool pauseForOta();
    /** Returns false when the MQTT task could not be recreated yet; safe to retry. */
    bool resumeAfterOta();

    /**
     * @brief Give the bridge the lock layer, so a broker can be answered.
     *
     * A client that reconnects asks nothing, and a broker that restarted retains
     * nothing, while publishes attempted while it was unreachable are dropped on this
     * build (CONFIG_MQTT_SKIP_PUBLISH_IF_DISCONNECTED is on). Something has to re-state
     * the position after the connect; the only position this board can state with
     * evidence is the lock layer's verified one. See answerStateQuery().
     */
    void setEqivaController(EqivaController *controller);

private:
    /**
      * @brief Publishes the current state of the lock.
      * Called by the main application loop when a state change is detected.
      * @param currentState The current physical state of the lock.
      * @param targetState The intended state of the lock.
      */
    void publishLockState(const int currentState, const int targetState);

    /**
      * @brief Publishes a successful HomeKey authentication event.
      * @param issuerId The ID of the authenticated issuer.
      * @param endpointId The ID of the authenticated endpoint.
      * @param readerId The ID of this reader device.
      */
    void publishHomeKeyTap(const std::vector<uint8_t>& issuerId, const std::vector<uint8_t>& endpointId, const std::vector<uint8_t>& readerId);

    /**
      * @brief Publishes a generic (non-HomeKey) NFC tag scan event.
      * @param uid Pointer to the UID byte array.
      * @param uidLen Length of the UID.
      * @param atqa Pointer to the ATQA byte array (can be null).
      * @param sak Pointer to the SAK byte array (can be null).
      */
    void publishUidTap(const std::vector<uint8_t>& uid, const std::array<uint8_t,2> &atqa, const uint8_t &sak);
    // --- Event Handling ---
    static void mqttEventHandler(void* handler_args, esp_event_base_t base, int32_t event_id, void* event_data);
    void onMqttEvent(esp_event_base_t base, int32_t event_id, void* event_data);
    void onConnected(esp_mqtt_client_handle_t client);
    void onData(const std::string& topic, const std::string& data, bool retained);

    // --- Publishing Logic ---
    void publish(const std::string& topic, const std::string& payload, int qos = 0, bool retain = false);
    void publishJson(const std::string& topic, JsonBuilder& payload, int qos = 0, bool retain = false);
    /**
     * @brief Re-publish the lock's position to a broker that has just been reached.
     *
     * Only what the lock layer verified is said. LockManager starts every boot at
     * (locked, locked) without having looked at anything, and an MQTT answer invented
     * from that would report a bolt as locked when it is not - the one wrong answer a
     * lock must not give. So the position comes from the controller's last verified
     * observation, `unknown` is published when there is none, and a status read is
     * queued so the answer is replaced by fresh evidence shortly after.
     */
    void answerStateQuery();
    void publishHassDiscovery();
    /**
     * @brief Publish what only this board's lock layer knows, as one JSON document.
     *
     * The HomeKit state topic carries a single number: which of two positions the bolt
     * is in. Everything that decides whether that number can be trusted - when it was
     * read, whether a request is still outstanding, what the last session cost, whether
     * the lock itself flagged its battery - is otherwise only reachable by HTTP. It is
     * published next to the state message so the two cannot drift apart.
     */
    void publishEqivaDiagnostics();
    /**
     * @brief Prefix shared by every topic this bridge publishes or subscribes to.
     *
     * Derived from the configured last-will topic, which is the topic a person types by
     * hand when setting the broker up.
     */
    std::string topicBase() const;
    /**
     * @brief Publish the hardware's low-battery bit, as Home Assistant sees it.
     *
     * One bit, retained: it is the only statement this lock makes about power, the wire
     * carries no percentage.
     */
    void publishBatteryState(bool low);
    void publishMqttStatus(bool connected, MqttErrorCode errorCode, const std::string& errorMessage = "");

    /** Caller must hold m_clientMutex. */
    bool startClient();
    /** Wait until no publish call is still using a detached client handle. */
    void waitForPublishDrain();
    // --- SSL/TLS Configuration ---
    bool configureSSL(esp_mqtt_client_config_t& mqtt_cfg);
    void logSSLError(const char* operation, esp_err_t error);

    // --- Member Variables ---
    std::string deviceID;
    // Owned copies taken from ConfigManager snapshots at construction: MQTT
    // config changes reboot the device, so the running client never needs to
    // observe a live mutation, and no reference into ConfigManager crosses tasks.
    espConfig::mqttConfig_t m_mqttConfig;
    espConfig::mqtt_ssl_t m_mqttSslConfig;
    esp_mqtt_client_handle_t m_client;
    // One small mutex guards the client pointer swap and publish refcount.
    // Publish calls only hold it around the pointer/count, never across the
    // esp-mqtt API call, so a blocking/flush path cannot deadlock lifecycle.
    std::mutex m_clientMutex;
    std::atomic<uint32_t> m_publishInFlight{0};
    std::atomic<bool> m_suspended{false};
    // Friendly name advertised to Home Assistant; MQTT client ID and topics stay
    // on the stable MAC-based identity so a device rename does not break them.
    std::string device_display_name;
    std::string device_hostname;

    // SSL/TLS related members
    bool m_sslConfigured;
    
    static const char* TAG;
    AppEventLoop::SubscriptionHandle m_lock_state_changed;
    // The bolt position as the lock layer just measured it, changed or not: the only
    // event that fires on a poll which confirms the position instead of moving it.
    AppEventLoop::SubscriptionHandle m_lock_sync_state;
    AppEventLoop::SubscriptionHandle m_alt_action;
    AppEventLoop::SubscriptionHandle m_nfc_event;

    std::atomic<uint32_t> m_publishCount{0};

    // Connection flag, error code/message and last state payload, each shared
    // across tasks and accessed through copies/values. The last state payload is
    // kept so one verified read does not publish the same position twice (it
    // arrives as both LOCK_SYNC_STATE and the LOCK_STATE_CHANGED derived from
    // it), and so the answer given after a reconnect is counted as published.
    MqttStatusState m_status;

    // The lock layer, for the answer a reconnecting broker is given. Never owned here;
    // set once at startup, and absent (nullptr) on a board with no eqiva controller.
    EqivaController *m_eqivaController = nullptr;
    LockManager& m_lockManager;
};
