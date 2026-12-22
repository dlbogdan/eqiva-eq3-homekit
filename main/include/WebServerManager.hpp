#pragma once
#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <atomic>
#include <string>
#include <vector>

// Forward declarations
class ConfigManager;
class NvsCredentialStore;
class SystemManager;
class MqttManager;
class NfcManager;
class EqivaController;
namespace loggable {
class WebSocketLogSinker;
}

// ============================================================================
// WebSocket Frame Structures
// ============================================================================

struct WsFrame {
  int fd;
  httpd_ws_type_t type;
  std::shared_ptr<const std::string> payload;
};

// ============================================================================
// WebServerManager Class
// ============================================================================

class WebServerManager {
public:
  // ------------------------------------------------------------------------
  // Public Interface
  // ------------------------------------------------------------------------
  WebServerManager(ConfigManager &configManager,
                   NvsCredentialStore &readerDataManager);
  ~WebServerManager();

  void begin();

  /**
   * @brief Stops the web server and cleans up all resources.
   *
   * Performs a complete shutdown of the web server by stopping the HTTP server,
   * deleting the WebSocket task and queue, and stopping/deleting the status timer.
   */
  void end();
  bool basicAuth(httpd_req_t* req);
  bool sessionCookieMatches(httpd_req_t* req) const;
  void setMqttManager(MqttManager *mqttManager) { m_mqttManager = mqttManager; }
  void setNfcManager(NfcManager *nfcManager) { m_nfcManager = nfcManager; }
  void setEqivaController(EqivaController *controller) { m_eqivaController = controller; }
  void broadcastWs(const uint8_t *payload, size_t len, httpd_ws_type_t type);
  void broadcastWs(std::string&& payload, httpd_ws_type_t type);
  void setWSBackLogSize(const uint16_t size);

  /**
   * @brief Number of WebSocket frames dropped because the send queue was full.
   *
   * Frames are dropped without blocking when the queue is full; this counter
   * makes that backpressure observable (e.g. in the metrics broadcast).
   */
  [[nodiscard]] uint64_t getWsFrameDropCount() const {
    return m_wsFrameDropped.load(std::memory_order_relaxed);
  }

  /** True when a WebSocket payload has somewhere to go: a live client or the
   *  log backlog. Lets the log sinker and metrics timer skip JSON formatting
   *  when nobody is listening instead of allocating a frame only to drop it. */
  [[nodiscard]] bool hasWsAudience() const {
    return !m_wsSuspended.load(std::memory_order_relaxed) &&
           (m_wsClientsCount.load(std::memory_order_relaxed) > 0 ||
            wsBacklogSize.load(std::memory_order_relaxed) > 0);
  }

  /**
   * @brief Milliseconds since the last HTTP request this server served.
   *
   * What the Wi-Fi-loss recovery reads to decide whether a portal has anyone in it
   * (`main/include/WifiLossRecovery.hpp`). A stamp of 0 means "no request since
   * boot", which reads as maximal idle; that is harmless, because the recovery only
   * consults this after it has checked how long the portal has been up.
   */
  [[nodiscard]] uint32_t requestIdleMs() const {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000) -
           m_lastRequestMs.load(std::memory_order_relaxed);
  }

  /**
   * @brief Whether a settings save is still running on its own task.
   *
   * A counter, not a flag: overlapping saves must not clear each other's guard. A
   * reboot while one is in flight writes a config that is never applied. `/config/save`
   * needs no guard because it completes on the HTTPD task before it answers.
   */
  [[nodiscard]] bool saveInProgress() const {
    return m_saveInFlight.load(std::memory_order_relaxed) > 0;
  }

  /**
   * @brief Whether an OTA upload is writing to flash right now.
   *
   * Anything that restarts the board has to wait for this. The whole-partition
   * upload erases its partition before the body arrives and has no rollback, so a
   * reboot in the middle of one leaves a board with no application to boot.
   */
  [[nodiscard]] bool otaInProgress() const {
    return m_otaInProgress.load(std::memory_order_relaxed);
  }

private:
  // ------------------------------------------------------------------------
  // Internal Types & Enums
  // ------------------------------------------------------------------------

  struct WsClient {
    int fd;
    std::mutex mutex;
    WsClient(int file_descriptor) : fd(file_descriptor) {}
  };

  enum class OTAUploadType { FIRMWARE, LITTLEFS };

  struct OTAState {
    esp_ota_handle_t handle = 0;
    const esp_partition_t *updatePartition = nullptr;
    const esp_partition_t *littlefsPartition = nullptr;
    size_t writtenBytes = 0;
    size_t totalBytes = 0;
    bool inProgress = false;
    std::string error;
    OTAUploadType currentUploadType = OTAUploadType::FIRMWARE;
  };

  struct OTAParams {
    httpd_req_t *req;
    WebServerManager *instance;
    OTAUploadType uploadType;
    size_t contentLength;
    OTAState state;
  };

  // ------------------------------------------------------------------------
  // Static Task Callbacks
  // ------------------------------------------------------------------------
  static void ws_send_task(void *arg);
  static void otaTask(void *pvParameters);
  static void resumeOtaTasksWork(void *arg);
  static void statusTimerCallback(void *arg);

  // ------------------------------------------------------------------------
  // HTTP Route Handlers (Static)
  // ------------------------------------------------------------------------
  static esp_err_t handleGetConfig(httpd_req_t *req);
  static esp_err_t handleGetEthConfig(httpd_req_t *req);
  static esp_err_t handleGetNfcPresets(httpd_req_t *req);
  static esp_err_t handleClearConfig(httpd_req_t *req);
  static esp_err_t handleSaveConfig(httpd_req_t *req);
  static esp_err_t handleReboot(httpd_req_t *req);
  static esp_err_t handleFactoryReset(httpd_req_t *req);
  static esp_err_t handleHKReset(httpd_req_t *req);
  static esp_err_t handleWifiReset(httpd_req_t *req);
  static esp_err_t handleStartConfigAP(httpd_req_t *req);
  static esp_err_t handleRootOrHash(httpd_req_t *req);
  static esp_err_t handleStaticFiles(httpd_req_t *req);
  static esp_err_t handleWebSocket(httpd_req_t *req);
  static esp_err_t handleOTAUpload(httpd_req_t *req);
  /**
   * `POST /ota/file?path=/assets/<name>`: one web asset written into the mounted
   * filesystem under a temporary name and renamed into place. Exists because the
   * whole-partition route (`/ota/littlefs`) erases the filesystem before the body
   * arrives, so an interrupted push 404s the entire UI - BENCH, check 33.
   */
  static esp_err_t handleAssetUpload(httpd_req_t *req);
  /** `GET /eqiva/webassets`: per-file size and SHA-256 of what is on the board. */
  static esp_err_t handleWebAssets(httpd_req_t *req);
  /**
   * Accepts only the two shapes the web partition actually serves -
   * `/index.html.gz` and `/assets/<file>` - and rejects traversal. A write
   * endpoint that takes an arbitrary path is a way to overwrite NVS-adjacent
   * state through the mounted filesystem.
   */
  static bool assetPathAllowed(const char *raw, std::string &out);
  static esp_err_t handleCertificateUpload(httpd_req_t *req);
  static esp_err_t handleCertificateStatus(httpd_req_t *req);
  static esp_err_t handleCertificateDelete(httpd_req_t *req);

  // EQIVA lock endpoints: registration, actuation and bench diagnostics.
  static esp_err_t handleEqivaStatus(httpd_req_t *req);
  static esp_err_t handleEqivaAction(httpd_req_t *req);
  static esp_err_t handleEqivaPair(httpd_req_t *req);
  static esp_err_t handleEqivaSettings(httpd_req_t *req);
  static esp_err_t handleEqivaForget(httpd_req_t *req);

  static void captivePortalSaveTask(void* pvParameters);
  static void captivePortalEthSaveTask(void* pvParameters);
  static esp_err_t handleCaptivePortal(httpd_req_t *req);
  static esp_err_t handleGetCaptivePortalConfig(httpd_req_t *req);
  static esp_err_t handleSaveCaptivePortalConfig(httpd_req_t *req);
  static esp_err_t handleFinishWifiSetup(httpd_req_t *req);
  static esp_err_t handleSetupReady(httpd_req_t *req);
  static esp_err_t handleWifiScan(httpd_req_t *req);

#if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH && CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF
  // The crash report, over HTTP: the ELF the panic handler leaves in the coredump
  // partition, what IDF reads out of it, and a way to clear it once it is collected.
  // Only where coredump-to-flash in ELF format exists, so the classic target, whose
  // app slot has 4 % left, carries none of it.
  static esp_err_t handleCoredumpInfo(httpd_req_t *req);
  static esp_err_t handleCoredump(httpd_req_t *req);
  static esp_err_t handleCoredumpErase(httpd_req_t *req);
#endif

  // The cheap status read, meant to be polled every few seconds. See the handler.
  static esp_err_t handleWatch(httpd_req_t *req);

  // Raw text view of the RTC panic box and the last failed heap allocation. Kept
  // out of JSON so reading it cannot itself allocate its way into an abort.
  static esp_err_t handlePanicBox(httpd_req_t *req);

  // Read-only view of one GPIO's allocator state and owner. See the handler.
  static esp_err_t handleDebugGpio(httpd_req_t *req);

  // ------------------------------------------------------------------------
  // Core Internal Methods
  // ------------------------------------------------------------------------

  // Server setup
  void setupRoutes();
  void setupCaptivePortalRoutes();

  // WebSocket management
  void addWebSocketClient(int fd);
  void removeWebSocketClient(int fd);
  void queue_ws_frame(int fd, std::shared_ptr<const std::string> payload,
                      httpd_ws_type_t type);
  esp_err_t handleWebSocketMessage(httpd_req_t *req,
                                   const std::string &message);

  // Device info/status
  std::string getDeviceMetrics();
  std::string getDeviceInfo();
  std::string getOTAInfo();
  // OTA management
  void broadcastOTAStatus(const OTAState& state);
  bool createWsTask();
  bool suspendWsTaskForOta();
  bool resumeWsTaskAfterOta();
  bool resumeOtaTasks();
  static void queueResumeOtaTasks(WebServerManager *instance);

  // Utility methods
  static bool validateRequest(httpd_req_t *req, cJSON *currentData,
                              cJSON *obj);
  static WebServerManager *getInstance(httpd_req_t *req);
  /** Stamps "a request was just served"; see `requestIdleMs()`. */
  void touchActivity();
  static esp_err_t sendAuthFailure(httpd_req_t *req);
  static esp_err_t ws_post_handshake_cb(httpd_req_t *req);
  static void httpdCloseCallback(httpd_handle_t hd, int sockfd);
  static esp_err_t sendJsonError(httpd_req_t *req, const std::string &msg, 
                            const char *status = "400 Bad Request");
  static bool heapGuardOk(httpd_req_t *req, bool otherActive,
                                    const char *thisName, const char *otherName);
  /** Reject handlers that reboot or tear down the server during OTA/save. */
  bool rejectIfBusy(httpd_req_t *req) const;
  bool shouldEnableHttps() const;

  // ------------------------------------------------------------------------
  // Filesystem reader/maintenance gate for LittleFS OTA
  // ------------------------------------------------------------------------
  // Asset handlers are readers (HTTPD task); a LittleFS OTA sets maintenance,
  // waits for readers to drain, then unmounts/erases the partition. Atomics
  // only: no heap and no long lock held across HTTP requests.
  bool acquireFsRead();
  void releaseFsRead();
  bool acquireFsMaintenance(uint32_t waitMs);
  void releaseFsMaintenance();
  struct FsReadGuard {
    WebServerManager *manager = nullptr;
    bool held = false;
    explicit FsReadGuard(WebServerManager *m);
    ~FsReadGuard();
    bool ok() const { return held; }
    FsReadGuard(const FsReadGuard &) = delete;
    FsReadGuard &operator=(const FsReadGuard &) = delete;
  };

  // ------------------------------------------------------------------------
  // Member Variables
  // ------------------------------------------------------------------------

  // HTTP Server
  httpd_handle_t m_server;
  static const char *TAG;
  std::string m_sessionId;

  // Dependencies
  ConfigManager &m_configManager;
  NvsCredentialStore &m_readerDataManager;
  MqttManager *m_mqttManager;
  NfcManager *m_nfcManager;
  EqivaController *m_eqivaController = nullptr;

  // WebSocket infrastructure
  QueueHandle_t m_wsQueue;
  TaskHandle_t m_wsTaskHandle;
  // Set by ws_send_task just before it deletes itself. end() waits for this instead
  // of deleting the task, because deleting it from there is a use-after-free race:
  // see the comment in end().
  std::atomic<bool> m_wsTaskGone{false};
  std::vector<std::unique_ptr<WsClient>> m_wsClients;
  std::mutex m_wsClientsMutex;
  esp_timer_handle_t m_statusTimer;
  std::deque<std::string> m_wsBroadcastBuffer;
  std::mutex m_wsBroadcastMutex;
  static constexpr size_t kMaxBacklogBytes = 16 * 1024;
  static constexpr uint16_t kMaxBacklogFrames = 100;
  size_t m_wsBroadcastBytes{0};
  std::atomic<uint16_t> wsBacklogSize{0};
  std::atomic<uint64_t> m_wsFrameDropped{0};
  // WebSocket sockets held now, and sockets dropped since boot. Counted instead of
  // logged, because the code that notices a vanished socket runs on the task with the
  // smallest stack here (see removeWebSocketClient), and reported on /eqiva/status
  // because a client closing abnormally is the trigger that takes that task deep.
  std::atomic<uint32_t> m_wsClientsCount{0};
  std::atomic<uint32_t> m_wsClientsRemoved{0};
  // True while the WS send task is intentionally stopped for an OTA upload;
  // queue_ws_frame/broadcastWs drop instead of filling the queue.
  std::atomic<bool> m_wsSuspended{false};
  uint64_t m_lastReportedWsFrameDropped{0};
  std::atomic<bool> m_otaInProgress{false};
  // Milliseconds (esp_timer time) of the last request served; 0 until the first.
  std::atomic<uint32_t> m_lastRequestMs{0};
  // Save tasks currently running; see saveInProgress().
  std::atomic<int8_t> m_saveInFlight{0};
  // LittleFS reader/maintenance gate; see acquireFsRead().
  std::atomic<uint32_t> m_fsReaders{0};
  std::atomic<bool> m_fsMaintenance{false};
  bool m_isInitialized{false};

  std::mutex m_authDigestMutex;
  std::string m_authDigest;
  std::string m_authDigestUser;
  std::string m_authDigestPass;
  bool m_authDigestValid{false};
};
