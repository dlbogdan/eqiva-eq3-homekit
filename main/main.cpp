#include <cstdint>
#include <cstdlib>
#include <atomic>
#include <memory>
// Keep Arduino startup from releasing the controller memory used by EQIVA's IDF NimBLE host.
#include "esp32-hal-alloc-ble-mem.h"
#include "ConsoleLogSinker.h"
#include "HomeSpan.h"
#include "config.hpp"
#include <esp_event.h>
#include <esp_wifi.h>
#include "dns_server.h"
#include "HomeKitLock.hpp"
#include "LockManager.hpp"
#include "NfcManager.hpp"
#include "ConfigManager.hpp"
#include "ReaderDataManager.hpp"
#include "HardwareManager.hpp"
#include "MqttManager.hpp"
#include "WebServerManager.hpp"
#include <functional>
#include <sodium/crypto_sign.h>
#include <sodium/crypto_box.h>
#include "HAP.h"
#include "loggable.hpp"
#include "loggable_espidf.hpp"
#include "WebSocketLogSinker.h"
#include "lwip/inet.h"
#include "nvs_flash.h"
#include "EqivaController.hpp"
#include "EqivaStore.hpp"
#include "SetupAp.hpp"

std::unique_ptr<LockManager> lockManager;
NvsCredentialStore readerDataManager;
ConfigManager configManager;
std::unique_ptr<HardwareManager> hardwareManager;
std::unique_ptr<MqttManager> mqttManager;
WebServerManager webServerManager(configManager, readerDataManager);
std::unique_ptr<HomeKitLock> homekitLock;
std::unique_ptr<NfcManager> nfcManager;
EqivaStore eqivaStore;
std::unique_ptr<EqivaController> eqivaController;

static dns_server_handle_t dns_server = NULL;

bool pollHS = false;

static void dhcp_set_captiveportal_url(void) {
    esp_netif_ip_info_t ip_info;
    esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_AP_DEF"), &ip_info);

    char ip_addr[16];
    inet_ntoa_r(ip_info.ip.addr, ip_addr, 16);
    ESP_LOGI("Main", "Setting up captive portal on IP: %s", ip_addr);

    char captiveportal_uri[32];
    snprintf(captiveportal_uri, sizeof(captiveportal_uri), "http://%s", ip_addr);

    esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");

    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_dhcps_stop(netif));
    ESP_ERROR_CHECK(esp_netif_dhcps_option(netif, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI, captiveportal_uri, strlen(captiveportal_uri)));
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_dhcps_start(netif));
}

/**
 * Is the setup access point's teardown already running? Guards against two teardowns
 * racing each other; cleared by the teardown itself and by a fresh bring-up.
 *
 * There is no timer here, and deliberately so. The access point has one ending
 * condition - the lock was registered over it - and no clock of any kind is allowed
 * to close it. Four were tried and all four failed a real run: a 12 s grace to let the
 * handoff page load, then 45 s when that proved too short, then a 300 s cap on an
 * abandoned setup, then an activity extension. The 45 s one is what closed the access
 * point under a pairing page in progress, twice, on 2026-12-03.
 */
static std::atomic<bool> apTeardownRunning{false};

static void start_captive_portal(void)
{
    // The access point is back, so a later teardown can be scheduled again.
    apTeardownRunning.store(false);
    dhcp_set_captiveportal_url();

    dns_server_config_t dns_config = DNS_SERVER_CONFIG_SINGLE("*", "WIFI_AP_DEF");
    dns_server = start_dns_server(&dns_config);
    ESP_LOGI("Main", "DNS server started for captive portal");
}

/**
 * @brief Cap Wi-Fi transmit power at 15 dBm on boards that need it.
 *
 * Unexpected Maker's own note on Wi-Fi stability
 * (help.unexpectedmaker.com/docs/boards/wifi-stability-issues) says the original
 * P4/P7 revisions of its ESP32-S3 boards are unstable below channel 6
 * "especially when using full TX power and when native USB is enabled", and it
 * lists "operating an access point on low channels" as an affected case. The
 * bench TinyS3's PCB revision is not confirmed and it always runs native USB, so
 * the cap is applied on both Wi-Fi paths.
 *
 * It used to be applied on only one of them: HomeKitLock.cpp installs it inside
 * the `setWifiBegin` hook, which HomeSpan runs when it begins the station with
 * saved credentials. Erase those credentials and the station is never begun, the
 * hook never runs, and the chip goes back to full power - which is what happened
 * on the bench: after the Wi-Fi reset the setup access point stopped being
 * receivable by two iPhones while the driver insisted it was up.
 */
static void apply_wifi_tx_power_limit(void)
{
#ifdef CONFIG_EQIVA_WIFI_TX_POWER_15_DBM
  if (!WiFi.setTxPower(WIFI_POWER_15dBm)) {
    ESP_LOGW("Main", "Could not apply the 15 dBm Wi-Fi transmit power limit");
  } else {
    ESP_LOGI("Main", "Wi-Fi transmit power limit applied: %d quarter-dBm", WiFi.getTxPower());
  }
#endif
}

/**
 * @brief Pick the 2.4 GHz channel for the setup access point by listening first.
 *
 * The access point used to be pinned to channel 11. On this bench that is the
 * most congested channel available: the whole Skynet family sits there at -53 dBm
 * while the same networks measure -78 dBm on channel 1. A soft-AP that shares a
 * channel with a strong, busy BSS has to win the medium before it can put a
 * beacon on air at all. So listen before transmitting and take the quieter of
 * 11 and 6.
 *
 * Never below 6: on this board family, low channels are a hardware problem of
 * their own, per apply_wifi_tx_power_limit().
 *
 * The scan happens BEFORE `WiFi.softAP()` and never after it. A scan on a running
 * soft-AP takes the radio away from the access point for its duration, and on
 * Apple devices that is the classic "Hotspot login could not open the page"
 * failure: the phone loses the network exactly while the portal is being loaded
 * or submitted. A diagnostic build of ours that scanned five seconds after AP
 * start produced that symptom on the bench (2026-12-02) and the scan was removed.
 */
static uint8_t pick_setup_ap_channel(void)
{
  const int found = WiFi.scanNetworks(false, true, true, false);
  if (found <= 0) {
    WiFi.scanDelete();
    ESP_LOGW("Main", "Setup AP channel: scan heard nothing (%d), falling back to channel 11", found);
    return 11;
  }

  uint8_t best = 11;
  int bestPenalty = INT32_MAX;
  for (int candidate : {11, 6}) {
    int penalty = 0;
    for (int i = 0; i < found; i++) {
      // A 20 MHz BSS collides with anything whose centre is within four channels.
      if (abs(candidate - WiFi.channel(i)) <= 4) {
        penalty -= WiFi.RSSI(i);          // a louder neighbour is a worse channel
      }
    }
    ESP_LOGI("Main", "Setup AP channel: channel %2d penalty %d", candidate, penalty);
    if (penalty < bestPenalty) {
      bestPenalty = penalty;
      best = static_cast<uint8_t>(candidate);
    }
  }
  WiFi.scanDelete();
  ESP_LOGI("Main", "Setup AP channel: choosing channel %u (%d networks heard)", best, found);
  return best;
}

/**
 * @brief Report what the Wi-Fi driver was actually told about the access point.
 *
 * Added while diagnosing an access point that the application reports as started
 * - `WiFi.softAP()` returns true, the AP interface comes up, its DHCP server
 * starts - but no radio in the room can find the network: both a phone and a Mac
 * say the SSID is not there at all. So every parameter the driver holds is
 * printed, and printed again later, in case something tears the access point
 * down after start-up without saying so.
 */
static void log_setup_ap_state(const char *when)
{
  static const char *authNames[] = {"open", "wep", "wpa_psk", "wpa2_psk", "wpa_wpa2_psk",
                                    "wpa2_enterprise", "wpa3_psk", "wpa2_wpa3_psk"};
  wifi_mode_t mode = WIFI_MODE_NULL;
  esp_wifi_get_mode(&mode);
  uint8_t channel = 0;
  wifi_second_chan_t second = WIFI_SECOND_CHAN_NONE;
  const esp_err_t chErr = esp_wifi_get_channel(&channel, &second);
  uint8_t proto = 0;
  const esp_err_t protoErr = esp_wifi_get_protocol(WIFI_IF_AP, &proto);
  ESP_LOGI("Main", "AP state (%s): mode=%d channel=%u+%d proto=0x%02x clients=%d tx=%d quarter-dBm",
           when, (int)mode, channel, (int)second, proto, WiFi.softAPgetStationNum(),
           WiFi.getTxPower());
  if (chErr != ESP_OK || protoErr != ESP_OK) {
    ESP_LOGW("Main", "AP state (%s): channel read %s, protocol read %s",
             when, esp_err_to_name(chErr), esp_err_to_name(protoErr));
  }

  wifi_config_t cfg{};
  const esp_err_t cfgErr = esp_wifi_get_config(WIFI_IF_AP, &cfg);
  if (cfgErr == ESP_OK) {
    const int auth = static_cast<int>(cfg.ap.authmode);
    ESP_LOGI("Main", "AP config (%s): ssid='%s' len=%u hidden=%d max=%d beacon=%u dtim=%u auth=%d(%s) "
                     "pmf_capable=%d pmf_required=%d",
             when, (const char *)cfg.ap.ssid, (unsigned)cfg.ap.ssid_len, (int)cfg.ap.ssid_hidden,
             (int)cfg.ap.max_connection, (unsigned)cfg.ap.beacon_interval, (unsigned)cfg.ap.dtim_period,
             auth, auth >= 0 && auth < static_cast<int>(sizeof(authNames) / sizeof(authNames[0]))
                       ? authNames[auth] : "?",
             (int)cfg.ap.pmf_cfg.capable, (int)cfg.ap.pmf_cfg.required);
  } else {
    ESP_LOGE("Main", "AP config (%s): could not read: %s", when, esp_err_to_name(cfgErr));
  }
}

static void ap_state_watchdog(void *)
{
  for (int waitMs : {5000, 15000, 40000}) {
    vTaskDelay(pdMS_TO_TICKS(waitMs));
    log_setup_ap_state("later");
  }
  vTaskDelete(nullptr);
}

// Guards against two access-point bring-ups running at once.
static std::atomic<bool> apStartInProgress{false};

// Neither `MqttManager::begin()` nor `WebServerManager::begin()` is idempotent - the
// first re-subscribes to the event loop, the second starts another listener - so what
// is already up is tracked here and only the missing piece is started on a reconnect.
static std::atomic<bool> mqttUp{false};
static std::atomic<bool> webServerUp{false};

// Defined below with the access-point bring-up; the Wi-Fi callback starts it.
static void start_setup_ap(void *);

/**
 * @brief How long the teardown waits before taking the access point down.
 *
 * Not a grace period and not a hold: it is the time the web server needs to finish
 * sending the answer that asked for this teardown in the first place. That answer is
 * what draws the browser's landing page, so pulling the network out while it is still
 * in flight loses the page - the failure measured on the bench (2026-12-03).
 */
static constexpr int AP_TEARDOWN_FLUSH_MS = 2000;

static void ap_off_task(void *);

/**
 * @brief End the setup access point and restart the board: onboarding is over.
 *
 * The access point's one ending condition, and there is no clock in it - deliberately.
 * Four were tried (a 12 s association grace, then 45 s, then a 300 s cap on an
 * abandoned setup, then an activity extension) and each one closed an open setup
 * network underneath a person who was still working. The 45 s grace is what killed a
 * pairing page in progress twice on 2026-12-03.
 *
 * One thing asks for it, and it is a request rather than an inference: the page
 * finishes the setup with POST /setup/finish once it holds the board's home-network
 * address. A status poll used to do this instead and it failed at the door
 * (2026-12-03): the reboot was scheduled from a GET, so a board with no lease yet, or
 * a page that had not taken the hand-off yet, lost the network anyway.
 *
 * The restart is what makes the hand-over clean. Doing it in place - dropping the
 * beacon and re-picking the route table - was what the earlier handoff did, and it
 * works for the web server, but `start_setup_ap()` stops HomeSpan polling
 * (`pollHS = false`) and nothing resumes it, so HomeKit would stay down until a
 * reboot. Restarting also brings MQTT and the advertiser back in a known state.
 */
void end_setup_ap(const char *reason)
{
  wifi_mode_t mode = WIFI_MODE_NULL;
  if (esp_wifi_get_mode(&mode) != ESP_OK || (mode != WIFI_MODE_AP && mode != WIFI_MODE_APSTA)) {
    return;   // no setup access point up, so nothing to end
  }
  if (apTeardownRunning.exchange(true)) {
    return;   // already tearing down; several events ask, and the first one wins
  }
  ESP_LOGI("Main", "Ending the setup access point: %s", reason);
  // 8 KB: this task stops the DNS server, drops the soft-AP and restarts the board,
  // which is the kind of work that overflowed the 4 KB `hs_cmd` stack on 2026-12-02.
  if (xTaskCreate(ap_off_task, "ap_off", 8192, nullptr, 2, nullptr) != pdPASS) {
    apTeardownRunning.store(false);
    ESP_LOGE("Main", "Could not schedule the setup access point teardown");
  }
}

/**
 * @brief Tear the setup access point down, then restart the board.
 *
 * One pass, started only by end_setup_ap(). Nothing in here decides whether the access
 * point should still be up: that question was answered by the event that got here.
 */
static void ap_off_task(void *)
{
  vTaskDelay(pdMS_TO_TICKS(AP_TEARDOWN_FLUSH_MS));

  if (dns_server != NULL) {
    stop_dns_server(dns_server);
    dns_server = NULL;
    ESP_LOGI("Main", "Captive-portal DNS server stopped");
  }
  const int modeBefore = static_cast<int>(WiFi.getMode());
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  ESP_LOGI("Main", "Setup access point is off (mode %d -> %d); the board is reachable at %s",
           modeBefore, static_cast<int>(WiFi.getMode()),
           WiFi.localIP().toString().c_str());
  apTeardownRunning.store(false);

  ESP_LOGI("Main", "Restarting; the board will be at %s", WiFi.localIP().toString().c_str());
  esp_restart();
}

/**
 * @brief Bring up the setup access point, its captive portal and its web server.
 *
 * Deliberately a task, never the caller's stack. The caller here is our own
 * `handleStartConfigAP`, which runs `homeSpan.processSerialCommand("A")` on a task it
 * creates with 4 KB (`main/WebServerManager.cpp`, the task named `hs_cmd`), and HomeSpan
 * calls back into `HomeKitLock::apStarted()` from that same stack. Parsing a command
 * fits in 4 KB; this does not: a channel scan, the soft-AP bring-up, the DNS server, a
 * DHCP option and a full web server restart. Measured on the bench (2026-12-02),
 * running it there produced `***ERROR*** A stack overflow in task hs_cmd has been
 * detected` immediately after `AP state (at start): mode=3 channel=6+0 ...`, followed by
 * `Rebooting...` - the access point came up and then the board reset, which is also the
 * shape of "Start AP sometimes does nothing".
 */
static void start_setup_ap(void *)
{
  pollHS = false;
  mqttManager->end();
  mqttUp.store(false);   // brought back by the Wi-Fi callback when the station is up
  webServerManager.end();
  WiFi.mode(WIFI_AP_STA);
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_BT);
  const std::string macStr = fmt::format("HK_{:02X}{:02X}{:02X}{:02X}", mac[2], mac[3], mac[4], mac[5]);
  auto misc = configManager.getConfig<espConfig::misc_config_t>();
  // Channel chosen by listening, WPA2, HT20: see pick_setup_ap_channel().
  const uint8_t apChannel = pick_setup_ap_channel();
  if (!WiFi.softAP(macStr.c_str(), misc.accessPointPassword.c_str(), apChannel, false, 4)) {
    ESP_LOGE("Main", "Could not start setup access point %s", macStr.c_str());
    apStartInProgress.store(false);
    vTaskDelete(nullptr);
    return;
  }
  // 802.11b/g keeps the BSS at 20 MHz. Allowing 11n here made the driver pick
  // a 40 MHz BSS (channel 11 with the secondary above), which only widens the
  // part of the band we are fighting over.
  const esp_err_t proto = esp_wifi_set_protocol(WIFI_IF_AP, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G);
  if (proto != ESP_OK) {
    ESP_LOGW("Main", "Could not set setup AP protocol: %s", esp_err_to_name(proto));
  }
  apply_wifi_tx_power_limit();
  start_captive_portal();
  ESP_LOGI("Main", "Setup access point %s at %s", macStr.c_str(), WiFi.softAPIP().toString().c_str());
  log_setup_ap_state("at start");
  if (xTaskCreate(ap_state_watchdog, "ap_watch", 8192, nullptr, 2, nullptr) != pdPASS) {
    ESP_LOGW("Main", "Could not start the access point state watchdog");
  }
  webServerManager.begin();
  apStartInProgress.store(false);
  vTaskDelete(nullptr);
}

std::function<void(int)> lambda = [](int status) {
  // HomeSpan reports (connected + 1) / 2, where `connected` counts up across the
  // process's life: the first connection is 1, the next one 2, then 3. Treating only
  // the value 1 as "connected" meant every reconnect after the first was ignored, so
  // a board whose station dropped came back with MQTT down and its web server still on
  // the captive route table, until someone rebooted it.
  if (status != 0) {
    // Started once and once only: neither begin() is idempotent, so a reconnect must
    // not subscribe MQTT twice or start a second listener on port 80.
    if (!webServerUp.exchange(true)) {
      webServerManager.begin();
    }
    if (!mqttUp.exchange(true)) {
      char identifier[18];
      sprintf(identifier, "%.2s%.2s%.2s%.2s%.2s%.2s", HAPClient::accessory.ID, HAPClient::accessory.ID + 3, HAPClient::accessory.ID + 6, HAPClient::accessory.ID + 9, HAPClient::accessory.ID + 12, HAPClient::accessory.ID + 15);
      if (!mqttManager->begin(std::string(identifier))) {
        // Not started (no broker configured). Leave the flag clear so a later
        // reconnect tries again once a broker exists.
        mqttUp.store(false);
      }
    }
    // Deliberately nothing about the setup access point here. The station being up is
    // not evidence about what a person at a phone is doing, and this callback used to
    // close the access point on exactly that reasoning: that is what took the network
    // away from a pairing page in progress. The access point ends when the Wi-Fi setup
    // landing page reaches the browser and asks for it (handleFinishWifiSetup).
  } else if (status == 0){
    // Moved off this stack on purpose; see start_setup_ap().
    if (apStartInProgress.exchange(true)) {
      ESP_LOGW("Main", "Setup access point start already in progress");
      return;
    }
    if (xTaskCreate(start_setup_ap, "ap_start", 8192, nullptr, 2, nullptr) != pdPASS) {
      apStartInProgress.store(false);
      ESP_LOGE("Main", "Could not start the setup access point task");
    }
  }
};
using namespace loggable;

bool initLogging(){
  uint8_t logLevel;
  if(!configManager.getNVSLogLevel(logLevel)) return false;
  uint16_t backlogMaxSize = 0;
  if(!configManager.getBacklogMaxSize(backlogMaxSize)) return false;
  webServerManager.setWSBackLogSize(backlogMaxSize);
  esp_log_level_set("*", static_cast<esp_log_level_t>(logLevel));
  loggable::Sinker::instance().set_level(static_cast<loggable::LogLevel>(logLevel));
  loggable::espidf::LogHook::install(false, true);
  SinkConfig console_cfg{};
  console_cfg.delivery = SinkConfig::Delivery::Sync;
  console_cfg.name = "console";
  Sinker::instance().add_sinker(std::make_shared<loggable::ConsoleLogSinker>(), console_cfg);
  SinkConfig ws_cfg{};
  ws_cfg.delivery = SinkConfig::Delivery::Async;
  ws_cfg.queue_capacity = 32;
  ws_cfg.max_batch = 8;
  ws_cfg.name = "log_ws";
  ws_cfg.task.task_stack_size = 3072;
  Sinker::instance().add_sinker(std::make_shared<loggable::WebSocketLogSinker>(webServerManager), ws_cfg);
  return true;
}

/**
 * @brief Initialize runtime, configure logging/serial, and instantiate core subsystem managers.
 *
 * Initializes the global runtime infrastructure (Sinker), sets logging levels and Serial,
 * constructs and assigns global manager instances (ReaderDataManager, ConfigManager, WebServerManager,
 * HardwareManager, LockManager, MqttManager, HomeKitLock, NfcManager), reads NFC-related configuration,
 * and starts managers that require explicit startup.
 *
 * @note This function allocates and assigns globals used across the application and invokes their
 *       initialization routines (calls to `begin()` where applicable). It also logs the resolved NFC
 *       GPIO pin configuration based on persisted settings.
 */
void setup() {
  #ifdef CONFIG_IDF_TARGET_ESP32
  gpio_set_pull_mode(GPIO_NUM_3, GPIO_PULLUP_ONLY); // U0RXD idle-HIGH in case UART-bridge not present
  #endif
  #ifdef CONFIG_INIT_ARDU_SERIAL_LOGGING
  Serial.begin(115200);
  #endif
  if(esp_err_t err = nvs_flash_init(); err != ESP_OK){
    ESP_LOGE("Main", "Failed to initialize NVS. Aborting. err=%d", err);
    return;
  }
  if(!initLogging()){
    ESP_LOGE("Main", "Could not initialize logging. Aborting.");
    return;
  }
  esp_err_t err = esp_event_loop_create_default();
  if (err != ESP_OK) {
    ESP_LOGE("Main", "Failed to create default event loop: %d", err);
  }
  // Why did we just boot? Without this a crash-reboot is indistinguishable in
  // the logs from a hang: the log simply stops and later resumes. The reset
  // reason separates a software panic from a watchdog timeout from a brownout,
  // which need entirely different fixes.
  {
    const esp_reset_reason_t why = esp_reset_reason();
    const char *name = "unknown";
    switch (why) {
      case ESP_RST_POWERON:  name = "power-on"; break;
      case ESP_RST_EXT:      name = "external pin"; break;
      case ESP_RST_SW:       name = "software restart"; break;
      case ESP_RST_PANIC:    name = "PANIC (exception / assert)"; break;
      case ESP_RST_INT_WDT:  name = "INTERRUPT WATCHDOG"; break;
      case ESP_RST_TASK_WDT: name = "TASK WATCHDOG"; break;
      case ESP_RST_WDT:      name = "other watchdog"; break;
      case ESP_RST_DEEPSLEEP:name = "deep sleep wake"; break;
      case ESP_RST_BROWNOUT: name = "BROWNOUT (supply dipped)"; break;
      case ESP_RST_SDIO:     name = "SDIO"; break;
      default: break;
    }
    const bool unexpected = (why == ESP_RST_PANIC || why == ESP_RST_INT_WDT ||
                             why == ESP_RST_TASK_WDT || why == ESP_RST_WDT ||
                             why == ESP_RST_BROWNOUT);
    if (unexpected) {
      ESP_LOGE("Boot", "*** UNEXPECTED RESET: %s (reason %d) ***", name, (int)why);
    } else {
      ESP_LOGI("Boot", "Reset reason: %s (%d)", name, (int)why);
    }
  }

  configManager.begin();
  // EQIVA: the store loads before the controller starts, so the very first
  // hardware action can already use a stored credential. begin() also brings up
  // the NimBLE host and subscribes to hardware actions.
  eqivaStore.begin();
  eqivaController = std::make_unique<EqivaController>(eqivaStore);
  eqivaController->begin();
  hardwareManager = std::make_unique<HardwareManager>(configManager.getConfig<espConfig::actions_config_t>());
  lockManager = std::make_unique<LockManager>(configManager.getConfig<espConfig::misc_config_t>(), configManager.getConfig<espConfig::actions_config_t>());
  lockManager->setEqivaController(eqivaController.get());
  mqttManager = std::make_unique<MqttManager>(configManager, *lockManager);
  // The MQTT bridge answers a reconnecting broker with the position the lock layer
  // verified, which is the only position this board has evidence for.
  mqttManager->setEqivaController(eqivaController.get());
  homekitLock = std::make_unique<HomeKitLock>(lambda, *lockManager, configManager, readerDataManager);
  espConfig::misc_config_t miscConfig = configManager.getConfig<espConfig::misc_config_t>();
  static const char* TAG = "Main";
  if(miscConfig.nfcPinsPreset != PIN_UNSET){
    ESP_LOGI(TAG, "NFC GPIO pins preset: %s", nfcGpioPinsPresets[miscConfig.nfcPinsPreset].name.c_str());
    ESP_LOGI(TAG, "NFC preset pins: %d, %d, %d, %d", nfcGpioPinsPresets[miscConfig.nfcPinsPreset].gpioPins[0], nfcGpioPinsPresets[miscConfig.nfcPinsPreset].gpioPins[1], nfcGpioPinsPresets[miscConfig.nfcPinsPreset].gpioPins[2], nfcGpioPinsPresets[miscConfig.nfcPinsPreset].gpioPins[3]);
  } else {
    ESP_LOGI(TAG, "NFC GPIO pins preset: Custom");
    ESP_LOGI(TAG, "NFC Custom GPIO pins: %d, %d, %d, %d", miscConfig.nfcGpioPins[0], miscConfig.nfcGpioPins[1], miscConfig.nfcGpioPins[2], miscConfig.nfcGpioPins[3]);
  }
  // Resolve the pins once. NfcManager is handed the preset array when one is
  // selected, so logging miscConfig.nfcGpioPins here would report SDA/SCL that
  // the reader is not actually using.
  const std::array<uint8_t, 4> &activeNfcPins =
      miscConfig.nfcPinsPreset == PIN_UNSET ? miscConfig.nfcGpioPins
                                            : nfcGpioPinsPresets[miscConfig.nfcPinsPreset].gpioPins;
  const char *readerName = miscConfig.nfcReaderType == 0   ? "PN532 (SPI)"
                           : miscConfig.nfcReaderType == 1 ? "PN7160"
                           : miscConfig.nfcReaderType == 2 ? "ST25R3916 (I2C)"
                           : miscConfig.nfcReaderType == 3 ? "none"
                                                           : "UNKNOWN";
  ESP_LOGI(TAG, "NFC reader type: %s (%u)", readerName, miscConfig.nfcReaderType);
  if (miscConfig.nfcReaderType == 1) {
    ESP_LOGI(TAG, "NFC IRQ pin: %d, VEN pin: %d", miscConfig.nfcIrqPin, miscConfig.nfcVenPin);
  } else if (miscConfig.nfcReaderType == 2) {
    ESP_LOGI(TAG, "NFC I2C pins: SDA=%d, SCL=%d", activeNfcPins[0], activeNfcPins[1]);
  }
  readerDataManager.begin();

  nfcManager = std::make_unique<NfcManager>(readerDataManager,
                              activeNfcPins,
                              miscConfig.nfcReaderType,
                              miscConfig.nfcIrqPin,
                              miscConfig.nfcVenPin,
                              miscConfig.hkAuthPrecomputeEnabled,
                              miscConfig.nfcFastPollingEnabled);
  nfcManager->begin();

  webServerManager.setNfcManager(nfcManager.get());
  webServerManager.setMqttManager(mqttManager.get());
  webServerManager.setEqivaController(eqivaController.get());
  hardwareManager->begin();
  homekitLock->begin();
  lockManager->begin();
  pollHS = true;
}
/**
 * @brief Run the main application loop: service HomeSpan events and yield to the RTOS.
*
 * Polls HomeSpan to process HomeKit and internal events, then delays 50 ms to allow other
 * FreeRTOS tasks to run.
 */

void loop() {
  if(pollHS)
    homeSpan.poll();
  vTaskDelay(pdMS_TO_TICKS(50));
}
