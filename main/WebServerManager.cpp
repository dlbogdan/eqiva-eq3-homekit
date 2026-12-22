// ============================================================================
// WebServerManager.cpp - ESP32 Web Server Implementation
// ============================================================================

#include "GPIOAllocator.hpp"
#include "AccessCodeManager.hpp"
#include "esp_https_server.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "app_event_loop.hpp"
#include "app_events.hpp"
#include "EthernetDriver.hpp"
#include "fmt/ranges.h"
#include "WebServerManager.hpp"
#include "ConfigManager.hpp"
#include "DeviceIdentity.hpp"
#include "EqivaController.hpp"
#include "eqiva/key_card.hpp"
#include "HomeKitLock.hpp"
#include "HomeSpan.h"
#include "HttpAsyncRequest.hpp"
#include "HttpBodyReader.hpp"
#include "BasicAuth.hpp"
#include "MemReport.hpp"
#include "MqttManager.hpp"
#include "LoggingControl.hpp"
#include "NfcManager.hpp"
#include "ReaderDataManager.hpp"
#include "ResetReason.hpp"
#include "panic_box/PanicBox.h"
#include "SetupAp.hpp"
#include "SetupFinish.hpp"
#include "cJSON.h"
#include "config.hpp"
#include "esp_chip_info.h"
#include "esp_core_dump.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_log_level.h"
#include "esp_partition.h"
#include "esp_wifi.h"
#include "eth_structs.hpp"
#include "eventStructs.hpp"
#include "freertos/idf_additions.h"
#include "loggable.hpp"
#include "mbedtls/sha256.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "portmacro.h"
#include "sodium/randombytes.h"
#include "sodium/utils.h"
#include <LittleFS.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <esp_app_desc.h>
#include <memory>
#include <mutex>
#include <new>
#include <esp_tls_crypto.h>
#include <stdbool.h>
#include <string>
#include <string_view>
#include <vector>
#include <unistd.h>
#include "JsonGuard.hpp"

// ============================================================================
// Constants
// ============================================================================

const char *WebServerManager::TAG = "WebServerManager";
const size_t MAX_WS_PAYLOAD = 1024;
const size_t HEAP_UPPER_THRESHOLD = 70 * 1000;
const size_t HEAP_LOWER_THRESHOLD = 50 * 1000;

// newlib's stdio allocates a st_blksize (4 KB on LittleFS) buffer on first
// fread/fwrite via __smakebuf_r; on the classic board that allocation failed
// while serving UI assets. Set a smaller buffer immediately after open, before
// any I/O, through the File wrapper's setvbuf helper.
constexpr size_t kFileBufferBytes = 512;

// URI handlers run serially on the single httpd task, so one shared chunk buffer
// can serve both the root document and static assets. It is deliberately static:
// the previous per-request 4 KB heap allocation fragmented the classic board's
// small default heap, and `new (std::nothrow)` still reached the abort-only C++
// exception stub when the allocation failed (panic in handleStaticFiles). 512 B
// chunks also keep each lwIP TCP send pbuf small enough to fit the remaining
// fragments while BLE, MQTT and HomeKit are active.
constexpr size_t kStaticFileChunkBytes = 512;
static char s_staticFileChunk[kStaticFileChunkBytes];

// ============================================================================
// Helper Functions
// ============================================================================

static inline bool str_ends_with(const char *str, const char *suffix) {
  if (!str || !suffix)
    return false;
  size_t lenstr = strlen(str), lensuf = strlen(suffix);
  return lenstr >= lensuf && memcmp(str + lenstr - lensuf, suffix, lensuf) == 0;
}

// Send a cJSON tree without copying its printed bytes into a std::string.
// cJSON's printer owns one heap buffer; the old path allocated a second copy
// through std::string, and that copy was the throw that reached the C++
// exception abort stub on the classic board when the default heap was tight.
static void formatHexBytes(const uint8_t *data, size_t len, char *out, size_t outSize) {
  static const char hex[] = "0123456789ABCDEF";
  if (outSize == 0) return;
  size_t pos = 0;
  for (size_t i = 0; i < len && pos + 2 < outSize; ++i) {
    out[pos++] = hex[data[i] >> 4];
    out[pos++] = hex[data[i] & 0x0f];
  }
  out[pos] = '\0';
}

static esp_err_t sendJsonOutOfMemory(httpd_req_t *req) {
  // Never answer a JSON request with an empty 200: Safari reports that as the
  // opaque "The string did not match the expected pattern." from response.json().
  httpd_resp_set_status(req, "500 Internal Server Error");
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_send(req,
                         "{\"success\":false,\"error\":\"Out of memory building response\"}",
                         HTTPD_RESP_USE_STRLEN);
}

static esp_err_t sendJsonGuard(httpd_req_t *req, JsonGuard guard) {
  if (!guard) return sendJsonOutOfMemory(req);
  char *raw = cJSON_PrintUnformatted(guard.get());
  // The printed buffer is independent of the cJSON tree; release the tree
  // before handing the bytes to lwIP. On the classic board the tree is several
  // KB and keeping it alive during httpd_resp_send starved WiFi TX buffers.
  guard.reset();
  if (!raw) return sendJsonOutOfMemory(req);
  httpd_resp_set_type(req, "application/json");
  const esp_err_t err = httpd_resp_send(req, raw, HTTPD_RESP_USE_STRLEN);
  cJSON_free(raw);
  return err;
}

// Wait briefly for lwIP to receive ACKs and release the TCP send pbufs of a
// just-finished response. Browser page loads open several connections at once;
// without this the previous connection's final in-flight pbuf (up to one MSS)
// can still be queued while the next response allocates its own, which on the
// classic board's small default heap fragments/fails later TCP allocations.
static void waitForHttpResponseDrain(size_t freeBeforeBytes) {
  constexpr size_t kRecoveredSlack = 512;
  for (int waited = 0; waited < 250; waited += 5) {
    vTaskDelay(pdMS_TO_TICKS(5));
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) +
            kRecoveredSlack >=
        freeBeforeBytes) {
      break;
    }
  }
}

static esp_err_t sendFsBusy(httpd_req_t *req) {
  httpd_resp_set_status(req, "503 Service Unavailable");
  httpd_resp_set_type(req, "text/plain");
  httpd_resp_sendstr(req, "Web filesystem is busy; retry shortly");
  return ESP_FAIL;
}

static bool json_append_raw(char *buf, size_t cap, size_t &used, const char *s) {
  const size_t n = strlen(s);
  if (used + n >= cap) return false;
  memcpy(buf + used, s, n);
  used += n;
  buf[used] = '\0';
  return true;
}

static bool json_append_fmt(char *buf, size_t cap, size_t &used, const char *fmt, ...) {
  if (used >= cap) return false;
  va_list ap;
  va_start(ap, fmt);
  const int n = vsnprintf(buf + used, cap - used, fmt, ap);
  va_end(ap);
  if (n < 0 || static_cast<size_t>(n) >= cap - used) return false;
  used += static_cast<size_t>(n);
  return true;
}

static bool json_append_string(char *buf, size_t cap, size_t &used, const char *s) {
  if (!json_append_raw(buf, cap, used, "\"")) return false;
  if (s != nullptr) {
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(s); *p != 0; ++p) {
      if (*p == '"' || *p == '\\') {
        char esc[2] = {'\\', static_cast<char>(*p)};
        char tmp[3] = {esc[0], esc[1], '\0'};
        if (!json_append_raw(buf, cap, used, tmp)) return false;
      } else if (*p == '\n') {
        if (!json_append_raw(buf, cap, used, "\\n")) return false;
      } else if (*p == '\r') {
        if (!json_append_raw(buf, cap, used, "\\r")) return false;
      } else if (*p == '\t') {
        if (!json_append_raw(buf, cap, used, "\\t")) return false;
      } else if (*p < 0x20) {
        if (!json_append_fmt(buf, cap, used, "\\u%04x", static_cast<unsigned>(*p))) return false;
      } else {
        if (used + 1 >= cap) return false;
        buf[used++] = static_cast<char>(*p);
        buf[used] = '\0';
      }
    }
  }
  return json_append_raw(buf, cap, used, "\"");
}

// Small fixed-buffer JSON writer: streams directly to httpd chunks so a large
// response costs no cJSON tree and no std::string on the heap. Used by the
// full /eqiva/status endpoint on the classic board where the default heap is
// measured in single-digit kilobytes.
class ChunkJsonWriter {
 public:
  explicit ChunkJsonWriter(httpd_req_t *req) : req_(req) {}

  [[nodiscard]] bool ok() const { return ok_; }

  void beginRoot() {
    rawChar('{');
    depth_ = 0;
    first_[0] = true;
  }

  void beginObject(const char *key_name) {
    key(key_name);
    rawChar('{');
    pushScope();
  }

  void endObject() {
    rawChar('}');
    popScope();
  }

  void beginArray(const char *key_name) {
    key(key_name);
    rawChar('[');
    pushScope();
  }

  void endArray() {
    rawChar(']');
    popScope();
  }

  void elementObject() {
    elementPrefix();
    rawChar('{');
    pushScope();
  }

  void fieldBool(const char *key_name, bool value) {
    key(key_name);
    valueBool(value);
  }

  void fieldString(const char *key_name, const char *value) {
    key(key_name);
    valueString(value);
  }

  void fieldUInt(const char *key_name, unsigned long value) {
    key(key_name);
    valueUInt(value);
  }

  void fieldInt(const char *key_name, long value) {
    key(key_name);
    valueInt(value);
  }

  void elementString(const char *value) {
    elementPrefix();
    valueString(value);
  }

  void elementUInt(unsigned long value) {
    elementPrefix();
    valueUInt(value);
  }

  esp_err_t finish() {
    flush();
    if (!ok_) return err_;
    err_ = httpd_resp_send_chunk(req_, nullptr, 0);
    if (err_ != ESP_OK) ok_ = false;
    return err_;
  }

 private:
  static constexpr size_t kCap = 512;
  static constexpr int kMaxDepth = 8;

  void pushScope() {
    if (depth_ + 1 >= kMaxDepth) {
      ok_ = false;
      return;
    }
    ++depth_;
    first_[depth_] = true;
  }

  void popScope() {
    if (depth_ > 0) --depth_;
  }

  void elementPrefix() {
    if (!ok_) return;
    if (!first_[depth_]) rawChar(',');
    first_[depth_] = false;
  }

  void key(const char *key_name) {
    elementPrefix();
    rawChar('"');
    raw(key_name);
    raw("\":");
  }

  void valueBool(bool value) { raw(value ? "true" : "false"); }

  void valueUInt(unsigned long value) {
    char tmp[24];
    const int n = snprintf(tmp, sizeof tmp, "%lu", value);
    if (n > 0) append(tmp, static_cast<size_t>(n));
  }

  void valueInt(long value) {
    char tmp[24];
    const int n = snprintf(tmp, sizeof tmp, "%ld", value);
    if (n > 0) append(tmp, static_cast<size_t>(n));
  }

  void valueString(const char *s) {
    rawChar('"');
    if (s != nullptr) {
      for (const unsigned char *p = reinterpret_cast<const unsigned char *>(s); ok_ && *p != 0; ++p) {
        if (*p == '"' || *p == '\\') {
          rawChar('\\');
          rawChar(static_cast<char>(*p));
        } else if (*p == '\n') {
          raw("\\n");
        } else if (*p == '\r') {
          raw("\\r");
        } else if (*p == '\t') {
          raw("\\t");
        } else if (*p < 0x20) {
          char tmp[8];
          const int n = snprintf(tmp, sizeof tmp, "\\u%04x", static_cast<unsigned>(*p));
          if (n > 0) append(tmp, static_cast<size_t>(n));
        } else {
          rawChar(static_cast<char>(*p));
        }
      }
    }
    rawChar('"');
  }

  void raw(const char *s) {
    if (s != nullptr && ok_) append(s, strlen(s));
  }

  void rawChar(char c) {
    if (ok_) append(&c, 1);
  }

  void append(const char *s, size_t n) {
    if (!ok_ || n == 0) return;
    if (used_ + n > kCap) flush();
    if (!ok_) return;
    if (n > kCap) {
      err_ = httpd_resp_send_chunk(req_, s, static_cast<int>(n));
      if (err_ != ESP_OK) ok_ = false;
      return;
    }
    memcpy(buf_ + used_, s, n);
    used_ += n;
    if (used_ == kCap) flush();
  }

  void flush() {
    if (!ok_ || used_ == 0) return;
    err_ = httpd_resp_send_chunk(req_, buf_, static_cast<int>(used_));
    used_ = 0;
    if (err_ != ESP_OK) ok_ = false;
  }

  httpd_req_t *req_;
  char buf_[kCap];
  size_t used_ = 0;
  int depth_ = 0;
  bool first_[kMaxDepth] = {};
  bool ok_ = true;
  esp_err_t err_ = ESP_OK;
};

inline std::optional<std::string> check_pin_reassignment(uint8_t incoming_pin,
                                                         uint8_t current_pin,
                                                         const std::string& key,
                                                         int array_index,
                                                         bool override_strapping,
                                                         uint8_t nfcReaderType) {
    if (incoming_pin == current_pin || incoming_pin == 255) return std::nullopt;

    GPIOAllocator::PinRole role = GPIOAllocator::PinRole::GpioOut;
    GPIOAllocator::PinConsumer consumer = GPIOAllocator::PinConsumer::Hardware;
    GPIOAllocator::PinConsumer ignore_consumer = GPIOAllocator::PinConsumer::None;
    bool output_capable = true;
    // With the reader set to none no NFC pin is ever claimed, so a change to one
    // of these keys cannot collide with anything and must not be refused.
    if ((key == "nfcGpioPins" || key == "nfcIrqPin" || key == "nfcVenPin") &&
        nfcReaderType == NFC_NONE) {
      return std::nullopt;
    }
    if (key == "nfcGpioPins") {
      consumer = GPIOAllocator::PinConsumer::Nfc;
      ignore_consumer = GPIOAllocator::PinConsumer::Nfc;
      if (nfcReaderType == 2) { // ST25R3916: I2C bus
        switch (array_index) {
          case 0: role = GPIOAllocator::PinRole::I2cSda; break;
          case 1: role = GPIOAllocator::PinRole::I2cScl; break;
        }
      } else {
        switch (array_index) {
          case 0: role = GPIOAllocator::PinRole::SpiCs;   break; // SS / SDA
          case 1: role = GPIOAllocator::PinRole::SpiSck;  break; // SCK / SCL
          case 2: role = GPIOAllocator::PinRole::SpiMiso; break;
          case 3: role = GPIOAllocator::PinRole::SpiMosi; break;
        }
      }
    } else if (key == "nfcIrqPin") {
      consumer = GPIOAllocator::PinConsumer::Nfc;
      ignore_consumer = GPIOAllocator::PinConsumer::Nfc;
      role = GPIOAllocator::PinRole::NfcIrq;
      output_capable = false;
    } else if (key == "nfcVenPin") {
      consumer = GPIOAllocator::PinConsumer::Nfc;
      ignore_consumer = GPIOAllocator::PinConsumer::Nfc;
      role = GPIOAllocator::PinRole::NfcVen;
    } else if (key == "ethRmiiConfig") {
      consumer = GPIOAllocator::PinConsumer::Eth;
      role = GPIOAllocator::PinRole::GpioOut;
    } else if (key == "keypadRowPins") {
      consumer = GPIOAllocator::PinConsumer::Hardware;
      role = GPIOAllocator::PinRole::GpioOut;
    } else if (key == "keypadColumnPins") {
      consumer = GPIOAllocator::PinConsumer::Hardware;
      role = GPIOAllocator::PinRole::GpioIn;
      output_capable = false;
    } else if (key == "ethSpiConfig") {
      consumer = GPIOAllocator::PinConsumer::Eth;
      switch (array_index) {
        case 1: role = GPIOAllocator::PinRole::SpiCs;   break; // CS
        case 2: role = GPIOAllocator::PinRole::EthIrq;  break; // IRQ
        case 3: role = GPIOAllocator::PinRole::EthRst;  break; // RST
        case 4: role = GPIOAllocator::PinRole::SpiSck;  break; // SCK
        case 5: role = GPIOAllocator::PinRole::SpiMiso; break;
        case 6: role = GPIOAllocator::PinRole::SpiMosi; break;
      }
    } else if (key == "controlPin") {
      consumer = GPIOAllocator::PinConsumer::HomeKit;
      role = GPIOAllocator::PinRole::GpioIn;
      output_capable = false;
    } else if (key == "hsStatusPin") {
      consumer = GPIOAllocator::PinConsumer::HomeKit;
      role = GPIOAllocator::PinRole::Led;
    } else if (key == "nfcSuccessPin" || key == "nfcFailPin" ||
               key == "tagEventPin" || key == "hkAltActionInitLedPin") {
      consumer = GPIOAllocator::PinConsumer::Hardware;
      role = GPIOAllocator::PinRole::Led;
    } else if (key == "hkAltActionInitPin") {
      consumer = GPIOAllocator::PinConsumer::Hardware;
      role = GPIOAllocator::PinRole::Irq;
      output_capable = false;
    }

    auto status = GPIOAllocator::instance().status_of(incoming_pin);
    if (status.strapping && status.holders.empty()) {
      if (override_strapping) return std::nullopt;
      return std::string("is a strapping pin and strapping override is disabled");
    }
    auto verdict = GPIOAllocator::instance().validate(
        gpio_num_t(incoming_pin),
        output_capable ? GPIO_MODE_OUTPUT : GPIO_MODE_INPUT,
        role, consumer, ignore_consumer);
    if (verdict) return std::nullopt;
    return std::string(GPIOAllocator::error_str(verdict.error())) +
           " (currently held by: " +
           GPIOAllocator::instance().owner_of(incoming_pin).value_or("unknown") + ")";
}

namespace {

// OTA receive budget (L1): esp_http_server's receive timeout is 5 s, so three
// consecutive timeouts *or* 15 s without a byte abort a stalled upload instead
// of holding m_otaInProgress forever.
constexpr httpbody::ReadPolicy kOtaReadPolicy{.maxConsecutiveTimeouts = 3,
                                              .deadlineMs = 15000};

// OTA peak memory. The task's 8,192-byte stack high-water marks measured 4,020 B
// used on the classic board and 4,160 B on TinyS3, so 5,632 B leaves ~1.5 KB of
// headroom. The 4,096 B receive buffer is reduced to 512 B; flash sector erase,
// not chunk size, dominates upload time. The upload task asks for ~4.6 KB less
// than before. On the classic board that is still tight while MQTT is connected,
// so the upload pauses the MQTT task when the 8-bit internal heap is low and
// resumes it when the upload finishes without rebooting.
static void noFreeGlobalCtx(void *) {}

constexpr uint32_t kOtaTaskStackBytes = 5376;
constexpr size_t kOtaBufferSize = 256;
// Pause MQTT on the classic board whenever the 8-bit internal heap is below this.
// Its idle free value there is ~18 KB, so any upload on that target pauses the
// MQTT task; the S3 board (100+ KB) keeps MQTT connected through the upload.
constexpr size_t kOtaPauseBelowFree8 = 32 * 1024;

struct HttpBodyReadOutcome {
  httpbody::ReadError error = httpbody::ReadError::None;
  const char *message = nullptr;
  const char *status = nullptr;
};

// Reads the complete request body (req->content_len bytes) into out, which
// must hold maxBodyBytes + 1 bytes, and NUL-terminates it. The bounded timeout
// and no-progress deadline live in HttpBodyReader.hpp so they are host-tested;
// this wrapper maps the result to the JSON error shape the handlers return.
HttpBodyReadOutcome readHttpBody(httpd_req_t *req, std::vector<char> &out,
                                 size_t maxBodyBytes) {
  const auto recv = [req](char *buf, size_t len) {
    const int got = httpd_req_recv(req, buf, len);
    if (got == HTTPD_SOCK_ERR_TIMEOUT) {
      return httpbody::RecvOutcome{0, true};
    }
    return httpbody::RecvOutcome{got, false};
  };
  const auto nowMs = []() -> uint64_t {
    return static_cast<uint64_t>(esp_timer_get_time() / 1000);
  };
  const httpbody::ReadResult result = httpbody::readFixedLength(
      req->content_len, maxBodyBytes, out.data(), recv, nowMs);

  HttpBodyReadOutcome outcome;
  outcome.error = result.error;
  switch (result.error) {
    case httpbody::ReadError::None:
      break;
    case httpbody::ReadError::TooLarge:
      outcome.message = httpbody::errorText(result.error);
      outcome.status = "413 Payload Too Large";
      break;
    case httpbody::ReadError::Timeout:
    case httpbody::ReadError::Deadline:
      outcome.message = httpbody::errorText(result.error);
      outcome.status = "408 Request Timeout";
      break;
    case httpbody::ReadError::EarlyClose:
    case httpbody::ReadError::RecvFailed:
      outcome.message = httpbody::errorText(result.error);
      outcome.status = "400 Bad Request";
      break;
  }
  return outcome;
}

}  // namespace

// ============================================================================
// Constructor & Destructor
/**
 * @brief Construct a WebServerManager and initialize internal references and defaults.
 *
 * Stores references to the provided ConfigManager and ReaderDataManager, initializes
 * the internal HTTP server pointer and MQTT manager pointer to null.
 *
 * @param configManager Reference to the configuration manager used for reading and saving settings.
 * @param readerDataManager Reference to the reader data manager used for accessing reader-related state.
 */

WebServerManager::WebServerManager(ConfigManager &configManager,
                                   NvsCredentialStore &readerDataManager)
    : m_server(nullptr), m_configManager(configManager),
      m_readerDataManager(readerDataManager), m_mqttManager(nullptr), m_nfcManager(nullptr) {
}

/**
 * @brief Clean up WebServerManager resources on destruction.
 *
 * Performs orderly shutdown of server-related subsystems and frees associated resources.
 *
 * @details Calls the OTA cleanup routine, stops the HTTP server if it is running, and
 * stops and deletes the periodic status timer.
 */
WebServerManager::~WebServerManager() {
  ESP_LOGI(TAG, "WebServerManager destructor called");

  if (m_server) {
    httpd_stop(m_server);
    m_server = nullptr;
  }
  if (m_statusTimer) {
    esp_timer_stop(m_statusTimer);
    esp_timer_delete(m_statusTimer);
    m_statusTimer = nullptr;
  }
}

bool WebServerManager::shouldEnableHttps() const {
    const auto miscConfig = m_configManager.snapshot<espConfig::misc_config_t>();
    if (!miscConfig.webHttpsEnabled) {
        return false;
    }

    const bool isMqttSslEnabled = m_configManager.snapshot<espConfig::mqttConfig_t>().useSSL;

    size_t freeHeap = esp_get_free_heap_size();

    if (isMqttSslEnabled && freeHeap < HEAP_UPPER_THRESHOLD) {
        ESP_LOGW(TAG, "HTTPS Web UI degraded to HTTP: Free heap (%zu bytes) insufficient for both HTTPS and MQTT SSL.", freeHeap);
        return false;
    }

    if (freeHeap < HEAP_LOWER_THRESHOLD) {
        ESP_LOGW(TAG, "HTTPS Web UI degraded to HTTP: Free heap (%zu bytes) below minimum threshold.", freeHeap);
        return false;
    }

    return true;
}

esp_err_t WebServerManager::sendJsonError(httpd_req_t *req, const std::string &msg,
                                      const char *status) {
  httpd_resp_set_status(req, status);
  JsonBuilder response = JsonBuilder::object();
  response.addBool("success", false);
  response.addString("error", msg.c_str());
  (void)sendJsonGuard(req, response.extractGuard());
  return ESP_OK;
}

std::string ownerConflictMsg(int pin, const std::string &key, const std::string &owner) {
  return std::to_string(pin) + " for \"" + key + "\" already owned by \"" + owner + "\".";
}

bool WebServerManager::rejectIfBusy(httpd_req_t *req) const {
  if (otaInProgress()) {
    sendJsonError(req, "Cannot restart or change configuration while an update is in progress.",
                  "409 Conflict");
    return true;
  }
  if (saveInProgress()) {
    sendJsonError(req, "Cannot restart or change configuration while a save is in progress.",
                  "409 Conflict");
    return true;
  }
  return false;
}

bool WebServerManager::acquireFsRead() {
  if (m_fsMaintenance.load(std::memory_order_acquire)) {
    return false;
  }
  m_fsReaders.fetch_add(1, std::memory_order_acq_rel);
  if (m_fsMaintenance.load(std::memory_order_acquire)) {
    m_fsReaders.fetch_sub(1, std::memory_order_acq_rel);
    return false;
  }
  return true;
}

void WebServerManager::releaseFsRead() {
  m_fsReaders.fetch_sub(1, std::memory_order_release);
}

bool WebServerManager::acquireFsMaintenance(uint32_t waitMs) {
  m_fsMaintenance.store(true, std::memory_order_release);
  for (uint32_t waited = 0; waited < waitMs; waited += 10) {
    if (m_fsReaders.load(std::memory_order_acquire) == 0) {
      return true;
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  if (m_fsReaders.load(std::memory_order_acquire) == 0) {
    return true;
  }
  m_fsMaintenance.store(false, std::memory_order_release);
  return false;
}

void WebServerManager::releaseFsMaintenance() {
  m_fsMaintenance.store(false, std::memory_order_release);
}

WebServerManager::FsReadGuard::FsReadGuard(WebServerManager *m) : manager(m) {
  held = manager != nullptr && manager->acquireFsRead();
}

WebServerManager::FsReadGuard::~FsReadGuard() {
  if (held && manager != nullptr) {
    manager->releaseFsRead();
  }
}

bool WebServerManager::heapGuardOk(httpd_req_t *req, bool otherActive,
                                    const char *thisName, const char *otherName) {
  size_t freeHeap = esp_get_free_heap_size();
  if (otherActive && freeHeap < HEAP_UPPER_THRESHOLD) {
    sendJsonError(req, std::string(thisName) + " cannot be enabled while " + otherName + " is active (low RAM).");
    return false;
  }
  if (freeHeap < HEAP_LOWER_THRESHOLD) {
    sendJsonError(req, std::string(thisName) + " cannot be enabled due to insufficient free heap memory.");
    return false;
  }
  return true;
}

// ============================================================================
// Initialization
/**
 * @brief Initialize and start the web server, WebSocket subsystem, and related resources.
 *
 * Initializes a new session identifier, mounts LittleFS, configures and starts the HTTP server,
 * creates the WebSocket send queue and worker task, registers HTTP/WebSocket routes, and
 * creates a periodic status timer. On failure of critical steps the method logs the error
 * and aborts initialization (server, queue, or task pointers may remain null).
 */

void WebServerManager::begin() {
  ESP_LOGI(TAG, "Initializing...");

  std::vector<uint8_t> sessionIdBytes(32);
  randombytes_buf(sessionIdBytes.data(), sessionIdBytes.size());
  m_sessionId = fmt::format("{:02x}", fmt::join(sessionIdBytes, ""));

  if (!LittleFS.begin()) {
    ESP_LOGW(TAG, "Failed to mount LittleFS");
  } else{
    ESP_LOGI(TAG, "LittleFS mounted: %d/%d bytes", LittleFS.usedBytes(),
            LittleFS.totalBytes());
  }
  wifi_mode_t currentMode;
  esp_err_t wifiErr = esp_wifi_get_mode(&currentMode);
  bool isApMode = (wifiErr == ESP_OK && (currentMode == WIFI_MODE_AP || currentMode == WIFI_MODE_APSTA));
  bool isHttpsActive = !isApMode && shouldEnableHttps();

  httpd_ssl_config_t ssl_config = HTTPD_SSL_CONFIG_DEFAULT();
  // 17 upstream routes + the 5 EQIVA endpoints, with headroom: a full route
  // table makes httpd_register_uri_handler fail silently in the log only.
  ssl_config.httpd.max_uri_handlers = 32;
  // 8, up from upstream's 4. Why: the UI opens its log socket by itself on every page
  // load (data/src/routes/layout.svelte calls ws.connect()), so a browser holds one of
  // the httpd sockets for the whole visit while a browser loading the SPA asks for five
  // assets at once. Measured on the bench 2026-12-06: `WebSocket connection established:
  // fd=54` eight seconds after boot with nobody touching a page, then
  // `httpd_ws_send_frame_async: Failed to send WS payload` during the failing load. With
  // 4 slots and `lru_purge_enable = true` below, the fifth connection closes the
  // least-recently-used one in mid-response, which is the shape of a truncated asset.
  // What it costs: nothing while idle - a slot is only a permit - and a live connection
  // costs its lwIP PCB plus its send buffer, 5,760 B here
  // (CONFIG_LWIP_TCP_SND_BUF_DEFAULT), against 48,320 B of free heap measured at
  // `HTTP server started` on this target and 23,540 B with the setup access point up.
  // Not proven to be the fault: a 10-way burst of simultaneous requests against an idle
  // board completed with every byte and no purge and no send error (docs/eqiva/BENCH.md,
  // 2026-12-06). This is the experiment, not the verdict.
  ssl_config.httpd.global_user_ctx = this;
  ssl_config.httpd.global_user_ctx_free_fn = noFreeGlobalCtx;
  ssl_config.httpd.close_fn = httpdCloseCallback;
  ssl_config.httpd.max_open_sockets = 8;
  // 8,192 B: 6,144 B overflowed the httpd task when a browser loaded the UI
  // (the page pulls several endpoints/assets at once), so the full stack is
  // required even in plain HTTP mode.
  ssl_config.httpd.stack_size = 8192;
  ssl_config.httpd.uri_match_fn = httpd_uri_match_wildcard;
  ssl_config.httpd.lru_purge_enable = true;
  ssl_config.httpd.backlog_conn = 4;

  if (!isHttpsActive) {
    ssl_config.transport_mode = HTTPD_SSL_TRANSPORT_INSECURE;
    ESP_LOGI(TAG, "Starting Web Server in HTTP mode");
  } else {
    ESP_LOGI(TAG, "Starting Web Server in HTTPS mode");
  }

  if (isHttpsActive) {
    const auto httpsCerts = m_configManager.getHttpsCertsConfig();
    if (!httpsCerts.serverCert.empty() && !httpsCerts.privateKey.empty()) {
      ssl_config.servercert = reinterpret_cast<const uint8_t *>(httpsCerts.serverCert.c_str());
      ssl_config.servercert_len = httpsCerts.serverCert.length() + 1;
      ssl_config.prvtkey_pem = reinterpret_cast<const uint8_t *>(httpsCerts.privateKey.c_str());
      ssl_config.prvtkey_len = httpsCerts.privateKey.length() + 1;
      if (!httpsCerts.caCert.empty()) {
        ssl_config.cacert_len = httpsCerts.caCert.length() + 1;
        ssl_config.cacert_pem = reinterpret_cast<const uint8_t *>(httpsCerts.caCert.c_str());
      }
      ESP_LOGI(TAG, "Loaded user HTTPS certificates (%d bytes cert, %d bytes key)",
              httpsCerts.serverCert.length(), httpsCerts.privateKey.length());
    } else ESP_LOGI(TAG, "No user HTTPS certificates found");
  }

  if (httpd_ssl_start(&m_server, &ssl_config) == ESP_OK) {
    ESP_LOGI(TAG, "HTTP server started, free heap: %zu", esp_get_free_heap_size());
  } else {
    ESP_LOGE(TAG, "Failed to start HTTP server");
    ssl_config.transport_mode = HTTPD_SSL_TRANSPORT_INSECURE;
    if (httpd_ssl_start(&m_server, &ssl_config) == ESP_OK) {
      ESP_LOGI(TAG, "HTTP server started (INSECURE)");
    } else {
      ESP_LOGE(TAG, "Failed to start HTTP server in INSECURE mode as well!");
      return;
    }
  }
  m_wsQueue = xQueueCreate(128, sizeof(WsFrame *));
  if (!m_wsQueue) {
    ESP_LOGE(TAG, "Failed to create WebSocket queue");
    httpd_stop(m_server);
    m_server = nullptr;
    return;
  }
  if (!createWsTask()) {
    ESP_LOGE(TAG, "Failed to create WebSocket task");
    vQueueDelete(m_wsQueue);
    m_wsQueue = nullptr;
    httpd_stop(m_server);
    m_server = nullptr;
    return;
  }

  if (isApMode) {
    setupCaptivePortalRoutes();
  } else {
    setupRoutes();
  }

  esp_timer_create_args_t timerArgs = {
      .callback = &statusTimerCallback, .arg = this, .name = "statusTimer"};
  if (esp_timer_create(&timerArgs, &m_statusTimer) != ESP_OK) {
    ESP_LOGE(TAG, "Failed to create status timer");
  }

  ESP_LOGI(TAG, "Web server initialization complete");

  m_isInitialized = true;
}

// 6,144 B, not 4,096. Measured on the door board (2026-12-10, same boot, one
// variable at a time): fresh boot with no client ever attached, 1,112 B of this
// task's stack still unused; one clean 10 s log client, no change; three clients
// killed mid-stream, 712 B left - 312 B under this tree's own 1,024 B floor, the
// state memdiag's guard names as the one that preceded the 2026-12-05 panic. The
// failed-send branch is the deepest path the task has, so the stack has to cover
// that, not the ordinary one. 6,144 B leaves 2,760 B clear of the measured worst.
bool WebServerManager::createWsTask() {
  m_wsTaskGone.store(false);
#ifndef CONFIG_FREERTOS_UNICORE
  BaseType_t task = xTaskCreatePinnedToCore(ws_send_task, "ws_send_task", 6144,
                                            this, 2, &m_wsTaskHandle, 1);
#else
  BaseType_t task = xTaskCreate(ws_send_task, "ws_send_task", 6144, this, 2,
                                &m_wsTaskHandle);
#endif
  return task == pdPASS;
}

bool WebServerManager::suspendWsTaskForOta() {
  if (m_wsSuspended.load(std::memory_order_relaxed)) {
    return true;
  }
  m_wsSuspended.store(true, std::memory_order_relaxed);
  if (!m_wsTaskHandle || !m_wsQueue) {
    return true;
  }
  WsFrame *sentinel = nullptr;
  if (xQueueSend(m_wsQueue, &sentinel, pdMS_TO_TICKS(100)) != pdTRUE) {
    ESP_LOGW(TAG, "Could not queue the WebSocket stop sentinel for OTA");
    m_wsSuspended.store(false, std::memory_order_relaxed);
    return false;
  }
  for (int waited = 0; waited < 2000 && !m_wsTaskGone.load(); waited += 10) {
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  if (!m_wsTaskGone.load()) {
    ESP_LOGW(TAG, "ws_send_task did not retire for OTA");
    return false;
  }
  m_wsTaskHandle = nullptr;
  // Let the idle task reclaim the deleted task's stack before the OTA task
  // allocation is attempted.
  vTaskDelay(pdMS_TO_TICKS(20));
  return true;
}

bool WebServerManager::resumeWsTaskAfterOta() {
  if (!m_wsSuspended.load(std::memory_order_relaxed)) {
    return true;
  }
  if (m_wsTaskHandle) {
    if (!m_wsTaskGone.load()) {
      return false;
    }
    m_wsTaskHandle = nullptr;
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  if (!m_wsQueue) {
    m_wsQueue = xQueueCreate(128, sizeof(WsFrame *));
    if (!m_wsQueue) {
      return false;
    }
  }
  if (!createWsTask()) {
    ESP_LOGE(TAG, "Failed to recreate WebSocket task after OTA failure");
    return false;
  }
  m_wsSuspended.store(false, std::memory_order_relaxed);
  return true;
}

bool WebServerManager::resumeOtaTasks() {
  bool ok = resumeWsTaskAfterOta();
  if (!logging_control::resumeWsLogSink()) {
    ok = false;
  }
  if (m_mqttManager && !m_mqttManager->resumeAfterOta()) {
    ok = false;
  }
  return ok;
}

/**
 * @brief Stops the web server and cleans up all resources.
 *
 * Performs a complete shutdown of the web server by stopping the HTTP server,
 * deleting the WebSocket task and queue, and stopping/deleting the status timer.
 */
void WebServerManager::end() {
  ESP_LOGI(TAG, "Ending WebServerManager...");

  if(!m_isInitialized) return;

  // The status timer goes first: it is what feeds the WebSocket queue, and stopping
  // it after the send task means that task can be handed new work while it is being
  // retired.
  if (m_statusTimer) {
    esp_timer_stop(m_statusTimer);
    esp_timer_delete(m_statusTimer);
    m_statusTimer = nullptr;
  }

  if (m_server) {
    httpd_ssl_stop(m_server);
    ESP_LOGI(TAG, "HTTP Server stopped!");
    m_server = nullptr;
  }

  bool retireTheQueue = true;
  if (m_wsTaskHandle) {
    WsFrame *sentinel = nullptr;
    if (xQueueSend(m_wsQueue, &sentinel, pdMS_TO_TICKS(100)) != pdTRUE) {
      ESP_LOGW(TAG, "Could not queue the WebSocket shutdown sentinel");
    }

    // Wait for the send task to retire itself, and never delete it from here. It
    // deletes itself when it reads the sentinel, so `vTaskDelete(m_wsTaskHandle)`
    // races with that, and it may equally be blocked inside a send on a server that
    // has just been stopped. Measured on the bench (2026-12-02) with Misc -> Start AP
    // while a WebSocket client was connected: `ws_send_task did not exit in time;
    // forcing deletion`, then `Guru Meditation Error: Core 0 panic'ed
    // (LoadProhibited)`, EXCVADDR 0x00000004, backtrace
    // `uxListRemove <- vTaskDelete <- WebServerManager::end() <- main.cpp (AP branch)
    // <- HomeKitLock::apStarted() <- Span::processSerialCommand` - a reset board, with
    // the access point never started. A leaked task costs one stack; this path costs
    // the whole onboarding flow.
    for (int waited = 0; waited < 3000 && !m_wsTaskGone.load(); waited += 100) {
      vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (m_wsTaskGone.load()) {
      m_wsTaskHandle = nullptr;
    } else {
      ESP_LOGW(TAG, "ws_send_task did not retire; leaving it and its queue alive "
                    "rather than deleting them");
      retireTheQueue = false;
    }
  }

  if (m_wsQueue && retireTheQueue) {
    WsFrame* frame = nullptr;
    while (xQueueReceive(m_wsQueue, &frame, 0) == pdPASS) {
      delete frame;
    }
    vQueueDelete(m_wsQueue);
    m_wsQueue = nullptr;
  }
  m_wsSuspended.store(false, std::memory_order_relaxed);

  ESP_LOGI(TAG, "WebServerManager ended");
}

bool WebServerManager::sessionCookieMatches(httpd_req_t* req) const {
  char sessionId[65] = {};
  size_t sessionIdLen = sizeof(sessionId);
  if (httpd_req_get_cookie_val(req, "sessionId", sessionId, &sessionIdLen) != ESP_OK) {
    return false;
  }
  // Compare the actual string length; do not rely on IDF's val_size including
  // (or excluding) the terminating NUL.
  const size_t gotLen = strnlen(sessionId, sizeof(sessionId) - 1);
  return gotLen == m_sessionId.size() &&
         sodium_memcmp(sessionId, m_sessionId.data(), gotLen) == 0;
}

bool WebServerManager::basicAuth(httpd_req_t* req){
  const auto cred = m_configManager.snapshot<espConfig::misc_config_t>();
  if(!cred.webAuthEnabled){
    return true;
  }
  // Once the browser has authenticated the page request, the unguessable
  // per-boot session cookie authenticates the SPA's follow-up API, asset and
  // WebSocket requests without triggering another Basic-auth prompt.
  if (sessionCookieMatches(req)) {
    return true;
  }
  size_t hdr_len = httpd_req_get_hdr_value_len(req, "Authorization");
  if(!(hdr_len > 0)){
    ESP_LOGD(TAG, "Authorization data not provided");
    return false;
  }
  std::string authReq; authReq.resize(hdr_len + 1);
  if(httpd_req_get_hdr_value_str(req, "Authorization", authReq.data(), authReq.size()) != ESP_OK){
    ESP_LOGD(TAG, "Invalid HTTP Header, authorization failed");
    return false;
  }
  std::scoped_lock lock(m_authDigestMutex);
  if (!m_authDigestValid || m_authDigestUser != cred.webUsername || m_authDigestPass != cred.webPassword) {
    const std::string userpass = fmt::format("{}:{}", cred.webUsername, cred.webPassword);
    // mbedtls_base64_encode reports the required buffer size including the
    // trailing NUL, and writes that NUL too. Size the string for it, encode
    // with the reported capacity, then trim to the actual payload length - the
    // old code kept the NUL inside the string, so the expected header was one
    // byte longer than the header any client can send and every login failed.
    size_t capacity = 0;
    esp_crypto_base64_encode(NULL, 0, &capacity, (const uint8_t*)userpass.c_str(), userpass.size());
    m_authDigest = "Basic ";
    m_authDigest.resize(6 + capacity);
    size_t written = 0;
    if (esp_crypto_base64_encode((uint8_t *)m_authDigest.data() + 6, capacity, &written,
                                 (const uint8_t *)userpass.c_str(), userpass.size()) == 0) {
      m_authDigest.resize(6 + written);
    }
    m_authDigestUser = cred.webUsername;
    m_authDigestPass = cred.webPassword;
    m_authDigestValid = true;
  }
  // Compare only the header bytes (authReq carries the API's trailing NUL in
  // its capacity-sized string) with libsodium's constant-time primitive.
  return basicAuth::authDigestMatches(
      std::string_view(m_authDigest), std::string_view(authReq.data(), hdr_len),
      [](const void *a, const void *b, size_t n) { return sodium_memcmp(a, b, n); });
}

// ============================================================================
// Route Setup
// ============================================================================

esp_err_t WebServerManager::ws_post_handshake_cb(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance) {
    return ESP_FAIL;
  }

  int sockfd = httpd_req_to_sockfd(req);
  ESP_LOGI(TAG, "WebSocket connection established: fd=%d", sockfd);
  instance->addWebSocketClient(sockfd);

  // Send initial device status & metrics
  instance->queue_ws_frame(sockfd, std::make_shared<std::string>(instance->getDeviceInfo()), HTTPD_WS_TYPE_TEXT);
  instance->queue_ws_frame(sockfd, std::make_shared<std::string>(instance->getDeviceMetrics()), HTTPD_WS_TYPE_TEXT);

  if (!esp_timer_is_active(instance->m_statusTimer)) {
    esp_timer_start_periodic(instance->m_statusTimer, 5000 * 1000);
  }

  std::deque<std::string> backlog;
  {
    std::scoped_lock lock(instance->m_wsBroadcastMutex);
    backlog.swap(instance->m_wsBroadcastBuffer);
    instance->m_wsBroadcastBytes = 0;
  }
  for (auto &message : backlog) {
    instance->queue_ws_frame(sockfd, std::make_shared<std::string>(std::move(message)), HTTPD_WS_TYPE_TEXT);
  }

  return ESP_OK;
}

// The log/OTA WebSocket route (`/ws`) is a build option, `CONFIG_EQIVA_SERVE_WS_ROUTE`,
// and off by default. It was turned off on 2026-12-06 while a portal load failure was
// being chased, for one reason and no other: the SPA opens that socket on every page
// load and keeps it for the whole visit, so it occupies one of the httpd sockets and its
// frames - every log line, since this fork set CONFIG_LOG_DEFAULT_LEVEL to INFO - are
// pushed on the same single httpd task that streams the page's assets.
//
// What is now known, and was not when the knob was cut: that retest settled nothing. The
// same `error in send : 11` -> `500 "TLS send error"` pair appeared on a build where this
// route could not be reached at all (BENCH.md, 19:27:05), so leaving it off buys no
// reliability - only headroom. What it costs is concrete: the live log page, the OTA
// progress frames and the pushed notifications stop working, and `scripts/ota-eq3.sh`
// cannot read `sysinfo`/`ota_info`, so its version and boot-slot checks skip instead of
// checking. The heap cost is measured rather than guessed (BENCH.md, check 40): one
// attached log client took a BLE-running board's internal heap from 16,072 B to
// 6,784 B. So the default stays n, and the classic ESP32 bench target opts in through
// `sdkconfig.defaults.esp32` - which leaves the S3 door builds on the heap profile they
// were measured with.
#ifdef CONFIG_EQIVA_SERVE_WS_ROUTE
static constexpr bool kServeWsRoute = true;
#else
static constexpr bool kServeWsRoute = false;
#endif

void WebServerManager::setupRoutes() {
  ESP_LOGI(TAG, "Setting up routes...");

  struct RouteConfig {
    const char *uri;
    httpd_method_t method;
    esp_err_t (*handler)(httpd_req_t *);
    void *ctx;
    bool is_ws = false;
  };

  RouteConfig routes[] = {
      // Static files
      {"/static/*", HTTP_GET, handleStaticFiles, this},
      {"/assets/*", HTTP_GET, handleStaticFiles, this},

      // Configuration endpoints
      {"/config", HTTP_GET, handleGetConfig, this},
      {"/config/clear", HTTP_POST, handleClearConfig, this},
      {"/config/save", HTTP_POST, handleSaveConfig, this},
      {"/eth_get_config", HTTP_GET, handleGetEthConfig, this},
      {"/nfc_get_presets", HTTP_GET, handleGetNfcPresets, this},

      // Action endpoints
      {"/reboot_device", HTTP_POST, handleReboot, this},
      {"/factory_reset", HTTP_POST, handleFactoryReset, this},
      {"/reset_hk_pair", HTTP_GET, handleHKReset, this},
      {"/reset_wifi_cred", HTTP_POST, handleWifiReset, this},
      {"/reset_wifi_cred", HTTP_GET, handleWifiReset, this},
      {"/start_config_ap", HTTP_GET, handleStartConfigAP, this},

      // WebSocket
      {"/ws", HTTP_GET, handleWebSocket, this, true},

      // OTA endpoints
      {"/ota/*", HTTP_POST, handleOTAUpload, this},

      // Certificate endpoints
      {"/certificates", HTTP_POST, handleCertificateUpload, this},
      {"/certificates", HTTP_GET, handleCertificateStatus, this},
      {"/certificates", HTTP_DELETE, handleCertificateDelete, this},

      // EQIVA lock endpoints
      {"/eqiva/status", HTTP_GET, handleEqivaStatus, this},
      {"/eqiva/action", HTTP_POST, handleEqivaAction, this},
      {"/eqiva/pair", HTTP_POST, handleEqivaPair, this},
      {"/eqiva/settings", HTTP_POST, handleEqivaSettings, this},
      {"/eqiva/forget", HTTP_POST, handleEqivaForget, this},
      // What the web partition actually holds, hashed: the push script compares it
      // against what the build produced and sends only the files that differ.
      // Registered before the `/*` catch-all, which would serve it as a file.
      {"/eqiva/webassets", HTTP_GET, handleWebAssets, this},

      {"/setup/ready", HTTP_GET, handleSetupReady, this},

#if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH && CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF
      // The crash report. A board in a sealed door has no cable, and until now the
      // panic backtrace went only to the console, so every crash discussion in
      // docs/eqiva/BENCH.md had to reason from heap figures instead of the fault
      // itself. The panic handler already writes a full ELF coredump to the
      // `coredump` partition (CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH, 256 KiB in
      // with_ota_8mb.csv); nothing read it back. These three routes serve it, describe
      // it, and clear it once it has been collected, so the next crash is unambiguous.
      {"/debug/coredump", HTTP_GET, handleCoredump, this},
      {"/debug/coredump", HTTP_DELETE, handleCoredumpErase, this},
      {"/debug/coredump/info", HTTP_GET, handleCoredumpInfo, this},
#endif
      // The cheap half of watching this board, for a poll that runs every few seconds.
      // See the handler for why this exists separately from /eqiva/status.
      {"/debug/watch", HTTP_GET, handleWatch, this},
      // Raw text panic box read: no cJSON/std::string, so it is safe to fetch even
      // when the default heap is what killed the previous boot.
      {"/debug/panicbox", HTTP_GET, handlePanicBox, this},
      // Read-only GPIO allocator query, for checking pin ownership without serial.
      {"/debug/gpio", HTTP_GET, handleDebugGpio, this},

      // Catch-all (must be last)
      {"/*", HTTP_GET, handleRootOrHash, this}};

  for (auto &r : routes) {
    if (!kServeWsRoute && strcmp(r.uri, "/ws") == 0) {
      continue;   // see kServeWsRoute
    }
    httpd_uri_t uri = {.uri = r.uri,
                       .method = r.method,
                       .handler = r.handler,
                       .user_ctx = r.ctx};
#ifdef CONFIG_HTTPD_WS_SUPPORT
    uri.is_websocket = r.is_ws;
    if (r.is_ws) {
      uri.ws_post_handshake_cb = ws_post_handshake_cb;
    }
#endif
    esp_err_t err = httpd_register_uri_handler(m_server, &uri);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to register URI %s: %s", r.uri, esp_err_to_name(err));
    }
  }
  ESP_LOGI(TAG, "Routes setup complete");
}

// ============================================================================
// Captive Portal Route Setup
// ============================================================================

/**
 * @brief Whether the captive portal has already put the board on the home network.
 *
 * Set by the portal's save path, cleared whenever the captive route table is put
 * up again (every time the setup access point starts). It is what lets the
 * catch-all handler tell the two states apart: before a save, the Apple
 * connectivity probe has to be answered with the 302 to the portal - that is what
 * makes the portal window appear at all - and after a save it has to be answered
 * with Apple's own success body, which is what makes iOS hand links over to
 * Safari. See handleCaptivePortal().
 */
static std::atomic<bool> captiveHandoffDone{false};

void WebServerManager::setupCaptivePortalRoutes() {
  ESP_LOGI(TAG, "Setting up captive portal routes...");
  captiveHandoffDone.store(false);

  struct RouteConfig {
    const char *uri;
    httpd_method_t method;
    esp_err_t (*handler)(httpd_req_t *);
    void *ctx;
    bool isWebSocket = false;
  };

  RouteConfig routes[] = {
      // Captive portal API endpoints
      {"/captive_portal_config", HTTP_GET, handleGetCaptivePortalConfig, this},
      {"/captive_portal_config", HTTP_POST, handleSaveCaptivePortalConfig, this},
      {"/setup/finish", HTTP_POST, handleFinishWifiSetup, this},
      {"/nfc_get_presets", HTTP_GET, handleGetNfcPresets, this},
      {"/eth_get_config", HTTP_GET, handleGetEthConfig, this},
      {"/wifi_scan", HTTP_GET, handleWifiScan, this},
      {"/reboot_device", HTTP_POST, handleReboot, this},
      // Static files needed for the captive portal UI
      {"/static/*", HTTP_GET, handleStaticFiles, this},
      {"/assets/*", HTTP_GET, handleStaticFiles, this},

      // The EQIVA lock endpoints, so a phone joined to the access point can
      // register a Key Card and actuate the lock without ever joining the home
      // network first. Deliberately the same handlers as the LAN route table: one
      // behaviour, one set of checks, no captive-portal-only variant to drift.
      {"/eqiva/status", HTTP_GET, handleEqivaStatus, this},
      {"/eqiva/action", HTTP_POST, handleEqivaAction, this},
      {"/eqiva/pair", HTTP_POST, handleEqivaPair, this},
      {"/eqiva/settings", HTTP_POST, handleEqivaSettings, this},
      {"/eqiva/forget", HTTP_POST, handleEqivaForget, this},

      // The captive portal page itself
      {"/captive-portal", HTTP_GET, handleRootOrHash, this},

      // The lock page too, and it has to be listed: the catch-all below answers
      // every other GET with a 302 to the portal, so without this line there is
      // no way to reach the pairing page while the access point is up - not by
      // typing http://<ap>/eqiva, not by a link. Measured on the bench
      // (2026-12-02): pairing from the phone's own Safari worked, and that is the
      // only container where the camera capture works at all, since iOS shows
      // this page in a Captive Network Assistant window that cannot open a camera
      // sheet. Same shell handler as the portal: the SPA routes the path itself.
      {"/eqiva", HTTP_GET, handleRootOrHash, this},

      // The log and status stream, so a laptop on the home network can watch an
      // onboarding run while it is happening. Without this the one moment worth
      // observing is the one moment that is blind: measured 2026-12-02, during a
      // setup-access-point run the board answered plain HTTP on its LAN address
      // (GET / -> 302 /captive-portal, /eqiva/status fine) while every WebSocket
      // reconnect failed with close code 1002, because /ws was not on this table.
      // Same exposure as the portal page itself, which already accepts Wi-Fi
      // credentials from whoever is on that access point.
      {"/ws", HTTP_GET, handleWebSocket, this, true},


      // Catch-all redirect to captive portal (must be last)
      {"/*", HTTP_GET, handleCaptivePortal, this}};

  for (auto &r : routes) {
    if (!kServeWsRoute && strcmp(r.uri, "/ws") == 0) {
      continue;   // see kServeWsRoute
    }
    httpd_uri_t uri = {.uri = r.uri,
                       .method = r.method,
                       .handler = r.handler,
                       .user_ctx = r.ctx,
                       .is_websocket = r.isWebSocket,
                       .handle_ws_control_frames = false,
                       .supported_subprotocol = nullptr};
    esp_err_t err = httpd_register_uri_handler(m_server, &uri);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to register captive portal URI %s: %s", r.uri, esp_err_to_name(err));
    }
  }
  ESP_LOGI(TAG, "Captive portal routes setup complete");
}

// ============================================================================
// Utility Methods
// ============================================================================

// Every httpd session teardown removes any WebSocket entry for that fd before
// the descriptor can be reused by a plain HTTP connection. Without this a
// cleanly-closed WebSocket left a stale fd in m_wsClients; ws_send_task could
// then write raw WebSocket frames onto the next HTTP connection that received
// the reused fd (observed corrupting an OTA POST with HTTP/0.9).
void WebServerManager::httpdCloseCallback(httpd_handle_t hd, int sockfd) {
  WebServerManager *instance =
      static_cast<WebServerManager *>(httpd_get_global_user_ctx(hd));
  if (instance) {
    instance->removeWebSocketClient(sockfd);
  }
  close(sockfd);
}

WebServerManager *WebServerManager::getInstance(httpd_req_t *req) {
  WebServerManager *instance = static_cast<WebServerManager *>(req->user_ctx);
  // Every request handler that touches this object reaches it through here, so this
  // is the one place that can record "someone is using the web UI" without each
  // handler having to remember to do it. That stamp is what the Wi-Fi-loss recovery
  // reads before it reboots a portal (main/include/WifiLossRecovery.hpp), so a
  // handler that forgets it makes the board cut a person off mid-form.
  //
  // Deliberately not stamped by handleCaptivePortal(): that is where Apple's
  // connectivity probe lands, and iOS sends it about every 40 s for as long as its
  // captive window is open. Counting it would keep an abandoned portal open forever.
  if (instance) {
    instance->touchActivity();
  }
  return instance;
}

void WebServerManager::touchActivity() {
  m_lastRequestMs.store(static_cast<uint32_t>(esp_timer_get_time() / 1000),
                        std::memory_order_relaxed);
}

esp_err_t WebServerManager::sendAuthFailure(httpd_req_t *req) {
  ESP_LOGE(TAG, "HTTP Authorization failed!");
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Connection", "keep-alive");
  httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"Polaris\"");
  httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, NULL);
  return ESP_OK;
}

// ============================================================================
// Static File Handler
// ============================================================================

esp_err_t WebServerManager::handleStaticFiles(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if(!instance->basicAuth(req)){
    return sendAuthFailure(req);
  }
  FsReadGuard fsGuard(instance);
  if (!fsGuard.ok()) {
    return sendFsBusy(req);
  }
  const char *last_slash = strrchr(req->uri, '/');
  const char *filename = last_slash ? last_slash + 1 : req->uri;
  std::string filepath = req->uri;
  bool use_compressed = false;
  if (strlen(filename) == 0){
    filename = "/index.html.gz";
    use_compressed = true;
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
  } else {
    httpd_resp_set_hdr(req, "Cache-Control", "public, max-age=31536000, immutable");
  }

  // Check for gzip compressed version
  if (str_ends_with(filename, ".js") || str_ends_with(filename, ".css")) {
    size_t accept_len = httpd_req_get_hdr_value_len(req, "Accept-Encoding");
    if (accept_len > 0 && accept_len < 256) {
      char hdr[256];
      if (httpd_req_get_hdr_value_str(req, "Accept-Encoding", hdr, sizeof(hdr)) == ESP_OK) {
        if (strstr(hdr, "gzip") != nullptr) {
          std::string compressed = filepath + ".gz";
          if (LittleFS.exists(compressed.c_str())) {
            use_compressed = true;
            filepath = compressed;
          }
        }
      }
    }
  }

  if (!LittleFS.exists(filepath.c_str())) {
    httpd_resp_send_404(req);
    return ESP_FAIL;
  }
  const size_t freeBeforeResponse =
      heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  File file = LittleFS.open(filepath.c_str(), "r");
  if (!file) {
    httpd_resp_send_404(req);
    return ESP_FAIL;
  }
  if (!file.setBufferSize(kFileBufferBytes)) {
    ESP_LOGW(TAG, "Could not set %u B file buffer for %s",
             static_cast<unsigned>(kFileBufferBytes), filepath.c_str());
    file.close();
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }

  // Determine content type
  const char *content_type = "text/plain";
  if (str_ends_with(filename, ".html"))
    content_type = "text/html";
  else if (str_ends_with(filename, ".css"))
    content_type = "text/css";
  else if (str_ends_with(filename, ".js"))
    content_type = "application/javascript";
  else if (str_ends_with(filename, ".json"))
    content_type = "application/json";
  else if (str_ends_with(filename, ".png"))
    content_type = "image/png";
  else if (str_ends_with(filename, ".jpg") || str_ends_with(filename, ".jpeg"))
    content_type = "image/jpeg";
  else if (str_ends_with(filename, ".ico"))
    content_type = "image/x-icon";
  else if (str_ends_with(filename, ".webp"))
    content_type = "image/webp";

  httpd_resp_set_type(req, content_type);
  httpd_resp_set_hdr(req, "Connection", "keep-alive");
  if (use_compressed)
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");

  size_t bytes_read;
  esp_err_t err = ESP_OK;
  while ((bytes_read = file.read((uint8_t *)s_staticFileChunk, kStaticFileChunkBytes)) > 0) {
      err = httpd_resp_send_chunk(req, s_staticFileChunk, bytes_read);
      if (err != ESP_OK) break;
  }

  file.close();
  if (err != ESP_OK) {
      // Headers (and possibly part of this chunk) are already on the wire.
      // Return the error so httpd closes the incomplete response immediately.
      ESP_LOGW(TAG, "Asset transfer interrupted: %s", req->uri);
      return err;
  }
  err = httpd_resp_send_chunk(req, NULL, 0); // End chunked stream cleanly
  if (err == ESP_OK) {
    waitForHttpResponseDrain(freeBeforeResponse);
  }
  return err;
}

/**
 * @brief Serve the single-page application entry (app.html) for root/hash requests.
 *
 * Authenticates the request, issues a sessionId cookie when different from the server's session,
 * sets appropriate response headers, and streams /app.html from LittleFS in chunks.
 *
 * @param req The HTTP request to handle.
 * @return esp_err_t ESP_OK on successful send; ESP_FAIL if authentication fails, the file is missing, or a send error occurs.
 */
esp_err_t WebServerManager::handleRootOrHash(httpd_req_t *req) {
  WebServerManager* instance = getInstance(req);
  if(!instance->basicAuth(req)){
    return sendAuthFailure(req);
  }
  std::string sessionCookie;
  if(!instance->sessionCookieMatches(req)){
    sessionCookie =
        fmt::format("sessionId={}; Path=/; HttpOnly; SameSite=Strict", instance->m_sessionId);
    httpd_resp_set_hdr(req, "Set-Cookie", sessionCookie.c_str());
  }

  FsReadGuard fsGuard(instance);
  if (!fsGuard.ok()) {
    return sendFsBusy(req);
  }
  const size_t freeBeforeResponse =
      heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  File file = LittleFS.open("/index.html.gz", "r");
  if (!file) {
    httpd_resp_send_404(req);
    return ESP_FAIL;
  }
  if (!file.setBufferSize(kFileBufferBytes)) {
    file.close();
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }
  httpd_resp_set_type(req, "text/html");
  httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
  httpd_resp_set_hdr(req, "Connection", "keep-alive");
  httpd_resp_set_hdr(req, "Content-Encoding", "gzip");

  size_t bytes_read;
  while ((bytes_read = file.read((uint8_t *)s_staticFileChunk, kStaticFileChunkBytes)) > 0) {
    if (httpd_resp_send_chunk(req, s_staticFileChunk, bytes_read) != ESP_OK) {
      file.close();
      return ESP_FAIL;
    }
  }
  file.close();
  const esp_err_t endErr = httpd_resp_send_chunk(req, NULL, 0);
  if (endErr == ESP_OK) {
    waitForHttpResponseDrain(freeBeforeResponse);
  }
  return endErr;
}

// ============================================================================
// Configuration Handlers
// ============================================================================

esp_err_t WebServerManager::handleGetConfig(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if(!instance->basicAuth(req)){
    return sendAuthFailure(req);
  }
  if (!instance) {
    httpd_resp_send_500(req);
    return ESP_OK;
  }

  char query[256], type_param[64];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
      httpd_query_key_value(query, "type", type_param, sizeof(type_param)) !=
          ESP_OK) {
    return sendJsonError(req, "Missing 'type' parameter");
  }

  std::string type = type_param;
  JsonGuard dataGuard(nullptr);

  if (type == "mqtt") {
    std::string s = instance->m_configManager.serializeToJson<espConfig::mqttConfig_t>();
    dataGuard.reset(cJSON_Parse(s.c_str()));
  } else if (type == "misc") {
    std::string s = instance->m_configManager.serializeToJson<espConfig::misc_config_t>();
    dataGuard.reset(cJSON_Parse(s.c_str()));
  } else if (type == "actions"){
    std::string s = instance->m_configManager.serializeToJson<espConfig::actions_config_t>();
    dataGuard.reset(cJSON_Parse(s.c_str()));
  } else if (type == "hkinfo") {
    const auto readerData = instance->m_readerDataManager.snapshot();
    JsonGuard hkInfo(cJSON_CreateObject());
    char hexBuf[80];
    formatHexBytes(readerData.identity.group_identifier.data(),
                   readerData.identity.group_identifier.size(), hexBuf, sizeof(hexBuf));
    cJSON_AddStringToObject(hkInfo.get(), "group_identifier", hexBuf);
    formatHexBytes(readerData.identity.sub_identifier.data(),
                   readerData.identity.sub_identifier.size(), hexBuf, sizeof(hexBuf));
    cJSON_AddStringToObject(hkInfo.get(), "unique_identifier", hexBuf);

    JsonGuard controllersArray(cJSON_CreateArray());
    int controllerCount = 0;
    for (auto it = homeSpan.controllerListBegin(); it != homeSpan.controllerListEnd(); ++it) {
      ++controllerCount;
      JsonGuard controllerJson(cJSON_CreateObject());
      formatHexBytes(it->getID(), 36, hexBuf, sizeof(hexBuf));
      cJSON_AddStringToObject(controllerJson.get(), "id", hexBuf);
      cJSON_AddBoolToObject(controllerJson.get(), "admin", it->isAdmin());
      cJSON_AddItemToArray(controllersArray.get(), controllerJson.release());
    }
    cJSON_AddBoolToObject(hkInfo.get(), "paired", controllerCount > 0);
    cJSON_AddItemToObject(hkInfo.get(), "controllers", controllersArray.release());

    JsonGuard issuersArray(cJSON_CreateArray());
    for (const auto &issuer : readerData.issuers) {
      JsonGuard issuerJson(cJSON_CreateObject());
      formatHexBytes(issuer.id.data(), issuer.id.size(), hexBuf, sizeof(hexBuf));
      cJSON_AddStringToObject(issuerJson.get(), "issuerId", hexBuf);
      
      JsonGuard endpointsArray(cJSON_CreateArray());
      for (const auto &endpoint : issuer.endpoints) {
        JsonGuard ep(cJSON_CreateObject());
        formatHexBytes(endpoint.id.data(), endpoint.id.size(), hexBuf, sizeof(hexBuf));
        cJSON_AddStringToObject(ep.get(), "endpointId", hexBuf);
        cJSON_AddItemToArray(endpointsArray.get(), ep.release());
      }
      cJSON_AddItemToObject(issuerJson.get(), "endpoints", endpointsArray.release());
      cJSON_AddItemToArray(issuersArray.get(), issuerJson.release());
    }
    cJSON_AddItemToObject(hkInfo.get(), "issuers", issuersArray.release());
    dataGuard = std::move(hkInfo);
  } else {
    return sendJsonError(req, "Invalid 'type' parameter");
  }

  JsonBuilder response = JsonBuilder::object();
  response.addBool("success", true);
  response.addItem("data", std::move(dataGuard));
  (void)sendJsonGuard(req, response.extractGuard());
  return ESP_OK;
}

esp_err_t WebServerManager::handleGetNfcPresets(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if(!instance->basicAuth(req)){
    return sendAuthFailure(req);
  }
  if (!instance) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }

  JsonBuilder presets = JsonBuilder::object();
  presets.withArray("presets", [&](JsonBuilder& presetsArray) {
    for (auto &&v : nfcGpioPinsPresets) {
      JsonBuilder preset = JsonBuilder::object();
      preset.addString("name", v.name);
      preset.addNumber("type", v.type);
      preset.withArray("gpioPins", [&](JsonBuilder& gpioArray) {
        for (auto &&pin : v.gpioPins) {
          gpioArray.addItemToArray(JsonGuard(cJSON_CreateNumber(pin)));
        }
      });
      preset.addNumber("irqPin", v.irqPin);
      preset.addNumber("venPin", v.venPin);
      presetsArray.addItemToArray(std::move(preset).release());
    }
  });
  JsonBuilder response = JsonBuilder::object();
  response.addItem("data", std::move(presets).release());
  response.addBool("success", true);

  (void)sendJsonGuard(req, response.extractGuard());
  return ESP_OK;
}

esp_err_t WebServerManager::handleGetEthConfig(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if(!instance->basicAuth(req)){
    return sendAuthFailure(req);
  }
  if (!instance) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }

  JsonBuilder eth_config = JsonBuilder::object();

  // Supported chips
  eth_config.withArray("supportedChips", [&](JsonBuilder& chipsArray) {
    for (auto &&v : eth_config_ns::supportedChips) {
      JsonBuilder chip = JsonBuilder::object();
      chip.addString("name", v.name);
      chip.addBool("emac", v.emac);
      chip.addNumber("phy_type", v.phy_type);
      chipsArray.addItemToArray(std::move(chip).release());
    }
  });

  // Board presets
  eth_config.withArray("boardPresets", [&](JsonBuilder& boardPresetsArray) {
    for (auto &&v : eth_config_ns::boardPresets) {
      JsonBuilder preset = JsonBuilder::object();
      preset.addString("name", v.name);

      preset.withObject("ethChip", [&](JsonBuilder& chip) {
        chip.addString("name", v.ethChip.name);
        chip.addBool("emac", v.ethChip.emac);
        chip.addNumber("phy_type", v.ethChip.phy_type);
      });

      if(v.ethChip.emac){
#if CONFIG_ETH_USE_ESP32_EMAC
        preset.withObject("rmii_conf", [&](JsonBuilder& rmii_conf) {
          rmii_conf.addNumber("phy_addr", v.rmii_conf.phy_addr);
          rmii_conf.addNumber("pin_mcd", v.rmii_conf.pin_mcd);
          rmii_conf.addNumber("pin_mdio", v.rmii_conf.pin_mdio);
          rmii_conf.addNumber("pin_power", v.rmii_conf.pin_power);
          rmii_conf.addNumber("pin_rmii_clock", v.rmii_conf.pin_rmii_clock);
        });
#endif
      } else {
        preset.withObject("spi_conf", [&](JsonBuilder& spi_conf) {
          spi_conf.addNumber("spi_freq_mhz", v.spi_conf.spi_freq_mhz);
          spi_conf.addNumber("pin_cs", v.spi_conf.pin_cs);
          spi_conf.addNumber("pin_irq", v.spi_conf.pin_irq);
          spi_conf.addNumber("pin_rst", v.spi_conf.pin_rst);
          spi_conf.addNumber("pin_sck", v.spi_conf.pin_sck);
          spi_conf.addNumber("pin_miso", v.spi_conf.pin_miso);
          spi_conf.addNumber("pin_mosi", v.spi_conf.pin_mosi);
        });
      }
      boardPresetsArray.addItemToArray(std::move(preset).release());
    }
  });

  eth_config.addBool("ethEnabled", instance->m_configManager.snapshot<espConfig::misc_config_t>().ethernetEnabled);
  eth_config.addNumber("numSpiBuses", SPI_HOST_MAX - 1);

  JsonBuilder response = JsonBuilder::object();
  response.addBool("success", true);
  response.addItem("data", std::move(eth_config).release());
  (void)sendJsonGuard(req, response.extractGuard());
  return ESP_OK;
}

/**
 * @brief Handle an HTTP request to save a configuration object for a given config type.
 *
 * Processes the request's "type" query parameter and JSON body, validates the payload
 * against the current configuration schema, applies updates, persists the configuration,
 * publishes relevant configuration change events, and sends an appropriate JSON HTTP response.
 * May trigger a device reboot when certain configuration keys change.
 *
 * @param req The HTTP request containing the query parameter `type=<mqtt|misc|actions>` and
 *            a JSON body with the configuration fields to update.
 * @return esp_err_t `ESP_OK` if the configuration was saved and applied; `ESP_FAIL` otherwise.
 */
esp_err_t WebServerManager::handleSaveConfig(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if(!instance->basicAuth(req)){
    return sendAuthFailure(req);
  }
  if (!instance) {
    httpd_resp_send_500(req);
    return ESP_OK;
  }
  if (instance->rejectIfBusy(req)) {
    return ESP_OK;
  }

  char query[256], type_param[64];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
      httpd_query_key_value(query, "type", type_param, sizeof(type_param)) != ESP_OK) {
    return sendJsonError(req, "Missing 'type' parameter");
  }

  const size_t max_content_size = 2048;
  std::vector<char> content(max_content_size, 0);
  // Buffer holds max_content_size bytes including the NUL terminator.
  const HttpBodyReadOutcome body = readHttpBody(req, content, max_content_size - 1);
  if (body.error != httpbody::ReadError::None) {
    return sendJsonError(req, body.message, body.status);
  }

  JsonGuard obj(cJSON_Parse(content.data()));
  if (!obj) {
    instance->sendJsonError(req, "Invalid JSON");
    return ESP_OK;
  }

  std::string type = type_param;
  JsonGuard configSchema(nullptr);

  if (type == "mqtt") {
    std::string s = instance->m_configManager.serializeToJson<espConfig::mqttConfig_t>();
    configSchema.reset(cJSON_Parse(s.c_str()));
  } else if (type == "misc") {
    std::string s = instance->m_configManager.serializeToJson<espConfig::misc_config_t>();
    configSchema.reset(cJSON_Parse(s.c_str()));
  } else if (type == "actions") {
    std::string s = instance->m_configManager.serializeToJson<espConfig::actions_config_t>();
    configSchema.reset(cJSON_Parse(s.c_str()));
  } else {
    return sendJsonError(req, "Invalid 'type' parameter");
  }

  if (!validateRequest(req, configSchema.get(), obj.get())) {
    return ESP_OK; // validateRequest already sent a full error response
  }

  bool success = false, rebootNeeded = false;
  std::string rebootMsg, errorMsg;

  cJSON *it = obj.get()->child;
  if (it == NULL) {
    return sendJsonError(req, "Received empty object, nothing to save");
  }
  
  // Safe string representation that cleans itself up
  std::string data_str = to_string_unformatted(obj);
  std::string result;

  // Change events are only published by ConfigManager after the candidate has
  // been validated, written and committed (and the config lock released), so
  // a failed save never announces a change and a reader never sees half of it.
  auto publishChanges = [&]() {
    for (cJSON *item = obj.get()->child; item != NULL; item = item->next) {
      cJSON *configSchemaItem = cJSON_GetObjectItem(configSchema.get(), item->string);
      if (cJSON_Compare(item, configSchemaItem, true)) {
        continue;
      }

      const std::string keyStr = item->string;

      if (keyStr == "setupCode") {
        EventValueChanged s{.name = keyStr, .str = item->valuestring};
        std::vector<uint8_t> d;
        alpaca::serialize(s, d);
        HomekitEvent event{.type = HomekitEventType::SETUP_CODE_CHANGED, .data = d};
        std::vector<uint8_t> event_data;
        alpaca::serialize(event, event_data);
        AppEventLoop::publish(HK_EVENT, HK_INTERNAL_EVENT, event_data.data(), event_data.size());
      } else if (keyStr == "nfcNeopixelPin") {
        rebootNeeded = true;
        rebootMsg = "Pixel GPIO pin changed, reboot needed! Rebooting...";
      } else if (str_ends_with(keyStr.c_str(), "Pin")) {
        EventValueChanged s{.name = keyStr, .oldValue = (uint8_t)configSchemaItem->valueint, .newValue = (uint8_t)item->valueint};
        std::vector<uint8_t> d;
        alpaca::serialize(s, d);
        AppEventLoop::publish(HW_EVENT, HW_CONFIG_CHANGED, d.data(), d.size());
      } else if (keyStr == "btrLowStatusThreshold") {
        EventValueChanged s{.name = "btrLowThreshold", .newValue = (uint8_t)item->valueint};
        std::vector<uint8_t> d;
        alpaca::serialize(s, d);
        HomekitEvent event{.type = HomekitEventType::BTR_PROP_CHANGED, .data = d};
        std::vector<uint8_t> event_data;
        alpaca::serialize(event, event_data);
        AppEventLoop::publish(HK_EVENT, HK_INTERNAL_EVENT, event_data.data(), event_data.size());
      } else if (keyStr == "neoPixelType") {
        rebootNeeded = true;
        rebootMsg = "Pixel Type changed, reboot needed! Rebooting...";
      }
    }
  };

  if (type == "mqtt") {
    success = instance->m_configManager.updateAndSaveFromJson<espConfig::mqttConfig_t>(
        data_str, result, publishChanges);
    if (success) {
      rebootNeeded = true;
      rebootMsg = "MQTT config saved, reboot needed! Rebooting...";
    }
  } else if (type == "misc") {
    success = instance->m_configManager.updateAndSaveFromJson<espConfig::misc_config_t>(
        data_str, result, publishChanges);
    if (success) {
      rebootNeeded = true;
      rebootMsg = "Misc config saved, reboot needed! Rebooting...";
    }
  } else if (type == "actions") {
    success = instance->m_configManager.updateAndSaveFromJson<espConfig::actions_config_t>(
        data_str, result, publishChanges);
  }

  if (success) {
    JsonBuilder res = JsonBuilder::object();
    res.addBool("success", true);
    res.addString("message", rebootNeeded ? rebootMsg.c_str() : "Saved and applied!");
    JsonGuard dataPtr(cJSON_Parse(result.c_str()));
    res.addItem("data", std::move(dataPtr));
    (void)sendJsonGuard(req, res.extractGuard());
    if (rebootNeeded) {
      vTaskDelay(pdMS_TO_TICKS(1000));
      esp_restart();
    }
  } else {
    JsonBuilder res = JsonBuilder::object();
    res.addBool("success", false);
    res.addString("error", errorMsg.empty() ? "Unable to save config!" : errorMsg.c_str());
    httpd_resp_set_status(req, HTTPD_500);
    (void)sendJsonGuard(req, res.extractGuard());
  }
  return ESP_OK;
}

bool WebServerManager::validateRequest(httpd_req_t *req, cJSON *currentData, cJSON *obj) {
  bool overrideStrapping = false;
  cJSON *ovrStrItem = cJSON_GetObjectItem(obj, "overrideStrappingRestriction");
  if (!ovrStrItem) ovrStrItem = cJSON_GetObjectItem(currentData, "overrideStrappingRestriction");

  if (ovrStrItem) {
    overrideStrapping = cJSON_IsBool(ovrStrItem) && cJSON_IsTrue(ovrStrItem);
  } else {
    overrideStrapping = getInstance(req)->m_configManager.snapshot<espConfig::misc_config_t>().overrideStrappingRestriction;
  }

  cJSON *readerTypeItem = cJSON_GetObjectItem(obj, "nfcReaderType");
  const uint8_t effectiveReaderType =
      (readerTypeItem && cJSON_IsNumber(readerTypeItem))
          ? static_cast<uint8_t>(readerTypeItem->valueint)
          : getInstance(req)->m_configManager.snapshot<espConfig::misc_config_t>().nfcReaderType;

  cJSON *it = obj->child;
  while (it) {
    std::string keyStr = it->string;
    cJSON *existingValue = cJSON_GetObjectItem(currentData, keyStr.c_str());

    if (!existingValue) {
      std::string msg = "\"" + keyStr + "\" is not a valid configuration key.";
      sendJsonError(req, msg);
      return false;
    }

    cJSON *incomingValue = it;
    bool typeOk = false;
    if (cJSON_IsString(existingValue))
      typeOk = cJSON_IsString(incomingValue);
    else if (cJSON_IsObject(existingValue))
      typeOk = cJSON_IsObject(incomingValue);
    else if (cJSON_IsArray(existingValue))
      typeOk = cJSON_IsArray(incomingValue);
    else if (cJSON_IsBool(existingValue))
      typeOk = cJSON_IsBool(incomingValue) ||
               (cJSON_IsNumber(incomingValue) &&
                (incomingValue->valueint == 0 || incomingValue->valueint == 1));
    else if (cJSON_IsNumber(existingValue))
      typeOk = cJSON_IsNumber(incomingValue);

    if (!typeOk) {
      char *valueStr = cJSON_PrintUnformatted(incomingValue);
      std::unique_ptr<char, decltype(&cJSON_free)> valueStrGuard(valueStr, &cJSON_free);
      std::string msg = "Invalid type for key \"" + keyStr + "\". Received: " + std::string(valueStr ? valueStr : "null");
      sendJsonError(req, msg);
      return false;
    }

    if (keyStr == "deviceName") {
      const std::string raw = incomingValue->valuestring ? incomingValue->valuestring : "";
      std::string normalized;
      if (!device_identity::normalizeDisplayName(raw, &normalized)) {
        sendJsonError(req, "Device name must be 1-64 printable characters.");
        return false;
      }
      if (!cJSON_SetValuestring(incomingValue, normalized.c_str())) {
        sendJsonError(req, "Failed to normalize device name.");
        return false;
      }
    }
    // WPA2 passphrases are 8..63 characters; an invalid saved AP password
    // would make softAP() fail later. Empty keeps the AP open.
    if (keyStr == "accessPointPassword") {
      const std::string password = incomingValue->valuestring;
      if (!password.empty() && (password.size() < 8 || password.size() > 63)) {
        sendJsonError(req, "Access point password must be empty or 8-63 characters.");
        return false;
      }
    }
    if (keyStr == "wifiTxPowerDbm") {
      if (!cJSON_IsNumber(incomingValue) ||
          (incomingValue->valuedouble != 11.0 && incomingValue->valuedouble != 14.0)) {
        sendJsonError(req, "Wi-Fi TX power limit must be 11 or 14 dBm.");
        return false;
      }
    }
    // Setup code validation
    if (keyStr == "setupCode") {
      // Type check above already guarantees cJSON_IsString
      std::string code = incomingValue->valuestring;
      if (code.length() != 8 ||
          std::find_if(code.begin(), code.end(), [](unsigned char c) {
            return !std::isdigit(c);
          }) != code.end()) {
        std::string msg =
            "\"" + code + "\" is not valid. Must be an 8-digit number.";
        sendJsonError(req, msg);
        return false;
      }
      static constexpr std::array<const char*, 12> kWeakCodes = {
        "00000000","11111111","22222222","33333333","44444444","55555555",
        "66666666","77777777","88888888","99999999","12345678","87654321"
      };
      if (std::find(kWeakCodes.begin(), kWeakCodes.end(), code) != kWeakCodes.end()) {
        sendJsonError(req, "\"" + code + "\" is too simple to use as a Setup Code.");
        return false;
      }
      if (homeSpan.controllerListBegin() != homeSpan.controllerListEnd() &&
          code.compare(cJSON_GetStringValue(existingValue)) != 0) {
        sendJsonError(req, "Setup Code can only be set if no devices are paired");
        return false;
      }
    }
    // Pin validation
    else if (str_ends_with(keyStr.c_str(), "Pin")) {
      // IRQ/VEN only exist on the PN7161 reader; for other reader types the
      // values are meaningless and must not fail validation.
      const bool nfcReaderPins = keyStr == "nfcIrqPin" || keyStr == "nfcVenPin";
      if (nfcReaderPins && effectiveReaderType != 1) {
        it = it->next;
        continue;
      }
      // Reject anything outside uint8_t range BEFORE truncating, so a value
      // like 256 can't wrap to a valid-looking pin (0) and slip past both
      // the GPIO-validity check and the ownership check below.
      if (incomingValue->valueint < 0 || incomingValue->valueint > 255) {
        std::string msg = std::to_string(incomingValue->valueint) +
                          " is not a valid GPIO Pin for \"" + keyStr + "\".";
        sendJsonError(req, msg);
        return false;
      }

      const uint8_t incomingPin = static_cast<uint8_t>(incomingValue->valueint);

      // Input roles may use input-only GPIOs (e.g. GPIO34-39 on classic ESP32).
      const bool input_role = keyStr == "controlPin" || keyStr == "hkAltActionInitPin" ||
                              keyStr == "nfcIrqPin";
      if (incomingPin != 255 &&
          (!GPIO_IS_VALID_GPIO(incomingPin) ||
           (!input_role && !GPIO_IS_VALID_OUTPUT_GPIO(incomingPin)))) {
        std::string msg = std::to_string(incomingPin) +
                          " is not a valid GPIO Pin for \"" + keyStr + "\".";
        sendJsonError(req, msg);
        return false;
      }

      if (nfcReaderPins && effectiveReaderType == 1) {
        cJSON *gpioPinsItem = cJSON_GetObjectItem(obj, "nfcGpioPins");
        if (gpioPinsItem && cJSON_IsArray(gpioPinsItem)) {
          bool dup = false;
          cJSON *gp = NULL;
          cJSON_ArrayForEach(gp, gpioPinsItem) {
            if (cJSON_IsNumber(gp) && gp->valueint >= 0 && gp->valueint <= 255 &&
                static_cast<uint8_t>(gp->valueint) == incomingPin) { dup = true; break; }
          }
          if (dup) {
            std::string msg = std::to_string(incomingPin) + " for \"" + keyStr +
                              "\" duplicates a pin in \"nfcGpioPins\".";
            sendJsonError(req, msg);
            return false;
          }
        }
      }

      const uint8_t currentPin   = (cJSON_IsNumber(existingValue) &&
                                    existingValue->valueint >= 0 &&
                                    existingValue->valueint <= 255)
                                        ? static_cast<uint8_t>(existingValue->valueint)
                                        : uint8_t{255};
      if (auto error = check_pin_reassignment(incomingPin, currentPin, keyStr, -1, overrideStrapping, effectiveReaderType)) {
        std::string msg = std::to_string(incomingPin) + " for \"" + keyStr + "\" " + *error + ".";
        sendJsonError(req, msg);
        return false;
      }
    } else if (keyStr == "ethSpiBus" && cJSON_IsNumber(incomingValue) && (incomingValue->valueint < SPI2_HOST || incomingValue->valueint >= SPI_HOST_MAX)){
        std::string msg = std::to_string(incomingValue->valueint) +
                      " is not a valid SPI Bus value";
        sendJsonError(req, msg);
        return false;
    } else if ((str_ends_with(keyStr.c_str(), "Pins") || str_ends_with(keyStr.c_str(), "SpiConfig")) && cJSON_IsArray(incomingValue)){
      cJSON *currentArr = cJSON_GetObjectItem(currentData, keyStr.c_str());
      std::array<bool, 256> seenPins{};
      bool checkDuplicates = keyStr == "nfcGpioPins";
      cJSON *el = NULL;
      int idx = 0;
      cJSON_ArrayForEach(el, incomingValue) {
        if (cJSON_IsNumber(el)) {
          if ((keyStr == "ethSpiConfig" && idx == 0) ||
              (keyStr == "ethRmiiConfig" && (idx == 0 || idx == 4))) {
            idx++;
            continue;
          }

          // Reject out-of-range values before truncating so a wrapped value
          // can't slip past the ownership lookup below.
          if (el->valueint < 0 || el->valueint > 255) {
            std::string msg = std::to_string(el->valueint) +
                              " is not a valid GPIO Pin for \"" + keyStr + "\".";
            sendJsonError(req, msg);
            return false;
          }
          const uint8_t elPin = static_cast<uint8_t>(el->valueint);

          if (checkDuplicates) {
            if (elPin != 255 && seenPins[elPin]) {
              std::string msg = std::to_string(elPin) +
                                " is assigned more than once in \"" + keyStr + "\".";
              sendJsonError(req, msg);
              return false;
            }
            seenPins[elPin] = true;
          }

          uint8_t currentPin = 255;
          if (currentArr && cJSON_IsArray(currentArr)) {
            cJSON *ce = cJSON_GetArrayItem(currentArr, idx);
            if (ce && cJSON_IsNumber(ce) && ce->valueint >= 0 && ce->valueint <= 255)
              currentPin = static_cast<uint8_t>(ce->valueint);
          }
          if (auto error = check_pin_reassignment(elPin, currentPin, keyStr, idx, overrideStrapping, effectiveReaderType)) {
            std::string msg = std::to_string(elPin) + " for \"" + keyStr + "\" " + *error + ".";
            sendJsonError(req, msg);
            return false;
          }
        }
        idx++;
      }
    }
    // --- Heap Memory Guard Checks ---
    if (keyStr == "webHttpsEnabled" && cJSON_IsTrue(it)) {
      bool mqttSsl = getInstance(req)->m_configManager.snapshot<espConfig::mqttConfig_t>().useSSL;
      if (!heapGuardOk(req, mqttSsl, "HTTPS", "MQTT SSL")) { return false; }
    } else if (keyStr == "useSSL" && cJSON_IsTrue(it)) {
      bool https = getInstance(req)->m_configManager.snapshot<espConfig::misc_config_t>().webHttpsEnabled;
      if (!heapGuardOk(req, https, "MQTT SSL", "HTTPS")) { return false; }
    }

    if (cJSON_IsBool(existingValue) && cJSON_IsNumber(incomingValue)) {
      cJSON_SetBoolValue(incomingValue, incomingValue->valueint);
    }
    
    it = it->next;
  }
  
  return true;
}

esp_err_t WebServerManager::handleClearConfig(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if(!instance->basicAuth(req)){
    return sendAuthFailure(req);
  }
  if (!instance) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }
  if (instance->rejectIfBusy(req)) {
    return ESP_OK;
  }

  char query[256], type_param[64];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
      httpd_query_key_value(query, "type", type_param, sizeof(type_param)) != ESP_OK) {
    httpd_resp_set_status(req, "400 Bad Request");
    JsonBuilder response = JsonBuilder::object();
    response.addBool("success", false);
    response.addString("error", "Missing 'type' parameter");
    (void)sendJsonGuard(req, response.extractGuard());
    return ESP_FAIL;
  }

  std::string type = type_param;
  bool success = false;
  if (type == "mqtt")        success = instance->m_configManager.deleteConfig<espConfig::mqttConfig_t>();
  else if (type == "misc")   success = instance->m_configManager.deleteConfig<espConfig::misc_config_t>();
  else if (type == "actions")success = instance->m_configManager.deleteConfig<espConfig::actions_config_t>();

  if (success) {
    httpd_resp_send(req, "Cleared! Rebooting...", HTTPD_RESP_USE_STRLEN);
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    return ESP_OK;
  }
  httpd_resp_send_500(req);
  return ESP_FAIL;
}

// ============================================================================
// Action Handlers
// ============================================================================

esp_err_t WebServerManager::handleReboot(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (instance && !instance->basicAuth(req)) {
    return sendAuthFailure(req);
  }
  if (instance && instance->rejectIfBusy(req)) {
    return ESP_OK;
  }
  httpd_resp_set_type(req, "application/json");
  httpd_resp_sendstr(req, "{\"success\":\"true\",\"message\":\"Rebooting...\"}");
  vTaskDelay(pdMS_TO_TICKS(1000));
  esp_restart();
  return ESP_OK;
}

esp_err_t WebServerManager::handleFactoryReset(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }
  if (!instance->basicAuth(req)) {
    return sendAuthFailure(req);
  }
  if (instance->rejectIfBusy(req)) {
    return ESP_OK;
  }
  ESP_LOGW(TAG, "Factory defaults requested from web interface; erasing NVS and restarting");
  JsonBuilder response = JsonBuilder::object();
  response.addBool("success", true);
  response.addString("message", "Factory defaults restored. Device is restarting into setup mode.");
  (void)sendJsonGuard(req, response.extractGuard());
  // Let the browser receive the answer before the board disappears.
  vTaskDelay(pdMS_TO_TICKS(1000));
  // erasing the whole NVS partition clears every persisted user setting:
  // ConfigManager sections, Wi-Fi credentials, HomeKit pairing/device id,
  // certificates, reader data, access codes and EQIVA lock records. Firmware
  // and the LittleFS web interface stay installed.
  const esp_err_t err = nvs_flash_erase();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Factory reset could not erase NVS: %s", esp_err_to_name(err));
  } else {
    ESP_LOGW(TAG, "NVS erased for factory reset; restarting");
  }
  esp_restart();
  return ESP_OK;
}

esp_err_t WebServerManager::handleHKReset(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if(!instance->basicAuth(req)){
    return sendAuthFailure(req);
  }
  if (!instance) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }
  if (instance->rejectIfBusy(req)) {
    return ESP_OK;
  }
  JsonBuilder response = JsonBuilder::object();
  response.addBool("success", true);
  response.addString("message", "Erasing HomeKit pairings, device will reboot");
  (void)sendJsonGuard(req, response.extractGuard());
  if (!instance->m_readerDataManager.deleteAllReaderData()) {
    ESP_LOGE(TAG, "Failed to erase HomeKey reader data during HK reset");
  }
  // HomeSpan's 'H' command erases the pairing NVS and restarts without firing
  // the controller callback, so the unpair wipe of access codes has to happen
  // here too (persisted regardless of keypad config, plus the live table).
  HomeKitLock::wipeAccessCodes();
  homeSpan.processSerialCommand("H");
  return ESP_OK;
}

esp_err_t WebServerManager::handleWifiReset(httpd_req_t *req) {
  WebServerManager* instance = getInstance(req);
  if(!instance->basicAuth(req)){
    return sendAuthFailure(req);
  }
  if (instance && instance->rejectIfBusy(req)) {
    return ESP_OK;
  }
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  // HomeSpan reads WIFI/WIFIDATA at boot to choose between STA and the setup AP.
  // Commit its removal while the HTTP client is still connected.
  nvs_handle_t wifi;
  esp_err_t err = nvs_open("WIFI", NVS_READWRITE, &wifi);
  if (err == ESP_OK) {
    err = nvs_erase_key(wifi, "WIFIDATA");
    if (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND) {
      err = nvs_commit(wifi);
    }
    nvs_close(wifi);
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Wi-Fi reset failed: %s", esp_err_to_name(err));
    return sendJsonError(req, "Could not erase saved Wi-Fi credentials", "500 Internal Server Error");
  }
  ESP_LOGI(TAG, "Wi-Fi credentials cleared; rebooting");
  JsonBuilder response = JsonBuilder::object();
  response.addBool("success", true);
  response.addString("message", "Wi-Fi credentials cleared. Restarting.");
  (void)sendJsonGuard(req, response.extractGuard());
  vTaskDelay(pdMS_TO_TICKS(1000));
  esp_restart();
  return ESP_OK;
}

esp_err_t WebServerManager::handleStartConfigAP(httpd_req_t *req) {
  WebServerManager* instance = getInstance(req);
  if(!instance->basicAuth(req)){
    return sendAuthFailure(req);
  }
  if (instance && instance->rejectIfBusy(req)) {
    return ESP_OK;
  }
  JsonBuilder response = JsonBuilder::object();
  response.addBool("success", true);
  response.addString("message", "Starting AP mode...");
  (void)sendJsonGuard(req, response.extractGuard());
  vTaskDelay(pdMS_TO_TICKS(1000));
  // 4 KiB is what this task has, and it has already overflowed once: BENCH
  // records `A stack overflow in task hs_cmd` on 2026-12-02 when the access-point
  // bring-up was run on this stack instead of its own task. The mark is now
  // reported when it finishes, which is the only way that 4 KiB gets argued down
  // or up with a number behind it.
  auto run = [](void* p){ homeSpan.processSerialCommand("A"); memdiag::reportOwnStackMark("hs_cmd"); vTaskDelete(nullptr); };
  xTaskCreate(run, "hs_cmd", 4096, NULL, 5, nullptr);
  return ESP_OK;
}

// ============================================================================
// Captive Portal
// ============================================================================

/**
 * @brief Apple's own connectivity-probe answer, byte for byte.
 *
 * iOS asks for `http://captive.apple.com/hotspot-detect.html` (and the older
 * `/library/test/success.html`) whenever it joins a network, whenever the page in
 * its Captive Network Assistant window makes a request, and about every 40 s. If
 * the answer is not exactly this body, iOS decides the network is captive and
 * opens that CNA window.
 *
 * The part that matters for onboarding, and the reason this is not just a 302
 * forever: while the CNA thinks the network is still captive, **every** link the
 * user taps opens inside the CNA, whatever the markup says - `target="_blank"` and
 * `target="_system"` both stay in the CNA, which is why the previous "Open the
 * board" button loaded a blank page in that window instead of Safari. Once the
 * probe is answered with this body, the window's button flips to *Done* and a
 * plain link then leaves the CNA and opens Safari - the "would you like to open
 * this page in Safari?" step hotels have. Documented that way in the long-standing
 * answer at stackoverflow.com/q/23281552, and reproduced here.
 */
static constexpr char APPLE_PROBE_SUCCESS[] =
    "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>";

static bool isConnectivityProbe(const char *uri) {
  return strcmp(uri, "/hotspot-detect.html") == 0 ||
         strcmp(uri, "/library/test/success.html") == 0 ||
         strcmp(uri, "/success_page.html") == 0;
}

/**
 * @brief Did this request reach the board over its setup access point interface?
 *
 * Yes when the `Host` header is the access point's own address (`192.168.4.1`). The
 * board does not forward between its two interfaces, so each address is only
 * reachable from the side that owns it, and the header says which side the person is
 * on. It is what lets the end-of-onboarding landing page appear only for someone
 * finishing a setup, and never for someone managing an already-onboarded board from
 * the home network.
 */
static bool requestCameOverSetupAp(httpd_req_t *req) {
  const IPAddress ap_ip = WiFi.softAPIP();
  char ap[16];
  snprintf(ap, sizeof ap, "%u.%u.%u.%u", static_cast<unsigned>(ap_ip[0]),
           static_cast<unsigned>(ap_ip[1]), static_cast<unsigned>(ap_ip[2]),
           static_cast<unsigned>(ap_ip[3]));
  if (strcmp(ap, "0.0.0.0") == 0) {
    return false;   // no access point up, so no request can have come over one
  }

  char host[72] = {0};
  const size_t len = httpd_req_get_hdr_value_len(req, "Host");
  if (len == 0 || len >= sizeof(host)) {
    return false;
  }
  if (httpd_req_get_hdr_value_str(req, "Host", host, len + 1) != ESP_OK) {
    return false;
  }

  const size_t ap_len = strlen(ap);
  return strcmp(host, ap) == 0 ||
         (strncmp(host, ap, ap_len) == 0 && host[ap_len] == ':');
}

esp_err_t WebServerManager::handleFinishWifiSetup(httpd_req_t *req) {
  const std::string lan = WiFi.localIP().toString().c_str();
  const std::string ap = WiFi.softAPIP().toString().c_str();

  // What the request itself says, logged before any decision: which address the
  // browser used, and which condition failed. At the door this is the only way to see
  // whether the phone could reach the page at all, and on which of the board's two
  // addresses it thought the board lived.
  char finishHost[72] = {0};
  const size_t hostLen = httpd_req_get_hdr_value_len(req, "Host");
  if (hostLen > 0 && hostLen < sizeof(finishHost)) {
    httpd_req_get_hdr_value_str(req, "Host", finishHost, hostLen + 1);
  }

  const setup_finish::Conditions conditions{
      std::string_view(finishHost),
      captiveHandoffDone.load(),
      WiFi.status() == WL_CONNECTED && lan != "0.0.0.0"};
  const setup_finish::Decision decision = setup_finish::decide(conditions, ap, lan);

  ESP_LOGI(TAG, "Finish requested: host='%s' lan=%s ap=%s mode=%d apClients=%d handoff=%d station=%d",
           finishHost, lan.c_str(), ap.c_str(), static_cast<int>(WiFi.getMode()),
           WiFi.softAPgetStationNum(), static_cast<int>(conditions.handoffSeen),
           static_cast<int>(conditions.stationHasAddress));

  if (decision.action == setup_finish::Action::Refuse) {
    ESP_LOGW(TAG, "Refusing to finish the setup: %s", decision.reason);
    return sendJsonError(req, decision.message, "409 Conflict");
  }

  // Whether a lock is on the board does not enter into it. The person has reached the
  // page that carries the board's home-network address, which is the whole job of the
  // access point: from here the lock page, HomeKit pairing and every other setting are
  // served by the board on that address. The one refusal above is the case with no
  // address to hand over - ending the access point there would leave the person with
  // neither.
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  JsonBuilder response = JsonBuilder::object();
  response.addBool("success", true);
  response.addString("boardUrl", ("http://" + lan + "/").c_str());
  const esp_err_t sent = sendJsonGuard(req, response.extractGuard());
  if (sent == ESP_OK) {
    end_setup_ap("the browser reached the Wi-Fi setup landing page");
  }
  return sent;
}

esp_err_t WebServerManager::handleSetupReady(httpd_req_t *req) {
  // Only the normal route table serves this empty response. A setup page can
  // check from its old AP origin before opening the dashboard on the LAN.
  httpd_resp_set_status(req, "204 No Content");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, nullptr, 0);
}

#if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH && CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF
namespace {
// Bounds of the ELF image inside the region IDF wrote to the coredump partition.
//
// What sits in that region is IDF's own header, then the ELF image, then a trailing
// CRC. esp_core_dump_image_get() reports the whole region, and only the ELF in the
// middle is what `idf.py coredump-info` reads, so its bounds are taken from the ELF
// itself: find the magic, then the largest (p_offset + p_filesz) over the program
// headers is where the image ends. IDF's own core_dump_header_t is deliberately not
// used - it is private to the component and its layout has moved between versions.
// The ELF fields are addressed by byte offset because ELF32 fixes them, while the
// host's <elf.h> and IDF's internal elf.h disagree on the member names. p_offset
// counts from the magic, not from the start of the partition.
bool coredumpElfBounds(const esp_partition_t *part, size_t region, size_t *offset, size_t *length) {
  uint8_t head[512] = {0};
  if (esp_partition_read(part, 0, head, sizeof head) != ESP_OK) {
    return false;
  }
  size_t magic = 0;
  bool found = false;
  for (size_t i = 0; i + 4 <= sizeof head; i++) {
    if (head[i] == 0x7f && head[i + 1] == 'E' && head[i + 2] == 'L' && head[i + 3] == 'F') {
      magic = i;
      found = true;
      break;
    }
  }
  if (!found || magic + 54 > sizeof head) {
    return false;  // the ELF header would not be inside what was read
  }
  uint32_t phoff = 0;
  uint16_t phnum = 0;
  std::memcpy(&phoff, head + magic + 28, sizeof phoff);  // e_phoff
  std::memcpy(&phnum, head + magic + 42, sizeof phnum);  // e_phnum
  if (phnum == 0 || phnum > 64 || magic + phoff + (size_t)phnum * 56 > region) {
    return false;
  }
  size_t end = 0;
  for (uint16_t i = 0; i < phnum; i++) {
    uint8_t phdr[56] = {0};
    if (esp_partition_read(part, (uint32_t)(magic + phoff + (size_t)i * sizeof phdr), phdr, sizeof phdr) != ESP_OK) {
      return false;
    }
    uint32_t poff = 0;
    uint32_t filesz = 0;
    std::memcpy(&poff, phdr + 4, sizeof poff);       // p_offset
    std::memcpy(&filesz, phdr + 16, sizeof filesz);  // p_filesz
    if ((size_t)poff + filesz > end) {
      end = (size_t)poff + filesz;
    }
  }
  if (end == 0 || magic + end > region) {
    return false;
  }
  *offset = magic;
  *length = end;
  return true;
}
}  // namespace

esp_err_t WebServerManager::handleCoredumpInfo(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance->basicAuth(req)) {
    return sendAuthFailure(req);
  }

  const esp_partition_t *part =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, nullptr);
  const esp_err_t check = esp_core_dump_image_check();
  size_t flashAddr = 0;
  size_t region = 0;
  if (esp_core_dump_image_get(&flashAddr, &region) != ESP_OK) {
    region = 0;
  }

  JsonBuilder response = JsonBuilder::object();
  // esp_core_dump_image_check() recomputes the CRC over the region, so `false` here
  // means either no dump or a dump that does not match its own checksum; `check` says
  // which, and the difference matters: a truncated dump is a flash problem, not an
  // absence of crashes.
  response.addBool("present", check == ESP_OK);
  response.addString("check", esp_err_to_name(check));
  response.addNumber("checkCode", (int)check);
  response.addNumber("regionBytes", (double)region);
  response.addString("partition", part != nullptr ? part->label : "not found");
  response.addBool("partitionPresent", part != nullptr);
  if (part != nullptr) {
    response.addNumber("partitionBytes", (double)part->size);
    response.addNumber("partitionAddress", (double)part->address);
  }
  // The table that is really in this flash, not the one the image was built with:
  // an update writes an app slot only, never the table at 0x8000, so a board
  // updated over the air keeps whatever layout its last cable flash wrote. That is
  // how a board ends up running an app built for a `coredump` partition it does not
  // have, with the panic handler finding nowhere to write (docs/eqiva/BUILD_RECORD.md
  // records exactly that on another bench board). Without this list, an absent
  // coredump partition and an empty one look identical from here.
  response.withArray("partitions", [&](JsonBuilder &list) {
    esp_partition_iterator_t it =
        esp_partition_find(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, nullptr);
    for (; it != nullptr; it = esp_partition_next(it)) {
      const esp_partition_t *row = esp_partition_get(it);
      if (row == nullptr) {
        continue;
      }
      JsonBuilder item = JsonBuilder::object();
      item.addString("label", row->label);
      item.addNumber("address", (double)row->address);
      item.addNumber("bytes", (double)row->size);
      list.addItemToArray(std::move(item).release());
    }
    esp_partition_iterator_release(it);
  });
  size_t elfOff = 0;
  size_t elfLen = 0;
  const bool located = part != nullptr && coredumpElfBounds(part, region, &elfOff, &elfLen);
  response.addBool("elfLocated", located);
  if (located) {
    response.addNumber("elfBytes", (double)elfLen);
  }

  if (check == ESP_OK) {
    // IDF's own read of the ELF notes: the task that faulted, the PC, the backtrace it
    // unwound on the device, and the SHA of the image that crashed. That SHA is what
    // makes a decode checkable from the far end: the host compares it against the ELF
    // its build produced, so a backtrace is never read as belonging to a firmware it
    // did not come from - which is the trap when a board is one build behind the tree.
    esp_core_dump_summary_t *summary =
        static_cast<esp_core_dump_summary_t *>(calloc(1, sizeof(esp_core_dump_summary_t)));
    if (summary != nullptr && esp_core_dump_get_summary(summary) == ESP_OK) {
      response.addString("crashTask", summary->exc_task);
      response.addNumber("crashPc", (double)summary->exc_pc);
      response.addNumber("coreDumpVersion", (double)summary->core_dump_version);
      response.addString("crashImageSha256", reinterpret_cast<const char *>(summary->app_elf_sha256));
      response.addBool("backtraceCorrupted", summary->exc_bt_info.corrupted);
      const size_t capacity = sizeof summary->exc_bt_info.bt / sizeof summary->exc_bt_info.bt[0];
      const size_t depth = summary->exc_bt_info.depth < capacity ? summary->exc_bt_info.depth : capacity;
      std::string trace;
      for (size_t i = 0; i < depth; i++) {
        char pc[12];
        snprintf(pc, sizeof pc, "%s0x%08lx", i == 0 ? "" : " ", (unsigned long)summary->exc_bt_info.bt[i]);
        trace += pc;
      }
      response.addString("backtrace", trace.c_str());
    }
    free(summary);

    // The panic handler's own first line, kept as a note in the dump: which exception,
    // and on which core. It answers "what kind of crash" without opening the ELF.
    char reason[256] = {0};
    if (esp_core_dump_get_panic_reason(reason, sizeof reason) == ESP_OK && reason[0] != '\0') {
      response.addString("panicReason", reason);
    }
  }

  response.addBool("success", true);
  return sendJsonGuard(req, response.extractGuard());
}

esp_err_t WebServerManager::handleCoredump(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance->basicAuth(req)) {
    return sendAuthFailure(req);
  }

  const esp_err_t check = esp_core_dump_image_check();
  if (check == ESP_ERR_NOT_FOUND) {
    return sendJsonError(req, "No coredump in flash: no crash since the last erase", "404 Not Found");
  }
  if (check != ESP_OK) {
    return sendJsonError(req,
                         std::string("The stored coredump failed its own checksum: ") +
                             esp_err_to_name(check) + " (" + std::to_string((int)check) + ")",
                         "500 Internal Server Error");
  }

  const esp_partition_t *part =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, nullptr);
  size_t flashAddr = 0;
  size_t region = 0;
  if (part == nullptr || esp_core_dump_image_get(&flashAddr, &region) != ESP_OK) {
    return sendJsonError(req, "The coredump partition is not readable", "500 Internal Server Error");
  }
  size_t elfOff = 0;
  size_t elfLen = 0;
  if (!coredumpElfBounds(part, region, &elfOff, &elfLen)) {
    return sendJsonError(req, "No ELF image located inside the coredump region", "500 Internal Server Error");
  }

  // Mapped rather than copied. The dump is up to a quarter of a megabyte and internal
  // RAM is the resource every other change in this tree fights over; mapping is the
  // same read esp_core_dump_get_summary() performs, and it costs no heap at all.
  const void *mapped = nullptr;
  esp_partition_mmap_handle_t handle = 0;
  if (esp_partition_mmap(part, 0, region, ESP_PARTITION_MMAP_DATA, &mapped, &handle) != ESP_OK) {
    return sendJsonError(req, "Could not map the coredump partition", "500 Internal Server Error");
  }
  httpd_resp_set_type(req, "application/octet-stream");
  httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"coredump.elf\"");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  const esp_err_t sent = httpd_resp_send(req, static_cast<const char *>(mapped) + elfOff, (int)elfLen);
  esp_partition_munmap(handle);
  if (sent != ESP_OK) {
    // A client that hangs up mid-transfer is the normal case when a watcher pulls
    // this over a weak link, so it is recorded rather than treated as a fault.
    ESP_LOGW(TAG, "Coredump transfer did not complete (%s), %zu B offered from %s",
             esp_err_to_name(sent), elfLen, part->label);
  } else {
    ESP_LOGI(TAG, "Served the crash report: %zu B of ELF from '%s' (region %zu B)", elfLen, part->label, region);
  }
  return sent;
}

esp_err_t WebServerManager::handleCoredumpErase(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance->basicAuth(req)) {
    return sendAuthFailure(req);
  }
  // Erasing is the collector's job once a dump is safely on a host: with it left in
  // place, the next crash is indistinguishable from the one already fetched. It is a
  // DELETE rather than a GET for exactly that reason - a poll must never destroy it.
  const esp_err_t err = esp_core_dump_image_erase();
  // Name and number: the name depends on CONFIG_ESP_ERR_TO_NAME_LOOKUP, which the
  // top config layer turns off and this board's profile turns back on.
  ESP_LOGW(TAG, "Coredump erased over HTTP: %s (%d)", esp_err_to_name(err), (int)err);

  JsonBuilder response = JsonBuilder::object();
  response.addBool("erased", err == ESP_OK);
  response.addString("result", esp_err_to_name(err));
  response.addBool("success", err == ESP_OK);
  if (err != ESP_OK) {
    httpd_resp_set_status(req, "500 Internal Server Error");
  }
  return sendJsonGuard(req, response.extractGuard());
}
#endif

esp_err_t WebServerManager::handleDebugGpio(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance || !instance->basicAuth(req)) {
    return sendAuthFailure(req);
  }
  char query[64], pin_param[16];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
      httpd_query_key_value(query, "pin", pin_param, sizeof(pin_param)) != ESP_OK) {
    return sendJsonError(req, "Missing 'pin' parameter");
  }
  char *end = nullptr;
  errno = 0;
  const long pin = std::strtol(pin_param, &end, 10);
  if (errno != 0 || end == pin_param || *end != '\0' || pin < 0 || pin > 255 ||
      pin_param[0] == '-' || pin_param[0] == '+') {
    return sendJsonError(req, "Invalid 'pin' parameter");
  }
  const uint8_t pin_num = static_cast<uint8_t>(pin);
  const GPIOAllocator::PinStatus status = GPIOAllocator::instance().status_of(pin_num);
  const std::optional<std::string> owner = GPIOAllocator::instance().owner_of(pin_num);

  JsonBuilder response = JsonBuilder::object();
  response.addNumber("pin", pin_num);
  response.addBool("claimed", status.claimed());
  response.addBool("restricted", status.restricted);
  response.addBool("strapping", status.strapping);
  response.addString("owner", owner ? *owner : "");
  response.addBool("success", true);
  return sendJsonGuard(req, response.extractGuard());
}

static void formatPanicPcs(char *out, size_t cap, const uint32_t *pcs, uint32_t len) {
  if (!out || cap == 0) return;
  out[0] = '\0';
  size_t used = 0;
  const uint32_t n = len < PANICBOX_BACKTRACE_LEN ? len : PANICBOX_BACKTRACE_LEN;
  for (uint32_t i = 0; i < n; ++i) {
    char pc[12];
    const int w = snprintf(pc, sizeof pc, "%s0x%08lx", i ? " " : "", (unsigned long)pcs[i]);
    if (w <= 0 || used + (size_t)w + 1 > cap) break;
    memcpy(out + used, pc, (size_t)w);
    used += (size_t)w;
    out[used] = '\0';
  }
}

esp_err_t WebServerManager::handlePanicBox(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance || !instance->basicAuth(req)) {
    return sendAuthFailure(req);
  }
  panicbox_snapshot_t box{};
  panicbox_snapshot(&box);
  char bt[112], abt[112];
  formatPanicPcs(bt, sizeof bt, box.record.backtrace, box.record.backtraceLen);
  formatPanicPcs(abt, sizeof abt, box.alloc.backtrace, box.alloc.backtraceLen);
  char buf[704];
  const int n = snprintf(
      buf, sizeof buf,
      "bootCount=%lu present=%lu resetReason=%lu lastPhase=%s\n"
      "panic serial=%lu cause=%s task=%s phase=%s diedOnBoot=%lu tick=%lu\n"
      "assertion=%s\n"
      "backtrace=%s\n"
      "allocFail count=%lu boot=%lu size=%lu caps=0x%lx func=%s task=%s "
      "freeDefault=%lu largestDefault=%lu lowDefault=%lu freeInternal=%lu "
      "largestInternal=%lu\n"
      "allocBacktrace=%s\n",
      (unsigned long)box.bootCount, (unsigned long)box.present,
      (unsigned long)box.resetReason, panicbox_phase_name(box.lastPhaseAtBoot),
      (unsigned long)box.record.serial, panicbox_cause_name(box.record.cause),
      box.record.task, panicbox_phase_name(box.record.phase),
      (unsigned long)box.record.diedOnBoot, (unsigned long)box.record.tick,
      box.record.assertion, bt, (unsigned long)box.alloc.count,
      (unsigned long)box.alloc.bootCount, (unsigned long)box.alloc.size,
      (unsigned long)box.alloc.caps, box.alloc.func, box.alloc.task,
      (unsigned long)box.alloc.freeDefault, (unsigned long)box.alloc.largestDefault,
      (unsigned long)box.alloc.lowDefault, (unsigned long)box.alloc.freeInternal,
      (unsigned long)box.alloc.largestInternal, abt);
  int len = n;
  if (len < 0) len = 0;
  if ((size_t)len >= sizeof buf) len = (int)sizeof(buf) - 1;
  httpd_resp_set_type(req, "text/plain");
  return httpd_resp_send(req, buf, len);
}

esp_err_t WebServerManager::handleWatch(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance->basicAuth(req)) {
    return sendAuthFailure(req);
  }
  if (!instance->m_eqivaController) {
    return sendJsonError(req, "EQIVA controller is not running", "503 Service Unavailable");
  }

  // Built directly into a fixed stack buffer: this endpoint is polled every
  // five seconds on a board whose default heap can be a few hundred bytes, and
  // a cJSON tree plus std::string copy here was a recurring allocation spike.
  const EqivaController::Snapshot snap = instance->m_eqivaController->snapshot();
  panicbox_snapshot_t panicBox{};
  panicbox_snapshot(&panicBox);
  const esp_reset_reason_t why = esp_reset_reason();

  char buf[1536];
  size_t used = 0;
  bool ok = true;
  ok = ok && json_append_fmt(buf, sizeof buf, used, "{\"bootId\":%lu,\"resetReason\":",
                             (unsigned long)instance->m_eqivaController->bootId());
  ok = ok && json_append_string(buf, sizeof buf, used, resetReasonName(why));
  ok = ok && json_append_fmt(buf, sizeof buf, used,
                             ",\"resetUnexpected\":%s,\"calibrationNeeded\":%s,\"calibrationReason\":",
                             resetReasonUnexpected(why) ? "true" : "false",
                             snap.calibrationNeeded ? "true" : "false");
  ok = ok && json_append_string(buf, sizeof buf, used, snap.calibrationReason.c_str());
  ok = ok && json_append_fmt(
                 buf, sizeof buf, used,
                 ",\"calibrationUnknownReads\":%lu,\"verifiedState\":%ld,\"linkUp\":%s,"
                 "\"bleHostUp\":%s,\"jobQueueBacklog\":%lu,\"lastJobAgeMs\":%lu,"
                 "\"counters\":{\"jobsRun\":%lu,\"jobsFailed\":%lu,\"jobsDropped\":%lu,"
                 "\"commandsSent\":%lu,\"writesSkipped\":%lu},"
                 "\"memory\":{\"internalFree\":%lu,\"internalLargestBlock\":%lu,"
                 "\"internalLowWater\":%lu,\"workerStackFreeBytes\":%lu},"
                 "\"panicBox\":{\"present\":%s,\"bootCount\":%lu,\"resetReason\":%lu,"
                 "\"lastPhaseAtBoot\":",
                 (unsigned long)snap.calibrationUnknownReads,
                 (long)snap.verifiedState, snap.linkUp ? "true" : "false",
                 snap.bleHostUp ? "true" : "false", (unsigned long)snap.jobQueueBacklog,
                 (unsigned long)snap.lastJobAgeMs, (unsigned long)snap.jobsRun,
                 (unsigned long)snap.jobsFailed, (unsigned long)snap.jobsDropped,
                 (unsigned long)snap.commandsSent, (unsigned long)snap.writesSkipped,
                 (unsigned long)snap.heapInternalFree,
                 (unsigned long)snap.heapInternalLargest,
                 (unsigned long)snap.heapInternalLowWater,
                 (unsigned long)snap.workerStackFreeBytes,
                 panicBox.present ? "true" : "false", (unsigned long)panicBox.bootCount,
                 (unsigned long)panicBox.resetReason);
  ok = ok && json_append_string(buf, sizeof buf, used,
                                panicbox_phase_name(panicBox.lastPhaseAtBoot));
  ok = ok && json_append_fmt(buf, sizeof buf, used, ",\"serial\":%lu,\"cause\":",
                             (unsigned long)panicBox.record.serial);
  ok = ok && json_append_string(buf, sizeof buf, used,
                                panicbox_cause_name(panicBox.record.cause));
  ok = ok && json_append_raw(buf, sizeof buf, used, ",\"task\":");
  ok = ok && json_append_string(buf, sizeof buf, used, panicBox.record.task);
  ok = ok && json_append_raw(buf, sizeof buf, used, ",\"phase\":");
  ok = ok && json_append_string(buf, sizeof buf, used,
                                panicbox_phase_name(panicBox.record.phase));
  ok = ok && json_append_raw(buf, sizeof buf, used, ",\"assertion\":");
  ok = ok && json_append_string(buf, sizeof buf, used, panicBox.record.assertion);
  ok = ok && json_append_fmt(
                 buf, sizeof buf, used,
                 ",\"tick\":%lu,\"diedOnBoot\":%lu},\"wsClients\":%lu,"
                 "\"wsClientsRemoved\":%lu,\"success\":true}",
                 (unsigned long)panicBox.record.tick,
                 (unsigned long)panicBox.record.diedOnBoot,
                 (unsigned long)instance->m_wsClientsCount.load(std::memory_order_relaxed),
                 (unsigned long)instance->m_wsClientsRemoved.load(std::memory_order_relaxed));
  if (!ok) {
    httpd_resp_set_status(req, "500 Internal Server Error");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "watch response overflow");
  }
  httpd_resp_set_type(req, "application/json");
  return httpd_resp_send(req, buf, static_cast<int>(used));
}

esp_err_t WebServerManager::handleCaptivePortal(httpd_req_t *req) {
  // Logged on each change of answer, and not per request: iOS probes every ~40 s
  // while it is attached, so this is the trace of what the phone thought of the
  // network over a run - when it decided the network was connected, and whether it
  // ever probed again after the access point was taken away.
  static int lastAnswer = -1;
  static char lastUri[128] = "";
  const int answer = (captiveHandoffDone.load() && isConnectivityProbe(req->uri)) ? 1 : 0;
  if (answer != lastAnswer || strncmp(lastUri, req->uri, sizeof(lastUri)) != 0) {
    lastAnswer = answer;
    snprintf(lastUri, sizeof(lastUri), "%.*s", 100, req->uri);
    ESP_LOGI(TAG, "Connectivity probe '%s' answered as %s", lastUri,
             answer == 1 ? "connected (iOS leaves the portal window for Safari)"
                         : "captive (302 to the portal)");
  }

  if (answer == 1) {
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, APPLE_PROBE_SUCCESS, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
  }

  httpd_resp_set_status(req, "302 Found");
  // Keep the Apple login sheet on its probe origin. After a successful save
  // its Continue link to the AP's IP must be a native, cross-origin tap.
  // Other clients can go directly to the numeric address.
  const std::string location = fmt::format("http://{}/captive-portal", WiFi.softAPIP().toString().c_str());
  httpd_resp_set_hdr(req, "Location", isConnectivityProbe(req->uri) ? "/captive-portal" : location.c_str());
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, NULL, 0);
}

esp_err_t WebServerManager::handleGetCaptivePortalConfig(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }

  const auto miscConfig = instance->m_configManager.snapshot<espConfig::misc_config_t>();

  JsonBuilder config = JsonBuilder::object();
  config.addString("setupCode", miscConfig.setupCode.c_str());
  config.addNumber("hk_key_color", miscConfig.hk_key_color);
  config.addNumber("nfcPinsPreset", miscConfig.nfcPinsPreset);
  
  config.withArray("nfcGpioPins", [&](JsonBuilder& arr) {
    for (auto &&pin : miscConfig.nfcGpioPins) {
      arr.addItemToArray(JsonGuard(cJSON_CreateNumber(pin)));
    }
  });
  
  config.addNumber("nfcReaderType", miscConfig.nfcReaderType);
  config.addNumber("nfcIrqPin", miscConfig.nfcIrqPin);
  config.addNumber("nfcVenPin", miscConfig.nfcVenPin);
  config.addBool("ethernetEnabled", miscConfig.ethernetEnabled);
  config.addNumber("ethActivePreset", miscConfig.ethActivePreset);
  config.addNumber("ethPhyType", miscConfig.ethPhyType);
  config.addNumber("ethSpiBus", miscConfig.ethSpiBus);

  config.withArray("ethRmiiConfig", [&](JsonBuilder& arr) {
    for (auto &&val : miscConfig.ethRmiiConfig) {
      arr.addItemToArray(JsonGuard(cJSON_CreateNumber(val)));
    }
  });

  config.withArray("ethSpiConfig", [&](JsonBuilder& arr) {
    for (auto &&val : miscConfig.ethSpiConfig) {
      arr.addItemToArray(JsonGuard(cJSON_CreateNumber(val)));
    }
  });

  config.addBool("overrideStrappingRestriction", miscConfig.overrideStrappingRestriction);
  config.addBool("nfcFastPollingEnabled", miscConfig.nfcFastPollingEnabled);

  JsonBuilder response = JsonBuilder::object();
  response.addBool("success", true);
  response.addItem("data", std::move(config).release());
  (void)sendJsonGuard(req, response.extractGuard());
  return ESP_OK;
}

static bool connectWiFi(const char* ssid, const char* password, int timeoutMs = 30000) {
  ESP_LOGI("WiFiTest", "Testing connection to SSID: %s", ssid);

  WiFi.begin(ssid, password);
  WiFi.setAutoReconnect(true);
  
  int elapsed = 0;
  const int checkInterval = 1000;
  bool connected = false;
  
  while (elapsed < timeoutMs) {
    vTaskDelay(pdMS_TO_TICKS(checkInterval));
    elapsed += checkInterval;
    
    if (WiFi.isConnected()) {
      ESP_LOGI("WiFiTest", "Connected to %s, RSSI: %d", ssid, WiFi.RSSI());
      connected = true;
      break;
    } else {
      ESP_LOGW("WiFiTest", "Not yet connected!");
    }
  }
  
  if (!connected) {
    ESP_LOGE("WiFiTest", "Connection timeout after %d ms", timeoutMs);
    WiFi.disconnect();
  }
  
  return connected;
}

struct WifiSaveParams {
    httpd_req_t* req;
    WebServerManager* instance;
    std::string ssid;
    std::string password;
    std::string setupCode;
    bool hasSetupCode;
    std::string cleaned_body_str;
};

struct EthSaveParams {
    httpd_req_t* req;
    WebServerManager* instance;
    std::string setupCode;
    bool hasSetupCode;
    std::string cleaned_body_str;
};

static constexpr int ETH_IP_WAIT_MS = 3000;

/**
 * @brief Persist the captive-portal submission, start the ethernet driver, and
 *        report whether it came up.
 *
 * Runs off the HTTPD task (the request is completed asynchronously). The
 * ETH_GOT_IP subscription is registered before the driver starts so the event
 * cannot be missed. Outcomes:
 * - driver failed to start -> 400, error message; the portal lets the user fix
 *   the ethernet settings and resubmit.
 * - driver started + IP within ETH_IP_WAIT_MS -> success with the real IP.
 * - driver started, no IP -> success with 0.0.0.0 and an explanatory message;
 *   the device reports 0.0.0.0 until the link/DHCP comes up after reboot.
 */
void WebServerManager::captivePortalEthSaveTask(void *pvParameters) {
  EthSaveParams *params = static_cast<EthSaveParams *>(pvParameters);

  std::string savedJson;
  if (!params->instance->m_configManager.updateAndSaveFromJson<espConfig::misc_config_t>(
          params->cleaned_body_str, savedJson)) {
    httpd_resp_set_status(params->req, HTTPD_500);
    JsonBuilder response = JsonBuilder::object();
    response.addBool("success", false);
    response.addString("error", "Failed to save configuration");
    (void)sendJsonGuard(params->req, response.extractGuard());
    httpd_req_async_handler_complete(params->req);
    params->instance->m_saveInFlight.fetch_sub(1, std::memory_order_relaxed);
    delete params;
    memdiag::reportOwnStackMark("eth_save_task");
    vTaskDelete(NULL);
  }

  if (params->hasSetupCode) {
    homeSpan.setPairingCode(params->setupCode.c_str(), false);
  }

  EventGroupHandle_t ethEvents = xEventGroupCreate();
  auto gotIpSub = AppEventLoop::subscribe(ETH_APP_EVENT, ETH_GOT_IP,
      [ethEvents](const uint8_t* data, size_t size){
        if (ethEvents) xEventGroupSetBits(ethEvents, BIT0);
      });

  const auto miscConfig =
      params->instance->m_configManager.snapshot<espConfig::misc_config_t>();
  const bool driverStarted = EthernetDriver::start(miscConfig);

  bool gotIp = false;
  std::string ipAddr = "0.0.0.0";
  if (driverStarted) {
    if (ethEvents && gotIpSub.is_valid()) {
      gotIp = (xEventGroupWaitBits(ethEvents, BIT0, pdFALSE, pdFALSE,
                                   pdMS_TO_TICKS(ETH_IP_WAIT_MS)) & BIT0) != 0;
    }
    if (gotIp) {
      ipAddr = ETH.localIP().toString().c_str();
    }
  }

  if (gotIpSub.is_valid()) gotIpSub.reset();
  if (ethEvents) vEventGroupDelete(ethEvents);

  httpd_resp_set_type(params->req, "application/json");
  JsonBuilder res = JsonBuilder::object();
  std::string message;
  if (!driverStarted) {
    httpd_resp_set_status(params->req, "400 Bad Request");
    res.addBool("success", false);
    message = "Ethernet driver failed to start. Please check your Ethernet "
              "module settings and try again.";
    res.addString("error", message.c_str());
  } else {
    res.addBool("success", true);
    if (gotIp) {
      message = "Configuration saved. Device will now reboot.";
    } else {
      message = "Configuration saved. The Ethernet driver started, but no IP "
                "address was assigned within 3 seconds. Device will now reboot.";
    }
    res.withObject("data", [&](JsonBuilder &data) {
      data.addString("ip_addr", ipAddr.c_str());
    });
    res.addString("message", message.c_str());
  }

  (void)sendJsonGuard(params->req, res.extractGuard());
  httpd_req_async_handler_complete(params->req);
  // Release the guard last: the save is not over until its reply is out, and this
  // task holds the only pointer to the manager from here on.
  params->instance->m_saveInFlight.fetch_sub(1, std::memory_order_relaxed);
  delete params;
  // Same argument as `wifi_save_task`: 8,192 bytes, transient, and it starts an
  // Ethernet driver plus a 3 s IP wait on the way out.
  memdiag::reportOwnStackMark("eth_save_task");
  vTaskDelete(NULL);
}

void WebServerManager::captivePortalSaveTask(void *pvParameters) {
  WifiSaveParams *params = static_cast<WifiSaveParams *>(pvParameters);
  // Held here rather than read off `params` at the end: both outcome paths below
  // delete `params` before the shared tail of this function, and the save guard has
  // to be released there, once the browser has its answer.
  WebServerManager *instance = params->instance;

  bool connected =
      connectWiFi(params->ssid.c_str(), params->password.c_str(), 15000);

  if (connected) {
    std::string savedJson;
    if (!params->instance->m_configManager.updateAndSaveFromJson<espConfig::misc_config_t>(
            params->cleaned_body_str, savedJson)) {
      httpd_resp_set_status(params->req, HTTPD_500);
      JsonBuilder response = JsonBuilder::object();
      response.addBool("success", false);
      response.addString("error", "Failed to save configuration");
      (void)sendJsonGuard(params->req, response.extractGuard());
      httpd_req_async_handler_complete(params->req);
      delete params;
    } else {
      homeSpan.setWifiCredentials(params->ssid.c_str(), params->password.c_str());
      if (params->hasSetupCode) {
        homeSpan.setPairingCode(params->setupCode.c_str(), false);
      }

      std::string ipAddr = WiFi.localIP().toString().c_str();

      // Let iOS offer its Safari hand-off on the next link: the answer is about to make
      // this page reload, and that request is what prompts the connectivity probe
      // again. The access point itself stays up until the landing page reached the
      // browser and asks the board to finish (handleFinishWifiSetup) - not until any
      // lock work is done.
      captiveHandoffDone.store(true);

      httpd_resp_set_type(params->req, "application/json");
      JsonBuilder res = JsonBuilder::object();
      res.addBool("success", true);
      res.addString("message", "Configuration saved successfully.");
      // The address this very page is being served from, and the only one the phone can
      // certainly reach at this moment: the page offered after the save links to it,
      // because the board does not forward between its two interfaces, so a home-network
      // address is unreachable from a phone that is still associated with the access point
      // (measured at the door, 2026-12-03, when such a link was a page that never loaded).
      //
      // Absolute and named by the board rather than derived in the page, because inside
      // iOS's captive-network window the document's host is Apple's: a relative href there
      // copies out as `http://captive.apple.com/join` - a link to Apple. Measured on the
      // bench (2026-12-02): tapping it still reached the board (that window resolves names
      // through our DNS), but copying it and pasting it into Safari was useless.
      const std::string apUrl = std::string("http://") + WiFi.softAPIP().toString().c_str();

      // Says whether a lock is already on the board. Reported for the bench and for the
      // page's own copy; it decides nothing about the access point, which ends when the
      // landing page asks it to, and the board serves the lock page on its own address
      // either way.
      bool lockRegistered = false;
      if (params->instance->m_eqivaController) {
        const auto snap = params->instance->m_eqivaController->snapshot();
        lockRegistered = snap.credentialConfirmed && !snap.pairingInProgress;
      }

      res.withObject("data", [&](JsonBuilder &data) {
        data.addString("ip_addr", ipAddr.c_str());
        data.addString("ap_url", apUrl.c_str());
        data.addBool("registered", lockRegistered);
      });

      (void)sendJsonGuard(params->req, res.extractGuard());
      httpd_req_async_handler_complete(params->req);
      delete params;
    }
  } else {
    httpd_resp_set_status(params->req, "400 Bad Request");
    JsonBuilder response = JsonBuilder::object();
    response.addBool("success", false);
    response.addString("error", "Failed to connect to WiFi network. Please "
                                "check your credentials and try again.");
    (void)sendJsonGuard(params->req, response.extractGuard());
    httpd_req_async_handler_complete(params->req);
    delete params;
  }
  // 8,192 bytes on a stack that does a Wi-Fi connect, an NVS write and a JSON
  // reply, and it is gone before /eqiva/status can ask.
  instance->m_saveInFlight.fetch_sub(1, std::memory_order_relaxed);
  memdiag::reportOwnStackMark("wifi_save_task");
  vTaskDelete(NULL);
}

esp_err_t WebServerManager::handleSaveCaptivePortalConfig(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }

  const size_t max_content_size = 2048;
  std::vector<char> content(max_content_size, 0);
  // Buffer holds max_content_size bytes including the NUL terminator.
  const HttpBodyReadOutcome body = readHttpBody(req, content, max_content_size - 1);
  if (body.error != httpbody::ReadError::None) {
    ESP_LOGW(TAG, "Captive portal config body rejected: %s", body.message);
    return sendJsonError(req, body.message, body.status);
  }

  JsonGuard obj(cJSON_Parse(content.data()));
  if (!obj) {
    httpd_resp_set_status(req, "400 Bad Request");
    JsonBuilder response = JsonBuilder::object();
    response.addBool("success", false);
    response.addString("error", "Invalid JSON");
    (void)sendJsonGuard(req, response.extractGuard());
    return ESP_FAIL;
  }

  std::string ssid;
  std::string password;
  std::string setupCode;
  bool wifiProvided = false;
  bool hasSetupCode = false;

  cJSON *ssidItem = cJSON_GetObjectItem(obj.get(), "wifiSsid");
  cJSON *passwordItem = cJSON_GetObjectItem(obj.get(), "wifiPassword");
  if (ssidItem && cJSON_IsString(ssidItem)) {
    ssid = ssidItem->valuestring;
    if (!ssid.empty()) wifiProvided = true;
  }
  if (passwordItem && cJSON_IsString(passwordItem)) {
    password = passwordItem->valuestring;
  }

  cJSON_DeleteItemFromObject(obj.get(), "wifiSsid");
  cJSON_DeleteItemFromObject(obj.get(), "wifiPassword");

  cJSON *ethEnabledItem = cJSON_GetObjectItem(obj.get(), "ethernetEnabled");
  bool ethernetEnabled = (ethEnabledItem && cJSON_IsBool(ethEnabledItem) && cJSON_IsTrue(ethEnabledItem));

  if (!ethernetEnabled && !wifiProvided) {
    httpd_resp_set_status(req, "400 Bad Request");
    JsonBuilder response = JsonBuilder::object();
    response.addBool("success", false);
    response.addString("error", "WiFi SSID and password are required (or enable Ethernet)");
    (void)sendJsonGuard(req, response.extractGuard());
    return ESP_FAIL;
  }

  if (wifiProvided) {
    if (ssid.length() > 32 || password.length() < 8 || password.length() > 64) {
      httpd_resp_set_status(req, "400 Bad Request");
      JsonBuilder response = JsonBuilder::object();
      response.addBool("success", false);
      response.addString("error", "Invalid WiFi credentials length");
      (void)sendJsonGuard(req, response.extractGuard());
      return ESP_FAIL;
    }
  }

  cJSON *colorItem = cJSON_GetObjectItem(obj.get(), "hk_key_color");
  if (colorItem && cJSON_IsNumber(colorItem) && colorItem->valueint > 3) {
    httpd_resp_set_status(req, "400 Bad Request");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"success\":false,\"error\":\"Invalid hk_key_color (must be <= 3)\"}");
    return ESP_FAIL;
  }

  cJSON *nfcReaderTypeItem = cJSON_GetObjectItem(obj.get(), "nfcReaderType");
  if (nfcReaderTypeItem && cJSON_IsNumber(nfcReaderTypeItem) && (nfcReaderTypeItem->valueint < 0 || nfcReaderTypeItem->valueint > 3)) {
    httpd_resp_set_status(req, "400 Bad Request");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"success\":false,\"error\":\"Invalid nfcReaderType (0 PN532, 1 PN7160, 2 ST25R3916, 3 none)\"}");
    return ESP_FAIL;
  }

  cJSON *setupCodeItem = cJSON_GetObjectItem(obj.get(), "setupCode");
  if (setupCodeItem && cJSON_IsString(setupCodeItem)) {
    setupCode = setupCodeItem->valuestring;
    hasSetupCode = true;
  }

  std::string currentConfigJson = instance->m_configManager.serializeToJson<espConfig::misc_config_t>();
  JsonGuard currentConfigData(cJSON_Parse(currentConfigJson.c_str()));
  if (!currentConfigData) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }

  bool isValid = instance->validateRequest(req, currentConfigData.get(), obj.get());
  if (!isValid) {
    return ESP_FAIL; 
  }
  
  std::string cleaned_body_str = to_string_unformatted(obj);

  // Both branches hand req to the async HTTP handler before spawning a task.
  // From that point only reqCopy may be answered, and it must be completed
  // exactly once after the response goes out; the original req stays owned by
  // the httpd task.
  auto launchSaveTask = [instance](httpd_req_t *reqCopy, auto *params,
                                   void (*taskEntry)(void *), const char *taskName,
                                   const char *label) -> esp_err_t {
    // The guard is taken here, before the task exists, and not inside the task:
    // between xTaskCreate and that task's first instruction the recovery watchdog
    // can tick, and a save it cannot see is a config written and never applied.
    instance->m_saveInFlight.fetch_add(1, std::memory_order_relaxed);

    BaseType_t task;
#ifndef CONFIG_FREERTOS_UNICORE
    task = xTaskCreatePinnedToCore(taskEntry, taskName, 8192, params, 5, nullptr, 1);
#else
    task = xTaskCreate(taskEntry, taskName, 8192, params, 5, nullptr);
#endif
    if (task != pdPASS) {
      ESP_LOGE(TAG, "Failed to create %s", label);
      return httpasync::failLaunch(
          reqCopy, params,
          [instance]() {
            instance->m_saveInFlight.fetch_sub(1, std::memory_order_relaxed);
          },
          [](httpd_req_t *copy) {
            return WebServerManager::sendJsonError(copy, "Failed to create save task");
          },
          [](httpd_req_t *copy) { httpd_req_async_handler_complete(copy); });
    }
    return ESP_OK;
  };

  if (wifiProvided) {
    httpd_req_t* reqCopy = nullptr;
    if (httpd_req_async_handler_begin(req, &reqCopy) != ESP_OK) {
      return sendJsonError(req, "Failed to start save operation");
    }

    WifiSaveParams* params = new WifiSaveParams{
      .req = reqCopy,
      .instance = instance,
      .ssid = ssid,
      .password = password,
      .setupCode = setupCode,
      .hasSetupCode = hasSetupCode,
      .cleaned_body_str = cleaned_body_str
    };

    return launchSaveTask(reqCopy, params, captivePortalSaveTask, "wifi_save_task",
                          "WiFi save task");
  }

  if (ethernetEnabled) {
    httpd_req_t* reqCopy = nullptr;
    if (httpd_req_async_handler_begin(req, &reqCopy) != ESP_OK) {
      return sendJsonError(req, "Failed to start save operation");
    }

    EthSaveParams* params = new EthSaveParams{
      .req = reqCopy,
      .instance = instance,
      .setupCode = setupCode,
      .hasSetupCode = hasSetupCode,
      .cleaned_body_str = cleaned_body_str
    };

    return launchSaveTask(reqCopy, params, captivePortalEthSaveTask, "eth_save_task",
                          "Ethernet save task");
  }

  JsonBuilder response = JsonBuilder::object();
  response.addBool("success", true);
  response.addString("message", "Configuration saved successfully");
  (void)sendJsonGuard(req, response.extractGuard());
  return ESP_OK;
}

esp_err_t WebServerManager::handleWifiScan(httpd_req_t *req) {
  // This handler reads no member of the manager, so it is the one portal endpoint
  // that would otherwise go unrecorded: a person sitting on the portal's **Scan**
  // button would look idle to the Wi-Fi-loss recovery and the portal would reboot
  // under them. getInstance() is where the stamp lives (see it).
  getInstance(req);
  ESP_LOGI(TAG, "Starting WiFi scan...");

  wifi_mode_t current_mode;
  esp_wifi_get_mode(&current_mode);

  bool need_restore_mode = false;
  if (current_mode == WIFI_MODE_AP) {
    ESP_LOGI(TAG, "Temporarily enabling APSTA mode for scanning");
    esp_err_t mode_err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (mode_err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to set APSTA mode: %s", esp_err_to_name(mode_err));
      httpd_resp_set_status(req, "500 Internal Server Error");
      JsonBuilder response = JsonBuilder::object();
      response.addBool("success", false);
      response.addString("error", "Failed to enable scan mode");
      (void)sendJsonGuard(req, response.extractGuard());
      return ESP_OK;
    }
    need_restore_mode = true;
  }

  wifi_scan_config_t scan_config = {};
  scan_config.channel = 0;
  scan_config.scan_type = WIFI_SCAN_TYPE_ACTIVE;
  scan_config.scan_time.active.min = 100;
  scan_config.scan_time.active.max = 300;

  esp_err_t err = esp_wifi_scan_start(&scan_config, true);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "WiFi scan failed to start: %s", esp_err_to_name(err));
    if (need_restore_mode) {
      esp_wifi_set_mode(current_mode);
    }
    httpd_resp_set_status(req, "500 Internal Server Error");
    JsonBuilder response = JsonBuilder::object();
    response.addBool("success", false);
    response.addString("error", "WiFi scan failed to start");
    (void)sendJsonGuard(req, response.extractGuard());
    return ESP_OK;
  }

  uint16_t ap_count = 0;
  esp_wifi_scan_get_ap_num(&ap_count);
  constexpr uint16_t MAX_AP_COUNT = 20;
  if (ap_count > MAX_AP_COUNT) {
    ESP_LOGW(TAG, "Capping AP scan results from %d to %d", ap_count, MAX_AP_COUNT);
    ap_count = MAX_AP_COUNT;
  }
  ESP_LOGI(TAG, "Found %d access points", ap_count);

  wifi_ap_record_t ap_records[MAX_AP_COUNT];
  esp_wifi_scan_get_ap_records(&ap_count, ap_records);

  if (need_restore_mode) {
    esp_wifi_set_mode(current_mode);
    ESP_LOGI(TAG, "Restored WiFi mode to AP");
  }

  JsonBuilder res = JsonBuilder::object();
  res.addBool("success", true);
  res.withArray("data", [&](JsonBuilder& networks) {
    for (int i = 0; i < ap_count; i++) {
      JsonBuilder network = JsonBuilder::object();
      network.addString("ssid", (char*)ap_records[i].ssid);
      network.addNumber("rssi", ap_records[i].rssi);
      network.addNumber("channel", ap_records[i].primary);

      const char* auth_mode;
      switch (ap_records[i].authmode) {
        case WIFI_AUTH_OPEN: auth_mode = "OPEN"; break;
        case WIFI_AUTH_WEP: auth_mode = "WEP"; break;
        case WIFI_AUTH_WPA_PSK: auth_mode = "WPA_PSK"; break;
        case WIFI_AUTH_WPA2_PSK: auth_mode = "WPA2_PSK"; break;
        case WIFI_AUTH_WPA_WPA2_PSK: auth_mode = "WPA_WPA2_PSK"; break;
        case WIFI_AUTH_WPA2_ENTERPRISE: auth_mode = "WPA2_ENTERPRISE"; break;
        case WIFI_AUTH_WPA3_PSK: auth_mode = "WPA3_PSK"; break;
        case WIFI_AUTH_WPA2_WPA3_PSK: auth_mode = "WPA2_WPA3_PSK"; break;
        default: auth_mode = "UNKNOWN"; break;
      }
      network.addString("auth", auth_mode);
      networks.addItemToArray(std::move(network).release());
    }
  });
  res.addString("message", "WiFi scan complete");

  (void)sendJsonGuard(req, res.extractGuard());
  return ESP_OK;
}

// ============================================================================
// WebSocket Implementation
// ============================================================================

struct AsyncWsData {
  httpd_handle_t server;
  int fd;
  httpd_ws_type_t type;
  std::vector<uint8_t> payload;
};

esp_err_t WebServerManager::handleWebSocket(httpd_req_t *req) {
#ifndef CONFIG_HTTPD_WS_SUPPORT
  httpd_resp_set_status(req, "501 Not Implemented");
  httpd_resp_send(req, "WebSocket not enabled", HTTPD_RESP_USE_STRLEN);
  return ESP_OK;
#else
  WebServerManager *instance = getInstance(req);
  if (!instance)
    return ESP_FAIL;

  if (req->method == HTTP_GET) {
    if (!instance->basicAuth(req)) {
      return sendAuthFailure(req);
    }

    // Handshake check succeeded. Returning ESP_OK completes the handshake.
    // The server will invoke WebServerManager::ws_post_handshake_cb immediately after.
    return ESP_OK;
  }

  // Receive WebSocket frame
  httpd_ws_frame_t ws_pkt = {};
  esp_err_t ret = httpd_ws_recv_frame(req, &ws_pkt, 0);

  if (ret != ESP_OK) {
    int sockfd = httpd_req_to_sockfd(req);
    const char *err_name = esp_err_to_name(ret);
    bool is_protocol_error =
        (err_name &&
         (strstr(err_name, "masked") || strstr(err_name, "MASKED"))) ||
        errno == ECONNRESET || errno == EPIPE || errno == ENOTCONN;
    if (ret == ESP_FAIL || ret == ESP_ERR_INVALID_STATE ||
        ret == ESP_ERR_INVALID_ARG || is_protocol_error) {
      instance->removeWebSocketClient(sockfd);
    }
    return ret;
  }

  if (ws_pkt.len > MAX_WS_PAYLOAD) {
    ESP_LOGE(TAG, "Payload too large: %zu", ws_pkt.len);
    instance->removeWebSocketClient(httpd_req_to_sockfd(req));
    return ESP_FAIL;
  }

  std::string payload;
  if (ws_pkt.len) {
    payload.resize(ws_pkt.len);
    ws_pkt.payload = (uint8_t *)payload.data();
    ret = httpd_ws_recv_frame(req, &ws_pkt, ws_pkt.len);
    if (ret != ESP_OK) {
      int sockfd = httpd_req_to_sockfd(req);
      const char *err_name = esp_err_to_name(ret);
      bool is_protocol_error =
          (err_name &&
           (strstr(err_name, "masked") || strstr(err_name, "MASKED"))) ||
          errno == ECONNRESET || errno == EPIPE || errno == ENOTCONN;
      if (ret == ESP_FAIL || ret == ESP_ERR_INVALID_STATE ||
          ret == ESP_ERR_INVALID_ARG || is_protocol_error) {
        instance->removeWebSocketClient(sockfd);
      }
      return ret;
    }
  }

  if (ws_pkt.type == HTTPD_WS_TYPE_TEXT) {
    return instance->handleWebSocketMessage(req, payload);
  } else if (ws_pkt.type == HTTPD_WS_TYPE_CLOSE) {
    instance->removeWebSocketClient(httpd_req_to_sockfd(req));
  }
  return ESP_OK;
#endif
}

void WebServerManager::addWebSocketClient(int fd) {
  std::scoped_lock lock(m_wsClientsMutex);
  auto it = std::find_if(
      m_wsClients.begin(), m_wsClients.end(),
      [fd](const std::unique_ptr<WsClient> &c) { return c->fd == fd; });
  if (it == m_wsClients.end()) {
    m_wsClients.emplace_back(std::make_unique<WsClient>(fd));
    m_wsClientsCount.store(static_cast<uint32_t>(m_wsClients.size()), std::memory_order_relaxed);
  }
}

void WebServerManager::removeWebSocketClient(int fd) {
  bool stopTimer = false;
  bool removed = false;
  {
    std::scoped_lock lock(m_wsClientsMutex);
    auto it = std::find_if(
        m_wsClients.begin(), m_wsClients.end(),
        [fd](const std::unique_ptr<WsClient> &c) { return c->fd == fd; });
    if (it != m_wsClients.end()) {
      m_wsClients.erase(it);
      m_wsClientsCount.store(static_cast<uint32_t>(m_wsClients.size()), std::memory_order_relaxed);
      stopTimer = m_wsClients.empty();
      removed = true;
    }
  }
  // Counted, not logged. One of this function's callers is ws_send_task, on the branch
  // taken when a send failed - a socket that closed abnormally - and that branch is the
  // deepest thing the task does. Measured on the door board, 2026-12-10, on one boot:
  // fresh boot with no client ever attached, 1,112 B of the task's stack still unused;
  // one clean 10 s log client, no change at all; three clients killed mid-stream, 712 B
  // left. A stack line here therefore formatted itself and fed the log sinkers - which
  // queue another WebSocket frame - on the task with the least stack on the board. The
  // same fact is now readable on /eqiva/status as wsClients/wsClientsRemoved, which is
  // also what the watcher needs: whether a socket was attached, and whether one had just
  // vanished, when the board reset.
  if (removed) {
    m_wsClientsRemoved.fetch_add(1, std::memory_order_relaxed);
  }
  if (stopTimer && m_statusTimer && esp_timer_is_active(m_statusTimer)) {
    esp_timer_stop(m_statusTimer);
  }
}

void WebServerManager::setWSBackLogSize(const uint16_t size){
  wsBacklogSize = size > kMaxBacklogFrames ? kMaxBacklogFrames : size;
}

void WebServerManager::broadcastWs(const uint8_t *payload, size_t len,
                                   httpd_ws_type_t type) {
  if (m_wsSuspended.load(std::memory_order_relaxed)) {
    return;
  }
  // The HTTP server has 8 sockets; a small stack array avoids the vector
  // allocation that used to precede every broadcast even with one client.
  int fds[16];
  size_t fdCount = 0;
  {
    std::scoped_lock lock(m_wsClientsMutex);
    for (const auto &c : m_wsClients) {
      if (fdCount < sizeof(fds) / sizeof(fds[0])) {
        fds[fdCount++] = c->fd;
      }
    }
  }
  if (fdCount == 0) {
    if (wsBacklogSize == 0 || len > kMaxBacklogBytes) {
      return;
    }
    std::scoped_lock lock(m_wsBroadcastMutex);
    while (!m_wsBroadcastBuffer.empty() &&
           (m_wsBroadcastBuffer.size() >= wsBacklogSize ||
            m_wsBroadcastBytes + len > kMaxBacklogBytes)) {
      m_wsBroadcastBytes -= m_wsBroadcastBuffer.front().size();
      m_wsBroadcastBuffer.pop_front();
    }
    m_wsBroadcastBytes += len;
    m_wsBroadcastBuffer.emplace_back(reinterpret_cast<const char *>(payload), len);
    return;
  }
  auto shared = std::make_shared<std::string>(reinterpret_cast<const char *>(payload), len);
  for (size_t i = 0; i < fdCount; ++i) {
    queue_ws_frame(fds[i], shared, type);
  }
}

// Broadcast an already-built payload by moving ownership into the shared string
// instead of copying its bytes first. Used by the periodic metrics and OTA status
// producers, which would otherwise hold two full copies during the broadcast.
void WebServerManager::broadcastWs(std::string&& payload, httpd_ws_type_t type) {
  if (m_wsSuspended.load(std::memory_order_relaxed)) {
    return;
  }
  int fds[16];
  size_t fdCount = 0;
  {
    std::scoped_lock lock(m_wsClientsMutex);
    for (const auto &c : m_wsClients) {
      if (fdCount < sizeof(fds) / sizeof(fds[0])) {
        fds[fdCount++] = c->fd;
      }
    }
  }
  if (fdCount == 0) {
    const size_t len = payload.size();
    if (wsBacklogSize == 0 || len > kMaxBacklogBytes) {
      return;
    }
    std::scoped_lock lock(m_wsBroadcastMutex);
    while (!m_wsBroadcastBuffer.empty() &&
           (m_wsBroadcastBuffer.size() >= wsBacklogSize ||
            m_wsBroadcastBytes + len > kMaxBacklogBytes)) {
      m_wsBroadcastBytes -= m_wsBroadcastBuffer.front().size();
      m_wsBroadcastBuffer.pop_front();
    }
    m_wsBroadcastBytes += len;
    m_wsBroadcastBuffer.emplace_back(std::move(payload));
    return;
  }
  auto shared = std::make_shared<std::string>(std::move(payload));
  for (size_t i = 0; i < fdCount; ++i) {
    queue_ws_frame(fds[i], shared, type);
  }
}

void WebServerManager::queue_ws_frame(int fd, std::shared_ptr<const std::string> payload,
                                      httpd_ws_type_t type) {
  if (m_wsSuspended.load(std::memory_order_relaxed) || !m_wsQueue) {
    return;
  }
  WsFrame *frame = new (std::nothrow) WsFrame{fd, type, std::move(payload)};
  if (!frame)
    return;

  // Never block the caller (this runs on the log sink task): drop and count
  // instead. A blocked enqueue here would stall all log dispatch.
  if (xQueueSend(m_wsQueue, &frame, 0) != pdTRUE) {
    m_wsFrameDropped.fetch_add(1, std::memory_order_relaxed);
    delete frame;
  }
}

void WebServerManager::ws_send_task(void *arg) {
  WebServerManager *instance = static_cast<WebServerManager *>(arg);
  WsFrame *raw_frame = nullptr;

  while (true) {
    if (xQueueReceive(instance->m_wsQueue, &raw_frame, portMAX_DELAY) !=
        pdPASS) {
      continue;
    }
    if (!raw_frame) {
      // Before anything else: end() is waiting on exactly this, and after
      // vTaskDelete(NULL) below there is no task left to ask.
      instance->m_wsTaskGone.store(true);
      vTaskDelete(NULL);
      return;
    }

    // xQueueReceive only blocks when the queue is empty, including during a burst.
    {
      std::unique_ptr<WsFrame> frame(raw_frame);

      int target_fd = -1;
      {
        std::scoped_lock<std::mutex> lock(instance->m_wsClientsMutex);
        auto it = std::find_if(
            instance->m_wsClients.begin(), instance->m_wsClients.end(),
            [fd = frame->fd](const std::unique_ptr<WsClient> &c) {
              return c->fd == fd;
            });
        if (it != instance->m_wsClients.end())
          target_fd = frame->fd;
      }

      if (target_fd != -1 &&
          (!instance->m_server ||
           httpd_ws_get_fd_info(instance->m_server, target_fd) !=
               HTTPD_WS_CLIENT_WEBSOCKET)) {
        instance->removeWebSocketClient(frame->fd);
        target_fd = -1;
      }
      if (target_fd != -1) {
        httpd_ws_frame_t ws_pkt = {};
        ws_pkt.final = true;
        ws_pkt.fragmented = false;
        ws_pkt.type = frame->type;
        ws_pkt.len = frame->payload->size();
        ws_pkt.payload = reinterpret_cast<uint8_t *>(const_cast<char *>(frame->payload->data()));

        esp_err_t send_ret = httpd_ws_send_frame_async(instance->m_server, target_fd, &ws_pkt);
        if (send_ret != ESP_OK) {
          const char *err = esp_err_to_name(send_ret);
          bool is_err =
              (err && (strstr(err, "masked") || strstr(err, "MASKED"))) ||
              send_ret == ESP_FAIL;
          if (is_err || send_ret == ESP_ERR_INVALID_STATE ||
              send_ret == ESP_ERR_INVALID_ARG) {
            instance->removeWebSocketClient(frame->fd);
          }
        }
      }
    }
  }
}

esp_err_t WebServerManager::handleWebSocketMessage(httpd_req_t *req, const std::string &message) {
  JsonGuard json(cJSON_Parse(message.c_str()));
  if (!json) {
    std::string err_str = JsonBuilder::object()
        .addString("type", "error")
        .addString("message", "Invalid JSON format")
        .toStringUnformatted();
    queue_ws_frame(httpd_req_to_sockfd(req), std::make_shared<std::string>(std::move(err_str)), HTTPD_WS_TYPE_TEXT);
    return ESP_OK;
  }

  cJSON *type_item = cJSON_GetObjectItem(json.get(), "type");
  if (!type_item || !cJSON_IsString(type_item)) {
    return ESP_OK;
  }

  std::string msg_type = type_item->valuestring;
  int sockfd = httpd_req_to_sockfd(req);
  std::string response;

  if (msg_type == "ping") {
    response = JsonBuilder::object()
        .addString("type", "pong")
        .addNumber("timestamp", static_cast<uint32_t>(esp_timer_get_time() / 1000))
        .toStringUnformatted();
  } else if (msg_type == "metrics") {
    response = getDeviceMetrics();
  } else if (msg_type == "sysinfo") {
    response = getDeviceInfo();
  } else if (msg_type == "ota_info") {
    response = getOTAInfo();
  } else if (msg_type == "set_log_level") {  
    cJSON *level_item = cJSON_GetObjectItem(json.get(), "data");
    if(level_item && cJSON_IsNumber(level_item)) {
      esp_log_level_t level = esp_log_level_t(level_item->valueint >= 0 && level_item->valueint < 6 ? level_item->valueint : ESP_LOG_WARN);
      esp_log_level_set("*", level);
      esp_log_level_set("httpd_txrx", ESP_LOG_ERROR);
      loggable::Sinker::instance().set_level(level_item->valueint >= 0 && level_item->valueint < 6 ? (loggable::LogLevel)level_item->valueint : loggable::LogLevel::Warning);
      m_configManager.setNVSLogLevel(level);
    }
    response = getDeviceInfo();
  } else if (msg_type == "set_backlog_max_size") {
    cJSON *item = cJSON_GetObjectItem(json.get(), "data");
    if(item && cJSON_IsNumber(item)) {
      if(item->valueint >= 0 && item->valueint <= kMaxBacklogFrames){
        wsBacklogSize = item->valueint;
        m_configManager.setBacklogMaxSize(item->valueint);
      } else ESP_LOGE(TAG, "Number outside of range for 'set_backlog_max_size'");
    }
    response = getDeviceInfo();
  } else {
    response = JsonBuilder::object()
        .addString("type", "error")
        .addString("message", "Unknown message type")
        .addString("received_type", msg_type.c_str())
        .toStringUnformatted();
  }

  queue_ws_frame(sockfd, std::make_shared<std::string>(std::move(response)), HTTPD_WS_TYPE_TEXT);
  return ESP_OK;
}

// ============================================================================
// Device Info/Status Methods
// ============================================================================

std::string WebServerManager::getDeviceMetrics() {
  JsonBuilder status = JsonBuilder::object();
  status.addString("type", "metrics");
  status.addNumber("uptime", std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::duration<int64_t, std::micro>(esp_timer_get_time())).count());
  status.addNumber("free_heap", esp_get_free_heap_size());
  status.addNumber("wifi_rssi", WiFi.RSSI());
  status.addBool("nfc_connected", m_nfcManager ? m_nfcManager->isConnected() : false);
  const auto miscConfig = m_configManager.snapshot<espConfig::misc_config_t>();
  status.addNumber("nfc_reader_type", miscConfig.nfcReaderType);
  const MqttStatusState::Snapshot mqttStatus =
      m_mqttManager ? m_mqttManager->getStatusSnapshot() : MqttStatusState::Snapshot{};
  status.addBool("mqtt_connected", mqttStatus.connected);
  status.addNumber("mqtt_error_code", mqttStatus.errorCode);
  // Publishes accepted since boot. The only way to see, from the board alone, whether
  // the bridge is still putting things on the broker.
  status.addNumber("mqtt_publishes", m_mqttManager ? m_mqttManager->publishCount() : 0u);
  status.addNumber("ws_frames_dropped", static_cast<uint64_t>(getWsFrameDropCount()));
  if (!mqttStatus.errorMessage.empty()) {
    status.addString("mqtt_error_message", mqttStatus.errorMessage.c_str());
  }
  return status.toStringUnformatted();
}

std::string WebServerManager::getDeviceInfo() {
  JsonBuilder info = JsonBuilder::object();
  const auto miscConfig = m_configManager.snapshot<espConfig::misc_config_t>();
  std::string displayName;
  if (!device_identity::normalizeDisplayName(miscConfig.deviceName, &displayName)) {
    displayName = default_device_name();
  }
  info.addString("type", "sysinfo");
  info.addString("deviceName", displayName.c_str());
  info.addString("version", esp_app_get_description()->version);
  info.addBool("eth_enabled", miscConfig.ethernetEnabled);
  info.addString("wifi_ssid", WiFi.SSID().c_str());
  info.addNumber("log_level", esp_log_level_get("*"));
  esp_chip_info_t chipInfo;
  esp_chip_info(&chipInfo);
  info.addNumber("chip_model", chipInfo.model);
  info.addNumber("backlog_max_size", wsBacklogSize);
  // Why this boot happened, served over the socket instead of only in the boot log.
  // The backlog that would carry the boot log does not exist until the web server is
  // up, so a crash-reboot left no witness: measured 2026-12-05, three unattributed
  // reboots over one morning, twice mid-session while watching a commanded bolt.
  const esp_reset_reason_t why = esp_reset_reason();
  info.addString("reset_reason", resetReasonName(why));
  info.addBool("reset_unexpected", resetReasonUnexpected(why));
  return info.toStringUnformatted();
}

void WebServerManager::statusTimerCallback(void *arg) {
  WebServerManager *instance = static_cast<WebServerManager *>(arg);
  if (!instance->hasWsAudience()) {
    return;
  }
  // An upload needs the last few KB of default heap. Skip the periodic metrics
  // JSON build while it runs rather than risk a std::bad_alloc in the timer task
  // (OTA progress frames still arrive through broadcastOTAStatus).
  if (instance->m_otaInProgress.load(std::memory_order_relaxed)) {
    return;
  }
  const uint64_t dropped = instance->getWsFrameDropCount();
  if (dropped > instance->m_lastReportedWsFrameDropped) {
    ESP_LOGW(TAG, "Dropped %llu WebSocket frames (send queue full)",
             dropped - instance->m_lastReportedWsFrameDropped);
    instance->m_lastReportedWsFrameDropped = dropped;
  }
  auto metrics = instance->getDeviceMetrics();
  instance->broadcastWs(std::move(metrics), HTTPD_WS_TYPE_TEXT);
}

// ============================================================================
// OTA Implementation
// ============================================================================

namespace {

/**
 * Ceiling for one web asset pushed through /ota/file. The largest file in the
 * bundle is 57,969 B (components-P64Lo1-n.js.gz, measured 2026-12-11: since
 * jsQR moved to its own 46,365 B lazy chunk, vendor fell from the 83,472 B
 * that was the largest at the 2026-12-06 measurement to 38,315 B) and the
 * whole partition is 917,504 B, so 256 KB is room to grow without letting a
 * client fill the web partition one file at a time.
 */
constexpr size_t kMaxAssetBytes = 256 * 1024;

/** Read/write granularity for the two asset routes. Heap, not stack. */
constexpr size_t kAssetChunkBytes = 2048;

/**
 * Where the web partition appears in the ESP-IDF VFS. `LittleFS.begin()` is called
 * with its default basePath (WebServerManager.cpp:274), and LittleFSFS::begin()
 * passes that to esp_vfs_littlefs_register() as base_path and to the FS layer as
 * its mountpoint, so `LittleFS.open("/assets/x")` is `fopen("/littlefs/assets/x")`.
 * Listing a directory has to use the absolute VFS path, because this core has no
 * openDir()/Dir API in the FS layer.
 */
constexpr const char *kFsMount = "/littlefs";

void digestToHex(const unsigned char *digest, size_t len, char *out) {
  static const char *digits = "0123456789abcdef";
  for (size_t i = 0; i < len; ++i) {
    out[i * 2] = digits[digest[i] >> 4];
    out[i * 2 + 1] = digits[digest[i] & 0x0F];
  }
  out[len * 2] = '\0';
}

/**
 * SHA-256 of a file on the board's LittleFS, as hex.
 *
 * @return false when the file cannot be opened or read, which the caller treats
 *         as "not on the board" - the answer the push script needs.
 */
bool fileSha256(const std::string &path, char *hexOut, size_t &bytesOut) {
  hexOut[0] = '\0';
  bytesOut = 0;
  File file = LittleFS.open(path.c_str(), "r");
  if (!file || !file.setBufferSize(kFileBufferBytes)) {
    if (file) file.close();
    return false;
  }
  mbedtls_sha256_context ctx;
  mbedtls_sha256_starts(&ctx, 0);
  std::vector<uint8_t> chunk(kAssetChunkBytes);
  size_t total = 0;
  while (true) {
    const size_t got = file.read(chunk.data(), chunk.size());
    if (got == 0) {
      break;
    }
    if (mbedtls_sha256_update(&ctx, chunk.data(), got) != 0) {
      file.close();
      return false;
    }
    total += got;
  }
  file.close();
  unsigned char digest[32];
  if (mbedtls_sha256_finish(&ctx, digest) != 0) {
    return false;
  }
  digestToHex(digest, sizeof(digest), hexOut);
  bytesOut = total;
  return true;
}

esp_err_t sendAssetError(httpd_req_t *req, const char *status, const char *error) {
  httpd_resp_set_status(req, status);
  JsonBuilder body = JsonBuilder::object();
  body.addBool("success", false);
  body.addString("error", error);
  return sendJsonGuard(req, body.extractGuard());
}

}  // namespace

bool WebServerManager::assetPathAllowed(const char *raw, std::string &out) {
  if (raw == nullptr) {
    return false;
  }
  const std::string path(raw);
  if (path == "/index.html.gz") {
    out = path;
    return true;
  }
  if (path.compare(0, 8, "/assets/") != 0) {
    return false;
  }
  const std::string leaf = path.substr(8);
  if (leaf.empty() || leaf.find('/') != std::string::npos || path.find("..") != std::string::npos) {
    return false;
  }
  out = path;
  return true;
}

esp_err_t WebServerManager::handleWebAssets(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance->basicAuth(req)) {
    return sendAuthFailure(req);
  }
  FsReadGuard fsGuard(instance);
  if (!fsGuard.ok()) {
    return sendFsBusy(req);
  }

  // The names are collected first and sorted so the aggregate digest is the same
  // value on every board and every boot, independent of the order littlefs hands
  // the directory out in. index.html.gz is not inside /assets but is served, so it
  // is named explicitly.
  // Listing has to use the absolute VFS path (kFsMount), while every other access
  // in this file goes through the FS layer, which adds the mountpoint itself.
  // A leftover `.part` from an interrupted push is not an asset.
  std::vector<std::string> names{"/index.html.gz"};
  const std::string assetsDir = std::string(kFsMount) + "/assets";
  if (DIR *dir = opendir(assetsDir.c_str()); dir != nullptr) {
    while (const dirent *entry = readdir(dir)) {
      const std::string leaf(entry->d_name);
      if (leaf == "." || leaf == "..") {
        continue;
      }
      if (leaf.size() >= 5 && leaf.compare(leaf.size() - 5, 5, ".part") == 0) {
        continue;
      }
      names.push_back("/assets/" + leaf);
    }
    closedir(dir);
  } else {
    ESP_LOGW(TAG, "webassets: opendir(%s) failed", assetsDir.c_str());
  }
  std::sort(names.begin(), names.end());

  // One digest over "path:sha256\n" for every file present. A script comparing that
  // single value against the same computation over data/dist answers "is the board
  // current" without transferring 176 KB to find out.
  mbedtls_sha256_context aggregate;
  mbedtls_sha256_starts(&aggregate, 0);
  JsonBuilder rows = JsonBuilder::array();
  size_t reported = 0;
  size_t totalBytes = 0;
  for (const std::string &path : names) {
    char hex[65];
    size_t bytes = 0;
    if (!fileSha256(path, hex, bytes)) {
      continue;  // absent: the push script sees the gap and sends that file
    }
    auto row = JsonBuilder::object();
    if (row) {
      row.addString("path", path);
      row.addNumber("bytes", bytes);
      row.addString("sha256", hex);
      rows.addItemToArray(row.extractGuard());
    }
    const std::string line = path + ":" + hex + "\n";
    if (mbedtls_sha256_update(&aggregate, reinterpret_cast<const unsigned char *>(line.data()), line.size()) != 0) {
      break;
    }
    ++reported;
    totalBytes += bytes;
  }

  unsigned char digest[32];
  char aggregateHex[65];
  if (mbedtls_sha256_finish(&aggregate, digest) != 0) {
    return sendAssetError(req, "500 Internal Server Error", "digest failed");
  }
  digestToHex(digest, sizeof(digest), aggregateHex);

  JsonBuilder body = JsonBuilder::object();
  body.addBool("success", true);
  body.addString("digest", aggregateHex);
  body.addNumber("files", reported);
  body.addNumber("bytes", totalBytes);
  body.addItem("assets", rows.extractGuard());
  return sendJsonGuard(req, body.extractGuard());
}

esp_err_t WebServerManager::handleAssetUpload(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);

  // Same lock as the whole-partition routes: a filesystem write and a partition
  // erase must not run at the same time, and the erase is the one that wins badly.
  bool expected = false;
  if (!instance->m_otaInProgress.compare_exchange_strong(expected, true)) {
    return sendAssetError(req, "409 Conflict", "OTA in progress");
  }
  struct LockGuard {
    std::atomic<bool> &flag;
    ~LockGuard() { flag.store(false); }
  } lock{instance->m_otaInProgress};

  char pathParam[192] = {0};
  char query[256];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
      httpd_query_key_value(query, "path", pathParam, sizeof(pathParam)) != ESP_OK) {
    return sendAssetError(req, "400 Bad Request", "path query parameter is required");
  }
  std::string target;
  if (!assetPathAllowed(pathParam, target)) {
    return sendAssetError(req, "400 Bad Request", "path must be /index.html.gz or /assets/<file>");
  }
  if (req->content_len == 0 || req->content_len > kMaxAssetBytes) {
    return sendAssetError(req, "413 Payload Too Large", "empty body or over 256 KB");
  }

  // Written to a second name, then renamed. Nothing at the served name is ever
  // half-written, which is the difference between a failed push that costs nothing
  // and the one recorded in BENCH check 33: an interrupted /ota/littlefs push left
  // the whole UI answering 404 until it was pushed again.
  const std::string temp = target + ".part";
  LittleFS.remove(temp.c_str());
  File out = LittleFS.open(temp.c_str(), "w");
  if (!out) {
    return sendAssetError(req, "500 Internal Server Error", "cannot open the temporary file");
  }
  if (!out.setBufferSize(kFileBufferBytes)) {
    out.close();
    LittleFS.remove(temp.c_str());
    return sendAssetError(req, "500 Internal Server Error", "cannot allocate file buffer");
  }

  mbedtls_sha256_context ctx;
  mbedtls_sha256_starts(&ctx, 0);
  std::vector<uint8_t> chunk(kAssetChunkBytes);
  size_t received = 0;
  while (received < req->content_len) {
    const int got = httpd_req_recv(req, reinterpret_cast<char *>(chunk.data()),
                                   std::min(chunk.size(), req->content_len - received));
    if (got <= 0) {
      out.close();
      LittleFS.remove(temp.c_str());
      return sendAssetError(req, "400 Bad Request",
                            got == HTTPD_SOCK_ERR_TIMEOUT ? "receive timed out" : "receive failed");
    }
    if (out.write(chunk.data(), static_cast<size_t>(got)) != static_cast<size_t>(got)) {
      out.close();
      LittleFS.remove(temp.c_str());
      return sendAssetError(req, "500 Internal Server Error", "filesystem write failed");
    }
    if (mbedtls_sha256_update(&ctx, chunk.data(), static_cast<size_t>(got)) != 0) {
      out.close();
      LittleFS.remove(temp.c_str());
      return sendAssetError(req, "500 Internal Server Error", "digest failed");
    }
    received += static_cast<size_t>(got);
  }
  out.close();

  // LittleFS rename replaces an existing destination in one commit; removing
  // the old file first left a window where a crash or failed rename lost the
  // working asset. On failure the old target stays in place.
  if (!LittleFS.rename(temp.c_str(), target.c_str())) {
    LittleFS.remove(temp.c_str());
    return sendAssetError(req, "500 Internal Server Error", "rename failed");
  }

  unsigned char digest[32];
  char hex[65];
  mbedtls_sha256_finish(&ctx, digest);
  digestToHex(digest, sizeof(digest), hex);
  ESP_LOGI(TAG, "web asset %s written: %lu B, sha256 %s", target.c_str(),
           static_cast<unsigned long>(received), hex);

  JsonBuilder body = JsonBuilder::object();
  body.addBool("success", true);
  body.addString("path", target);
  body.addNumber("bytes", received);
  body.addString("sha256", hex);
  return sendJsonGuard(req, body.extractGuard());
}

esp_err_t WebServerManager::handleOTAUpload(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance->basicAuth(req)) {
    return sendAuthFailure(req);
  }

  // /ota/file?path=... is the per-file route: one asset into the mounted
  // filesystem, no partition erase. It has to be taken out of the suffix dispatch
  // below, which reads anything that is not "littlefs" as firmware. Prefix match,
  // not last-slash: esp_http_server keeps the query string in req->uri, so a suffix
  // test would see "x" for `/ota/file?path=/assets/x` and fall through to the
  // firmware branch.
  if (strncmp(req->uri, "/ota/file", 9) == 0) {
    return handleAssetUpload(req);
  }

  if (req->content_len == 0) {
    httpd_resp_set_status(req, "400 Bad Request");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"success\":false,\"error\":\"Invalid request\"}");
    return ESP_OK;
  }

  bool expected = false;
  if (!instance->m_otaInProgress.compare_exchange_strong(expected, true)) {
    httpd_resp_set_status(req, "409 Conflict");
    httpd_resp_sendstr(req, "{\"success\":false,\"error\":\"OTA in progress\"}");
    return ESP_OK;
  }

  char *type = strrchr(req->uri, '/');
  OTAUploadType uploadType = (type && strncmp(type + 1, "littlefs", 8) == 0)
                                 ? OTAUploadType::LITTLEFS
                                 : OTAUploadType::FIRMWARE;

 auto app_part =  esp_ota_get_running_partition();
  if (uploadType == OTAUploadType::FIRMWARE && req->content_len > app_part->size) {
    ESP_LOGE(TAG, "OTA size %zu > max %zu", req->content_len, app_part->size);
    instance->m_otaInProgress = false;
    httpd_resp_set_status(req, "413 Payload Too Large");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"success\":false,\"error\":\"Firmware too large\"}");
    return ESP_OK;
  }
  auto fs_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "spiffs");
  if (uploadType == OTAUploadType::LITTLEFS) {
    if (!fs_part) {
      ESP_LOGE(TAG, "No LittleFS (spiffs) partition found");
      instance->m_otaInProgress = false;
      httpd_resp_set_status(req, "500 Internal Server Error");
      httpd_resp_set_type(req, "application/json");
      httpd_resp_sendstr(req, "{\"success\":false,\"error\":\"No LittleFS partition\"}");
      return ESP_OK;
    }
    if (req->content_len > fs_part->size) {
      ESP_LOGE(TAG, "OTA size %zu > max %zu", req->content_len, fs_part->size);
      instance->m_otaInProgress = false;
      httpd_resp_set_status(req, "413 Payload Too Large");
      httpd_resp_set_type(req, "application/json");
      httpd_resp_sendstr(req, "{\"success\":false,\"error\":\"LittleFS too large\"}");
      return ESP_OK;
    }
  }

  // Keep the OTA task + receive buffer allocation feasible on the classic board.
  // Only tear down optional tasks when the 8-bit internal heap is tight; the S3
  // door board has plenty and keeps MQTT/WebSocket/logging up through the upload.
  const size_t free8 = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  const size_t largest8 = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  bool wsSuspended = false;
  bool logSuspended = false;
  bool mqttSuspended = false;
  if (free8 < kOtaPauseBelowFree8 || largest8 < kOtaTaskStackBytes) {
    logSuspended = logging_control::suspendWsLogSink();
    wsSuspended = instance->suspendWsTaskForOta();
    if (instance->m_mqttManager) {
      mqttSuspended = instance->m_mqttManager->pauseForOta();
    }
  }
  ESP_LOGI(TAG, "OTA heap before task: 8bit free=%u largest=%u ws=%d log=%d mqtt=%d",
           static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
           static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
           wsSuspended ? 1 : 0, logSuspended ? 1 : 0, mqttSuspended ? 1 : 0);

  httpd_req_t *reqCopy = nullptr;
  if (httpd_req_async_handler_begin(req, &reqCopy) != ESP_OK) {
    instance->m_otaInProgress = false;
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_status(req, "500 Internal Server Error");
    httpd_resp_sendstr(req, "{\"success\":false,\"error\":\"Failed to start OTA\"}");
    WebServerManager::queueResumeOtaTasks(instance);
    return ESP_OK;
  }

  OTAParams *params = new OTAParams{reqCopy, instance, uploadType, req->content_len, OTAState()};
  params->state.inProgress = true;

BaseType_t task;
#ifndef CONFIG_FREERTOS_UNICORE
    task = xTaskCreatePinnedToCore(otaTask, "ota_task", kOtaTaskStackBytes, params, 5, NULL, 1);
#else
    task = xTaskCreate(otaTask, "ota_task", kOtaTaskStackBytes, params, 5, NULL);
#endif
  if (task != pdPASS) {
    ESP_LOGE(TAG, "Failed to create OTA task");
    delete params;
    httpd_resp_set_type(reqCopy, "application/json");
    httpd_resp_set_status(reqCopy, "500 Internal Server Error");
    httpd_resp_sendstr(reqCopy, "{\"success\":false,\"error\":\"Failed to create OTA task\"}");
    httpd_req_async_handler_complete(reqCopy);
    instance->m_otaInProgress = false;
    WebServerManager::queueResumeOtaTasks(instance);
    return ESP_FAIL; 
  }

  return ESP_OK;
}

// Runs on the httpd task after a failed OTA upload. The OTA task deletes itself
// immediately; wait for the idle task to reclaim its stack and coalesce the heap
// before recreating the tasks torn down for the upload.
void WebServerManager::resumeOtaTasksWork(void *arg) {
  WebServerManager *instance = static_cast<WebServerManager *>(arg);
  for (int attempt = 0; attempt < 5; ++attempt) {
    vTaskDelay(pdMS_TO_TICKS(attempt == 0 ? 100 : 200));
    if (instance->resumeOtaTasks()) {
      return;
    }
  }
  ESP_LOGE(TAG, "Could not restore all tasks after OTA failure");
}

void WebServerManager::queueResumeOtaTasks(WebServerManager *instance) {
  if (!instance) {
    return;
  }
  if (httpd_queue_work(instance->m_server, resumeOtaTasksWork, instance) != ESP_OK) {
    ESP_LOGW(TAG, "Could not queue OTA task restore; retrying inline");
    if (!instance->resumeOtaTasks()) {
      ESP_LOGE(TAG, "OTA task restore incomplete");
    }
  }
}

void WebServerManager::otaTask(void *pvParameters) {
  OTAParams *params = static_cast<OTAParams *>(pvParameters);
  WebServerManager *instance = params->instance;
  httpd_req_t *req = params->req;
  
  params->state.currentUploadType = params->uploadType;
  params->state.totalBytes = params->contentLength;
  params->state.writtenBytes = 0;
  params->state.error.clear();

  params->state.handle = 0;
  params->state.updatePartition = nullptr;
  params->state.littlefsPartition = nullptr;

  ESP_LOGI(TAG, "Starting OTA task. Type: %d, Size: %zu", (int)params->uploadType, params->contentLength);

  const size_t buffer_size = kOtaBufferSize;
  char *buffer = (char *)heap_caps_malloc(buffer_size, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
  bool littlefsUnmounted = false;
  bool fsMaintenance = false;
  if (!buffer) {
    params->state.error = "Buffer allocation failed";
    ESP_LOGE(TAG, "OTA buffer allocation failed: 8bit free=%u largest=%u",
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
             static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
    goto error;
  }
  ESP_LOGI(TAG, "OTA buffer allocated: 8bit free=%u largest=%u",
           static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
           static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));

  if (params->uploadType == OTAUploadType::FIRMWARE) {
    params->state.updatePartition = esp_ota_get_next_update_partition(NULL);
    if (!params->state.updatePartition) {
       params->state.error = "No OTA partition";
       goto error;
    }
    if (esp_ota_begin(params->state.updatePartition, params->contentLength, &params->state.handle) != ESP_OK) {
       params->state.error = "OTA begin failed";
       goto error;
    }
  } else {
    params->state.littlefsPartition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "spiffs");
    if (!params->state.littlefsPartition) {
      params->state.error = "No LittleFS partition";
      goto error;
    }
    if (params->contentLength > params->state.littlefsPartition->size) {
      params->state.error = "Image too large";
      goto error;
    }
    if (!instance->acquireFsMaintenance(5000)) {
      params->state.error = "Web filesystem is busy serving assets; retry the upload";
      goto error;
    }
    fsMaintenance = true;
    LittleFS.end();
    littlefsUnmounted = true;
    if (esp_partition_erase_range(params->state.littlefsPartition, 0, params->state.littlefsPartition->size) != ESP_OK) {
      params->state.error = "Erase failed";
      goto error;
    }
  }

  {
    size_t last_broadcast = 0;
    bool writeFailed = false;
    const auto recv = [req](char *buf, size_t len) {
      const int got = httpd_req_recv(req, buf, len);
      if (got == HTTPD_SOCK_ERR_TIMEOUT) {
        return httpbody::RecvOutcome{0, true};
      }
      return httpbody::RecvOutcome{got, false};
    };
    const auto onChunk = [&](char *chunk, size_t len) {
      if (params->uploadType == OTAUploadType::FIRMWARE) {
        if (esp_ota_write(params->state.handle, chunk, len) != ESP_OK) {
          writeFailed = true;
          return false;
        }
      } else {
        if (esp_partition_write(params->state.littlefsPartition,
                                params->state.writtenBytes, chunk, len) != ESP_OK) {
          writeFailed = true;
          return false;
        }
      }
      params->state.writtenBytes += len;
      const bool finished = params->state.writtenBytes >= params->contentLength;
      if ((params->state.writtenBytes - last_broadcast) >=
              std::max(params->contentLength / 20, (size_t)1) ||
          finished) {
        instance->broadcastOTAStatus(params->state);
        last_broadcast = params->state.writtenBytes;
      }
      return true;
    };
    const auto nowMs = []() -> uint64_t {
      return static_cast<uint64_t>(esp_timer_get_time() / 1000);
    };
    const httpbody::ReadResult received = httpbody::streamFixedLength(
        params->contentLength, buffer_size, buffer, recv, onChunk, nowMs,
        kOtaReadPolicy);
    if (received.error != httpbody::ReadError::None) {
      switch (received.error) {
        case httpbody::ReadError::Timeout:
        case httpbody::ReadError::Deadline:
          ESP_LOGW(TAG, "OTA receive timed out after %zu/%zu bytes (%u timeouts)",
                   received.bytesRead, params->contentLength, received.timeouts);
          params->state.error = "Receive timeout";
          break;
        case httpbody::ReadError::EarlyClose:
          params->state.error = "Received empty payload, aborting";
          break;
        case httpbody::ReadError::RecvFailed:
        default:
          params->state.error = writeFailed ? "Write error" : "Receive error";
          break;
      }
      goto error;
    }
  }

  if (params->uploadType == OTAUploadType::FIRMWARE) {
    if (esp_ota_end(params->state.handle) != ESP_OK || esp_ota_set_boot_partition(params->state.updatePartition) != ESP_OK) {
        params->state.error = "End/SetBoot failed";
        goto error;
    }
  } else if (params->uploadType == OTAUploadType::LITTLEFS) {
    if(!LittleFS.begin()) {
      ESP_LOGE(TAG, "Failed to remount LittleFS after OTA");
      params->state.error = "LittleFS remount failed after OTA";
      goto error;
    }
    if (fsMaintenance) {
      instance->releaseFsMaintenance();
      fsMaintenance = false;
    }
  }

  {
    params->state.inProgress = false;
    instance->broadcastOTAStatus(params->state);
    instance->m_otaInProgress = false;
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"success\":true,\"message\":\"Update Complete\"}");
    httpd_req_async_handler_complete(req);

    // Reported here, before the reboot: this task runs an HTTPS client, an
    // mbedTLS session and esp_ota_write, and it is the one transient task whose
    // failure mode is a board that no longer boots.
    memdiag::reportOwnStackMark("ota_task");

    if (buffer) free(buffer);
    delete params;

    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    vTaskDelete(NULL);
    return;
  }

error:
  params->state.inProgress = false;
  if (littlefsUnmounted) {
    // The web partition was erased before this failure. Try to mount it again
    // so the HTTP server serves the filesystem (even if empty) instead of
    // leaving it unmounted until reboot. A partial image is usually not
    // mountable, so fall back to formatting an empty filesystem that /ota/file
    // can refill; either way report the resulting state truthfully.
    bool formatted = false;
    bool remounted = LittleFS.begin();
    if (!remounted) {
      remounted = LittleFS.begin(/*formatOnFail=*/true);
      formatted = remounted;
    }
    if (remounted) {
      ESP_LOGW(TAG, "LittleFS remounted after OTA failure%s",
               formatted ? " (partition formatted empty)" : "; web assets may be incomplete");
      if (params->state.error == "LittleFS remount failed after OTA") {
        params->state.error = formatted
            ? "LittleFS remounted empty after formatting (web assets missing)"
            : "LittleFS remounted after OTA (web assets may be incomplete)";
      } else if (params->state.error.find("LittleFS remounted") == std::string::npos) {
        params->state.error += formatted
            ? "; LittleFS remounted empty after formatting (web assets missing)"
            : "; LittleFS remounted (web assets may be incomplete)";
      }
    } else {
      ESP_LOGE(TAG, "LittleFS remount failed after OTA failure; web UI unavailable until a web image is pushed");
      if (params->state.error.find("remount failed") == std::string::npos) {
        params->state.error += "; LittleFS remount failed";
      }
    }
  }
  if (fsMaintenance) {
    instance->releaseFsMaintenance();
    fsMaintenance = false;
  }
  instance->broadcastOTAStatus(params->state);
  if (params->state.handle) esp_ota_abort(params->state.handle);
  if (buffer) free(buffer);
  // Cleared before answering, so the next upload cannot see a stale 409 once the
  // failed request's response has been received.
  instance->m_otaInProgress = false;

  httpd_resp_set_status(req, "500 Internal Server Error");
  JsonBuilder errJson = JsonBuilder::object();
  errJson.addBool("success", false);
  errJson.addString("error", params->state.error.c_str());
  (void)sendJsonGuard(req, errJson.extractGuard());
  httpd_req_async_handler_complete(req);
  memdiag::reportOwnStackMark("ota_task");
  WebServerManager::queueResumeOtaTasks(instance);
  delete params;
  vTaskDelete(NULL);
}

std::string WebServerManager::getOTAInfo() {
  JsonBuilder status = JsonBuilder::object();
  status.addString("type", "ota_info");
  
  status.addString("current_version",
                          esp_app_get_description()->version);

  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_partition_t *next_update = esp_ota_get_next_update_partition(NULL);
  if (running)
    status.addString("running_partition", running->label);
  if (next_update)
    status.addString("next_update_partition",
                            next_update->label);
  return status.toStringUnformatted();
}

void WebServerManager::broadcastOTAStatus(const OTAState& state) {
  if (!hasWsAudience()) {
    return;
  }
  JsonBuilder status = JsonBuilder::object();
  status.addString("type", "ota_status");
  if (!state.error.empty()) {
    status.addString("error", state.error.c_str());
  }
  status.addBool("in_progress", state.inProgress);
  status.addNumber("bytes_written", state.writtenBytes);
  status.addString("upload_type", (state.currentUploadType == OTAUploadType::LITTLEFS) ? "littlefs" : "firmware");

  if (state.inProgress && state.totalBytes > 0) {
    status.addNumber("progress_percent", (float)state.writtenBytes / state.totalBytes * 100.0f);
    status.addNumber("total_bytes", state.totalBytes);
  }
  
  std::string otaStatus = status.toStringUnformatted();
  broadcastWs(std::move(otaStatus), HTTPD_WS_TYPE_TEXT);
}

// ============================================================================
// Certificate Handlers
// ============================================================================

esp_err_t WebServerManager::handleCertificateUpload(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if(!instance->basicAuth(req)){
    return sendAuthFailure(req);
  }
  if (!instance) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }
  
  char query[256], type_param[8];
  if(httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
      (httpd_query_key_value(query, "type", type_param, sizeof(type_param)) != ESP_OK )) {
    return sendJsonError(req, "Missing 'type' parameter", "400 Bad Request");
  }
  
  char* end = nullptr;
  long type_int = strtol(type_param, &end, 10);
  if (end == type_param || *end != '\0' || type_int < 0 || type_int >= static_cast<long>(espConfig::CertType::MAX)) {
    return sendJsonError(req, "Invalid 'type' parameter", "400 Bad Request");
  }
  const espConfig::CertType type = static_cast<espConfig::CertType>(type_int);
  
  const size_t content_len = req->content_len;
  if (content_len == 0 || content_len > 8192) {
    return sendJsonError(req, "Invalid bundle content length", "400 Bad Request");
  }

  std::string certBuf;
  certBuf.reserve(content_len + 1);
  char buffer[1024];
  size_t remaining = content_len;

  while (remaining > 0) {
    size_t chunk_size = std::min(remaining, sizeof(buffer) - 1);
    int received = httpd_req_recv(req, buffer, chunk_size);
    if (received <= 0) {
      return sendJsonError(req, "Failed to receive bundle data", "400 Bad Request");
    }
    buffer[received] = '\0';
    certBuf.append(buffer, received);
    remaining -= received;
  }

  bool success = instance->m_configManager.saveCertificate(type, certBuf);

  if (success) {
    JsonBuilder response = JsonBuilder::object();
    response.addBool("success", true);
    response.addString("message", "Certificate saved successfully!");
    response.addNumber("size", content_len);
    (void)sendJsonGuard(req, response.extractGuard());
    return ESP_OK;
  }

  return sendJsonError(req, "Failed to save certificate", HTTPD_500);
}

esp_err_t WebServerManager::handleCertificateStatus(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if(!instance->basicAuth(req)){
    return sendAuthFailure(req);
  }
  if (!instance) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }

  JsonBuilder response = JsonBuilder::object();
  response.withObject("data", [&](JsonBuilder& certificates) {
    std::vector<CertificateStatus> status = instance->m_configManager.getCertificatesStatus();
    for (auto cert : status) {
      JsonBuilder certInfo = JsonBuilder::object();
      bool isPrivateKey = (cert.type == espConfig::CertType::MQTT_PRIVATE_KEY || cert.type == espConfig::CertType::HTTPS_PRIVATE_KEY);
      bool isCA = (cert.type == espConfig::CertType::MQTT_CA || cert.type == espConfig::CertType::HTTPS_CA_CERT);

      if (!isPrivateKey) {
        if (!cert.issuer.empty()) certInfo.addString("issuer", cert.issuer.c_str());
        if (!cert.subject.empty()) certInfo.addString("subject", cert.subject.c_str());
        if (!cert.serial.empty()) certInfo.addString("serial", cert.serial.c_str());
        if (!cert.fingerprint.empty()) certInfo.addString("fingerprint", cert.fingerprint.c_str());
        if (!cert.expiration.from.empty() && !cert.expiration.to.empty()) {
          certInfo.withObject("expiration", [&](JsonBuilder& exp) {
            exp.addString("from", cert.expiration.from.c_str());
            exp.addString("to", cert.expiration.to.c_str());
          });
        }
        if(!isCA){
          certInfo.addBool("keyMatchesCert", cert.keyMatchesCert);
        }
      } else {
        certInfo.addBool("exists", true);
        certInfo.addString("keyType", cert.keyType.c_str());
      }
      certificates.addItem(std::to_string(static_cast<uint8_t>(cert.type)).c_str(), std::move(certInfo).release());
    }
  });
  response.addBool("success", true);

  (void)sendJsonGuard(req, response.extractGuard());
  return ESP_OK;
}


esp_err_t WebServerManager::handleCertificateDelete(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if(!instance->basicAuth(req)){
    return sendAuthFailure(req);
  }
  if (!instance) {
    httpd_resp_send_500(req);
    return ESP_FAIL;
  }
  
  char query[256], type_param[8];
  if(httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
      (httpd_query_key_value(query, "type", type_param, sizeof(type_param)) != ESP_OK )) {
    return sendJsonError(req, "Missing 'type' parameter", "400 Bad Request");
  }
  
  char* end = nullptr;
  long type_int = strtol(type_param, &end, 10);
  if (end == type_param || *end != '\0' || type_int < 0 || type_int >= static_cast<long>(espConfig::CertType::MAX)) {
    return sendJsonError(req, "Invalid 'type' parameter", "400 Bad Request");
  }
  const espConfig::CertType type = static_cast<espConfig::CertType>(type_int);

  bool success = instance->m_configManager.deleteCertificate(type);

  if (success) {
    JsonBuilder response = JsonBuilder::object();
    response.addBool("success", true);
    response.addString("message", "Certificate deleted");
    (void)sendJsonGuard(req, response.extractGuard());
    return ESP_OK;
  }

  return sendJsonError(req, "Failed to delete certificate", HTTPD_500);
}

// ============================================================================
// EQIVA lock endpoints
// ============================================================================
//
// Bench and diagnostic surface for the EQIVA path: registration, actuation and
// the stage timings of the most recent session. They never report key material,
// only which lock is registered and what it last told us.

namespace {

JsonGuard parseJsonBody(httpd_req_t *req, const char *&errorOut, const char *&statusOut) {
  constexpr size_t kMaxBody = 1024;
  errorOut = nullptr;
  statusOut = "400 Bad Request";
  if (req->content_len == 0) {
    errorOut = "Empty request body";
    return JsonGuard(nullptr);
  }
  std::vector<char> content(kMaxBody, 0);
  // Buffer holds kMaxBody bytes including the NUL terminator.
  const HttpBodyReadOutcome body = readHttpBody(req, content, kMaxBody - 1);
  if (body.error != httpbody::ReadError::None) {
    errorOut = body.message;
    statusOut = body.status;
    return JsonGuard(nullptr);
  }
  JsonGuard parsed(cJSON_Parse(content.data()));
  if (!parsed) {
    errorOut = "Invalid JSON";
  }
  return parsed;
}

const char *jsonStringField(const cJSON *root, const char *key) {
  const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
  if (item == nullptr || !cJSON_IsString(item) || item->valuestring == nullptr) {
    return nullptr;
  }
  return item->valuestring;
}

esp_err_t sendQueued(httpd_req_t *req, bool queued, const char *what, uint32_t requestSeq = 0, uint32_t bootId = 0) {
  JsonBuilder response = JsonBuilder::object();
  response.addBool("success", queued);
  response.addBool("queued", queued);
  response.addString("message", queued ? "Queued for the BLE worker" : what);
  if (requestSeq) {
    response.addNumber("requestSeq", requestSeq);
    response.addNumber("bootId", bootId);
  }
  return sendJsonGuard(req, response.extractGuard());
}

}  // namespace

esp_err_t WebServerManager::handleEqivaStatus(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance->basicAuth(req)) {
    return sendAuthFailure(req);
  }
  if (!instance->m_eqivaController) {
    return sendJsonError(req, "EQIVA controller is not running", "503 Service Unavailable");
  }
  // Stream the full status directly into HTTP chunks from a 512-byte stack
  // buffer. No cJSON tree or printed std::string exists on the heap, so the
  // classic board's tiny default heap has room for concurrent Wi-Fi TX buffers
  // and the response is no longer a transient heap spike.
  const EqivaController::Snapshot snap = instance->m_eqivaController->snapshot();
  const bool viaSetupAp = requestCameOverSetupAp(req);
  const IPAddress ip = WiFi.localIP();
  char lan[16];
  snprintf(lan, sizeof lan, "%u.%u.%u.%u", static_cast<unsigned>(ip[0]),
           static_cast<unsigned>(ip[1]), static_cast<unsigned>(ip[2]),
           static_cast<unsigned>(ip[3]));

  httpd_resp_set_type(req, "application/json");
  ChunkJsonWriter out(req);
  out.beginRoot();
  out.fieldBool("registered", snap.registered);
  if (strcmp(lan, "0.0.0.0") != 0) {
    char boardUrl[24];
    snprintf(boardUrl, sizeof boardUrl, "http://%s/", lan);
    out.fieldString("boardUrl", boardUrl);
  }
  out.fieldBool("viaSetupAp", viaSetupAp);
  out.fieldBool("credentialConfirmed", snap.credentialConfirmed);
  out.fieldBool("pendingPairing", snap.pendingPairing);
  out.fieldBool("pairingInProgress", snap.pairingInProgress);
  out.fieldBool("credentialSuspect", snap.credentialSuspect);
  out.fieldBool("calibrationNeeded", snap.calibrationNeeded);
  out.fieldString("calibrationReason", snap.calibrationReason.c_str());
  out.fieldUInt("calibrationUnknownReads", static_cast<unsigned long>(snap.calibrationUnknownReads));
  out.fieldBool("linkUp", snap.linkUp);
  if (snap.registered) {
    char address[18];
    snprintf(address, sizeof address, "%02x:%02x:%02x:%02x:%02x:%02x",
             static_cast<unsigned>(snap.address[0]), static_cast<unsigned>(snap.address[1]),
             static_cast<unsigned>(snap.address[2]), static_cast<unsigned>(snap.address[3]),
             static_cast<unsigned>(snap.address[4]), static_cast<unsigned>(snap.address[5]));
    out.fieldString("address", address);
    out.fieldUInt("userId", static_cast<unsigned long>(snap.userId));
  }
  out.fieldInt("verifiedState", static_cast<long>(snap.verifiedState));
  out.fieldBool("inMotion", snap.inMotion);
  out.fieldUInt("requestSeq", static_cast<unsigned long>(snap.requestSeq));
  out.fieldUInt("bootId", static_cast<unsigned long>(instance->m_eqivaController->bootId()));
  const esp_reset_reason_t why = esp_reset_reason();
  out.fieldString("resetReason", resetReasonName(why));
  out.fieldBool("resetUnexpected", resetReasonUnexpected(why));
  out.fieldUInt("lastFinishedRequest", static_cast<unsigned long>(snap.lastFinishedRequest));
  out.fieldString("lastRequestVerdict", snap.lastRequestVerdict);
  if (snap.requestedTarget >= 0) {
    out.fieldInt("requestedTarget", static_cast<long>(snap.requestedTarget));
  }
  if (snap.verifiedAgeMs != UINT32_MAX) {
    out.fieldUInt("verifiedAgeMs", static_cast<unsigned long>(snap.verifiedAgeMs));
  }
  out.fieldUInt("pollIntervalSec", static_cast<unsigned long>(snap.pollIntervalSec));
  wifi_ps_type_t wifiPs = WIFI_PS_NONE;
  if (esp_wifi_get_ps(&wifiPs) == ESP_OK) {
    out.fieldInt("wifiPs", static_cast<long>(wifiPs));
  }
  out.fieldInt("wifiTxPower", static_cast<long>(WiFi.getTxPower()));
  out.fieldBool("autoActuation", snap.autoActuation);
  out.fieldBool("persistentLink", snap.persistentLink);
  out.fieldString("cccdMode",
                  eqiva::ble::cccdModeName(static_cast<eqiva::ble::CccdMode>(snap.cccdMode)));
  out.fieldBool("bleHostUp", snap.bleHostUp);
  out.fieldUInt("jobQueueBacklog", static_cast<unsigned long>(snap.jobQueueBacklog));
  out.fieldUInt("wsClients",
                static_cast<unsigned long>(instance->m_wsClientsCount.load(std::memory_order_relaxed)));
  out.fieldUInt("wsClientsRemoved",
                static_cast<unsigned long>(instance->m_wsClientsRemoved.load(std::memory_order_relaxed)));
  out.fieldUInt("lastJobAgeMs", static_cast<unsigned long>(snap.lastJobAgeMs));
  if (snap.followUpInMs != 0) {
    out.fieldUInt("followUpInMs", static_cast<unsigned long>(snap.followUpInMs));
    out.fieldBool("followUpDecides", snap.followUpDecides);
  }

  out.beginObject("lastJob");
  out.fieldInt("trigger", static_cast<long>(snap.lastTrigger));
  out.fieldString("stage", eqiva::stageName(static_cast<eqiva::Stage>(snap.lastStage)));
  out.fieldString("error", eqiva::errorName(static_cast<eqiva::ErrorCode>(snap.lastError)));
  out.fieldInt("lockStatus", static_cast<long>(snap.lastLockStatus));
  if (!snap.lastStatusRaw.empty()) {
    out.fieldString("statusRaw", snap.lastStatusRaw.c_str());
  }
  out.fieldBool("commandSent", snap.lastCommandSent);
  out.fieldBool("writeSkipped", snap.lastWriteSkipped);
  out.fieldBool("motionSeen", snap.lastMotionSeen);
  out.beginObject("timingsMs");
  out.fieldUInt("total", static_cast<unsigned long>(snap.timings.totalMs));
  out.fieldUInt("scan", static_cast<unsigned long>(snap.timings.scanMs));
  out.fieldUInt("connect", static_cast<unsigned long>(snap.timings.connectMs));
  out.fieldUInt("discover", static_cast<unsigned long>(snap.timings.discoverMs));
  out.fieldUInt("subscribe", static_cast<unsigned long>(snap.timings.subscribeMs));
  out.fieldUInt("sessionInit", static_cast<unsigned long>(snap.timings.initMs));
  out.fieldUInt("action", static_cast<unsigned long>(snap.timings.actionMs));
  out.fieldUInt("close", static_cast<unsigned long>(snap.timings.closeMs));
  out.endObject();
  out.fieldUInt("notifyFragments", static_cast<unsigned long>(snap.timings.notifyFragments));
  if (snap.timings.rssi != eqiva::ble::Timings::kRssiUnknown) {
    out.fieldInt("bleRssi", static_cast<long>(snap.timings.rssi));
  }
  if (snap.timings.wifiRssi != eqiva::ble::Timings::kRssiUnknown) {
    out.fieldInt("wifiRssi", static_cast<long>(snap.timings.wifiRssi));
  }
  out.endObject();

  out.beginObject("counters");
  out.fieldUInt("jobsRun", static_cast<unsigned long>(snap.jobsRun));
  out.fieldUInt("jobsFailed", static_cast<unsigned long>(snap.jobsFailed));
  out.fieldUInt("jobsDropped", static_cast<unsigned long>(snap.jobsDropped));
  out.fieldUInt("commandsSent", static_cast<unsigned long>(snap.commandsSent));
  out.fieldUInt("writesSkipped", static_cast<unsigned long>(snap.writesSkipped));
  out.endObject();

  out.beginObject("memory");
  out.fieldUInt("internalFree", static_cast<unsigned long>(snap.heapInternalFree));
  out.fieldUInt("internalLargestBlock", static_cast<unsigned long>(snap.heapInternalLargest));
  out.fieldUInt("internalLowWater", static_cast<unsigned long>(snap.heapInternalLowWater));
  out.fieldUInt("workerStackFreeBytes", static_cast<unsigned long>(snap.workerStackFreeBytes));
  const memdiag::Heap heap = memdiag::heap();
  out.fieldUInt("internalTotal", static_cast<unsigned long>(heap.internalTotal));
  out.fieldUInt("psramFree", static_cast<unsigned long>(heap.psramFree));
  out.fieldUInt("psramLargestBlock", static_cast<unsigned long>(heap.psramLargest));
  memdiag::TaskStack marks[memdiag::kMaxTasks];
  const size_t marksCount = memdiag::stacks(marks, memdiag::kMaxTasks);
  out.fieldUInt("taskStacksReported", static_cast<unsigned long>(marksCount));
  out.beginArray("taskStacks");
  for (size_t i = 0; i < marksCount && out.ok(); ++i) {
    out.elementObject();
    out.fieldString("name", marks[i].name);
    out.fieldUInt("freeBytes", static_cast<unsigned long>(marks[i].freeBytes));
    out.endObject();
  }
  out.endArray();
  if (marksCount > 0 && marks[0].freeBytes < memdiag::kStackWarnBytes) {
    ESP_LOGW(TAG, "task %s has %lu B of stack left, under the %lu B floor: the next deeper call "
                  "path corrupts memory rather than failing",
             marks[0].name, static_cast<unsigned long>(marks[0].freeBytes),
             static_cast<unsigned long>(memdiag::kStackWarnBytes));
  }
  out.endObject();

  out.fieldBool("success", true);
  out.endObject();
  return out.finish();
}

esp_err_t WebServerManager::handleEqivaAction(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance->basicAuth(req)) {
    return sendAuthFailure(req);
  }
  if (!instance->m_eqivaController) {
    return sendJsonError(req, "EQIVA controller is not running", "503 Service Unavailable");
  }

  const char *parseError = nullptr;
  const char *parseStatus = "400 Bad Request";
  JsonGuard body = parseJsonBody(req, parseError, parseStatus);
  if (!body) {
    return sendJsonError(req, parseError, parseStatus);
  }
  const char *action = jsonStringField(body.get(), "action");
  if (action == nullptr) {
    return sendJsonError(req, "Missing 'action': expected lock, unlock or status");
  }

  bool queued = false;
  uint32_t requestSeq = 0;
  if (strcmp(action, "status") == 0) {
    queued = instance->m_eqivaController->enqueueStatus();
  } else if (strcmp(action, "lock") == 0) {
    queued = instance->m_eqivaController->enqueueReconcile(LockManager::LOCKED, LockManager::HTTP, &requestSeq);
  } else if (strcmp(action, "unlock") == 0) {
    queued = instance->m_eqivaController->enqueueReconcile(LockManager::UNLOCKED, LockManager::HTTP, &requestSeq);
  } else {
    return sendJsonError(req, "Unknown action");
  }
  if (!queued) httpd_resp_set_status(req, "503 Service Unavailable");
  return sendQueued(req, queued, "BLE worker unavailable or queue full", requestSeq, instance->m_eqivaController->bootId());
}

esp_err_t WebServerManager::handleEqivaPair(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance->basicAuth(req)) {
    return sendAuthFailure(req);
  }
  if (!instance->m_eqivaController) {
    return sendJsonError(req, "EQIVA controller is not running", "503 Service Unavailable");
  }
  const char *parseError = nullptr;
  const char *parseStatus = "400 Bad Request";
  JsonGuard body = parseJsonBody(req, parseError, parseStatus);
  if (!body) {
    return sendJsonError(req, parseError, parseStatus);
  }
  const char *card = jsonStringField(body.get(), "card");
  if (card == nullptr) {
    return sendJsonError(req, "Missing 'card': the Key Card QR payload or card key");
  }
  // Same parser the worker uses, run here so a mis-read QR gets its actual
  // reason instead of "Key Card rejected or worker queue full", which tells a
  // phone nothing. The worker re-checks; this is only a better answer.
  const eqiva::KeyCardParseResult parsed = eqiva::parseKeyCard(card);
  if (!parsed.ok) {
    return sendJsonError(req, parsed.error.empty() ? "The code is not a Key Card payload" : parsed.error.c_str());
  }
  if (!parsed.card.hasCardKey) {
    return sendJsonError(req, "No card key found in that code");
  }
  if (!parsed.card.hasAddress) {
    return sendJsonError(req,
                         "That code carries a card key but no lock address; pairing on it could register the wrong door");
  }
  const char *name = jsonStringField(body.get(), "name");
  const std::string user = name != nullptr ? name : "ESP_HOMEKIT";
  const cJSON *confirm = cJSON_GetObjectItemCaseSensitive(body.get(), "confirm");
  if (confirm != nullptr && !cJSON_IsBool(confirm)) {
    return sendJsonError(req, "'confirm' must be a boolean");
  }
  const bool confirmed = cJSON_IsTrue(confirm);

  ESP_LOGI(TAG, "Registration requested for card ending %.4s", card + (strlen(card) > 4 ? strlen(card) - 4 : 0));
  switch (instance->m_eqivaController->enqueuePair(card, user, confirmed)) {
    case EqivaController::PairEnqueueResult::Queued:
      return sendQueued(req, true, "Key Card rejected or worker queue full");
    case EqivaController::PairEnqueueResult::Busy:
      return sendJsonError(req,
                           "A pairing or forget is already queued or in progress; wait for it to finish before pairing again",
                           "409 Conflict");
    case EqivaController::PairEnqueueResult::NeedsConfirmation:
      return sendJsonError(req,
                           "That lock address already has a stored credential; pass \"confirm\":true to register again and take another user slot",
                           "409 Conflict");
    case EqivaController::PairEnqueueResult::QueueFull:
      return sendQueued(req, false, "Key Card rejected or worker queue full");
    case EqivaController::PairEnqueueResult::Rejected:
    default:
      return sendJsonError(req, "Key Card rejected");
  }
}

esp_err_t WebServerManager::handleEqivaSettings(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance->basicAuth(req)) {
    return sendAuthFailure(req);
  }
  if (!instance->m_eqivaController) {
    return sendJsonError(req, "EQIVA controller is not running", "503 Service Unavailable");
  }

  const char *parseError = nullptr;
  const char *parseStatus = "400 Bad Request";
  JsonGuard body = parseJsonBody(req, parseError, parseStatus);
  if (!body) {
    return sendJsonError(req, parseError, parseStatus);
  }

  bool changed = false;
  const cJSON *interval = cJSON_GetObjectItemCaseSensitive(body.get(), "pollIntervalSec");
  if (interval != nullptr && cJSON_IsNumber(interval)) {
    // Stored in a uint16_t and multiplied by 1000 in the worker's wait, so a value
    // outside the range would either wrap into a small interval or overflow the
    // period. 0 is a real answer, not an absent one: it means read the lock only
    // when someone asks.
    constexpr double kPollIntervalMax = 65535.0;
    const double wanted = interval->valuedouble;
    if (wanted < 0 || wanted > kPollIntervalMax || wanted != static_cast<double>(static_cast<long>(wanted))) {
      return sendJsonError(req, "pollIntervalSec must be a whole number of seconds from 0 to 65535");
    }
    instance->m_eqivaController->setPollInterval(static_cast<uint16_t>(wanted));
    changed = true;
  }
  const cJSON *persistent = cJSON_GetObjectItemCaseSensitive(body.get(), "persistentLink");
  if (persistent != nullptr && cJSON_IsBool(persistent)) {
    // Persisted opt-in setting: faster repeated sessions, at the cost of lock
    // battery drain and blocking the phone app / other central connections.
    instance->m_eqivaController->setPersistentConnection(cJSON_IsTrue(persistent));
    changed = true;
  }
  const cJSON *cccd = cJSON_GetObjectItemCaseSensitive(body.get(), "cccdMode");
  if (cJSON_IsString(cccd)) {
    // Diagnostic-only switch: "write" enables notifications the normal way,
    // "skip" leaves the client config descriptor alone. See eqiva::ble.
    const std::string_view mode = cccd->valuestring;
    if (mode == "write") {
      instance->m_eqivaController->setCccdMode(eqiva::ble::CccdMode::Write);
      changed = true;
    } else if (mode == "skip") {
      instance->m_eqivaController->setCccdMode(eqiva::ble::CccdMode::Skip);
      changed = true;
    } else {
      return sendJsonError(req, "cccdMode must be \"write\" or \"skip\"");
    }
  }
  const cJSON *autoActuation = cJSON_GetObjectItemCaseSensitive(body.get(), "autoActuation");
  if (cJSON_IsBool(autoActuation)) {
    // Safety switch, and deliberately awkward to turn on: it decides whether a
    // target state arriving from the lock layer (boot notification, momentary
    // re-lock timer, NFC option, HomeKit) may move the bolt without anyone
    // asking. Off is the shipped default.
    const bool enable = cJSON_IsTrue(autoActuation);
    if (enable) {
      ESP_LOGW(TAG, "Auto-actuation being ENABLED over HTTP: the board may now lock the door on its own");
    }
    instance->m_eqivaController->setAutoActuation(enable);
    changed = true;
  }
  if (!changed) {
    return sendJsonError(req,
                         "Nothing to change: expected pollIntervalSec, persistentLink, cccdMode or autoActuation");
  }

  const EqivaController::Snapshot after = instance->m_eqivaController->snapshot();
  JsonBuilder response = JsonBuilder::object();
  response.addBool("success", true);
  response.addNumber("pollIntervalSec", instance->m_eqivaController->pollInterval());
  response.addBool("autoActuation", instance->m_eqivaController->autoActuation());
  response.addBool("persistentLink", after.persistentLink);
  response.addString("cccdMode", eqiva::ble::cccdModeName(static_cast<eqiva::ble::CccdMode>(after.cccdMode)));
  (void)sendJsonGuard(req, response.extractGuard());
  return ESP_OK;
}

esp_err_t WebServerManager::handleEqivaForget(httpd_req_t *req) {
  WebServerManager *instance = getInstance(req);
  if (!instance->basicAuth(req)) {
    return sendAuthFailure(req);
  }
  if (!instance->m_eqivaController) {
    return sendJsonError(req, "EQIVA controller is not running", "503 Service Unavailable");
  }

  const char *parseError = nullptr;
  const char *parseStatus = "400 Bad Request";
  JsonGuard body = parseJsonBody(req, parseError, parseStatus);
  if (!body) {
    return sendJsonError(req, parseError, parseStatus);
  }
  const cJSON *confirm = cJSON_GetObjectItemCaseSensitive(body.get(), "confirm");
  if (confirm == nullptr || !cJSON_IsTrue(confirm)) {
    // Erasing the credential un-pairs the door and cannot be undone from this
    // device, so a stray POST or a browser prefetch must not do it.
    return sendJsonError(req, "Pass \"confirm\":true to erase the stored lock credential");
  }

  const bool forgotten = instance->m_eqivaController->forgetLocks();
  JsonBuilder response = JsonBuilder::object();
  response.addBool("success", forgotten);
  response.addBool("registered", instance->m_eqivaController->snapshot().registered);
  (void)sendJsonGuard(req, response.extractGuard());
  return ESP_OK;
}
