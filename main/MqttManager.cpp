#include "fmt/ranges.h"
#include "config.hpp"
#include "DeviceIdentity.hpp"
#include "MqttManager.hpp"
#include "LockManager.hpp"
#include "EqivaController.hpp"
#include "ConfigManager.hpp"
#include "JsonGuard.hpp"
#include <cstdlib>
#include <esp_log.h>
#include "esp_heap_caps.h"
#include <esp_app_desc.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "eventStructs.hpp"
#include <string>
#include <vector>
#include <cstring>

const char* MqttManager::TAG = "MqttManager";

/**
 * @brief Initialize MqttManager from configuration and register MQTT-related event subscribers and publishers.
 *
 * Constructs the manager using settings from the provided ConfigManager, initializes internal MQTT configuration
 * and device name, and registers event subscribers and publishers used to bridge internal events (lock state,
 * alternate lock actions, and NFC/Home Key events) to MQTT publishing and vice versa.
 *
 * @param configManager Source of runtime configuration values used to initialize the MQTT manager.
 */
MqttManager::MqttManager(const ConfigManager& configManager, LockManager& lockManager)
    : m_mqttConfig(configManager.snapshot<espConfig::mqttConfig_t>()),
      m_mqttSslConfig(configManager.getMqttSslConfig()),
      m_client(nullptr),
      m_sslConfigured(false), m_lockManager(lockManager)
{
  const auto misc = configManager.snapshot<espConfig::misc_config_t>();
  if (!device_identity::normalizeDisplayName(misc.deviceName, &device_display_name)) {
    device_display_name = default_device_name();
  }
  device_hostname =
      device_identity::identifierOrFallback(device_display_name, default_device_identifier());
}

/**
 * @brief Stops and destroys the MQTT client (if active) and unsubscribes all EventBus listeners registered by this instance.
 *
 * Ensures the MQTT client is cleanly stopped and its resources freed, then removes subscriptions for lock state, alternate action, and NFC events from the shared EventBus.
 */
MqttManager::~MqttManager() {
    end();
}

/**
 * @brief Stops the MQTT client and unsubscribes from all EventBus listeners.
 *
 * Performs a clean shutdown of the MQTT client by stopping and destroying it,
 * then removes all EventBus subscriptions registered by this instance.
 */
void MqttManager::end() {
    esp_mqtt_client_handle_t client = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_clientMutex);
        if (!m_client) {
            return;
        }
        ESP_LOGI(TAG, "Stopping MQTT client...");
        m_suspended.store(true, std::memory_order_release);
        client = m_client;
        m_client = nullptr;
        m_status.setConnected(false);
    }
    waitForPublishDrain();
    if (esp_mqtt_client_stop(client) != ESP_OK) {
        ESP_LOGW(TAG, "MQTT client stop returned an error");
    }
    esp_mqtt_client_destroy(client);
    ESP_LOGI(TAG, "MQTT client stopped");
}

void MqttManager::waitForPublishDrain() {
    while (m_publishInFlight.load(std::memory_order_acquire) != 0) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

// Stop and tear down the MQTT client while an OTA upload needs the classic
// board's default heap. Stopping frees the 5 KB task stack; destroying also
// releases the client's buffers, outbox, transport and config copies, giving the
// upload task enough contiguous headroom that WiFi TX buffer allocations do not
// fail. The EventBus subscriptions stay installed; resumeAfterOta() recreates
// the client and its event handler, and onConnected() re-publishes presence,
// discovery and the verified position.
bool MqttManager::pauseForOta() {
    esp_mqtt_client_handle_t client = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_clientMutex);
        if (!m_client || m_suspended.load(std::memory_order_relaxed)) {
            return false;
        }
        ESP_LOGI(TAG, "Pausing MQTT client for OTA upload (8bit free=%u largest=%u)",
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
                 static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
        // Detach and block new publishers before any stop/destroy work.
        m_suspended.store(true, std::memory_order_release);
        client = m_client;
        m_client = nullptr;
        m_status.setConnected(false);
    }
    waitForPublishDrain();
    if (esp_mqtt_client_stop(client) != ESP_OK) {
        ESP_LOGW(TAG, "MQTT client could not be stopped for OTA upload");
        {
            std::lock_guard<std::mutex> lock(m_clientMutex);
            if (!m_client) {
                m_client = client;
                m_suspended.store(false, std::memory_order_release);
                client = nullptr;
            }
        }
        return false;
    }
    esp_mqtt_client_destroy(client);
    // Let the idle task reap the stopped MQTT task's stack before the caller
    // allocates the upload task.
    vTaskDelay(pdMS_TO_TICKS(50));
    ESP_LOGI(TAG, "MQTT paused for OTA (8bit free=%u largest=%u)",
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
             static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
    return true;
}

bool MqttManager::resumeAfterOta() {
    std::lock_guard<std::mutex> lock(m_clientMutex);
    if (!m_suspended.load(std::memory_order_relaxed)) {
        return true;
    }
    if (!m_client) {
        ESP_LOGI(TAG, "Resuming MQTT client after OTA upload");
        if (!startClient()) {
            ESP_LOGE(TAG, "Failed to restart MQTT client after OTA upload; will retry");
            return false;
        }
    } else {
        // startClient() clears this on success; a client that is already
        // present just needs publishing re-enabled.
        m_suspended.store(false, std::memory_order_release);
    }
    return true;
}

/**
 * @brief Configure and start the MQTT client using the manager's stored configuration and a device identifier.
 *
 * Initializes the MQTT client configuration (including optional SSL/TLS), registers the instance event handler,
 * subscribes to internal EventBus topics for lock and NFC events, and starts the MQTT client.
 *
 * @param deviceID Unique device identifier used for MQTT client identification and discovery topics.
 * @return true if the MQTT client was started successfully, false otherwise.
 */
bool MqttManager::begin(std::string deviceID) {
    if (m_mqttConfig.mqttBroker.empty() || m_mqttConfig.mqttBroker == "0.0.0.0") {
        ESP_LOGW(TAG, "MQTT broker host is not configured. MQTT client will not start.");
        return false;
    }

    m_lock_state_changed = AppEventLoop::subscribe(LOCK_EVENT, LOCK_STATE_CHANGED, [&](const uint8_t* data, size_t size){
      if(size == 0 || data == nullptr) return;
      std::span<const uint8_t> payload(data, size);
      std::error_code ec;
      EventLockState s = alpaca::deserialize<EventLockState>(payload, ec);
      if(ec) { ESP_LOGE(TAG, "Failed to deserialize lock state event: %s", ec.message().c_str()); return; }
      ESP_LOGD(TAG, "Received lock state event: %d -> %d", s.currentState, s.targetState);
      if(!ec) publishLockState(s.currentState, m_lockManager.effectiveTarget(s.targetState));
    });
    // A poll that confirms the position says nothing on the bus: LockManager drops an
    // agreeing read (syncPosition returns early), so with only the subscription above
    // the bridge can stay silent for hours and Home Assistant's timestamp means "as of
    // the last change", not "as of the last read". LOCK_SYNC_STATE is the lock layer
    // reporting what it just measured, changed or not, and is the only event that does.
    // The in-flight case needs nothing extra here: LockManager republishes
    // LOCK_UPDATE_STATE as LOCK_STATE_CHANGED, which the handler above already covers.
    m_lock_sync_state = AppEventLoop::subscribe(LOCK_EVENT, LOCK_SYNC_STATE, [&](const uint8_t* data, size_t size){
      if(size == 0 || data == nullptr) return;
      std::span<const uint8_t> payload(data, size);
      std::error_code ec;
      EventLockState s = alpaca::deserialize<EventLockState>(payload, ec);
      if(ec) { ESP_LOGE(TAG, "Failed to deserialize bolt position: %s", ec.message().c_str()); return; }
      publishLockState(s.currentState, m_lockManager.effectiveTarget(s.targetState));
    });
    m_alt_action = AppEventLoop::subscribe(HW_EVENT, HW_ALT_ACTION, [&](const uint8_t* data, size_t size){
      (void)data; (void)size;
      publish(m_mqttConfig.hkAltActionTopic, "1");
    });
    m_nfc_event = AppEventLoop::subscribe(NFC_EVENT, NFC_TAP_EVENT, [&](const uint8_t* data, size_t size){
      if(size == 0 || data == nullptr) return;
      std::span<const uint8_t> payload(data, size);
      std::error_code ec;
      NfcEvent nfc_event = alpaca::deserialize<NfcEvent>(payload, ec);
      if(ec) { ESP_LOGE(TAG, "Failed to deserialize NFC event: %s", ec.message().c_str()); return; }
      switch(nfc_event.type) {
        case HOMEKEY_TAP: {
          EventHKTap s = alpaca::deserialize<EventHKTap>(nfc_event.data, ec);
          if(!ec){
            if(s.status){
              publishHomeKeyTap(s.issuerId, s.endpointId, s.readerId);
            }
          } else {
            ESP_LOGE(TAG, "Failed to deserialize HomeKey event: %s", ec.message().c_str());
            return;
          }
        }
        break;
        case TAG_TAP: {
          EventTagTap s = alpaca::deserialize<EventTagTap>(nfc_event.data, ec);
          if(!ec){
            publishUidTap(s.uid, s.atqa, s.sak);
          } else {
            ESP_LOGE(TAG, "Failed to deserialize Tag event: %s", ec.message().c_str());
            return;
          }
        }
        break;
        default:
          break;
      }
    });
    this->deviceID = deviceID;
    std::lock_guard<std::mutex> lock(m_clientMutex);
    return startClient();
}

// Builds and starts the esp-mqtt client from the stored configuration snapshot.
// EventBus subscriptions are installed once in begin(); pausing/destroying and
// resuming the client around an OTA must not add duplicate subscriptions.
bool MqttManager::startClient() {
    if (m_client) {
        m_suspended.store(false, std::memory_order_release);
        return true;
    }
    esp_mqtt_client_config_t mqtt_cfg = {};
    mqtt_cfg.broker.address.hostname = m_mqttConfig.mqttBroker.c_str();
    mqtt_cfg.broker.address.port = m_mqttConfig.mqttPort;
    
    if (m_mqttConfig.useSSL) {
        ESP_LOGI(TAG, "SSL/TLS is enabled for MQTT connection");
        mqtt_cfg.broker.address.transport = MQTT_TRANSPORT_OVER_SSL;
        
        if (m_mqttConfig.allowInsecure) {
            ESP_LOGW(TAG, "Security warning: SSL/TLS is enabled but certificate validation is disabled");
        }
        if (!configureSSL(mqtt_cfg)) {
            ESP_LOGE(TAG, "Failed to configure SSL/TLS for MQTT connection");
            return false;
        }
    } else {
        mqtt_cfg.broker.address.transport = MQTT_TRANSPORT_OVER_TCP;
    }
    
    mqtt_cfg.credentials.client_id = m_mqttConfig.mqttClientId.c_str();
    mqtt_cfg.credentials.username = m_mqttConfig.mqttUsername.c_str();
    mqtt_cfg.credentials.authentication.password = m_mqttConfig.mqttPassword.c_str();
    mqtt_cfg.session.last_will.topic = m_mqttConfig.lwtTopic.c_str();
    mqtt_cfg.session.last_will.msg = "offline";
    mqtt_cfg.session.last_will.msg_len = 7;
    mqtt_cfg.session.last_will.retain = true;
    mqtt_cfg.session.last_will.qos = 1;
    mqtt_cfg.buffer.size = 512;
    mqtt_cfg.outbox.limit = 2048;
    // 6,144 B left 3,336 B unused in the live task; 5,120 B keeps >2 KB of
    // margin and frees 1 KB of default heap on the classic board (also making
    // resuming after an OTA fit more easily).
    mqtt_cfg.task.stack_size = 5120;

    esp_mqtt_client_handle_t client = esp_mqtt_client_init(&mqtt_cfg);
    if (!client) {
        ESP_LOGE(TAG, "Failed to initialize MQTT client");
        return false;
    }
    esp_err_t reg_result = esp_mqtt_client_register_event(client, MQTT_EVENT_ANY, mqttEventHandler, this);
    if (reg_result != ESP_OK) {
        ESP_LOGE(TAG, "Failed to register MQTT event handler: %s", esp_err_to_name(reg_result));
        esp_mqtt_client_destroy(client);
        return false;
    }
    m_client = client;
    // Allow callbacks and initial publishes before start returns; the mutex
    // held by the caller keeps them serialized until this function exits.
    m_suspended.store(false, std::memory_order_release);
    esp_err_t start_result = esp_mqtt_client_start(client);

    if (start_result != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start MQTT client: %s", esp_err_to_name(start_result));
        m_client = nullptr;
        m_suspended.store(true, std::memory_order_release);
        waitForPublishDrain();
        esp_mqtt_client_destroy(client);
        return false;
    }

    ESP_LOGI(TAG, "MQTT client started successfully%s", m_mqttConfig.useSSL ? " with SSL/TLS" : "");
    return true;
}

/**
 * @brief Publish a message to the configured MQTT broker.
 *
 * Publishes the given payload to the specified MQTT topic using the provided QoS and retain flag.
 *
 * @param topic Destination MQTT topic.
 * @param payload Message payload (may be empty).
 * @param qos MQTT quality of service level (typically 0, 1, or 2).
 * @param retain If true, the broker will retain the message as the last known value for the topic.
 */
void MqttManager::publish(const std::string& topic, const std::string& payload, int qos, bool retain) {
    esp_mqtt_client_handle_t client = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_clientMutex);
        if (m_suspended.load(std::memory_order_relaxed)) {
            return;
        }
        client = m_client;
        if (!client) {
            ESP_LOGW(TAG, "Cannot publish, MQTT client not initialized.");
            return;
        }
        // The lifecycle path waits for this count to reach zero before it
        // touches the handle, so the API call below stays outside the lock.
        m_publishInFlight.fetch_add(1, std::memory_order_acq_rel);
    }
    esp_mqtt_client_publish(client, topic.c_str(), payload.c_str(), payload.length(), qos, retain);
    m_publishInFlight.fetch_sub(1, std::memory_order_acq_rel);
    // Counted because "is the bridge still talking?" is otherwise unanswerable without
    // standing at a broker: a QoS 0 publish produces no event and leaves no trace on the
    // board. A window in which this does not move, while the lock layer reads the bolt,
    // is the bridge going quiet.
    m_publishCount.fetch_add(1, std::memory_order_relaxed);
}

// Print a JSON tree straight to the MQTT client. esp_mqtt_client_publish copies the
// bytes into its own outbound buffer before returning, so the cJSON tree can be freed
// before the call and the printed buffer right after, without the intermediate
// std::string copy that used to double the peak allocation for every JSON payload.
void MqttManager::publishJson(const std::string& topic, JsonBuilder& payload, int qos, bool retain) {
    if (m_suspended.load(std::memory_order_relaxed)) {
        return;
    }
    JsonGuard guard = payload.extractGuard();
    char* raw = guard ? cJSON_PrintUnformatted(guard.get()) : nullptr;
    guard.reset();
    if (!raw) {
        ESP_LOGW(TAG, "Cannot publish %s, JSON payload unavailable", topic.c_str());
        return;
    }
    esp_mqtt_client_handle_t client = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_clientMutex);
        if (m_suspended.load(std::memory_order_relaxed)) {
            cJSON_free(raw);
            return;
        }
        client = m_client;
        if (!client) {
            ESP_LOGW(TAG, "Cannot publish, MQTT client not initialized.");
            cJSON_free(raw);
            return;
        }
        m_publishInFlight.fetch_add(1, std::memory_order_acq_rel);
    }
    esp_mqtt_client_publish(client, topic.c_str(), raw, static_cast<int>(strlen(raw)), qos, retain);
    m_publishInFlight.fetch_sub(1, std::memory_order_acq_rel);
    cJSON_free(raw);
    m_publishCount.fetch_add(1, std::memory_order_relaxed);
}

/**
 * @brief MQTT event callback that forwards received events to the associated MqttManager instance.
 *
 * Casts @p handler_args to a MqttManager pointer and invokes the instance's onMqttEvent method with
 * the provided MQTT event parameters.
 *
 * @param handler_args Pointer to the MqttManager instance (passed by the MQTT library).
 * @param base MQTT event base identifier.
 * @param event_id Numeric MQTT event identifier.
 * @param event_data Pointer to event-specific data provided by the MQTT library.
 */

void MqttManager::mqttEventHandler(void* handler_args, esp_event_base_t base, int32_t event_id, void* event_data) {
    MqttManager* instance = static_cast<MqttManager*>(handler_args);
    instance->onMqttEvent(base, event_id, event_data);
}

/**
 * @brief Dispatches incoming MQTT events to the appropriate handlers and logs status.
 *
 * Interprets the MQTT event contained in `event_data` and:
 * - invokes onConnected() when a connection is established,
 * - logs disconnection and errors,
 * - extracts topic and payload and forwards them to onData() for incoming messages,
 * - logs unhandled event types.
 *
 * @param base MQTT event base (unused by this method).
 * @param event_id Raw event identifier (unused; the method reads the id from `event_data`).
 * @param event_data Pointer to an `esp_mqtt_event_t`-compatible structure containing the MQTT event, topic, and payload.
 */
void MqttManager::onMqttEvent(esp_event_base_t base, int32_t event_id, void* event_data) {
    if (m_suspended.load(std::memory_order_acquire)) {
        return;
    }
    esp_mqtt_event_handle_t event = (esp_mqtt_event_handle_t)event_data;

    ESP_LOGD(TAG, "MQTT Event received: %d", event->event_id);

    switch (event->event_id) {
        case MQTT_EVENT_CONNECTED:
            ESP_LOGI(TAG, "MQTT_EVENT_CONNECTED: Connection established successfully");
            m_status.setConnected(true);
            publishMqttStatus(true, MqttErrorCode::NONE);
            if (event->client) {
                onConnected(event->client);
            }
            break;
        case MQTT_EVENT_DISCONNECTED:
            ESP_LOGW(TAG, "MQTT_EVENT_DISCONNECTED: Client disconnected from broker");
            m_status.setConnected(false);
            publishMqttStatus(false, MqttErrorCode::NONE);
            break;
        case MQTT_EVENT_SUBSCRIBED:
            ESP_LOGI(TAG, "MQTT_EVENT_SUBSCRIBED: Successfully subscribed to topic (msg_id=%d)", event->msg_id);
            break;
        case MQTT_EVENT_UNSUBSCRIBED:
            ESP_LOGI(TAG, "MQTT_EVENT_UNSUBSCRIBED: Successfully unsubscribed from topic (msg_id=%d)", event->msg_id);
            break;
        case MQTT_EVENT_PUBLISHED:
            ESP_LOGD(TAG, "MQTT_EVENT_PUBLISHED: Message published successfully (msg_id=%d)", event->msg_id);
            break;
        case MQTT_EVENT_DATA: {
            std::string topic(event->topic, event->topic_len);
            std::string data(event->data, event->data_len);
            ESP_LOGD(TAG, "MQTT_EVENT_DATA: Received %d bytes on topic '%s'", event->data_len, topic.c_str());
            onData(topic, data, event->retain);
            break;
        }
        case MQTT_EVENT_BEFORE_CONNECT:
            ESP_LOGI(TAG, "MQTT_EVENT_BEFORE_CONNECT: Initiating connection attempt to %s:%d",
                     m_mqttConfig.mqttBroker.c_str(), m_mqttConfig.mqttPort);
            break;
        case MQTT_EVENT_ERROR:
            ESP_LOGE(TAG, "MQTT_EVENT_ERROR: Connection or protocol error occurred");
            {
                MqttErrorCode errCode = MqttErrorCode::UNKNOWN;
                std::string errMsg;
                if (event->error_handle) {
                    ESP_LOGE(TAG, "MQTT Error Type: %d", event->error_handle->error_type);

                    // Categorize and handle different error types with detailed logging
                    switch (event->error_handle->error_type) {
                        case MQTT_ERROR_TYPE_TCP_TRANSPORT:
                            errCode = MqttErrorCode::NETWORK_ERROR;
                            if (event->error_handle->esp_transport_sock_errno != 0) {
                                errMsg = "Transport socket error";
                                ESP_LOGE(TAG, "Transport socket error: errno=%d (%s)",
                                         event->error_handle->esp_transport_sock_errno,
                                         strerror(event->error_handle->esp_transport_sock_errno));
                            }
                            break;
                        case MQTT_ERROR_TYPE_CONNECTION_REFUSED:
                            errCode = MqttErrorCode::CONNECTION_REFUSED;
                            errMsg = "Connection refused";
                            ESP_LOGE(TAG, "Connection refused - broker may be down or rejecting connection");
                            break;
                        case MQTT_ERROR_TYPE_SUBSCRIBE_FAILED:
                            errCode = MqttErrorCode::AUTH_FAILED;
                            errMsg = "Subscribe failed";
                            ESP_LOGE(TAG, "Subscribe failed - check topic permissions");
                            break;
                        default:
                            errCode = MqttErrorCode::UNKNOWN;
                            errMsg = "Unknown error";
                            ESP_LOGE(TAG, "Unknown MQTT error type: %d", event->error_handle->error_type);
                            break;
                    }

                if (event->error_handle->esp_tls_last_esp_err != 0) {
                    logSSLError("MQTT SSL/TLS connection", event->error_handle->esp_tls_last_esp_err);
                }

                if (event->error_handle->esp_tls_stack_err != 0) {
                    ESP_LOGE(TAG, "TLS stack error: 0x%x", event->error_handle->esp_tls_stack_err);
                }

                ESP_LOGI(TAG, "Connection attempt details: broker=%s:%d, client_id=%s, ssl=%s",
                         m_mqttConfig.mqttBroker.c_str(), m_mqttConfig.mqttPort,
                         m_mqttConfig.mqttClientId.c_str(), m_mqttConfig.useSSL ? "enabled" : "disabled");
                    publishMqttStatus(false, errCode, errMsg);
                } else {
                    ESP_LOGE(TAG, "MQTT error occurred but no error handle available");
                    publishMqttStatus(false, MqttErrorCode::UNKNOWN, "No error details");
                }
            }
            break;
        default:
            ESP_LOGD(TAG, "Unhandled MQTT event: %d", event->event_id);
            break;
    }
}

/**
 * @brief Handle actions to perform immediately after the MQTT client connects.
 *
 * Publishes the configured "online" last-will/retain presence message, subscribes to configured command topics used for lock and battery commands, and triggers Home Assistant MQTT discovery if enabled.
 *
 * The retained presence message is published to the configured LWT topic with QoS 1. Subscriptions include lock state/command topics and the battery level command topic; the custom lock state command topic is subscribed only when custom states are enabled. If Home Assistant discovery is enabled in configuration, discovery payloads are published.
 */
void MqttManager::onConnected(esp_mqtt_client_handle_t client) {
    m_status.setConnected(true);

    publish(m_mqttConfig.lwtTopic, "online", 1, true);

    int ret;
    ret = esp_mqtt_client_subscribe(client, m_mqttConfig.lockStateCmd.c_str(), 0);
    if (ret < 0) ESP_LOGW(TAG, "Failed to subscribe to lockStateCmd");
    ret = esp_mqtt_client_subscribe(client, m_mqttConfig.lockCStateCmd.c_str(), 0);
    if (ret < 0) ESP_LOGW(TAG, "Failed to subscribe to lockCStateCmd");
    ret = esp_mqtt_client_subscribe(client, m_mqttConfig.lockTStateCmd.c_str(), 0);
    if (ret < 0) ESP_LOGW(TAG, "Failed to subscribe to lockTStateCmd");
    ret = esp_mqtt_client_subscribe(client, m_mqttConfig.btrLvlCmdTopic.c_str(), 0);
    if (ret < 0) ESP_LOGW(TAG, "Failed to subscribe to btrLvlCmdTopic");
    if (m_mqttConfig.lockEnableCustomState) {
        ret = esp_mqtt_client_subscribe(client, m_mqttConfig.lockCustomStateCmd.c_str(), 0);
        if (ret < 0) ESP_LOGW(TAG, "Failed to subscribe to lockCustomStateCmd");
    }

    if (m_mqttConfig.hassMqttDiscoveryEnabled) {
        publishHassDiscovery();
    }

    answerStateQuery();
    publishEqivaDiagnostics();

    // Measured rather than assumed. An MQTT command fans out into LockManager,
    // HomeKitLock and HomeSpan's setVal on the esp-mqtt task, because IDF services the
    // client's event loop from that task (`mqtt_client.c`: a task-less event loop, run
    // by `esp_mqtt_task`) - this is the only place that task's margin becomes visible
    // without a serial console.
    ESP_LOGI(TAG, "mqtt task stack free: %u words",
             static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
}

/**
 * @brief Publish what the lock layer last verified, to a broker that just appeared.
 *
 * A reconnecting broker holds nothing: publishes attempted while it was unreachable
 * were dropped (CONFIG_MQTT_SKIP_PUBLISH_IF_DISCONNECTED is on) and a broker restart
 * clears what it retained. Without an answer here, Home Assistant shows whatever
 * number last survived - possibly one that predates a bolt the owner moved by hand -
 * for as long as nothing happens to change it.
 *
 * The answer is taken from the controller's verified observation, never from
 * LockManager's remembered pair: LockManager initialises to (locked, locked) on every
 * boot without having looked at anything, and reporting that over MQTT would claim a
 * locked bolt that is not locked. `unknown` is published when nothing has been read,
 * and a status read is queued so the answer stops being a gap within seconds instead
 * of waiting a whole poll interval.
 */
void MqttManager::answerStateQuery() {
    if (!m_eqivaController) {
        ESP_LOGW(TAG, "No lock layer wired in; the state topic stays as the broker left it");
        return;
    }
    const auto snap = m_eqivaController->snapshot();

    int code;
    if (snap.inMotion) {
        // The bolt is travelling, so there is no position to name. The same vocabulary
        // the live path uses for that moment is used here.
        code = (snap.requestedTarget == LockManager::UNLOCKED) ? LockManager::UNLOCKING
                                                               : LockManager::LOCKING;
    } else if (snap.verifiedState >= LockManager::UNLOCKED && snap.verifiedState <= LockManager::UNKNOWN) {
        code = snap.verifiedState;
    } else {
        code = LockManager::UNKNOWN;
    }

    // Unconditional, whatever was published before this connect: a broker that came
    // back holds nothing, so the cache of "what the broker was last told" starts over
    // here rather than suppressing the answer.
    m_status.publishStateUnconditional(std::to_string(code), [&](const std::string &payload) {
        publish(m_mqttConfig.lockStateTopic, payload, 0, true);
    });
    const std::string age = snap.verifiedAgeMs == UINT32_MAX
                                ? std::string("never")
                                : std::to_string(snap.verifiedAgeMs / 1000) + "s";
    ESP_LOGI(TAG, "Answered the broker with %d (verifiedState:%d age:%s)", code, snap.verifiedState,
             age.c_str());

    if (snap.verifiedAgeMs == UINT32_MAX || snap.verifiedAgeMs > 60000) {
        // Stale or absent: go and look, so the retained answer is a reading and not a
        // placeholder for the next five minutes.
        m_eqivaController->enqueueStatus();
    }
}

void MqttManager::publishEqivaDiagnostics() {
    if (!m_eqivaController) {
        return;
    }
    const auto snap = m_eqivaController->snapshot();
    JsonBuilder body = JsonBuilder::object();
    if (!body) {
        ESP_LOGW(TAG, "no memory for the lock diagnostics payload");
        return;
    }
    // HomeKit's vocabulary, deliberately: -1 never observed, 0 unlocked, 1 locked,
    // 2 jammed, 3 unknown. `lastJob.lockStatus` numbers the same ideas differently and
    // putting both on one topic invites exactly the misreading the bench scripts had to
    // be corrected for.
    body.addNumber("verifiedState", snap.verifiedState);
    body.addBool("inMotion", snap.inMotion);
    body.addNumber("requestedTarget", snap.requestedTarget);
    body.addNumber("requestSeq", snap.requestSeq);
    body.addNumber("bootId", m_eqivaController->bootId());
    body.addNumber("lastFinishedRequest", snap.lastFinishedRequest);
    body.addString("lastRequestVerdict", snap.lastRequestVerdict);
    if (snap.verifiedAgeMs != UINT32_MAX) {
        body.addNumber("verifiedAgeMs", snap.verifiedAgeMs);
    }
    // The STATUS_INFO bytes `verifiedState` was decoded from. Without them, an
    // `unknown` verdict cannot be distinguished from a value this parser has not named.
    if (!snap.lastStatusRaw.empty()) {
        body.addString("statusRaw", snap.lastStatusRaw.c_str());
    }
    // The lock's own flag. There is no battery percentage on this wire: `batteryLow` is
    // the whole of what the lock reports, and it is only as fresh as `verifiedAgeMs`.
    body.addBool("batteryLow", snap.batteryLow);
    body.addNumber("pollIntervalSec", snap.pollIntervalSec);
    body.addNumber("jobsRun", snap.jobsRun);
    body.addNumber("jobsFailed", snap.jobsFailed);
    body.addNumber("jobsDropped", snap.jobsDropped);
    // What the last session did to the bolt. `lastRequestVerdict` says whether a
    // request ended where it was asked for; these say whether the bolt was ever
    // commanded to get there - a `verified` with `lastWriteSkipped` is a lock that was
    // already in place, a `verified` with `lastCommandSent` is a motion.
    body.addBool("lastCommandSent", snap.lastCommandSent);
    body.addBool("lastWriteSkipped", snap.lastWriteSkipped);
    body.addNumber("commandsSent", snap.commandsSent);
    body.addNumber("writesSkipped", snap.writesSkipped);
    body.addNumber("internalHeapFree", snap.heapInternalFree);
    body.addNumber("internalHeapLowWater", snap.heapInternalLowWater);
    // Whether the lock can see its bolt at all. A lock that cannot is not failing to
    // obey: it will not name a position until the bolt has travelled both directions,
    // so every actuation against it is unconfirmable until then (BENCH 40).
    body.addBool("calibrationNeeded", snap.calibrationNeeded);
    body.addString("calibrationReason", snap.calibrationReason.c_str());

    // Same topic family the board's own configuration names - every topic there is
    // `<prefix>/...`, and the prefix is what a person copies out of `/config?type=mqtt`.
    publishJson(topicBase() + "/eqiva/status", body, 0, true);

    // The same flag as something Home Assistant can put on a dashboard and alert on.
    // It is its own topic because the lock says this only while a read is happening:
    // retained, a broker or Home Assistant restart finds the answer waiting instead of
    // an entity that has forgotten the batteries were flat.
    publishBatteryState(snap.batteryLow);
}

/**
 * @brief Prefix every topic this bridge publishes or subscribes to.
 *
 * Taken from the configured last-will topic, because that is the one topic a person
 * types by hand when they set the board up, and every other topic in the board's
 * configuration is built the same way. `deviceID` would work but it is the HomeKit
 * pairing id (26AF6C49460E on this board) and nothing else on the broker uses it, so
 * a topic built from it is unguessable.
 */
std::string MqttManager::topicBase() const {
    const std::string &lwt = m_mqttConfig.lwtTopic;
    const auto slash = lwt.rfind('/');
    if (slash == std::string::npos) {
        return deviceID;
    }
    return lwt.substr(0, slash);
}

/**
 * @brief Publish the lock's own low-battery bit.
 *
 * This is the whole of what the hardware reports about its power: the eqiva wire has a
 * low-battery flag and no percentage (`docs/eqiva/PROTOCOL_NOTES.md`, "Wire facts used
 * by the implementation"). HomeKit gets the same flag as `StatusLowBattery`, from the
 * lock layer directly.
 */
void MqttManager::publishBatteryState(bool low) {
    publish(topicBase() + "/eqiva/battery", low ? "LOW" : "OK", 0, true);
}

/**
 * @brief Translate received MQTT command messages into internal EventBus events.
 *
 * Processes configured MQTT command topics (lock state/target/current/custom and battery level)
 * and publishes the corresponding EventLockState or HomeKit events onto the EventBus.
 *
 * @param topic MQTT topic of the received message (used to determine the command).
 * @param data Payload of the received message as a string (interpreted per-topic).
 */
void MqttManager::onData(const std::string& topic, const std::string& data, bool retained) {
    ESP_LOGI(TAG, "Received message on topic '%s': %s", topic.c_str(), data.c_str());

    // A position nobody read from the bolt must not become what HomeKit and Home
    // Assistant are shown. With a lock registered the position on this board is
    // measured, so the two topics that *state* a position are refused here;
    // `set_target_state` is kept, because a request is checked against the hardware by
    // being carried out or refused. Bench evidence, 2026-12-04: publishing `1` to
    // `homekit/set_state` while the bolt was verified unlocked put Locked in front of
    // HomeKit and re-published the claim on the state topic; the board queued a
    // verification read, that read failed (`peer-not-found`), and the false state stayed
    // up. Upstream needs those topics for boards whose state is driven externally; this
    // board is not one of them.
    const bool position_is_measured = m_eqivaController && m_eqivaController->snapshot().registered;
    if (position_is_measured &&
        (topic == m_mqttConfig.lockStateCmd || topic == m_mqttConfig.lockCStateCmd)) {
      ESP_LOGW(TAG, "Refusing to state a position for a measured lock: '%s' = '%s' is ignored, "
                    "the bolt is what answers", topic.c_str(), data.c_str());
      return;
    }

    auto to_u8 = [](const std::string &str, uint8_t& out) -> bool {
      const char* begin = str.c_str(); char* end = nullptr;
      unsigned long v = strtoul(begin, &end, 10);
      if (end == begin || *end != '\0' || v > 255) return false;
      out = static_cast<uint8_t>(v); return true;
    };
    EventLockState s{
    .source = LockManager::MQTT
    };
    std::array<uint8_t, sizeof(EventLockState)> d{};
    auto requestTarget = [&](uint8_t target) {
      // On (re)subscription a retained command predates this connection.
      if (position_is_measured && retained) {
        publish(topicBase() + "/eqiva/request", "refused-retained", 0, false);
      } else if (!m_lockManager.requestTargetState(target, LockManager::MQTT)) {
        publish(topicBase() + "/eqiva/request", "refused", 0, false);
      }
    };
    if (topic == m_mqttConfig.lockStateCmd) {
      uint8_t v; if (!to_u8(data, v)) { ESP_LOGW(TAG, "Invalid lockStateCmd payload: %s", data.c_str()); return; }
      s.currentState = v;
      s.targetState = v;
      size_t d_len = alpaca::serialize(s, d);
      AppEventLoop::publish(LOCK_EVENT, LOCK_OVERRIDE_STATE, d.data(), d_len);
    } else if (topic == m_mqttConfig.lockTStateCmd) {
      uint8_t v; if (!to_u8(data, v)) { ESP_LOGW(TAG, "Invalid lockTStateCmd payload: %s", data.c_str()); return; }
      requestTarget(v);
    } else if (topic == m_mqttConfig.lockCStateCmd) {
      uint8_t v; if (!to_u8(data, v)) { ESP_LOGW(TAG, "Invalid lockCStateCmd payload: %s", data.c_str()); return; }
      s.currentState = v;
      s.targetState = LockManager::UNKNOWN;
      size_t d_len = alpaca::serialize(s, d);
      AppEventLoop::publish(LOCK_EVENT, LOCK_UPDATE_STATE, d.data(), d_len);
    } else if (m_mqttConfig.lockEnableCustomState &&
               topic == m_mqttConfig.lockCustomStateCmd) {
      uint8_t v; if (!to_u8(data, v)) { ESP_LOGW(TAG, "Invalid lockCStateCmd payload: %s", data.c_str()); return; }
      const auto& states = m_mqttConfig.customLockStates;
      auto stateOf = [&](size_t i) { return states[i]; };
      if (stateOf(1) == v) {        // C_UNLOCKING
        requestTarget(LockManager::UNLOCKED);
      } else if (stateOf(3) == v) { // C_LOCKING
        requestTarget(LockManager::LOCKED);
      } else if (position_is_measured &&
                 (stateOf(2) == v || stateOf(0) == v || stateOf(4) == v || stateOf(5) == v)) {
        ESP_LOGW(TAG, "Refusing custom state '%s' for a measured lock: the bolt is what answers",
                 data.c_str());
        return;
      } else if (stateOf(2) == v) { // C_UNLOCKED
        s.currentState = LockManager::UNLOCKED;
        s.targetState = LockManager::UNLOCKED;
        size_t d_len = alpaca::serialize(s, d);
        AppEventLoop::publish(LOCK_EVENT, LOCK_OVERRIDE_STATE, d.data(), d_len);
      } else if (stateOf(0) == v) { // C_LOCKED
        s.currentState = LockManager::LOCKED;
        s.targetState = LockManager::LOCKED;
        size_t d_len = alpaca::serialize(s, d);
        AppEventLoop::publish(LOCK_EVENT, LOCK_OVERRIDE_STATE, d.data(), d_len);
      } else if (stateOf(4) == v) { // C_JAMMED
        s.currentState = LockManager::JAMMED;
        s.targetState = LockManager::MAX;
        size_t d_len = alpaca::serialize(s, d);
        AppEventLoop::publish(LOCK_EVENT, LOCK_OVERRIDE_STATE, d.data(), d_len);
      } else if (stateOf(5) == v) { // C_UNKNOWN
        s.currentState = LockManager::UNKNOWN;
        s.targetState = LockManager::MAX;
        size_t d_len = alpaca::serialize(s, d);
        AppEventLoop::publish(LOCK_EVENT, LOCK_OVERRIDE_STATE, d.data(), d_len);
      }
    } else if (topic == m_mqttConfig.btrLvlCmdTopic) { 
        uint8_t v; if (!to_u8(data, v)) { ESP_LOGW(TAG, "Invalid btrLvlCmdTopic payload: %s", data.c_str()); return; }
        EventValueChanged s{
          .name = "btrLevel",
          .oldValue = 0,
          .newValue = v,
        };
        std::vector<uint8_t> d;
        alpaca::serialize(s, d);
        HomekitEvent event{.type = HomekitEventType::BTR_PROP_CHANGED, .data = d};
        std::vector<uint8_t> event_data;
        alpaca::serialize(event, event_data);
        AppEventLoop::publish(HK_EVENT, HK_INTERNAL_EVENT, event_data.data(), event_data.size());
    }
}

/**
 * @brief Publish the lock's current/target state to the configured MQTT state topic.
 *
 * Publishes a string representation of the lock state to the MQTT topic configured in m_mqttConfig.lockStateTopic.
 * If the current state differs from the target state, the published value indicates an in-transition state
 * ("locking" or "unlocking"); otherwise the numeric current state is published. The message is sent with QoS 0
 * and retained.
 *
 * @param currentState Numeric code representing the lock's current state.
 * @param targetState Numeric code representing the lock's target state.
 */

void MqttManager::publishLockState(const int currentState, const int targetState) {
    std::string stateStr;
    if (currentState != targetState) {
        stateStr = (targetState == LockManager::UNLOCKED) ? std::to_string(LockManager::UNLOCKING) : std::to_string(LockManager::LOCKING);
    } else {
        stateStr = std::to_string(currentState);
    }
    // One verified read can reach this method twice - once as LOCK_SYNC_STATE and once
    // as the LOCK_STATE_CHANGED that LockManager derives from it - and Home Assistant
    // drops an identical state write anyway (its state machine compares values, and the
    // MQTT entity sets `_attr_force_update = False`). So the number is sent only when it
    // differs; what refreshes the house's idea of *when* the position was read is the
    // diagnostics payload below, whose attributes change every read.
    if (m_status.publishStateIfChanged(stateStr, [&](const std::string &payload) {
            publish(m_mqttConfig.lockStateTopic, payload, 0, true);
        })) {
        // Logged because the state topic is the only thing Home Assistant looks at, and
        // a QoS 0 publish leaves no other trace: when the house disagrees with the board,
        // this is the line that says whether the board ever said otherwise.
        ESP_LOGI(TAG, "Published %s on %s (current:%d target:%d)", stateStr.c_str(),
                 m_mqttConfig.lockStateTopic.c_str(), currentState, targetState);
    }
    if(m_mqttConfig.lockEnableCustomState){
      publish(m_mqttConfig.lockCustomStateTopic, (targetState == LockManager::UNLOCKED) ? std::to_string(m_mqttConfig.customLockActions[0]) : std::to_string(m_mqttConfig.customLockActions[1]));
    }
    // Travel together: a state number with nothing saying when it was read is the
    // difference between "locked" and "locked as of four minutes ago".
    publishEqivaDiagnostics();
}

/**
 * @brief Publish a Home Key Tap event to the configured Home Key MQTT topic.
 *
 * Constructs a JSON payload containing hex-encoded identifiers and a "homekey" flag, then publishes it to the configured Home Key topic.
 *
 * @param issuerId Byte sequence of the issuer identifier; encoded as an uppercase hex string in the `issuerId` JSON field.
 * @param endpointId Byte sequence of the endpoint identifier; encoded as an uppercase hex string in the `endpointId` JSON field.
 * @param readerId Byte sequence of the reader identifier; encoded as an uppercase hex string in the `readerId` JSON field.
 */
void MqttManager::publishHomeKeyTap(const std::vector<uint8_t>& issuerId, const std::vector<uint8_t>& endpointId, const std::vector<uint8_t>& readerId) {
    JsonBuilder payload = JsonBuilder::object();
    payload.addString("issuerId", fmt::format("{:02X}", fmt::join(issuerId, "")));
    payload.addString("endpointId", fmt::format("{:02X}", fmt::join(endpointId, "")));
    payload.addString("readerId", fmt::format("{:02X}", fmt::join(readerId, "")));
    payload.addBool("homekey", true);
    publishJson(m_mqttConfig.hkTopic, payload);
}

/**
 * @brief Publish an NFC tag UID tap payload to the configured Home Key topic.
 *
 * When configured to allow NFC tag publishing, builds a JSON payload containing
 * the tag UID, ATQA, and SAK as uppercase hex strings and a `homekey` flag set
 * to `false`, then publishes it to the manager's configured hkTopic.
 *
 * @param uid Byte vector of the tag UID to include in the payload.
 * @param atqa Byte vector of the tag ATQA to include in the payload.
 * @param sak Byte vector of the tag SAK to include in the payload.
 *
 * If NFC tag publishing is disabled in the MQTT configuration, no publish is performed.
 */
void MqttManager::publishUidTap(const std::vector<uint8_t>& uid, const std::array<uint8_t,2> &atqa, const uint8_t &sak) {
    if(!m_mqttConfig.nfcTagNoPublish){
      JsonBuilder payload = JsonBuilder::object();
      payload.addString("uid", fmt::format("{:02X}", fmt::join(uid, "")));
      payload.addBool("homekey", false);
      payload.addString("atqa", fmt::format("{:02X}", fmt::join(atqa, "")));
      payload.addString("sak", fmt::format("{:02X}", sak));
      payload.addString("readerId", this->deviceID);
      publishJson(m_mqttConfig.hkTopic, payload);
    } else ESP_LOGW(TAG, "MQTT publishing of Tag UID not enabled, ignoring!");
}

/**
 * @brief Publish Home Assistant MQTT discovery payloads for the device's lock and (optionally) NFC tag.
 *
 * Composes a device descriptor and sends retained, QoS 1 discovery messages to Home Assistant discovery topics
 * so the lock entity and, if enabled, an NFC tag entity are automatically discovered. The lock payload includes
 * state and command topics, payload values for lock states, and the availability topic. The NFC/tag payload
 * includes the topic and a JSON value template for extracting the tag UID.
 */
void MqttManager::publishHassDiscovery() {
    ESP_LOGI(TAG, "Publishing Home Assistant discovery messages...");

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_BT);
    std::string macStr = fmt::format("HK-{:02X}{:02X}{:02X}{:02X}", mac[2], mac[3], mac[4], mac[5]);

    JsonBuilder device = JsonBuilder::object();
    if (!device) {
        ESP_LOGE(TAG, "Failed to allocate device JSON object (OOM)");
        return;
    }

    JsonBuilder identifiers = JsonBuilder::array();
    if (identifiers) {
        identifiers.addItemToArray(JsonGuard(cJSON_CreateString(deviceID.c_str())));
        identifiers.addItemToArray(JsonGuard(cJSON_CreateString(macStr.c_str())));
    }
    device.addItem("identifiers", JsonGuard(identifiers.release()));
    
    device.addString("name", device_display_name.c_str());
    device.addString("manufacturer", "rednblkx");
    device.addString("model", "HomeKey-ESP32");
    device.addString("sw_version", esp_app_get_description()->version);
    device.addString("configuration_url", fmt::format("http://{}.local", device_hostname).c_str());
    device.addString("serial_number", macStr.c_str());

    std::string lockedStr = std::to_string(LockManager::LOCKED);
    std::string unlockedStr = std::to_string(LockManager::UNLOCKED);
    std::string lockingStr = std::to_string(LockManager::LOCKING);
    std::string unlockingStr = std::to_string(LockManager::UNLOCKING);
    std::string jammedStr = std::to_string(LockManager::JAMMED);

    // `unique_id` is what Home Assistant keys its entity registry on, and it has to be
    // unique within a platform. The three tag entities used to share the lock's value
    // verbatim, so only one of them could ever be registered; the lock keeps the bare
    // deviceID, because that is the id an installation that already added this lock has
    // on file and changing it would orphan the entity.
    auto publishConfig = [&](const char* name, const std::string& topicSuffix,
                             const std::string& uniqueId, auto fillPayload) {
        JsonBuilder payload = JsonBuilder::object();
        if (!payload) {
            ESP_LOGE(TAG, "Failed to allocate payload JSON object (OOM)");
            return;
        }

        payload.addString("name", name);
        payload.addString("unique_id", uniqueId.c_str());
        payload.addItem("device", JsonGuard(cJSON_Duplicate(device.get(), true)));

        fillPayload(payload);

        std::string topic = "homeassistant/" + topicSuffix;
        publishJson(topic, payload, 1, true);
    };

    // Publish Lock config
    publishConfig("Lock", "lock/" + m_mqttConfig.mqttClientId + "/lock/config", deviceID, [&](JsonBuilder& p) {
        p.addString("state_topic", m_mqttConfig.lockStateTopic.c_str());
        p.addString("command_topic", m_mqttConfig.lockTStateCmd.c_str());
        p.addString("payload_lock", lockedStr.c_str());
        p.addString("payload_unlock", unlockedStr.c_str());
        p.addString("state_locked", lockedStr.c_str());
        p.addString("state_unlocked", unlockedStr.c_str());
        p.addString("state_locking", lockingStr.c_str());
        p.addString("state_unlocking", unlockingStr.c_str());
        p.addString("state_jammed", jammedStr.c_str());
        // Home Assistant's MQTT lock ignores a state payload that matches none of
        // `state_locked`/`state_unlocked`/`state_jammed`/`state_locking`/
        // `state_unlocking` - there is no else branch in its `_message_received`, so the
        // entity simply keeps whatever it last believed. This board publishes `3`
        // (HomeKit's "unknown", which is a legal LockCurrentState and what the hardware
        // answers after the bolt is turned by key) - so without this, Home Assistant
        // showed a locked bolt while HomeKit correctly showed unknown. `payload_reset` is
        // the one payload that clears it, so `3` is named as that payload and the entity
        // goes to unknown, as the hardware said.
        p.addString("payload_reset", std::to_string(LockManager::UNKNOWN).c_str());
        p.addString("availability_topic", m_mqttConfig.lwtTopic.c_str());
        // Where the state number's provenance lives: `verifiedState`, how old that
        // reading is, whether a request is still outstanding, and the heap counters.
        // Naming it here is what makes Home Assistant rewrite the entity's attributes on
        // every read, and therefore what makes its timestamp mean "as of the last read".
        p.addString("json_attributes_topic", (topicBase() + "/eqiva/status").c_str());
    });

    // The lock reports one thing about power - a low-battery bit, no percentage - so
    // this is a binary sensor and not a gauge. Inventing a percentage would put a figure
    // in the house that nothing measured.
    publishConfig("Lock battery", "binary_sensor/" + m_mqttConfig.mqttClientId + "/battery/config",
                  deviceID + "_battery_low", [&](JsonBuilder& p) {
        p.addString("state_topic", (topicBase() + "/eqiva/battery").c_str());
        p.addString("payload_on", "LOW");
        p.addString("payload_off", "OK");
        p.addString("device_class", "battery");
        p.addString("availability_topic", m_mqttConfig.lwtTopic.c_str());
    });

    // Publish HomeKey Issuer config
    publishConfig("HomeKey Issuer", "tag/" + m_mqttConfig.mqttClientId + "/hk_issuer/config",
                  deviceID + "_hk_issuer", [&](JsonBuilder& p) {
        p.addString("topic", m_mqttConfig.hkTopic.c_str());
        p.addString("value_template", "{{ value_json.issuerId }}");
    });

    // Publish HomeKey Endpoint config
    publishConfig("HomeKey Endpoint", "tag/" + m_mqttConfig.mqttClientId + "/hk_endpoint/config",
                  deviceID + "_hk_endpoint", [&](JsonBuilder& p) {
        p.addString("topic", m_mqttConfig.hkTopic.c_str());
        p.addString("value_template", "{{ value_json.endpointId }}");
    });

    // Publish NFC Tag config (conditional)
    if (!m_mqttConfig.nfcTagNoPublish) {
        publishConfig("NFC Tag", "tag/" + m_mqttConfig.mqttClientId + "/rfid/config",
                      deviceID + "_nfc_tag", [&](JsonBuilder& p) {
            p.addString("topic", m_mqttConfig.hkTopic.c_str());
            p.addString("value_template", "{{ value_json.uid }}");
        });
    }

    ESP_LOGI(TAG, "HASS discovery messages published.");
}

// --- SSL/TLS Configuration Methods ---

/**
 * @brief Configure SSL/TLS settings for MQTT connection
 *
 * This method sets up SSL/TLS parameters for the MQTT client using pre-validated certificates
 * from ConfigManager. Certificate validation and loading is now centralized in ConfigManager.
 *
 * @param mqtt_cfg Reference to MQTT client configuration structure to be updated
 * @return true if SSL configuration was successful, false otherwise
 */
bool MqttManager::configureSSL(esp_mqtt_client_config_t& mqtt_cfg) {
    mqtt_cfg.broker.verification.use_global_ca_store = false;
    if (!m_mqttSslConfig.caCert.empty()) {
        mqtt_cfg.broker.verification.certificate = m_mqttSslConfig.caCert.c_str();
        mqtt_cfg.broker.verification.certificate_len = m_mqttSslConfig.caCert.size();
        mqtt_cfg.broker.verification.skip_cert_common_name_check = m_mqttConfig.allowInsecure;
        ESP_LOGI(TAG, "MQTT TLS: Certificate validation mode = %s", m_mqttConfig.allowInsecure ? "SKIP_COMMON_NAME" : "FULL_VALIDATION");
    } else {
        ESP_LOGE(TAG, "MQTT TLS: FAILED - No CA certificate provided");
        return false;
    }

    if (!m_mqttSslConfig.clientCert.empty() && !m_mqttSslConfig.clientKey.empty()) {
        mqtt_cfg.credentials.authentication.certificate = m_mqttSslConfig.clientCert.c_str();
        mqtt_cfg.credentials.authentication.certificate_len = m_mqttSslConfig.clientCert.size();
        mqtt_cfg.credentials.authentication.key = m_mqttSslConfig.clientKey.c_str();
        mqtt_cfg.credentials.authentication.key_len = m_mqttSslConfig.clientKey.size();
        ESP_LOGI(TAG, "MQTT TLS: TLS client authentication configured");
    } else {
        ESP_LOGI(TAG, "MQTT TLS: No client certificate configured - using server-only authentication");
    }

    m_sslConfigured = true;
    return true;
}


void MqttManager::logSSLError(const char* operation, esp_err_t error) {
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "SSL/TLS error during %s: %s (0x%x)", operation, esp_err_to_name(error), error);

        // Provide detailed error information and troubleshooting hints for common SSL/TLS errors
        switch (error) {
            case ESP_FAIL:
                ESP_LOGE(TAG, "SSL/TLS operation failed - general failure");
                break;
            case ESP_ERR_INVALID_ARG:
                ESP_LOGE(TAG, "Invalid SSL/TLS configuration argument");
                break;
            case ESP_ERR_NO_MEM:
                ESP_LOGE(TAG, "Insufficient memory for SSL/TLS operation");
                break;
            case ESP_ERR_INVALID_STATE:
                ESP_LOGE(TAG, "Invalid SSL/TLS state for operation");
                break;
            case ESP_ERR_INVALID_SIZE:
                ESP_LOGE(TAG, "Invalid size in SSL/TLS operation");
                break;
            default:
                ESP_LOGE(TAG, "SSL/TLS error code: 0x%x", error);
                if (error >= 0x1000 && error < 0x2000) {
                    ESP_LOGE(TAG, "This appears to be a TLS protocol error - check cipher suite compatibility");
                } else if (error >= 0x2000 && error < 0x3000) {
                    ESP_LOGE(TAG, "This appears to be a certificate validation error - verify certificate chain");
                }
                break;
        }

        // Log current SSL configuration state for debugging
        ESP_LOGI(TAG, "SSL Configuration state: useSSL=%s, allowInsecure=%s, hasCACert=%s, hasClientCert=%s, hasClientKey=%s",
                 m_mqttConfig.useSSL ? "true" : "false",
                 m_mqttConfig.allowInsecure ? "true" : "false",
                 !m_mqttSslConfig.caCert.empty() ? "true" : "false",
                 !m_mqttSslConfig.clientCert.empty() ? "true" : "false",
                 !m_mqttSslConfig.clientKey.empty() ? "true" : "false");
    }
}

void MqttManager::setEqivaController(EqivaController *controller) {
    m_eqivaController = controller;
}

bool MqttManager::isConnected() const {
    return m_status.connected();
}

void MqttManager::publishMqttStatus(bool connected, MqttErrorCode errorCode, const std::string& errorMessage) {
    m_status.setError(static_cast<uint8_t>(errorCode), errorMessage);
    ESP_LOGD(TAG, "Updated MQTT status: connected=%s, errorCode=%d", connected ? "true" : "false", static_cast<uint8_t>(errorCode));
}
