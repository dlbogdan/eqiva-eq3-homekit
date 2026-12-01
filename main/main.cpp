#include <cstdint>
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

// Bench diagnostic: reports client joins and leaves on the setup access point.
// The Wi-Fi driver does not log association failures at INFO level, and the
// owner's phone listed the network but could not join it, so the join/leave
// events and their reason codes are the evidence needed. Remove together with
// report_setup_ap once the captive portal is verified end to end.
static void setup_ap_event_handler(void *arg, esp_event_base_t base, int32_t id, void *event_data)
{
  if (base != WIFI_EVENT) {
    return;
  }
  if (id == WIFI_EVENT_AP_STACONNECTED) {
    const wifi_event_ap_staconnected_t *joined =
        static_cast<const wifi_event_ap_staconnected_t *>(event_data);
    ESP_LOGI("ApDiag", "client joined ap: %02x:%02x:%02x:%02x:%02x:%02x aid=%u",
             joined->mac[0], joined->mac[1], joined->mac[2], joined->mac[3],
             joined->mac[4], joined->mac[5], (unsigned)joined->aid);
  } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
    const wifi_event_ap_stadisconnected_t *left =
        static_cast<const wifi_event_ap_stadisconnected_t *>(event_data);
    ESP_LOGI("ApDiag", "client left ap: %02x:%02x:%02x:%02x:%02x:%02x reason=%d",
             left->mac[0], left->mac[1], left->mac[2], left->mac[3], left->mac[4],
             left->mac[5], (int)left->reason);
  }
}

// Bench diagnostic, not a feature. The setup access point reported success on
// two ESP32-S3 boards while neither a phone nor a Mac ever listed the SSID, so
// the board now reports its own view of the access point: the channel it is on
// and whether its own beacon comes back through a passive scan. That
// distinguishes "the access point is not on air" from "it is on air and the
// receiver is not showing it", which is the question the phone cannot answer
// alone. Remove once the bench has settled the AP question.
static void report_setup_ap(const char *ssid, const char *password)
{
  uint8_t primary = 0;
  wifi_second_chan_t second = WIFI_SECOND_CHAN_NONE;
  if (esp_wifi_get_channel(&primary, &second) == ESP_OK) {
    ESP_LOGI("ApDiag", "ap channel=%u second=%d", (unsigned)primary, (int)second);
  } else {
    ESP_LOGW("ApDiag", "could not read ap channel");
  }

  wifi_config_t cfg = {};
  if (esp_wifi_get_config(WIFI_IF_AP, &cfg) == ESP_OK) {
    ESP_LOGI("ApDiag", "ap ssid=%s authmode=%d beacon=%u dtim=%u hidden=%d max_conn=%d pmf=%d/%d",
             (const char *)cfg.ap.ssid, (int)cfg.ap.authmode,
             (unsigned)cfg.ap.beacon_interval, (unsigned)cfg.ap.dtim_period,
             (int)cfg.ap.ssid_hidden, (int)cfg.ap.max_connection,
             (int)cfg.ap.pmf_cfg.capable, (int)cfg.ap.pmf_cfg.required);
  } else {
    ESP_LOGW("ApDiag", "could not read ap config");
  }
  ESP_LOGI("ApDiag", "ap password length=%u (never logged itself)",
           (unsigned)strlen(password));
  uint8_t proto = 0;
  if (esp_wifi_get_protocol(WIFI_IF_AP, &proto) == ESP_OK) {
    // 1=11b 2=11g 4=11n
    ESP_LOGI("ApDiag", "ap protocol bitmap=%u", (unsigned)proto);
  }

  // Passive scan, all channels, hidden networks included.
  const int16_t found = WiFi.scanNetworks(false, true, true);
  ESP_LOGI("ApDiag", "passive scan found %d networks", (int)found);
  bool self_visible = false;
  for (int16_t i = 0; i < found && i < 30; ++i) {
    const String name = WiFi.SSID(i);
    ESP_LOGI("ApDiag", "saw %-20s ch=%2u rssi=%4d auth=%d", name.c_str(),
             (unsigned)WiFi.channel(i), (int)WiFi.RSSI(i), (int)WiFi.encryptionType(i));
    if (name == ssid) {
      self_visible = true;
    }
  }
  if (self_visible) {
    ESP_LOGI("ApDiag", "own beacon received by the station interface: %s is on air", ssid);
  } else {
    // Carries no information: the driver leaves the chip's own BSS out of scan
    // results, and a station on the same chip cannot associate with its own
    // soft-AP. Kept only as a cross-check that the receiver is working.
    ESP_LOGI("ApDiag", "own ssid not in scan results (expected): %s", ssid);
  }
  WiFi.scanDelete();
}

static void start_captive_portal(void)
{
    dhcp_set_captiveportal_url();

    dns_server_config_t dns_config = DNS_SERVER_CONFIG_SINGLE("*", "WIFI_AP_DEF");
    dns_server = start_dns_server(&dns_config);
    ESP_LOGI("Main", "DNS server started for captive portal");
}

std::function<void(int)> lambda = [](int status) {
  if (status == 1) {
    char identifier[18];
    sprintf(identifier, "%.2s%.2s%.2s%.2s%.2s%.2s", HAPClient::accessory.ID, HAPClient::accessory.ID + 3, HAPClient::accessory.ID + 6, HAPClient::accessory.ID + 9, HAPClient::accessory.ID + 12, HAPClient::accessory.ID + 15);
    mqttManager->begin(std::string(identifier));
    webServerManager.begin(); 
  } else if (status == 0){
    pollHS = false;
    mqttManager->end();
    webServerManager.end();
    WiFi.mode(WIFI_AP_STA);
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_BT);
    const std::string macStr = fmt::format("HK_{:02X}{:02X}{:02X}{:02X}", mac[2], mac[3], mac[4], mac[5]);
    auto misc = configManager.getConfig<espConfig::misc_config_t>();
    // Deliberately the same call HomeSpan itself uses for its captive portal:
    // WPA2-PSK, HT20, driver-chosen channel. The previous explicit form
    // (channel 11, WPA2/WPA3-transitional, 40 MHz) was visible to a phone but
    // the phone could not authenticate, and the board's own scan showed the
    // UniFi network at -56 dBm on the very same channel.
    if (!WiFi.softAP(macStr.c_str(), misc.accessPointPassword.c_str())) {
      ESP_LOGE("Main", "Could not start setup access point %s", macStr.c_str());
      return;
    }
    // Force HT20. Arduino leaves 802.11n enabled, which puts the soft-AP in a
    // 40 MHz BSS in 2.4 GHz; every measurement here showed the ESP32's own
    // beacon on a 40 MHz BSS overlapping a UniFi network at -57 dBm.
    const esp_err_t proto = esp_wifi_set_protocol(WIFI_IF_AP, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G);
    if (proto != ESP_OK) {
      ESP_LOGW("Main", "could not force ht20 on the setup ap: %s", esp_err_to_name(proto));
    }
    static bool ap_events_registered = false;
    if (!ap_events_registered) {
      ap_events_registered = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                        &setup_ap_event_handler, nullptr) == ESP_OK;
    }
    start_captive_portal();
    ESP_LOGI("Main", "Setup access point %s at %s", macStr.c_str(), WiFi.softAPIP().toString().c_str());
    webServerManager.begin();
    report_setup_ap(macStr.c_str(), misc.accessPointPassword.c_str());
    while(true){
      vTaskDelay(pdMS_TO_TICKS(100));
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
  mqttManager = std::make_unique<MqttManager>(configManager);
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
