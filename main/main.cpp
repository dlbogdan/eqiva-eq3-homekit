#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <memory>
#include <vector>
// Keep Arduino startup from releasing the controller memory used by EQIVA's IDF NimBLE host.
#include "esp32-hal-alloc-ble-mem.h"
#include "ConsoleLogSinker.h"
#include "HomeSpan.h"
#include "config.hpp"
#include <esp_event.h>
#include <esp_wifi.h>
#include <esp_heap_caps.h>
#include <esp_netif.h>
#include <esp_ota_ops.h>
#include <esp_timer.h>
#include <nvs.h>
#include "dns_server.h"
#include "HomeKitLock.hpp"
#include "LockManager.hpp"
#include "NfcManager.hpp"
#include "ConfigManager.hpp"
#include "ReaderDataManager.hpp"
#include "HardwareManager.hpp"
#include "MqttManager.hpp"
#include "MemReport.hpp"
#include "WebServerManager.hpp"
#include <functional>
#include <sodium/crypto_sign.h>
#include <sodium/crypto_box.h>
#include "HAP.h"
#include "loggable.hpp"
#include "loggable_espidf.hpp"
#include "WebSocketLogSinker.h"
#include "LoggingControl.hpp"
#include "lwip/inet.h"
#include "nvs_flash.h"
#include "EqivaController.hpp"
#include "EqivaStore.hpp"
#include "ResetReason.hpp"
#include "panic_box/PanicBox.h"
#include "SetupAp.hpp"
#include "WifiLossRecovery.hpp"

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

namespace {
std::shared_ptr<loggable::WebSocketLogSinker> ws_log_sinker;
loggable::SinkConfig ws_log_sinker_cfg{};
bool ws_log_sink_attached = false;
bool ws_log_sink_suspended = false;
}  // namespace

namespace logging_control {

void startWsLogSink() noexcept {
  if (!ws_log_sinker || ws_log_sink_attached) {
    return;
  }
  if (loggable::Sinker::instance().add_sinker(ws_log_sinker, ws_log_sinker_cfg)) {
    ws_log_sink_attached = true;
  }
}

bool suspendWsLogSink() noexcept {
  if (!ws_log_sinker || !ws_log_sink_attached || ws_log_sink_suspended) {
    return true;
  }
  loggable::Sinker::instance().remove_sinker(ws_log_sinker);
  ws_log_sink_suspended = true;
  return true;
}

bool resumeWsLogSink() noexcept {
  if (!ws_log_sink_suspended) {
    return true;
  }
  if (!ws_log_sinker) {
    ws_log_sink_suspended = false;
    return true;
  }
  if (!loggable::Sinker::instance().add_sinker(ws_log_sinker, ws_log_sinker_cfg)) {
    return false;
  }
  ws_log_sink_attached = true;
  ws_log_sink_suspended = false;
  return true;
}

}  // namespace logging_control

bool pollHS = false;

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

// ============================================================================
// Wi-Fi-loss self-recovery
//
// A board mounted in a sealed enclosure cannot be reached when its uplink goes
// away, so both falling into the captive-portal state and climbing back out of it
// have to happen without anyone touching the hardware. The two decisions - when to
// raise the portal, and when a portal the watchdog raised may reboot the board -
// live in main/include/WifiLossRecovery.hpp so the host suite can check them
// (test/host/src/tests.cpp: testWifiLossRecovery). What is here is the state those
// decisions read and the actions they ask for.
//
// Behaviour contract ported from HomeKey-ESP32 `b5711da` + `1bf83a5` through
// `patch-recover-from-wifi-loss.md`. Its §2 rules are carried over; the one place
// this fork differs is that the idle reboot applies **only** to a portal the
// watchdog raised, never to one a person asked for - this tree deleted four clocks
// that closed setup networks under people on 2026-12-03 (see the comment on
// `apTeardownRunning`), and `end_setup_ap()`'s one trigger is still the browser's
// `POST /setup/finish`.
// ============================================================================

/// The station has an address. Set by `ARDUINO_EVENT_WIFI_STA_GOT_IP`.
static std::atomic<bool> s_staUp{false};
/// When the station stopped having one; 0 while it has one. Downtime is measured
/// from here and never by counting disconnect events: HomeSpan retries the station
/// on its own backoff and every attempt drops it, so a counter eventually trips on
/// blips that have already recovered.
static std::atomic<uint32_t> s_staDownSince{0};
/// A setup access point is up in this boot, whoever asked for it. Set **before**
/// anything is torn down: HomeSpan stops the station on the way into its own AP
/// path, and that deliberate drop must not read as an uplink failure to the very
/// watchdog that asked for this portal.
static std::atomic<bool> s_portalUp{false};
/// This portal was raised by the watchdog rather than asked for. Only such a portal
/// is ever closed by a clock.
static std::atomic<bool> s_recoveryPortal{false};
/// When the portal became reachable; the idle window counts from here.
static std::atomic<uint32_t> s_portalUpSince{0};
/// "Nothing to retry" is logged once per outage, not once per 50 ms tick.
static bool s_missingCredsLogged{false};
/// The portal watchdog's reboot request is armed and its teardown is in flight.
/// `wifi_loss::decideExit()` is a pure function of the present moment, so once the
/// portal has been up and idle long enough it answers `Reboot` again on every one of
/// the ticks that follow - and the restart itself waits behind
/// `AP_TEARDOWN_FLUSH_MS`. Measured on the classic bench board 2026-12-09: 37
/// identical WARN lines and 37 open/set/commit cycles of the reboot marker's NVS key
/// in the 2.018 s between the decision and `rst:0xc`. One-shot, the same shape as
/// `s_missingCredsLogged`; cleared when a pass stops pointing at a reboot, or when the
/// teardown could not be scheduled, so a heap blip at that moment is retried later
/// instead of leaving the portal open for the rest of the boot.
static std::atomic<bool> s_portalRebootAsked{false};

static inline uint32_t now_ms(void)
{
  return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

/**
 * @brief Whether HomeSpan has credentials worth rebooting for.
 *
 * HomeSpan keeps them in the `WIFIDATA` blob of the `WIFI` NVS namespace with the
 * SSID first, so an empty first byte means a board that was never given a network.
 * Retrying those is the entire point of the portal's reboot; without them a reboot
 * buys nothing and the board cycles forever.
 */
static bool stored_credentials_present(void)
{
  nvs_handle_t handle;
  if (nvs_open("WIFI", NVS_READONLY, &handle) != ESP_OK) {
    return false;
  }
  size_t len = 0;
  bool present = false;
  if (nvs_get_blob(handle, "WIFIDATA", nullptr, &len) == ESP_OK && len > 0) {
    std::vector<uint8_t> blob(len);
    if (nvs_get_blob(handle, "WIFIDATA", blob.data(), &len) == ESP_OK) {
      present = blob[0] != 0;
    }
  }
  nvs_close(handle);
  return present;
}

/**
 * @brief One-shot NVS marker saying the portal watchdog restarted this board.
 *
 * `esp_restart()` is otherwise indistinguishable, after the fact, from a reboot
 * asked for by the web UI or by an OTA - and `esp_reset_reason()` says only
 * "software restart". Set before the reboot, cleared once the link is back, and
 * only ever written when it is not already on record.
 */
static bool portal_watchdog_flagged(void)
{
  nvs_handle_t handle;
  if (nvs_open("SAVED_DATA", NVS_READONLY, &handle) != ESP_OK) {
    return false;
  }
  uint8_t flagged = 0;
  const esp_err_t err = nvs_get_u8(handle, "APREBOOT", &flagged);
  nvs_close(handle);
  return err == ESP_OK && flagged != 0;
}

static void portal_watchdog_flag_set(void)
{
  nvs_handle_t handle;
  if (nvs_open("SAVED_DATA", NVS_READWRITE, &handle) != ESP_OK) {
    // Worth nothing next boot, but worth saying now: without it the restart that
    // follows is indistinguishable from a crash.
    ESP_LOGE("Main", "Could not record the portal reboot in NVS; the next boot will not know why it restarted.");
    return;
  }
  nvs_set_u8(handle, "APREBOOT", 1);
  nvs_commit(handle);
  nvs_close(handle);
}

static void portal_watchdog_flag_clear(void)
{
  nvs_handle_t handle;
  if (nvs_open("SAVED_DATA", NVS_READWRITE, &handle) != ESP_OK) {
    return;
  }
  nvs_erase_key(handle, "APREBOOT");
  nvs_commit(handle);
  nvs_close(handle);
}

/**
 * @brief Make the access point hand itself out as the DNS server in its lease.
 *
 * Without this a phone joins `HK_…`, gets an address, and resolves nothing: the
 * captive page is reached by name (`captive.apple.com` among others), and the fork's
 * redirect responder only answers queries that reach it. Two parts are needed and
 * both are on purpose: the DHCP option flag alone hands out an **empty** resolver
 * list, because the address in the lease comes from the interface's DNS info, which
 * defaults to nothing.
 *
 * The option is set with the access point's DHCP server stopped and restarted after,
 * because that is what the stack requires: `esp_netif_dhcps_option()` answers a set
 * on a running server with `ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED`. Every result is
 * logged, because the failure this is here to prevent - a portal that exists and a
 * lease no phone can use - is otherwise only visible on a phone.
 *
 * Worth knowing before reading the log: this call runs its work on the netif's IPC
 * task, and `ipc0` is the task the fork's own stack floor check has caught at 312 B
 * of margin (main.cpp's comment on `ap_off_task`, 2026-12-06). It is a shallow call
 * and the same task carries the ARP/DHCP work of bringing the access point up at
 * all, but the margin is measured, not assumed: the `task ipc0` line in the stack
 * floor warning is the thing to watch on the first run.
 */
static void offer_ap_as_resolver(void)
{
  esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
  if (!netif) {
    ESP_LOGE("Main", "No access-point interface to hand out as the DNS server");
    return;
  }

  esp_netif_ip_info_t ip{};
  if (esp_netif_get_ip_info(netif, &ip) != ESP_OK || ip.ip.addr == 0) {
    ESP_LOGE("Main", "The access point has no address to offer as the DNS server");
    return;
  }

  uint8_t offered = 0;
  const esp_err_t readErr = esp_netif_dhcps_option(netif, ESP_NETIF_OP_GET,
                                                   ESP_NETIF_DOMAIN_NAME_SERVER, &offered, sizeof(offered));
  // Numbers, not esp_err_to_name(): `CONFIG_ESP_ERR_TO_NAME_LOOKUP=n` in
  // sdkconfig.defaults (a size cut on both bench targets) makes that function answer
  // "UNKNOWN ERROR" for every code, ESP_OK included. Measured on the classic bench
  // board, 2026-12-09, where the first run of this line read
  // `was offering a DNS server: 0 (UNKNOWN ERROR)`. 0 is ESP_OK.
  ESP_LOGW("Main", "Access point was offering a DNS server: %u (read %d)",
           static_cast<unsigned>(offered), static_cast<int>(readErr));

  const esp_err_t stopErr = esp_netif_dhcps_stop(netif);
  uint8_t offerDns = 1;
  const esp_err_t setErr = esp_netif_dhcps_option(netif, ESP_NETIF_OP_SET,
                                                  ESP_NETIF_DOMAIN_NAME_SERVER, &offerDns, sizeof(offerDns));
  esp_netif_dns_info_t apAsDns{};
  apAsDns.ip.type = ESP_IPADDR_TYPE_V4;
  apAsDns.ip.u_addr.ip4 = ip.ip;
  const esp_err_t dnsErr = esp_netif_set_dns_info(netif, ESP_NETIF_DNS_MAIN, &apAsDns);
  const esp_err_t startErr = esp_netif_dhcps_start(netif);

  uint8_t nowOffered = 0;
  esp_netif_dhcps_option(netif, ESP_NETIF_OP_GET, ESP_NETIF_DOMAIN_NAME_SERVER, &nowOffered, sizeof(nowOffered));
  esp_netif_dns_info_t readBack{};
  esp_netif_get_dns_info(netif, ESP_NETIF_DNS_MAIN, &readBack);
  char readBackIp[16] = "0.0.0.0";
  // esp_ip4_addr_t and lwIP's ip4_addr_t are the same single u32; esp_netif hands
  // out the former and lwIP's printer wants the latter.
  ip4addr_ntoa_r(reinterpret_cast<const ip4_addr_t *>(&readBack.ip.u_addr.ip4), readBackIp, sizeof(readBackIp));
  // Numbers again (see above): what matters is the read-back - `offered=1` with the
  // access point's own address in `resolver=` is a lease a phone can use by name. The
  // four call results are printed as evidence, because `dhcps_stop`/`dhcps_start` can
  // each legitimately report an "already" code and the read-back is the verdict.
  ESP_LOGW("Main", "Access point now offers itself as the DNS server: offered=%u resolver=%s (stop %d, option %d, dns info %d, start %d)%s",
           static_cast<unsigned>(nowOffered), readBackIp,
           static_cast<int>(stopErr), static_cast<int>(setErr), static_cast<int>(dnsErr),
           static_cast<int>(startErr),
           nowOffered == 1 ? "" : " - the lease names no resolver: the portal will not resolve");
}

static void start_captive_portal(void)
{
    // The access point is back, so a later teardown can be scheduled again.
    apTeardownRunning.store(false);
    // DHCP option 114 advertises an HTTPS captive-portal API, not an HTML page.
    // Use the existing DNS and HTTP probe redirect for this HTTP-only portal.

    // Started once per boot. The handle is never freed - stopping the responder is
    // what wedged a board silent on 2026-12-06 (see ap_off_task) - so a second call
    // here would leak a task and a socket and leave two responders on port 53.
    if (dns_server != NULL) {
        ESP_LOGW("Main", "Captive-portal DNS responder is already running; not starting it twice");
        return;
    }

    // The lease has to name this access point as the resolver, or nothing that
    // follows this line is reachable by name. See offer_ap_as_resolver().
    offer_ap_as_resolver();

    dns_server_config_t dns_config = DNS_SERVER_CONFIG_SINGLE("*", "WIFI_AP_DEF");
    dns_server = start_dns_server(&dns_config);
    if (dns_server == NULL) {
        ESP_LOGE("Main", "Captive-portal DNS responder did not start; the portal will not resolve");
    }
    ESP_LOGW("Main", "DNS server started for captive portal");
}

/**
 * @brief Cap Wi-Fi transmit power on the setup AP path when the hardware quirk
 *        setting is enabled.
 *
 * First-generation Unexpected Maker S3 boards are unstable above ~14 dBm, and
 * the classic board stopped transmitting under sustained transfers at 15 dBm and
 * above. The station path applies the same setting in HomeKitLock.cpp's
 * setWifiBegin hook; this keeps the setup access point on the same limit when no
 * station credentials are stored or the Wi-Fi-loss watchdog has raised the
 * portal.
 */
static void apply_wifi_tx_power_limit(bool enabled, uint8_t dbm)
{
  if (!enabled) {
    ESP_LOGI("Main", "Wi-Fi transmit power limit disabled");
    return;
  }
  const uint8_t effectiveDbm = dbm == 14 ? 14 : 11;
  const esp_err_t err = esp_wifi_set_max_tx_power(static_cast<int8_t>(effectiveDbm * 4));
  if (err != ESP_OK) {
    ESP_LOGW("Main", "Could not apply the %u dBm Wi-Fi transmit power limit: %s",
             unsigned(effectiveDbm), esp_err_to_name(err));
  } else {
    ESP_LOGI("Main", "Wi-Fi transmit power limit applied: %u dBm", unsigned(effectiveDbm));
  }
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
        penalty += std::max(1, 100 + static_cast<int>(WiFi.RSSI(i)));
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
  // 8,192 bytes for three delayed log lines. The mark is what justifies the next
  // number: this task and `ap_off` are 16 KiB of internal RAM spent on logging
  // and a teardown, and they are created while the setup AP is up - the one
  // moment the board is also running a portal, a DNS server and a web server.
  memdiag::reportOwnStackMark("ap_watch");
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
bool end_setup_ap(const char *reason)
{
  wifi_mode_t mode = WIFI_MODE_NULL;
  if (esp_wifi_get_mode(&mode) != ESP_OK || (mode != WIFI_MODE_AP && mode != WIFI_MODE_APSTA)) {
    return false;  // no setup access point up, so nothing to end
  }
  if (apTeardownRunning.exchange(true)) {
    return true;   // already tearing down; several events ask, and the first one wins
  }
  ESP_LOGI("Main", "Ending the setup access point: %s", reason);
  // 4 KB: this task now only waits, prints one line and restarts the chip, so it asks
  // the heap for half of what it used to at the moment the heap is smallest. It is not
  // smaller than nothing: the work here once overflowed the 4 KB `hs_cmd` stack on
  // 2026-12-02, and the size was 8 KB until 2026-12-06, when 8 KB turned out to be the
  // failure rather than the fix - on the classic ESP32 bench board (PICO-D4, no PSRAM)
  // `xTaskCreate` failed right after the AP/STA hand-off, the setup access point stayed
  // up and the portal sat at "restarting on your network". The high-water mark of the
  // version that did all the teardown work in place was 2,996 B used of 8,192; this one
  // does strictly less, and `reportOwnStackMark` below says how much less. What was
  // actually available is in the failure line.
  if (xTaskCreate(ap_off_task, "ap_off", 4096, nullptr, 2, nullptr) != pdPASS) {
    apTeardownRunning.store(false);
    ESP_LOGE("Main", "Could not schedule the setup access point teardown: internal heap %lu B free, largest block %lu B",
             static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             static_cast<unsigned long>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
    return false;   // nothing is in flight, so the caller is allowed to ask again
  }
  return true;
}

/**
 * @brief Restart the board: the setup access point ends with the chip.
 *
 * One pass, started only by end_setup_ap(). Nothing in here decides whether the access
 * point should still be up: that question was answered by the event that got here.
 *
 * It does one thing now, and it used to do three. Measured on the bench on 2026-12-06,
 * classic ESP32 bench board (PICO-D4, no PSRAM), during a real portal onboarding:
 *
 *   16:35:11 [123941] Ending the setup access point: the browser reached the ... page
 *   16:35:13 [125939] dns_server stack: 4400 B of its stack still unused   <- last line
 *
 * The task woke at 125,941 ms, one millisecond after that DNS line, and the board then
 * printed nothing for the remaining 4 minutes 28 seconds of the capture: not the
 * "Captive-portal DNS server stopped" line this function used to print first, not a
 * panic, not a backtrace. The access point went on beaconing - the phone stayed
 * attached to it - and the web server answered requests with an empty body, which is
 * the shape of the report "it does not stop the self AP, I am stuck at restarting on
 * your network".
 *
 * The first thing the task did was `stop_dns_server()`, which is `vTaskDelete(handle->task)`
 * followed by `free(handle)` (components/dns_server/dns_server.c:304) on a task that at
 * that instant was blocked in `recvfrom` on a captive-portal socket. Deleting a task that
 * owns a blocked lwIP socket and freeing the handle it dereferences in its loop is how a
 * board ends up alive, mute and unreachable without a word of blame in the log. Which
 * exact lock it wedged is marked as inferred: a silent hang prints no evidence, and the
 * capture shows only that the silence begins at that call.
 *
 * A second way the same line of work fails on this board, measured on 2026-12-06 at
 * 16:47:13 of a quiet idle board: `task ipc0 has 312 B of stack left, under the 1024 B
 * floor: the next deeper call path corrupts memory rather than failing` - the fork's own
 * stack floor check (WebServerManager.cpp) reading the IPC task, which is where
 * `WiFi.softAPdisconnect()` and `WiFi.mode()` do their work. So the mode change this task
 * used to make runs on a task that is already 312 B from the end of its stack. Which of
 * the two paths (the deleted socket task, or the deeper call on ipc0) produced the silence
 * is inferred, not shown: a hang that kills the log prints no verdict. Both are gone.
 *
 * Stopping the redirect server and re-picking the Wi-Fi mode are therefore both out: the
 * restart below takes the access point, the DNS server, the socket and this task with it,
 * in one instruction, on a board that had 11-26 KB of internal heap free at the moment the
 * old version needed several KB of it. What decides the next boot's network is the saved
 * credentials, not this function: they were written at 16:35:08 (`MISCDATA successfully
 * saved`) before this ran, and `start_setup_ap()` is only reached while the station is
 * down (main.cpp, the Wi-Fi callback).
 */
static void ap_off_task(void *)
{
  vTaskDelay(pdMS_TO_TICKS(AP_TEARDOWN_FLUSH_MS));

  // `WiFi.localIP()` is 0.0.0.0 in exactly the case this path exists for - the watchdog
  // rebooting a board that has no station address - and that path printed
  // "Restarting; the board will be at 0.0.0.0" on the bench 2026-12-09: a promise that
  // never resolves, at the one moment the person reading it needs a usable address. Name
  // the address the board actually has instead.
  const IPAddress station = WiFi.localIP();
  if (station[0] == 0 && station[1] == 0 && station[2] == 0 && station[3] == 0) {
    ESP_LOGI("Main", "Restarting; if the uplink is still down the board will answer on http://%s",
             WiFi.softAPIP().toString().c_str());
  } else {
    ESP_LOGI("Main", "Restarting; the board will be at %s", station.toString().c_str());
  }
  memdiag::reportOwnStackMark("ap_off");
  apTeardownRunning.store(false);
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
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_BT);
  const std::string macStr = fmt::format("HK_{:02X}{:02X}{:02X}{:02X}", mac[2], mac[3], mac[4], mac[5]);
  auto misc = configManager.snapshot<espConfig::misc_config_t>();
  // Channel chosen by listening, WPA2, HT20: see pick_setup_ap_channel().
  const uint8_t apChannel = pick_setup_ap_channel();
  // scanNetworks enables STA. Keep an existing LAN connection, otherwise let
  // WiFi.begin() enable STA when the user actually submits credentials.
  if (!WiFi.isConnected()) {
    WiFi.mode(WIFI_AP);
  }
  if (!WiFi.softAP(macStr.c_str(), misc.accessPointPassword.c_str(), apChannel, false, 4)) {
    // The normal station services were already stopped above. Restoring them
    // here would race the half-configured Wi-Fi mode and leave pollHS false,
    // so restart into a known-good boot instead of leaving the board mute.
    ESP_LOGE("Main", "Could not start setup access point %s; restarting to recover", macStr.c_str());
    apStartInProgress.store(false);
    s_portalUp.store(false);
    s_recoveryPortal.store(false);
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    vTaskDelete(nullptr);
    return;
  }
  // Limit channel width without disabling 802.11n for portal clients.
  const esp_err_t bandwidth = esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
  if (bandwidth != ESP_OK) {
    ESP_LOGW("Main", "Could not set setup AP bandwidth: %s", esp_err_to_name(bandwidth));
  }
  apply_wifi_tx_power_limit(misc.wifiTxPowerLimitEnabled, misc.wifiTxPowerDbm);
  start_captive_portal();
  ESP_LOGI("Main", "Setup access point %s at %s", macStr.c_str(), WiFi.softAPIP().toString().c_str());
  log_setup_ap_state("at start");
  if (xTaskCreate(ap_state_watchdog, "ap_watch", 8192, nullptr, 2, nullptr) != pdPASS) {
    ESP_LOGW("Main", "Could not start the access point state watchdog");
  }
  webServerManager.begin();
  apStartInProgress.store(false);
  // The idle window counts from here, not from the top of this function: nothing
  // could reach the portal before the web server was listening on it, and an idle
  // timer that starts before the portal exists is how a board reboots out of a
  // portal nobody ever saw.
  s_portalUpSince.store(now_ms());
  if (s_recoveryPortal.load()) {
    // Warning level deliberately: the field log level is read from NVS at boot and
    // this is the one line that says why the lock stopped answering HomeKit.
    if (misc.apPortalTimeoutSeconds == 0 || !stored_credentials_present()) {
      ESP_LOGW("Main", "Captive portal started as %s; it stays open until the device is reset.",
               macStr.c_str());
    } else {
      ESP_LOGW("Main", "Captive portal started as %s; rebooting back to credential retries after %u s idle.",
               macStr.c_str(), static_cast<unsigned>(misc.apPortalTimeoutSeconds));
    }
  }
  // This stack has a history: main.cpp's comment above records the hs_cmd overflow
  // that happened when this work ran on 4 KiB. 8,192 is the answer to that, and the
  // mark says whether 8,192 is also too much.
  memdiag::reportOwnStackMark("ap_start");
  vTaskDelete(nullptr);
}

/**
 * @brief Ask for the setup access point, on a stack that can carry it.
 *
 * One path for both reasons it comes up: HomeSpan's own AP-started callback (a
 * boot with no stored credentials, or **Misc -> Start AP** in the UI) and the
 * Wi-Fi-loss watchdog. Neither of them does the work inline. HomeSpan calls its
 * callback from its poll task, from the 4 kB `hs_cmd` task that `/start_config_ap`
 * spawns, or from `setup()` while `begin()` is still running, and this work is a
 * channel scan, a soft-AP bring-up, a DNS responder, a DHCP option dance and a full
 * web server restart: `hs_cmd`'s 4 kB overflowed doing it (BENCH, 2026-12-02). So
 * this only sets the state the portal itself reports and hands the work to its own
 * 8 KiB task. Nothing here ever parks waiting for the portal to end - the tick in
 * `loop()` decides that, and blocking here would block whichever context asked.
 */
static void request_setup_ap(const char *reason, const bool raisedByWatchdog)
{
  // Announce the portal before tearing anything down. HomeSpan stops the station on
  // the way into its AP path, and that deliberate drop must not read as an uplink
  // failure - on the recovery path it would be the watchdog reporting its own doing.
  //
  // The exchange is also the guard against a second entry: a portal that is already
  // up in this boot is not raised again, because `start_setup_ap()` stops the web
  // server it is serving and starts another one, which cuts off whoever is sitting
  // in it. A failed attempt clears the flag (see start_setup_ap), so this does not
  // retire the feature for the boot.
  if (s_portalUp.exchange(true)) {
    ESP_LOGW("Main", "A setup access point is already up in this boot; not raising a second one");
    return;
  }
  s_recoveryPortal.store(raisedByWatchdog);
  s_portalUpSince.store(now_ms());
  s_missingCredsLogged = false;
  s_portalRebootAsked.store(false);
  if (raisedByWatchdog) {
    ESP_LOGW("Main", "Uplink down for %lu s - %s.",
             static_cast<unsigned long>(wifi_loss::downtimeMs(s_staDownSince.load(), now_ms()) / 1000u),
             reason);
  }
  if (apStartInProgress.exchange(true)) {
    ESP_LOGW("Main", "Setup access point start already in progress");
    return;
  }
  if (xTaskCreate(start_setup_ap, "ap_start", 8192, nullptr, 2, nullptr) != pdPASS) {
    apStartInProgress.store(false);
    s_portalUp.store(false);
    s_recoveryPortal.store(false);
    ESP_LOGE("Main", "Could not start the setup access point task");
  }
}

/**
 * @brief The uplink has been down long enough: ask for the portal.
 *
 * Runs from `loop()`, once per 50 ms, and only while HomeSpan is being polled. The
 * decision itself is in wifi_loss::decide(), where the host suite can reach it.
 */
static void wifi_loss_watchdog_tick(void)
{
  const auto misc = configManager.snapshot<espConfig::misc_config_t>();
  const uint32_t now = now_ms();
  const wifi_loss::Decision decision = wifi_loss::decide({
      .featureEnabled = misc.apOnWifiLossEnabled,
      .ethernetUplink = misc.ethernetEnabled,
      .graceMs = static_cast<uint32_t>(misc.apOnWifiLossGraceSeconds) * 1000u,
      .portalUp = s_portalUp.load(),
      .portalStartInProgress = apStartInProgress.load(),
      .staDownSinceMs = s_staDownSince.load(),
      .nowMs = now,
  });
  if (decision.action != wifi_loss::Action::RaisePortal) {
    return;
  }
  request_setup_ap("the uplink stayed down", true);
}

/**
 * @brief Decide whether a watchdog-raised portal may now reboot the board.
 *
 * Runs from `loop()` while the portal is up, which is the only place the fork
 * decides when a portal ends - no timer task, no clock that can close a network
 * under someone. The reboot goes through `end_setup_ap()`, the one teardown path
 * this tree has, so the access point, the DNS responder and this task all die
 * together in the restart.
 */
static void portal_watchdog_tick(void)
{
  if (!s_portalUp.load()) {
    return;   // no portal of ours is up; the ordinary loop carries on
  }
  const auto misc = configManager.snapshot<espConfig::misc_config_t>();
  const uint32_t now = now_ms();

  // First pass over the decision, with only the facts that cost nothing to read. The
  // two questions that are not free - is the bolt moving, is there anything stored to
  // retry - answer false/true here, which is what "not consulted yet" means to
  // `decideExit`, and are filled in below only if everything else already points at a
  // reboot. This tick runs at 20 Hz on a board that has ~23 kB of internal heap free
  // with the access point up (docs/eqiva/BUILD_RECORD.md): `snapshot()` copies
  // strings and `stored_credentials_present()` opens NVS.
  wifi_loss::ExitDecision decision = wifi_loss::decideExit({
      .timeoutMs = static_cast<uint32_t>(misc.apPortalTimeoutSeconds) * 1000u,
      .raisedByWatchdog = s_recoveryPortal.load(),
      .upSinceMs = s_portalUpSince.load(),
      .nowMs = now,
      .requestIdleMs = webServerManager.requestIdleMs(),
      .clientAssociated = WiFi.softAPgetStationNum() > 0,
      .saveInProgress = webServerManager.saveInProgress(),
      .otaInProgress = webServerManager.otaInProgress(),
      .lockOutputActive = lockManager && lockManager->isActuating(),
      .boltInMotion = false,
      .storedCredentials = true,
  });

  if (decision.exit == wifi_loss::Exit::Reboot) {
    // A candidate reboot, so the two expensive facts are worth their cost now - and
    // they are answered by the same decision function, not by an if-statement next to
    // it, so the host suite that checks these guards is checking the code that runs.
    // In the normal case this is the tick that reboots; it only repeats while the
    // bolt is moving or there is nothing stored.
    const bool boltInMotion = eqivaController && eqivaController->snapshot().inMotion;
    const bool storedCredentials = stored_credentials_present();
    if (!boltInMotion && !storedCredentials) {
      // Logging it once, not once per tick: a board with nothing to retry holds the
      // portal open deliberately, and a 20 Hz line about it is not information.
      if (!s_missingCredsLogged) {
        ESP_LOGE("Main", "No stored WiFi credentials to retry - keeping the portal open instead of cycling.");
        s_missingCredsLogged = true;
      }
    }
    decision = wifi_loss::decideExit({
        .timeoutMs = static_cast<uint32_t>(misc.apPortalTimeoutSeconds) * 1000u,
        .raisedByWatchdog = s_recoveryPortal.load(),
        .upSinceMs = s_portalUpSince.load(),
        .nowMs = now,
        .requestIdleMs = webServerManager.requestIdleMs(),
        .clientAssociated = WiFi.softAPgetStationNum() > 0,
        .saveInProgress = webServerManager.saveInProgress(),
        .otaInProgress = webServerManager.otaInProgress(),
        .lockOutputActive = lockManager && lockManager->isActuating(),
        .boltInMotion = boltInMotion,
        .storedCredentials = storedCredentials,
    });
  }

  if (decision.exit == wifi_loss::Exit::Reboot) {
    // Once is enough. The restart waits behind `AP_TEARDOWN_FLUSH_MS`, and every tick
    // inside that window answers `Reboot` again: 37 of them measured on 2026-12-09,
    // each one a WARN line, an NVS open/set/commit of the marker, an NVS read of the
    // credentials and a controller snapshot. The guard cannot live in `end_setup_ap()`
    // instead: its own guard answers before its log, so it covers that function's work
    // and not this tick's.
    if (s_portalRebootAsked.exchange(true)) {
      return;
    }
    ESP_LOGW("Main", "Portal up for %lu s with no web activity (idle %lu s) - rebooting to retry stored credentials.",
             static_cast<unsigned long>((now - s_portalUpSince.load()) / 1000u),
             static_cast<unsigned long>(webServerManager.requestIdleMs() / 1000u));
    portal_watchdog_flag_set();
    if (!end_setup_ap("the portal sat idle and the stored credentials are worth retrying")) {
      // Nothing was scheduled - no access point to end, or the 4 KB teardown task did
      // not fit. Holding the latch would leave the portal open for the rest of the
      // boot, so let a later tick try again.
      s_portalRebootAsked.store(false);
    }
    return;
  }
  // This pass says the reboot is not due, so nothing is armed: a portal that someone
  // started using again, or a reboot that failed to schedule, must be decidable again.
  s_portalRebootAsked.store(false);
  if (decision.reason != nullptr && decision.reason[0] != '\0') {
    // Debug level, and only on a change of reason: "the portal has web activity in
    // it" is true on nearly every tick of a portal someone is actually using, and a
    // 20 Hz line about it would bury the one line that matters.
    static const char *lastReason = "";
    if (strcmp(lastReason, decision.reason) != 0) {
      lastReason = decision.reason;
      ESP_LOGD("Main", "Portal reboot held: %s", decision.reason);
    }
  }
}

/**
 * @brief Clear the "the watchdog rebooted me" marker once the link is back.
 *
 * One NVS write per outage at most, and only when the marker is actually on record.
 */
static void link_up_housekeeping(void)
{
  static bool checked = false;
  if (s_staUp.load() && !checked) {
    checked = true;
    if (portal_watchdog_flagged()) {
      portal_watchdog_flag_clear();
      ESP_LOGW("Main", "Uplink is back; the portal watchdog marker has been cleared.");
    }
  }
}

/**
 * @brief Keep the image this boot is running, once it has proved it serves HTTP.
 *
 * CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y arms every over-the-air update: the new
 * image starts in ESP_OTA_IMG_PENDING_VERIFY and stays there until the app says it
 * works. Nothing in this tree ever said so, so a successfully flashed image stayed
 * pending for its whole life and every reboot counted against
 * CONFIG_BOOTLOADER_APP_MAX_RETRY_COUNT (IDF's default, 10) - after which the
 * bootloader puts the previous slot back on its own, over the network, with nothing
 * to see it. On a board that crashes as often as this one (docs/eqiva/BENCH.md), a
 * fix aimed at the crashes therefore quietly uninstalls itself during them, and the
 * board ends up running firmware without the endpoint that was added to diagnose it.
 *
 * Confirmed where the web server has just started, which is the case rollback is
 * actually meant to catch: an image that boots but cannot serve anything. HomeSpan's
 * own rollback call (components/HomeSpan/upstream/src/HomeSpan.cpp) is a separate
 * path, gated on its OTA_REQUIRED marker, and is not involved.
 */
static void confirm_running_image(void)
{
  static std::atomic<bool> done{false};
  if (done.exchange(true)) {
    return;
  }
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
  if (running == nullptr || esp_ota_get_state_partition(running, &state) != ESP_OK) {
    // No otadata record for this slot: nothing is armed, so there is nothing to cancel.
    return;
  }
  if (state == ESP_OTA_IMG_PENDING_VERIFY) {
    ESP_LOGW("Main", "Cancelling the rollback armed for '%s': this image serves its web server.",
             running->label);
  }
  const esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
  if (err != ESP_OK) {
    ESP_LOGE("Main", "Could not confirm the running image (%s); a later reboot may revert to the other slot.",
             esp_err_to_name(err));
  }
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
      confirm_running_image();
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
    // HomeSpan's AP-started callback: a boot with no stored credentials, or
    // **Misc -> Start AP**. Both reasons go through the same request, which does no
    // work on this stack (see request_setup_ap) and is not a watchdog entry - so no
    // clock will ever close the access point this raises.
    request_setup_ap("HomeSpan started the access point", false);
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
  // Clients routinely reset idle/probe sockets; httpd logs each as ECONNRESET at WARN.
  // Keep it out of the WARN stream whatever the global level is.
  esp_log_level_set("httpd_txrx", ESP_LOG_ERROR);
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
  ws_log_sinker_cfg = ws_cfg;
  ws_log_sinker = std::make_shared<loggable::WebSocketLogSinker>(webServerManager);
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
  // The panic box first: snapshot whatever the previous boot left in RTC memory
  // before anything else runs (the NimBLE host comes up with eqivaStore.begin()).
  panicbox_init();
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
  // which need entirely different fixes. The same figure is served on
  // `/eqiva/status` and over `sysinfo`, because this line is gone by the time
  // anyone can read it: the WebSocket log backlog does not exist until the web
  // server has started, ~10 s after this.
  {
    const esp_reset_reason_t why = esp_reset_reason();
    if (resetReasonUnexpected(why)) {
      ESP_LOGE("Boot", "*** UNEXPECTED RESET: %s (reason %d) ***", resetReasonName(why), (int)why);
    } else {
      ESP_LOGI("Boot", "Reset reason: %s (%d)", resetReasonName(why), (int)why);
    }
    // A software restart says nothing about who asked for it, and the portal
    // watchdog's restart is the one that means "the board has been off your network
    // and is trying its stored credentials again". Without this line the only way to
    // tell that reboot from a web-UI reboot is to have been watching for it.
    if (portal_watchdog_flagged()) {
      ESP_LOGW("Boot", "The portal watchdog has rebooted this board since the link last came up.");
    }
    // What the previous death left in RTC memory: which task, in which job phase,
    // with which assert location. A reason-4 panic prints all of that to the UART
    // and nowhere else; this board is sealed in a door, so the box is how it gets
    // out. Logged at E level because that is what the boot ws capture carries.
    {
      panicbox_snapshot_t box{};
      panicbox_snapshot(&box);
      if (box.present) {
        ESP_LOGE("Boot",
                 "*** PANIC BOX (boot #%lu): death of boot #%lu - cause=%s task='%s' phase=%s "
                 "assert='%s' tick=%lu serial=%lu ***",
                 (unsigned long)box.bootCount, (unsigned long)box.record.diedOnBoot,
                 panicbox_cause_name(box.record.cause), box.record.task,
                 panicbox_phase_name(box.record.phase), box.record.assertion,
                 (unsigned long)box.record.tick, (unsigned long)box.record.serial);
      }
      if (resetReasonUnexpected(why) && box.lastPhaseAtBoot != PANICBOX_PHASE_NONE) {
        ESP_LOGE("Boot",
                 "*** PANIC BOX: unexpected reset; previous boot's last mirrored job phase was %s ***",
                 panicbox_phase_name(box.lastPhaseAtBoot));
      }
      if (box.alloc.count > 0) {
        ESP_LOGE("Boot",
                 "*** PANIC BOX ALLOC: boot #%lu count=%lu size=%lu caps=0x%lx func=%s "
                 "task='%s' freeDefault=%lu largestDefault=%lu freeInternal=%lu "
                 "largestInternal=%lu ***",
                 (unsigned long)box.alloc.bootCount, (unsigned long)box.alloc.count,
                 (unsigned long)box.alloc.size, (unsigned long)box.alloc.caps,
                 box.alloc.func, box.alloc.task, (unsigned long)box.alloc.freeDefault,
                 (unsigned long)box.alloc.largestDefault,
                 (unsigned long)box.alloc.freeInternal,
                 (unsigned long)box.alloc.largestInternal);
      }
    }
  }

  configManager.begin();
  const espConfig::misc_config_t miscConfig = configManager.snapshot<espConfig::misc_config_t>();
  // EQIVA: the store loads before the controller starts, so the very first
  // hardware action can already use a stored credential. begin() also brings up
  // the NimBLE host and subscribes to hardware actions.
  eqivaStore.begin();
#if defined(CONFIG_IDF_TARGET_ESP32)
  // The classic board with a registered lock keeps NimBLE active and, on the
  // live board, MQTT too; its default heap cannot also carry the 3 KB WS log
  // consumer task and queue without starving HTTP/JSON and WiFi TX allocations.
  if (eqivaStore.lockCount() == 0) {
    logging_control::startWsLogSink();
  }
#else
  logging_control::startWsLogSink();
#endif
  eqivaController = std::make_unique<EqivaController>(eqivaStore, miscConfig.bleTxPowerDbm);
  eqivaController->begin();
  hardwareManager = std::make_unique<HardwareManager>(configManager);
  lockManager = std::make_unique<LockManager>(configManager);
  lockManager->setEqivaController(eqivaController.get());
  mqttManager = std::make_unique<MqttManager>(configManager, *lockManager);
  // The MQTT bridge answers a reconnecting broker with the position the lock layer
  // verified, which is the only position this board has evidence for.
  mqttManager->setEqivaController(eqivaController.get());
  homekitLock = std::make_unique<HomeKitLock>(lambda, *lockManager, configManager, readerDataManager);
  static const char* TAG = "Main";
  if(miscConfig.nfcPinsPreset != PIN_UNSET){
    ESP_LOGI(TAG, "NFC GPIO pins preset: %s", nfcGpioPinsPresets[miscConfig.nfcPinsPreset].name);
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
  // Watchdog inputs for the Wi-Fi-loss recovery, registered before HomeSpan starts
  // so no transition is missed while it brings the station up. Only the uplink's
  // transitions are tracked, and downtime is measured from the last address the
  // board was handed - never by counting disconnect events, because HomeSpan retries
  // on its own backoff (main/HomeKitLock.cpp's setConnectionTimes(8,30,8)) and every
  // attempt drops the station.
  //
  // The callback runs on the system event task, which this tree already had to raise
  // to 4,608 B of stack because esp_wifi, the captive portal and the HomeKit Wi-Fi
  // handlers all run there (sdkconfig.defaults). So it stays shallow: two atomics
  // and nothing else. The reason code is not logged from here - HomeKitLock.cpp's
  // own `Wi-Fi disconnected: %u (%s)` line already carries it, at warning level.
  WiFi.onEvent([](arduino_event_t *) {
    // Re-assert after HomeSpan/WiFi.begin in case the stack re-applied its default.
    const esp_err_t psErr = esp_wifi_set_ps(WIFI_PS_NONE);
    if (psErr != ESP_OK) {
      ESP_LOGW("Main", "Could not enforce WIFI_PS_NONE: %s", esp_err_to_name(psErr));
    }
    s_staUp.store(true);
    s_staDownSince.store(0);
  }, ARDUINO_EVENT_WIFI_STA_GOT_IP);
  WiFi.onEvent([](arduino_event_t *) {
    if (s_staUp.exchange(false)) {
      s_staDownSince.store(now_ms());
    }
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  // A board that never got an address this boot is down as of now. Without this the
  // grace period would restart on each of HomeSpan's retries instead of running
  // continuously, and a board that has never reached its network would never be
  // allowed to fall back to its own.
  if (!miscConfig.ethernetEnabled && !WiFi.isConnected()) {
    s_staDownSince.store(now_ms());
  }
  // Arduino defaults to WIFI_PS_MIN_MODEM; its DTIM sleep adds 100-600 ms latency
  // spikes and drops frames on the classic board's small TCP buffers while serving
  // the web UI. This board is mains-powered, so keep the station radio awake.
  if (!WiFi.setSleep(false)) {
    ESP_LOGW(TAG, "Could not disable Wi-Fi modem sleep");
  }
  // Arduino's WiFi defaults override the sdkconfig TX/RX buffer counts (dynamic
  // TX=32, RX=32) unless this is set, letting one asset transfer allocate 32 x
  // ~1.6 KB TX buffers from the internal heap and drop the board to ~8 KB free
  // (measured while downloading the 105 KB UI bundle). Use the bounded static
  // buffer layout from sdkconfig for both the LAN station and the setup AP.
  WiFi.useStaticBuffers(true);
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
  // The two watchdog ticks live here, and the split is the state machine: while
  // HomeSpan is being polled the board is a station, and the question is whether the
  // uplink has been down long enough to fall back onto its own access point. Once
  // start_setup_ap() has stopped the polling, the only portal decision left is
  // whether an idle portal may reboot the board onto its stored credentials.
  //
  // Neither tick blocks, and neither parks the loop: a blocked loop() stops HomeSpan
  // polling, and that is how a portal entry used to wedge whichever context entered
  // it (docs/eqiva/BENCH.md; the porting guide's rule 3, against upstream v0.9's
  // `while(true)` at the end of AP entry).
  if(pollHS) {
    homeSpan.poll();
    link_up_housekeeping();
    wifi_loss_watchdog_tick();
  } else {
    portal_watchdog_tick();
  }
  vTaskDelay(pdMS_TO_TICKS(50));
}
