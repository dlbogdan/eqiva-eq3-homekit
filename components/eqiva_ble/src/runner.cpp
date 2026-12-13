#include "eqiva_ble/runner.hpp"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <vector>

#include "esp_attr.h"
#include "esp_bt.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "panic_box/PanicBox.h"

#include "eqiva/gap.hpp"
#include "eqiva/key_card.hpp"
#include "eqiva/motion.hpp"
#include "esp_heap_caps.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

namespace eqiva {
namespace ble {
namespace {

constexpr const char *TAG = "EqivaBle";

/**
 * @brief Internal-heap low water below which a session also logs an error.
 *
 * `heap_caps_get_minimum_free_size()` is the all-time minimum since boot, so it is a
 * ratchet: once a session has emptied internal RAM, every later line repeats the same
 * number and says nothing about which session did it. Logging it per session, and
 * loudly below this floor, is what ties a mid-session reboot to the session that ran
 * out of RAM. Measured 2026-12-05: 39828 -> 13620 on a boot that then rebooted itself
 * 3.7 s after its last log line, mid-watch on a commanded bolt.
 */
constexpr uint32_t kInternalHeapFloorBytes = 8192;

/**
 * GATT identifiers in canonical display order, reversed once into NimBLE's
 * least-significant-byte-first layout. A byte-order slip in a 128-bit UUID is
 * invisible until discovery fails, so the order is stated here rather than
 * buried in a literal.
 */
constexpr std::array<uint8_t, 16> kServiceUuid = {0x58, 0xe0, 0x69, 0x00, 0x15, 0xd8, 0x11, 0xe6, 0xb7, 0x37,
                                                  0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b};
constexpr std::array<uint8_t, 16> kWriteUuid = {0x31, 0x41, 0xdd, 0x40, 0x15, 0xdb, 0x11, 0xe6,
                                                0xa2, 0x4b, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b};
constexpr std::array<uint8_t, 16> kNotifyUuid = {0x35, 0x9d, 0x48, 0x20, 0x15, 0xdb, 0x11, 0xe6,
                                                 0x82, 0xbd, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b};

/**
 * Scan at full duty cycle while a session is waiting for the lock: the window
 * equals the interval, so the receiver is never deliberately deaf. This is not a
 * power setting - it only applies for the second or two a scan takes - and it
 * halves the latency floor, because with a half-duty scan the lock's next
 * advertisement can fall in a blind slot.
 */
constexpr uint16_t kScanIntervalUnits = 0x0030;
constexpr uint16_t kScanWindowUnits = 0x0030;
/** Settle time between one scan pass ending and the next starting. */
constexpr uint16_t kScanRetryGapMs = 150;

/**
 * How long a cancelled GAP procedure is given to unwind before the next one is
 * asked for. `ble_gap_conn_cancel()` and `ble_gap_disc_cancel()` are requests: the
 * host clears its "procedure in flight" flag when the controller answers, which is
 * milliseconds later. Measured 2026-12-06 21:42:45: the scan called 1 ms after a
 * cancelled connect was refused with `ble_gap_disc_ext_validate rc=15`
 * (BLE_HS_EBUSY) and the session reported scan/peer-not-found for a lock we never
 * listened for.
 */
constexpr uint16_t kGapSettleMs = 1000;
/** Poll interval while waiting for GAP to report nothing in flight. */
constexpr uint16_t kGapSettlePollMs = 20;
/**
 * Refusals to start a scan that are tolerated inside one scan stage. The budget,
 * not this count, bounds the stage: a refusal costs at most kGapSettleMs of it, so
 * four of them cannot eat the 10 s the stage is meant to spend listening.
 */
constexpr unsigned kScanRefusalMax = 4;

/** A lock fragment is one status byte plus at most 15 payload bytes. */
constexpr size_t kMaxFragment = 32;

ble_uuid_any_t uuid128(const std::array<uint8_t, 16> &displayOrder) {
  ble_uuid_any_t uuid;
  std::array<uint8_t, 16> reversed{};
  for (size_t i = 0; i < displayOrder.size(); ++i) {
    reversed[i] = displayOrder[displayOrder.size() - 1 - i];
  }
  ble_uuid_init_from_buf(&uuid, reversed.data(), reversed.size());
  return uuid;
}

/** NimBLE keeps the six address bytes least significant first. */
ble_addr_t toBleAddr(const Address &address) {
  ble_addr_t out{};
  out.type = BLE_ADDR_PUBLIC;
  for (size_t i = 0; i < address.bytes.size(); ++i) {
    out.val[i] = address.bytes[address.bytes.size() - 1 - i];
  }
  return out;
}

int64_t nowUs() {
  return esp_timer_get_time();
}

uint32_t elapsedMs(int64_t sinceUs) {
  return static_cast<uint32_t>((nowUs() - sinceUs) / 1000);
}

int16_t readWifiRssi() {
  wifi_ap_record_t ap{};
  if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
    return Timings::kRssiUnknown;
  }
  return static_cast<int16_t>(ap.rssi);
}

/**
 * @brief Short label for a NimBLE host error code.
 *
 * This NimBLE copy ships no error-name helper, and a bare number in a bench log
 * is unsearchable, so the codes this runner can actually hit are named here.
 */
const char *hsErrName(int rc) {
  switch (rc) {
    case 0:
      return "ok";
    case BLE_HS_EAGAIN:
      return "try-again";
    case BLE_HS_EALREADY:
      return "already";
    case BLE_HS_EINVAL:
      return "invalid-params";
    case BLE_HS_ENOENT:
      return "not-found";
    case BLE_HS_ENOMEM:
      return "no-memory";
    case BLE_HS_ENOTCONN:
      return "not-connected";
    case BLE_HS_ETIMEOUT:
      return "timeout";
    case BLE_HS_EDONE:
      return "done";
    case BLE_HS_EBUSY:
      return "busy";
    case BLE_HS_EREJECT:
      return "rejected";
    case BLE_HS_ECONTROLLER:
      return "controller";
    default:
      return "host-error";
  }
}

/**
 * @brief Classify a GAP start refusal as retryable or not, in the terms eqiva/gap.hpp
 *        decides over.
 *
 * The classification itself lives in that header and is checked on the host; this is
 * only the mapping from NimBLE's numbers to it, kept here because it needs the host
 * header. Naming each code, rather than testing `rc != 0`, is the point: BLE_HS_EBUSY
 * (a procedure still unwinding) and BLE_HS_EINVAL (we passed nonsense) need different
 * answers, and the one measured failure was the first of those.
 */
GapRefusal gapRefusalFromHs(int rc) {
  switch (rc) {
    case 0:
      return GapRefusal::None;
    case BLE_HS_EBUSY:
      return GapRefusal::Busy;
    case BLE_HS_EALREADY:
      return GapRefusal::Already;
    case BLE_HS_EPREEMPTED:
      return GapRefusal::Preempted;
    case BLE_HS_EAGAIN:
      return GapRefusal::TryAgain;
    case BLE_HS_EINVAL:
      return GapRefusal::InvalidParams;
    case BLE_HS_EDISABLED:
      return GapRefusal::Disabled;
    default:
      return GapRefusal::Other;
  }
}

/**
 * @brief Short label for an ATT/GATT status, as the GATT client reports it.
 *
 * The lock answers GATT operations with 0x100 plus the ATT error code, and the
 * distinction matters a lot here: 0x105 (insufficient authentication) means the
 * attribute is protected, while 0x103 (write not permitted) means it simply
 * does not accept a write. Named, so the bench log can be searched.
 */
const char *attErrName(int status) {
  // GATT completion callbacks report ATT errors as 0x100 + code, while discovery
  // terminators report the bare ATT code, so normalise before naming.
  const int code = status >= 0x100 ? status - 0x100 : status;
  switch (code) {
    case 0:
      return "ok";
    case 0x01:
      return "ATT_INVALID_HANDLE";
    case 0x02:
      return "ATT_READ_NOT_PERMITTED";
    case 0x03:
      return "ATT_WRITE_NOT_PERMITTED";
    case 0x04:
      return "ATT_INVALID_PDU";
    case 0x05:
      return "ATT_INSUFFICIENT_AUTHEN";
    case 0x06:
      return "ATT_REQ_NOT_SUPPORTED";
    case 0x07:
      return "ATT_INVALID_OFFSET";
    case 0x08:
      return "ATT_INSUFFICIENT_AUTHOR";
    case 0x09:
      return "ATT_PREPARE_QUEUE_FULL";
    case 0x0a:
      return "ATT_ATTR_NOT_FOUND";
    case 0x0b:
      return "ATT_ATTR_NOT_LONG";
    case 0x0c:
      return "ATT_INSUFFICIENT_KEY_SIZE";
    case 0x0d:
      return "ATT_INVALID_ATTR_VALUE_LEN";
    case 0x0e:
      return "ATT_UNLIKELY";
    case 0x0f:
      return "ATT_INSUFFICIENT_ENC";
    case 0x10:
      return "ATT_UNSUPPORTED_GROUP";
    case 0x11:
      return "ATT_INSUFFICIENT_RES";
    default:
      return "ATT_unknown";
  }
}

std::string hexDump(const uint8_t *data, size_t len) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(len * 3);
  for (size_t i = 0; i < len; ++i) {
    if (i != 0) {
      out.push_back(' ');
    }
    out.push_back(kHex[data[i] >> 4]);
    out.push_back(kHex[data[i] & 0x0FU]);
  }
  return out;
}

const char *messageName(uint8_t id) {
  switch (id) {
    case msg::kAnswerWithSecurity:
      return "ANSWER_WITH_SECURITY";
    case msg::kAnswerWithoutSecurity:
      return "ANSWER_WITHOUT_SECURITY";
    case msg::kCloseConnection:
      return "CLOSE_CONNECTION";
    case msg::kCommand:
      return "COMMAND";
    case msg::kConnectionInfo:
      return "CONNECTION_INFO";
    case msg::kConnectionRequest:
      return "CONNECTION_REQUEST";
    case msg::kFragmentAck:
      return "FRAGMENT_ACK";
    case msg::kMountOptionsSet:
      return "MOUNT_OPTIONS_SET";
    case msg::kPairingRequest:
      return "PAIRING_REQUEST";
    case msg::kStatusChangedNotification:
      return "STATUS_CHANGED";
    case msg::kStatusInfo:
      return "STATUS_INFO";
    case msg::kStatusRequest:
      return "STATUS_REQUEST";
    case msg::kUserInfo:
      return "USER_INFO";
    case msg::kUserNameSet:
      return "USER_NAME_SET";
    default:
      return "UNKNOWN_MESSAGE";
  }
}

// "Is this report a resting position or motion?" lives in eqiva/motion.hpp, so
// the session, the controller and the HomeKit characteristic all answer it the
// same way.

}  // namespace

const char *actionName(Action action) {
  switch (action) {
    case Action::Status:
      return "status";
    case Action::Lock:
      return "lock";
    case Action::Unlock:
      return "unlock";
    case Action::Pair:
      return "pair";
    default:
      return "unknown";
  }
}

const char *cccdModeName(CccdMode mode) {
  switch (mode) {
    case CccdMode::Skip:
      return "skip";
    case CccdMode::Write:
    default:
      return "write";
  }
}

/**
 * @brief Short label for an HCI/GAP disconnect reason.
 *
 * The reason is what distinguishes "the lock hung up because of what we just
 * wrote" from "the link timed out", and the interesting ones here are host-level
 * codes (0x200 + HCI error), not the plain 0x13 a peer normally sends.
 */
const char *disconnectReasonName(int reason) {
  switch (reason) {
    case 0x0013:  // BLE_ERR_REM_USER_CONN_TERM
      return "remote terminated";
    case 0x0014:  // BLE_ERR_RD_CONN_TERM_RESRCS
      return "remote terminated, resources";
    case 0x0015:  // BLE_ERR_RD_CONN_TERM_PWROFF
      return "remote terminated, power off";
    case 0x0016:  // BLE_ERR_CONN_TERM_LOCAL
      return "local terminated";
    case 0x0008:  // BLE_ERR_CONN_SPVN_TMO
      return "supervision timeout";
    case 0x0200:  // BLE_HS_HCI_ERR(BLE_ERR_SUCCESS)
      return "unspecified";
    case 0x020a:  // BLE_ERR_CONN_LIMIT
      return "connection limit";
    case 0x020c:  // BLE_ERR_CMD_DISALLOWED
      return "command disallowed";
    case 0x020d:  // BLE_ERR_CONN_REJ_RESOURCES
      return "rejected, resources";
    case 0x020e:  // BLE_ERR_CONN_REJ_SECURITY
      return "rejected for security reasons";
    case 0x0216:  // BLE_ERR_CONN_TERM_LOCAL
      return "terminated locally";
    default:
      return "other reason";
  }
}

/**
 * @brief One lock session, driven synchronously from the caller's task.
 *
 * NimBLE callbacks run on the host task and do two things only: record link
 * transitions, and copy received characteristic values into a queue. Protocol
 * state advances exclusively on the calling task, so the Session needs no lock
 * and a notification from a previous connection cannot reach it.
 */
class Runner::Impl {
public:
  Impl() {
    m_jobMutex = xSemaphoreCreateMutex();
    m_linkSem = xSemaphoreCreateBinary();
    m_gattSem = xSemaphoreCreateBinary();
    m_rx = xQueueCreate(24, sizeof(Received));
    if (!m_jobMutex || !m_linkSem || !m_gattSem || !m_rx) {
      ESP_LOGE(TAG, "runner primitives allocation failed");
    }
  }

  Result run(const Address &address, Action action, const Credentials &credentials, const Budget &budget,
             const AesKey *cardKey, std::string_view userName, const AesKey *newUserKey) {
    Result result;
    if (!Runner::hostStarted()) {
      result.stage = Stage::Radio;
      result.error = ErrorCode::RadioUnavailable;
      return result;
    }
    if (xSemaphoreTake(m_jobMutex, portMAX_DELAY) != pdTRUE) {
      result.stage = Stage::Local;
      result.error = ErrorCode::LocalAbort;
      return result;
    }

    beginJob();
    panicbox_set_phase(PANICBOX_PHASE_START);
    result.timings.wifiRssi = readWifiRssi();
    const int64_t jobStart = nowUs();
    Stage failure = Stage::None;

    do {
      if (!m_persistent || !linkUp()) {
        // Try connecting straight away before scanning anything. The address is
        // already known from the credential, and a scan is pure cost here:
        // measured 0.008-7.0 s of the 4.7-13.5 s a session takes, with the wide
        // spread because the lock stops advertising for a while after every
        // connection. If the direct attempt takes, the whole stage disappears.
        int64_t stageStart = nowUs();
        panicbox_set_phase(PANICBOX_PHASE_CONNECT);
        bool connected = connectPeer(address, budget, budget.connectFastMs);
        if (connected) {
          result.timings.connectMs = elapsedMs(stageStart);
          ESP_LOGI(TAG, "connected without scanning (%" PRIu32 " ms)", result.timings.connectMs);
        } else {
          stageStart = nowUs();
          panicbox_set_phase(PANICBOX_PHASE_SCAN);
          const ScanOutcome found = scanPeer(address, budget);
          // Recorded whether or not it worked: a scan/peer-not-found row with
          // scan=0 is useless in the timing tables, and the scan is exactly the
          // stage that explains a long failed session.
          result.timings.scanMs = elapsedMs(stageStart);
          if (found != ScanOutcome::Found) {
            failure = Stage::Scan;
            // Three outcomes, two sentences. `scan/peer-not-found` now always
            // means the radio listened for the budget and the lock said nothing;
            // a scan GAP refused is `scan/radio-unavailable`, which is our
            // problem, not the lock's absence.
            result.error = scanError(found);
            break;
          }

          stageStart = nowUs();
          panicbox_set_phase(PANICBOX_PHASE_LINK);
          if (!connectPeer(address, budget, budget.connectMs)) {
            failure = Stage::Connect;
            result.error = m_connectStatus == BLE_HS_ETIMEOUT ? ErrorCode::Timeout : ErrorCode::ConnectFailed;
            break;
          }
          result.timings.connectMs = elapsedMs(stageStart);
        }

        stageStart = nowUs();
        panicbox_set_phase(PANICBOX_PHASE_DISCOVER);
        if (!discoverService(budget)) {
          failure = Stage::Discover;
          result.error = m_discoverError;
          break;
        }
        result.timings.discoverMs = elapsedMs(stageStart);

        stageStart = nowUs();
        panicbox_set_phase(PANICBOX_PHASE_SUBSCRIBE);
        if (!subscribe(budget)) {
          failure = Stage::Subscribe;
          result.error = m_subscribeError;
          break;
        }
        result.timings.subscribeMs = elapsedMs(stageStart);
      }

      int8_t rssi = 0;
      if (m_connHandle != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_rssi(m_connHandle, &rssi) == 0) {
        result.timings.rssi = rssi;
      }

      Session session(credentials);
      Deframer deframer;
      m_session = &session;
      m_deframer = &deframer;
      m_positionCounts.fill(0);
      m_lastPosition = LockStatus::Unknown;
      m_positionSeen = false;
      panicbox_set_phase(PANICBOX_PHASE_ACTION);
      failure = drive(action, credentials, budget, cardKey, userName, newUserKey, result);
      m_session = nullptr;
      m_deframer = nullptr;
    } while (false);

    panicbox_set_phase(PANICBOX_PHASE_CLOSE);
    result.timings.closeMs = teardown(budget);
    result.timings.totalMs = elapsedMs(jobStart);
    result.timings.notifyFragments = m_notifyFragments;

    // The status as the lock wrote it: three bytes, of which one nibble becomes `lock=`
    // in the summary below. When that word says UNKNOWN these bytes are the difference
    // between "this lock does not know where its bolt is" and "this parser has not named
    // the value it used", and that difference decides whether a mechanically turned bolt
    // is unknowable over this protocol or merely unread by us.
    std::string rawStatus = "-";
    if (result.statusValid && result.status.rawLen > 0) {
      std::string hex;
      const size_t shown = std::min<size_t>(result.status.rawLen, 4);
      for (size_t i = 0; i < shown; ++i) {
        char buf[4];
        std::snprintf(buf, sizeof(buf), "%s%02X", i != 0 ? ":" : "", result.status.raw[i]);
        hex += buf;
      }
      rawStatus = std::move(hex);
    }

    if (failure != Stage::None) {
      result.stage = failure;
    } else {
      result.stage = Stage::Close;
      result.error = ErrorCode::None;
    }

    ESP_LOGI(TAG,
             "%s %s -> %s/%s total=%" PRIu32 "ms scan=%" PRIu32 "ms connect=%" PRIu32 "ms discover=%" PRIu32
             "ms sub=%" PRIu32 "ms init=%" PRIu32 "ms action=%" PRIu32 "ms lock=%s cmd=%d motion=%d rssi=%d "
             "notify=%u cccd=%s raw=%s heap=%" PRIu32 " low=%" PRIu32,
             actionName(action), formatAddress(address.bytes).c_str(), stageName(result.stage), errorName(result.error),
             result.timings.totalMs, result.timings.scanMs, result.timings.connectMs, result.timings.discoverMs,
             result.timings.subscribeMs, result.timings.initMs, result.timings.actionMs,
             result.statusValid ? statusName(result.status.status) : "-", result.commandSent ? 1 : 0,
             result.motionSeen ? 1 : 0, static_cast<int>(result.timings.rssi),
             static_cast<unsigned>(result.timings.notifyFragments), cccdModeName(m_cccdMode), rawStatus.c_str(),
             heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    // One line instead of one per read: what the lock said about its bolt through the
    // whole session. This is the figure that separates "the lock cannot see its bolt"
    // (329 unknown, 0 moving) from "the bolt was moving while we looked" (10 moving) -
    // both shapes were seen on 2026-12-05 and the old log showed neither.
    ESP_LOGI(TAG, "positions this session: unknown=%u moving=%u unlocked=%u locked=%u opened=%u",
             static_cast<unsigned>(m_positionCounts[static_cast<size_t>(LockStatus::Unknown)]),
             static_cast<unsigned>(m_positionCounts[static_cast<size_t>(LockStatus::Moving)]),
             static_cast<unsigned>(m_positionCounts[static_cast<size_t>(LockStatus::Unlocked)]),
             static_cast<unsigned>(m_positionCounts[static_cast<size_t>(LockStatus::Locked)]),
             static_cast<unsigned>(m_positionCounts[static_cast<size_t>(LockStatus::Opened)]));
    // `low` is the all-time minimum since boot, so reading it after every session says
    // which session drove it down. Measured 2026-12-05: the figure went 39828 -> 13620
    // across a boot that then rebooted itself mid-session, and 1068 on the next boot.
    // A reboot with no warning line and no reset reason is what that looked like from
    // the bench, and a supply dip was then only one candidate left standing.
    const uint32_t lowWater = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    if (lowWater < kInternalHeapFloorBytes) {
      ESP_LOGE(TAG, "internal heap has been within %" PRIu32 " bytes of empty this boot (now %" PRIu32 " free)",
               lowWater, heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    }

    // Between jobs now: a death from here to the next beginJob() is not a job
    // death, and the box should say phase=none rather than blame the last job's
    // teardown for it.
    panicbox_set_phase(PANICBOX_PHASE_NONE);
    xSemaphoreGive(m_jobMutex);
    return result;
  }

  void setPersistent(bool persistent) {
    m_persistent = persistent;
    if (!persistent) {
      dropLink();
    }
  }

  bool persistent() const {
    return m_persistent;
  }

  void setCccdMode(CccdMode mode) {
    m_cccdMode = mode;
  }

  CccdMode cccdMode() const {
    return m_cccdMode;
  }

  bool linkUp() const {
    return m_connHandle != BLE_HS_CONN_HANDLE_NONE && m_writeHandle != 0 && m_notifyHandle != 0;
  }

  void dropLink() {
    if (m_connHandle == BLE_HS_CONN_HANDLE_NONE) {
      return;
    }
    const int rc = ble_gap_terminate(m_connHandle, BLE_ERR_CONN_TERM_LOCAL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
      ESP_LOGW(TAG, "disconnect request failed: %s", hsErrName(rc));
    }
    waitForDisconnect(3000);
    clearLink();
  }

  void onGapEvent(struct ble_gap_event *event) {
    switch (event->type) {
      case BLE_GAP_EVENT_DISC:
        if (m_scanning && ble_addr_cmp(&event->disc.addr, &m_peer) == 0) {
          m_scanMatched = true;
          xSemaphoreGive(m_linkSem);
        }
        break;
      case BLE_GAP_EVENT_DISC_COMPLETE:
        m_scanComplete = true;
        xSemaphoreGive(m_linkSem);
        break;
      case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
          m_connHandle = event->connect.conn_handle;
        } else {
          m_connectStatus = event->connect.status;
        }
        xSemaphoreGive(m_linkSem);
        break;
      case BLE_GAP_EVENT_DISCONNECT:
        if (event->disconnect.conn.conn_handle == m_connHandle) {
          m_disconnectSeen = true;
          // One line per session is cheap and it is the only place the lock's
          // own reason for hanging up is visible: "the lock terminated the link
          // because of what we just wrote" and "we timed out waiting" look
          // identical in the stage/error pair.
          ESP_LOGI(TAG, "link closed, reason=%u (0x%03x %s)", event->disconnect.reason, event->disconnect.reason,
                   disconnectReasonName(event->disconnect.reason));
          xSemaphoreGive(m_linkSem);
        }
        break;
      case BLE_GAP_EVENT_NOTIFY_RX:
        queueNotification(event);
        break;
      default:
        break;
    }
  }

  void onDiscSvc(uint16_t connHandle, const struct ble_gatt_error *error, const struct ble_gatt_svc *svc) {
    if (error->status == 0 && svc != nullptr && connHandle == m_connHandle) {
      m_service = *svc;
      m_serviceFound = true;
      return;
    }
    m_gattStatus = error->status;
    xSemaphoreGive(m_gattSem);
  }

  void onDiscChr(uint16_t connHandle, const struct ble_gatt_error *error, const struct ble_gatt_chr *chr) {
    if (error->status == 0 && chr != nullptr && connHandle == m_connHandle) {
      char uuidText[BLE_UUID_STR_LEN];
      ESP_LOGI(TAG, "chr def=%u val=%u props=0x%02x uuid=%s", static_cast<unsigned>(chr->def_handle),
               static_cast<unsigned>(chr->val_handle), chr->properties, ble_uuid_to_str(&chr->uuid.u, uuidText));
      const ble_uuid_any_t wantedWrite = uuid128(kWriteUuid);
      const ble_uuid_any_t wantedNotify = uuid128(kNotifyUuid);
      if (ble_uuid_cmp(&chr->uuid.u, &wantedWrite.u) == 0) {
        m_writeHandle = chr->val_handle;
        m_writeWithResponse = (chr->properties & BLE_GATT_CHR_F_WRITE) != 0;
      } else if (ble_uuid_cmp(&chr->uuid.u, &wantedNotify.u) == 0) {
        m_notifyHandle = chr->val_handle;
      }
      return;
    }
    m_gattStatus = error->status;
    xSemaphoreGive(m_gattSem);
  }

  void onDiscDsc(uint16_t connHandle, const struct ble_gatt_error *error, uint16_t chrValHandle,
                 const struct ble_gatt_dsc *dsc) {
    if (chrValHandle != m_notifyHandle) {
      return;  // descriptors of the write characteristic are not our business
    }
    if (error->status == 0 && dsc != nullptr && connHandle == m_connHandle) {
      char uuidText[BLE_UUID_STR_LEN];
      ESP_LOGI(TAG, "dsc handle=%u uuid=%s", static_cast<unsigned>(dsc->handle),
               ble_uuid_to_str(&dsc->uuid.u, uuidText));
      if (dsc->uuid.u.type == BLE_UUID_TYPE_16 && dsc->uuid.u16.value == BLE_GATT_DSC_CLT_CFG_UUID16) {
        m_cccdHandle = dsc->handle;
      }
      return;
    }
    m_gattStatus = error->status;
    xSemaphoreGive(m_gattSem);
  }

  void onWriteDone(uint16_t connHandle, const struct ble_gatt_error *error) {
    if (connHandle != m_connHandle) {
      return;
    }
    m_gattStatus = error->status;
    xSemaphoreGive(m_gattSem);
  }

private:
  struct Received {
    uint16_t connHandle = 0;
    uint16_t len = 0;
    uint8_t data[kMaxFragment] = {};
  };

  using Predicate = bool (*)(const Session::Event &);

  void beginJob() {
    ++m_generation;
    m_events.clear();
    m_acks = 0;
    m_notifyFragments = 0;
    m_disconnectSeen = false;
    m_connectStatus = 0;
    drainQueue();
  }

  void clearLink() {
    m_connHandle = BLE_HS_CONN_HANDLE_NONE;
    m_writeHandle = 0;
    m_notifyHandle = 0;
    m_cccdHandle = 0;
    m_serviceFound = false;
    m_disconnectSeen = false;
  }

  void drainQueue() {
    Received item;
    while (xQueueReceive(m_rx, &item, 0) == pdTRUE) {
    }
  }

  void queueNotification(struct ble_gap_event *event) {
    struct os_mbuf *om = event->notify_rx.om;
    if (om == nullptr) {
      return;
    }
    Received item;
    item.connHandle = event->notify_rx.conn_handle;
    const size_t len = OS_MBUF_PKTLEN(om);
    item.len = static_cast<uint16_t>(std::min(len, kMaxFragment));
    if (item.len == 0) {
      return;
    }
    if (os_mbuf_copydata(om, 0, static_cast<int>(item.len), item.data) != 0) {
      return;
    }
    if (len > kMaxFragment) {
      ESP_LOGW(TAG, "notification of %u bytes exceeds a fragment", len);
    }
    // Counted per session and logged as it arrives: whether any notification
    // comes at all, and how many, is the question the CCCD experiment answers.
    ++m_notifyFragments;
    ESP_LOGI(TAG, "notify +%u bytes, status=0x%02x, total=%u", static_cast<unsigned>(item.len), item.data[0],
             static_cast<unsigned>(m_notifyFragments));
    // NimBLE frees the mbuf after the callback returns; only the copy is ours.
    // This runs on the NimBLE host task, not an ISR.
    if (xQueueSend(m_rx, &item, 0) != pdTRUE) {
      ESP_LOGW(TAG, "notification queue full, fragment dropped");
    }
  }

  uint8_t ownAddrType() {
    if (m_ownAddrType == 0xFF) {
      ble_hs_id_infer_auto(0, &m_ownAddrType);
    }
    return m_ownAddrType;
  }

  /**
   * @brief Wait until GAP reports no procedure in flight.
   *
   * Both `ble_gap_conn_active()` and `ble_gap_disc_active()` are plain reads of the
   * host's single "master operation" field (ble_gap.c), so polling them from this
   * task is safe; it is what NimBLE's own refusal checks look at, which makes it the
   * only honest thing to wait on.
   */
  bool gapIdle(uint32_t waitMs) const {
    const int64_t start = nowUs();
    while (ble_gap_conn_active() || ble_gap_disc_active()) {
      if (elapsedMs(start) >= waitMs) {
        return false;
      }
      vTaskDelay(pdMS_TO_TICKS(kGapSettlePollMs));
    }
    return true;
  }

  ScanOutcome scanPeer(const Address &address, const Budget &budget) {
    m_peer = toBleAddr(address);
    m_scanning = true;
    m_scanMatched = false;

    struct ble_gap_disc_params params {};
    params.itvl = kScanIntervalUnits;
    params.window = kScanWindowUnits;
    params.passive = 0;
    // Controller-side filtering when the controller supports it; the callback
    // matches the address as well, so a controller that ignores the whitelist
    // still behaves correctly.
    if (ble_gap_wl_set(&m_peer, 1) == 0) {
      params.filter_policy = 1;
    }

    // The budget is spent as several short passes rather than one long one. Each
    // pass ends as soon as the controller has heard everything it is going to
    // hear, and the next starts 150 ms later, so a lock that starts advertising
    // partway through is picked up on its first advertisement instead of at the
    // end of a pre-committed window.
    const int64_t start = nowUs();
    unsigned passes = 0;
    unsigned refusals = 0;
    while (elapsedMs(start) < budget.scanMs) {
      const uint32_t spent = elapsedMs(start);
      const uint32_t left = budget.scanMs > spent ? budget.scanMs - spent : 0;
      const uint32_t passMs = left < budget.scanPassMs ? left : budget.scanPassMs;
      m_scanComplete = false;
      const int rc = ble_gap_disc(ownAddrType(), static_cast<int32_t>(passMs), &params, handleGap, this);
      if (rc != 0) {
        // Our radio refusing to listen. Retrying is worth it exactly when the
        // reason is state that clears by itself - usually the connect the stage
        // before this one just cancelled.
        const GapRefusal refusal = gapRefusalFromHs(rc);
        ++refusals;
        const bool settled = gapIdle(kGapSettleMs);
        ESP_LOGW(TAG, "scan pass %u refused: %s (%d), gap %s", passes + 1, gapRefusalName(refusal), rc,
                 settled ? "settled" : "still busy");
        if (!retryable(refusal) || refusals >= kScanRefusalMax) {
          m_scanning = false;
          // This line is the difference between the two sentences "the lock did
          // not answer" and "we did not ask it", which the summary below cannot
          // make on its own.
          ESP_LOGE(TAG, "%s: discovery never ran (%u pass(es) started, %u refused): our radio, not the lock",
                   formatAddress(address.bytes).c_str(), passes, refusals);
          return ScanOutcome::Refused;
        }
        continue;
      }
      ++passes;
      while (!m_scanMatched && !m_scanComplete) {
        if (xSemaphoreTake(m_linkSem, pdMS_TO_TICKS(passMs)) != pdTRUE) {
          break;
        }
      }
      ble_gap_disc_cancel();
      if (m_scanMatched) {
        m_scanning = false;
        return ScanOutcome::Found;
      }
      // Clamped, not subtracted: elapsed can pass the budget between the loop test
      // and here, and an unsigned subtraction printed 4294967295 ms of "budget
      // left" in every such line of the 2026-12-06 bench log.
      const uint32_t spentAfter = elapsedMs(start);
      ESP_LOGD(TAG, "scan pass %u heard nothing (%" PRIu32 " ms of budget left)", passes,
               budget.scanMs > spentAfter ? budget.scanMs - spentAfter : 0);
      vTaskDelay(pdMS_TO_TICKS(kScanRetryGapMs));
    }

    m_scanning = false;
    ESP_LOGW(TAG, "%s not seen within %" PRIu32 " ms over %u scan passes", formatAddress(address.bytes).c_str(),
             budget.scanMs, passes);
    return ScanOutcome::NotSeen;
  }

  bool connectPeer(const Address &address, const Budget &budget, uint32_t timeoutMs) {
    // The peer address comes from the credential, so a connection can be
    // attempted before any scanning; NimBLE's ble_gap_connect does not require a
    // preceding discovery. m_peer is set here rather than in scanPeer() so both
    // paths use the same value.
    m_peer = toBleAddr(address);
    m_connectStatus = 0;
    const int rc = ble_gap_connect(ownAddrType(), &m_peer, static_cast<uint32_t>(timeoutMs), nullptr, handleGap, this);
    if (rc != 0) {
      ESP_LOGW(TAG, "connect could not start: %s (%d)", hsErrName(rc), rc);
      return false;
    }
    const int64_t start = nowUs();
    while (m_connHandle == BLE_HS_CONN_HANDLE_NONE) {
      const uint32_t remaining = timeoutMs > elapsedMs(start) ? timeoutMs - static_cast<uint32_t>(elapsedMs(start)) : 0;
      if (remaining == 0 || xSemaphoreTake(m_linkSem, pdMS_TO_TICKS(remaining)) != pdTRUE) {
        break;
      }
    }
    if (m_connHandle == BLE_HS_CONN_HANDLE_NONE) {
      ble_gap_conn_cancel();
      // INFO, not debug: at the board's log level 3 a debug line is not a record,
      // and this is the only place the lock's own reason for refusing a link
      // appears. The 21:46:47 session on 2026-12-06 spent 9,698 ms and ended
      // `connect/connect-failed` with no reason of any kind because of this.
      // The stage that follows says whether the session gave up or started over.
      ESP_LOGI(TAG, "connect to %s within %" PRIu32 " ms failed: %s", formatAddress(address.bytes).c_str(), timeoutMs,
               m_connectStatus != 0 ? hsErrName(m_connectStatus) : "no response");
      // Let the cancelled procedure finish before anything else is asked of GAP.
      // The scan this stage hands off to starts milliseconds later, and a scan
      // attempted while a connect is still unwinding is refused (rc=15).
      gapIdle(kGapSettleMs);
      return false;
    }
    return true;
  }

  /** Wait for the completion of the GATT operation started last. */
  bool waitGatt(uint32_t timeoutMs) {
    return xSemaphoreTake(m_gattSem, pdMS_TO_TICKS(timeoutMs)) == pdTRUE;
  }

  void resetGattWait() {
    m_gattStatus = 0;
    while (xSemaphoreTake(m_gattSem, 0) == pdTRUE) {
    }
  }

  bool discoverService(const Budget &budget) {
    m_serviceFound = false;
    m_discoverError = ErrorCode::None;
    const ble_uuid_any_t service = uuid128(kServiceUuid);

    resetGattWait();
    if (ble_gattc_disc_svc_by_uuid(m_connHandle, &service.u, handleSvc, this) != 0) {
      m_discoverError = ErrorCode::ServiceNotFound;
      return false;
    }
    if (!waitGatt(budget.discoverMs) || !m_serviceFound) {
      m_discoverError = ErrorCode::ServiceNotFound;
      return false;
    }

    resetGattWait();
    if (ble_gattc_disc_all_chrs(m_connHandle, m_service.start_handle, m_service.end_handle, handleChr, this) != 0) {
      m_discoverError = ErrorCode::CharacteristicNotFound;
      return false;
    }
    if (!waitGatt(budget.discoverMs)) {
      m_discoverError = ErrorCode::Timeout;
      return false;
    }
    if (m_writeHandle == 0 || m_notifyHandle == 0) {
      ESP_LOGE(TAG, "EQIVA characteristics missing: write=%u notify=%u", m_writeHandle, m_notifyHandle);
      m_discoverError = ErrorCode::CharacteristicNotFound;
      return false;
    }
    return true;
  }

  /**
   * @brief Enable notifications, without treating a refused CCCD as fatal.
   *
   * Measured on a real lock (2026-12-02): the notify characteristic
   * (val 1057, props 0x1a) does have a CCCD, 0x2902 at handle 1072, and a GATT
   * Write Request to it is answered ATT_INSUFFICIENT_AUTHEN; the lock then
   * closes the link with its own reason 0x20e. Two facts make that survivable:
   * - The ESP-IDF NimBLE host delivers an incoming ATT Handle Notification to
   *   the application without any prior local registration, and without
   *   encryption while BLE_SM_LVL is 0 (ble_att_svr.c:ble_att_svr_rx_notify ->
   *   ble_gap_notify_rx_event). ble_gattc_register_for_notification() is only a
   *   convenience that discovers descriptors and writes the CCCD for you.
   * - The working ESPHome reference calls esp_ble_gattc_register_for_notify()
   *   and starts the session immediately without waiting for or examining the
   *   result (eqiva_key_ble.cpp, ESP_GATTC_SEARCH_CMPL_EVT); it never even logs
   *   that callback, because its handler labels the case SEARCH_RES_EVT.
   * So a refusal is logged and survived, and the session stage decides the real
   * question - whether the lock notifies anyway. If it does not, that shows up
   * as session-init/timeout with notify=unconfirmed, not as a swallowed CCCD.
   */
  bool subscribe(const Budget &budget) {
    m_subscribeError = ErrorCode::None;
    m_cccdHandle = 0;
    m_notificationsConfirmed = false;

    if (m_cccdMode == CccdMode::Skip) {
      // Measured on a real lock: it answers with plain ATT Handle Notifications
      // whether or not the CCCD was ever written, and writing it is the one ATT
      // operation that makes it hang up (ATT_INSUFFICIENT_AUTHEN, then GAP reason
      // 0x20e). So this stage does nothing by default, and `notify=N` on the
      // session line is what proves the replies still arrived.
      return true;
    }

    resetGattWait();
    const int dscRc = ble_gattc_disc_all_dscs(m_connHandle, m_notifyHandle, m_service.end_handle, handleDsc, this);
    if (dscRc != 0) {
      // The call refusing is a different fault from the lock answering "there
      // are no descriptors": the first means the link or the handle is bad.
      ESP_LOGW(TAG, "descriptor discovery not started: rc=%s link_up=%d", hsErrName(dscRc), linkUp() ? 1 : 0);
      m_subscribeError = ErrorCode::SubscribeFailed;
      return false;
    }
    if (!waitGatt(budget.subscribeMs)) {
      ESP_LOGW(TAG, "descriptor discovery unanswered after %" PRIu16 " ms; link_up=%d", budget.subscribeMs,
               linkUp() ? 1 : 0);
      m_subscribeError = ErrorCode::Timeout;
      return false;
    }
    if (m_gattStatus != 0) {
      // Discovery ends with ATT_ATTR_NOT_FOUND on some stacks even when the
      // descriptors were delivered; the dump above is the evidence, not this.
      ESP_LOGD(TAG, "descriptor discovery terminated with %s", attErrName(m_gattStatus));
    }
    if (m_cccdHandle == 0) {
      ESP_LOGW(TAG, "no CCCD below the notify characteristic (val=%u service=%u..%u); the lock probably "
                    "notifies without one",
               static_cast<unsigned>(m_notifyHandle), static_cast<unsigned>(m_service.start_handle),
               static_cast<unsigned>(m_service.end_handle));
      return true;
    }

    const uint8_t notifyOn[2] = {0x01, 0x00};
    resetGattWait();
    const int rc = ble_gattc_write_flat(m_connHandle, m_cccdHandle, notifyOn, sizeof(notifyOn), handleWrite, this);
    if (rc == 0) {
      if (waitGatt(budget.subscribeMs)) {
        if (m_gattStatus == 0) {
          m_notificationsConfirmed = true;
          ESP_LOGI(TAG, "notifications enabled through CCCD handle %u", static_cast<unsigned>(m_cccdHandle));
          return true;
        }
        ESP_LOGW(TAG, "lock refused the CCCD write at handle %u: %s", static_cast<unsigned>(m_cccdHandle),
                 attErrName(m_gattStatus));
      } else {
        ESP_LOGW(TAG, "CCCD write at handle %u unanswered after %" PRIu16 " ms; link_up=%d",
                 static_cast<unsigned>(m_cccdHandle), budget.subscribeMs, linkUp() ? 1 : 0);
      }
    } else {
      ESP_LOGW(TAG, "CCCD write at handle %u not started: rc=%s link_up=%d", static_cast<unsigned>(m_cccdHandle),
               hsErrName(rc), linkUp() ? 1 : 0);
    }

    // A lock that refuses the CCCD often hangs up right afterwards. Give that
    // frame a moment to arrive, so "the lock dropped the link over this" and
    // "the lock let us go but will not notify" stay two different verdicts.
    vTaskDelay(pdMS_TO_TICKS(150));
    if (!linkUp()) {
      ESP_LOGW(TAG, "lock dropped the link right after the CCCD attempt (handle %u)",
               static_cast<unsigned>(m_cccdHandle));
      m_subscribeError = ErrorCode::SubscribeFailed;
      return false;
    }

    // The reference's shape: try a notification enable nobody waits for, then go
    // straight into the session.
    const int nrc = ble_gattc_write_no_rsp_flat(m_connHandle, m_cccdHandle, notifyOn, sizeof(notifyOn));
    ESP_LOGW(TAG, "notifications unconfirmed (write command rc=%s); continuing into the session, which proves "
                  "whether the lock notifies anyway",
             hsErrName(nrc));
    return true;
  }

  bool writeFragment(const std::vector<uint8_t> &fragment) {
    if (m_connHandle == BLE_HS_CONN_HANDLE_NONE) {
      return false;
    }
    if (m_writeWithResponse) {
      resetGattWait();
      if (ble_gattc_write_flat(m_connHandle, m_writeHandle, fragment.data(), fragment.size(), handleWrite, this) != 0) {
        return false;
      }
      return waitGatt(3000) && m_gattStatus == 0;
    }
    return ble_gattc_write_no_rsp_flat(m_connHandle, m_writeHandle, fragment.data(), fragment.size()) == 0;
  }

  /** Take one notification from the queue and advance protocol state. */
  bool pumpInbound(uint32_t waitMs, Result &result) {
    Received item;
    if (xQueueReceive(m_rx, &item, pdMS_TO_TICKS(waitMs)) != pdTRUE) {
      return true;  // nothing arrived yet; the caller keeps waiting
    }
    if (item.connHandle != m_connHandle) {
      ESP_LOGW(TAG, "ignoring %u bytes from stale connection %u", item.len, item.connHandle);
      return true;
    }

    const auto framed = m_deframer->feed(std::span<const uint8_t>(item.data, item.len));
    switch (framed.kind) {
      case Deframer::Result::Kind::Incomplete:
        return true;
      case Deframer::Result::Kind::AckRequired: {
        const auto ack = m_session->acknowledgeFragment(framed.statusByte);
        if (ack.empty() || !writeFragment(ack[0])) {
          result.error = ErrorCode::WriteFailed;
          return false;
        }
        return true;
      }
      case Deframer::Result::Kind::Invalid:
        ESP_LOGW(TAG, "framing error: %s", framed.detail.c_str());
        result.error = ErrorCode::Protocol;
        return false;
      case Deframer::Result::Kind::Complete:
        break;
    }

    const auto event = m_session->onMessage(framed.messageId, framed.data);
    ESP_LOGI(TAG, "<- %s (0x%02x) %u byte(s)%s", messageName(framed.messageId), framed.messageId,
             static_cast<unsigned>(framed.data.size()), msg::isSecure(framed.messageId) ? " secure" : "");
    ESP_LOGD(TAG, "   payload %s", hexDump(framed.data.data(), framed.data.size()).c_str());
    // The position behind every STATUS_INFO, not just the last one of the session. The
    // summary line carries one reading; on 2026-12-05 a 60 s watch answered 337 reads
    // and every one of them was `Unknown`, which nothing in the log said. "This lock
    // cannot see its own bolt" and "the bolt was moving while we looked" have to be
    // separable after the fact, from the bench, with no cable attached.
    // The position behind every STATUS_INFO, counted rather than printed. A session
    // that watches a commanded bolt asks the lock hundreds of times, and printing each
    // answer is socket traffic on a board already short of internal RAM; what the bench
    // needs is the distribution (see m_positionCounts) and every moment it changed.
    if (event.kind == Session::Event::Kind::StatusInfo) {
      const LockStatus position = event.status.status;
      if (static_cast<size_t>(position) < m_positionCounts.size()) {
        ++m_positionCounts[static_cast<size_t>(position)];
      }
      if (!m_positionSeen || position != m_lastPosition) {
        char raw[16];
        std::snprintf(raw, sizeof(raw), "%02X:%02X:%02X", event.status.raw[0], event.status.raw[1],
                      event.status.raw[2]);
        ESP_LOGI(TAG, "   position=%s raw=%s userRight=%u%s", statusName(position), raw,
                 static_cast<unsigned>(event.status.userRightType),
                 event.status.batteryLow ? " battery-low" : "");
        m_lastPosition = position;
        m_positionSeen = true;
      }
    }
    if (event.kind == Session::Event::Kind::SecurityFailure) {
      ESP_LOGW(TAG, "security failure: %s", event.detail.c_str());
      result.error = event.detail.find("counter") != std::string::npos ? ErrorCode::SecurityReplay
                                                                      : ErrorCode::AuthenticationFailed;
      return false;
    }
    if (event.kind == Session::Event::Kind::WriteAcknowledged) {
      ++m_acks;
      return true;
    }
    m_events.push_back(event);
    return true;
  }

  /** Wait until a queued or newly received message satisfies @p predicate. */
  bool waitEvent(Predicate predicate, uint32_t timeoutMs, Session::Event *out, Result &result) {
    const int64_t start = nowUs();
    while (true) {
      for (auto it = m_events.begin(); it != m_events.end(); ++it) {
        if (predicate(*it)) {
          if (out != nullptr) {
            *out = *it;
          }
          m_events.erase(it);
          return true;
        }
      }
      const uint32_t spent = elapsedMs(start);
      if (spent >= timeoutMs) {
        return false;
      }
      if (!pumpInbound(timeoutMs - spent, result)) {
        return false;
      }
      if (!linkUp()) {
        // The lock ended the link. Waiting out the budget would report a timeout
        // and hide the far more useful fact that the peer hung up mid-exchange.
        ESP_LOGW(TAG, "lock closed the link while a message was expected (%" PRIu32 " ms of %" PRIu32 " left)",
                 timeoutMs - spent, timeoutMs);
        result.error = ErrorCode::LinkLost;
        return false;
      }
    }
  }

  /** Wait for the lock to acknowledge a non-final fragment we wrote. */
  bool waitAck(uint32_t timeoutMs, Result &result) {
    const int64_t start = nowUs();
    while (m_acks == 0) {
      const uint32_t spent = elapsedMs(start);
      if (spent >= timeoutMs) {
        result.error = ErrorCode::Timeout;
        return false;
      }
      if (!pumpInbound(timeoutMs - spent, result)) {
        return false;
      }
    }
    --m_acks;
    return true;
  }

  bool sendFragments(const std::vector<std::vector<uint8_t>> &fragments, Result &result, const Budget &budget) {
    if (fragments.empty()) {
      result.error = ErrorCode::Protocol;
      return false;
    }
    if (!fragments.front().empty() && (fragments.front()[0] & eqiva::framing::kFirstFlag) != 0U &&
        fragments.front().size() > 1) {
      // Naming both directions is what makes one session legible in one screen of
      // log: which message the lock answered, and which one it did not.
      const uint8_t id = fragments.front()[1];
      ESP_LOGI(TAG, "-> %s (0x%02x) in %u fragment(s)", messageName(id), id, static_cast<unsigned>(fragments.size()));
    }
    for (size_t index = 0; index < fragments.size(); ++index) {
      if (!writeFragment(fragments[index])) {
        result.error = ErrorCode::WriteFailed;
        return false;
      }
      if (index + 1 < fragments.size() && !waitAck(budget.fragmentAckMs, result)) {
        return false;
      }
    }
    return true;
  }

  static bool anyConnectionInfo(const Session::Event &event) {
    return event.kind == Session::Event::Kind::ConnectionInfo;
  }
  static bool anyStatusOrChange(const Session::Event &event) {
    return event.kind == Session::Event::Kind::StatusInfo || event.kind == Session::Event::Kind::StatusChanged;
  }
  static bool anyPairAnswer(const Session::Event &event) {
    return event.kind == Session::Event::Kind::PairingAccepted || event.kind == Session::Event::Kind::PairingRejected;
  }
  static bool anyUserName(const Session::Event &event) {
    return event.kind == Session::Event::Kind::UserNameAccepted;
  }

  Stage drive(Action action, const Credentials &credentials, const Budget &budget, const AesKey *cardKey,
              std::string_view userName, const AesKey *newUserKey, Result &result) {
    const int64_t initStart = nowUs();
    SessionNonce localNonce{};
    if (!fillRandom(localNonce.data(), localNonce.size())) {
      result.error = ErrorCode::NoResources;
      return Stage::SessionInit;
    }
    if (!sendFragments(m_session->open(localNonce), result, budget)) {
      return Stage::SessionInit;
    }

    Session::Event info;
    if (!waitEvent(anyConnectionInfo, budget.initMs, &info, result)) {
      if (result.error == ErrorCode::None) {
        result.error = ErrorCode::Timeout;
      }
      return Stage::SessionInit;
    }
    result.timings.initMs = elapsedMs(initStart);

    if (action == Action::Pair) {
      return drivePairing(cardKey, newUserKey, userName, budget, result);
    }
    return driveAction(action, budget, result);
  }

  Stage drivePairing(const AesKey *cardKey, const AesKey *newUserKey, std::string_view userName, const Budget &budget,
                     Result &result) {
    if (cardKey == nullptr) {
      result.error = ErrorCode::InvalidArgument;
      return Stage::Command;
    }
    const auto request =
        newUserKey != nullptr ? m_session->pairWithCard(*cardKey, *newUserKey) : m_session->pairWithCard(*cardKey);
    if (!sendFragments(request, result, budget)) {
      return Stage::Command;
    }

    const int64_t start = nowUs();
    Session::Event answer;
    if (!waitEvent(anyPairAnswer, budget.actionMs, &answer, result)) {
      // Nothing answered. The lock only accepts a pairing request while its
      // button has been held, so an unanswered request is reported as such and
      // the owner can retry with pairing mode confirmed.
      result.error = result.error == ErrorCode::None ? ErrorCode::PairingModeExpired : result.error;
      result.timings.actionMs = elapsedMs(start);
      return Stage::Command;
    }
    if (answer.kind == Session::Event::Kind::PairingRejected) {
      ESP_LOGW(TAG, "lock refused pairing; raw answer byte=0x%02x", answer.pairAnswer.rawFirstByte);
      result.error = ErrorCode::PairingRejected;
      result.timings.actionMs = elapsedMs(start);
      return Stage::Command;
    }

    if (!userName.empty()) {
      if (sendFragments(m_session->setUserName(userName), result, budget) &&
          !waitEvent(anyUserName, budget.messageMs, nullptr, result)) {
        // Registration already succeeded; the name is cosmetic and its absence
        // must not make the caller re-register into another slot.
        ESP_LOGW(TAG, "pairing accepted, user name not confirmed");
        result.error = ErrorCode::None;
      }
    }

    result.credentials = m_session->credentials();
    result.credentialsValid = result.credentials.hasUserKey;
    result.timings.actionMs = elapsedMs(start);
    return Stage::None;
  }

  /**
   * @brief Ask the lock where the bolt is, inside the connection we already hold.
   *
   * @return false with `result.error` set when the session itself is broken (the
   *         write failed, the link went away, the security check failed), and
   *         false with the error left at None when the lock simply did not
   *         answer: silence is normal on this lock and the caller decides what a
   *         silence is worth.
   */
  bool readPosition(const Budget &budget, uint32_t waitMs, Result &result, LockStatus &out) {
    for (int attempt = 0; attempt < 2; ++attempt) {
      if (!sendFragments(m_session->requestStatus(currentDeviceTime()), result, budget)) {
        return false;
      }
      Session::Event event;
      if (!waitEvent(anyStatusOrChange, waitMs, &event, result)) {
        if (result.error != ErrorCode::None) {
          return false;  // a link or protocol verdict, not a slow lock
        }
        return false;    // silence
      }
      if (event.kind == Session::Event::Kind::StatusChanged) {
        // The lock volunteered that something changed without naming a position.
        // Asking once more inside this same exchange is the cheapest answer.
        continue;
      }
      result.status = event.status;
      result.statusValid = true;
      if (event.status.status == LockStatus::Moving) {
        result.motionSeen = true;
      }
      out = event.status.status;
      return true;
    }
    return false;
  }

  Stage driveAction(Action action, const Budget &budget, Result &result) {
    if (action == Action::Lock || action == Action::Unlock) {
      // A request to move the bolt is move-then-watch in one connection: the
      // command goes out first, and the position it produced is what is read.
      return sendCommandAndWatch(action, budget, result) ? Stage::None : result.stage;
    }
    return readStatusOnly(budget, result);
  }

  /**
   * @brief Ask the lock where the bolt is and stop at the first answer.
   *
   * This is the poll the 300 s timer runs and the follow-up read after a motion.
   * It asks repeatedly rather than waiting once, because the lock volunteers
   * nothing while it works and a quiet window is normal.
   */
  Stage readStatusOnly(const Budget &budget, Result &result) {
    const int64_t start = nowUs();
    while (true) {
      const uint32_t spent = elapsedMs(start);
      const uint32_t remaining = budget.statusMs > spent ? budget.statusMs - spent : 0;
      if (remaining == 0) {
        ESP_LOGW(TAG, "no position within %" PRIu32 " ms of asking", budget.statusMs);
        result.error = ErrorCode::Timeout;
        return Stage::Command;
      }
      LockStatus now = LockStatus::Unknown;
      const uint32_t waitSlice = std::min(remaining, static_cast<uint32_t>(budget.pollSliceMs));
      if (!readPosition(budget, waitSlice, result, now)) {
        if (result.error != ErrorCode::None) {
          // The link went away or the protocol broke: that is the verdict, not a
          // slow lock.
          return Stage::Command;
        }
        continue;
      }
      result.timings.actionMs = elapsedMs(start);
      // MOVING is a legitimate answer to a read, and is reported as itself: the
      // caller decides whether it is worth coming back for the rest.
      return Stage::None;
    }
  }

  /**
   * @brief One actuation, start to finish, inside the connection we already hold.
   *
   * Move, then watch. The command goes out as soon as the session is open:
   * nothing is asked of the lock first. A status question that goes unanswered
   * cost the person at the door six seconds, twice, before the motor was even
   * told to turn - measured at ~20-25 s to the bolt once the reconnect that
   * follows such a timeout is counted - and that wait bought only a position
   * nobody needed in order to move.
   *
   * Two things are given up with it, both accepted on 2026-12-05 in exchange for
   * a press that reaches the bolt at once:
   *  - the bolt's position before the motion is never known, so a request whose
   *    bolt already sat where it was asked goes to the lock anyway. Nothing may
   *    skip a write, `writesSkipped` stays at zero, and a redundant motion is
   *    possible;
   *  - a command can reach a bolt that is already travelling.
   *
   * What is **not** given up: the verdict still comes from the lock, never from
   * the request. The watch below listens for the position the command was meant
   * to produce, and only a report naming it settles a request as verified.
   *
   * @return false when the actuation did not achieve its goal; `result.stage` and
   *         `result.error` carry the verdict.
   */
  bool sendCommandAndWatch(Action action, const Budget &budget, Result &result) {
    const Command command = action == Action::Lock ? Command::Lock : Command::Unlock;
    const int64_t start = nowUs();

    // 1. Ask for the motion. Nothing has been read, so nothing is claimed about
    //    where the bolt started from: `before` stays Unknown and `observe` is
    //    read knowing it, which keeps an unchanged bolt a `never-moved` rather
    //    than letting an unanswered question pass as evidence either way.
    const LockStatus before = LockStatus::Unknown;
    if (!sendFragments(m_session->sendCommand(command), result, budget)) {
      result.stage = Stage::Write;
      return false;
    }
    result.commandSent = true;
    ESP_LOGI(TAG, "COMMAND %s sent with no preceding read; the bolt may not start for %u ms", commandName(command),
             static_cast<unsigned>(budget.motionStartMs));

    // 2. Watch for the position the command was meant to produce.
    const int64_t watchStart = nowUs();
    bool motionSeen = false;
    while (true) {
      const uint32_t spent = elapsedMs(watchStart);
      const uint32_t remaining = budget.actionMs > spent ? budget.actionMs - spent : 0;
      const bool motorMayStillStart = spent < budget.motionStartMs;
      if (remaining == 0) {
        result.motionSeen = motionSeen;
        result.timings.actionMs = elapsedMs(start);
        result.error = motionSeen ? ErrorCode::Timeout : ErrorCode::ActuationFailed;
        result.stage = Stage::Command;
        ESP_LOGW(TAG, "no %s within %" PRIu32 " ms of the %s command (%s motion reported)",
                 statusName(motion::targetPosition(command)), budget.actionMs, commandName(command),
                 motionSeen ? "some" : "no");
        return false;
      }

      LockStatus now = LockStatus::Unknown;
      const uint32_t waitSlice = std::min(remaining, static_cast<uint32_t>(budget.pollSliceMs));
      if (!readPosition(budget, waitSlice, result, now)) {
        if (result.error != ErrorCode::None) {
          // A link or protocol failure is the verdict, never a mechanical one.
          result.stage = Stage::Command;
          return false;
        }
        continue;  // silence: the lock volunteers nothing while the motor runs
      }
      if (now == LockStatus::Moving) {
        motionSeen = true;
      }

      const motion::Verdict verdict = motion::observe(command, now, before, motionSeen, motorMayStillStart);
      if (verdict == motion::Verdict::KeepWaiting) {
        continue;
      }
      result.motionSeen = motionSeen;
      result.timings.actionMs = elapsedMs(start);
      if (verdict == motion::Verdict::ReachedTarget) {
        ESP_LOGI(TAG, "bolt reached %s %" PRIu32 " ms after the %s command (motion %s)", statusName(now),
                 elapsedMs(watchStart), commandName(command), motionSeen ? "seen" : "not seen");
        return true;
      }
      result.error = ErrorCode::ActuationFailed;
      result.stage = Stage::Command;
      ESP_LOGW(TAG, "%s did not do its work: %s (bolt %s -> %s, motion %s, start window %u ms)", commandName(command),
               motion::verdictName(verdict), statusName(before), statusName(now), motionSeen ? "seen" : "not seen",
               static_cast<unsigned>(budget.motionStartMs));
      return false;
    }
  }

  static DeviceTime currentDeviceTime() {
    DeviceTime out;
    const time_t now = time(nullptr);
    struct tm local {};
    localtime_r(&now, &local);
    out.year = static_cast<uint8_t>(local.tm_year - 100);
    out.month = static_cast<uint8_t>(local.tm_mon + 1);
    out.day = static_cast<uint8_t>(local.tm_mday);
    out.hour = static_cast<uint8_t>(local.tm_hour);
    out.minute = static_cast<uint8_t>(local.tm_min);
    out.second = static_cast<uint8_t>(local.tm_sec);
    return out;
  }

  bool waitForDisconnect(uint32_t timeoutMs) {
    const int64_t start = nowUs();
    while (!m_disconnectSeen) {
      const uint32_t spent = elapsedMs(start);
      if (spent >= timeoutMs) {
        return false;
      }
      if (xSemaphoreTake(m_linkSem, pdMS_TO_TICKS(timeoutMs - spent)) != pdTRUE) {
        return false;
      }
    }
    return true;
  }

  uint32_t teardown(const Budget &budget) {
    const int64_t start = nowUs();
    if (m_connHandle != BLE_HS_CONN_HANDLE_NONE && !m_persistent) {
      // CLOSE_CONNECTION is best effort. The disconnect event is what actually
      // frees the single slot on the lock, so it is waited for regardless.
      Session closer(Credentials{});
      const auto fragments = closer.closeConnection();
      if (!fragments.empty()) {
        writeFragment(fragments[0]);
      }
      if (!waitForDisconnect(budget.disconnectMs)) {
        ESP_LOGW(TAG, "no disconnect event observed; forcing link teardown");
        dropLink();
      }
      clearLink();
    } else if (m_disconnectSeen) {
      clearLink();
    }
    drainQueue();
    return elapsedMs(start);
  }

  static int handleGap(struct ble_gap_event *event, void *arg) {
    static_cast<Impl *>(arg)->onGapEvent(event);
    return 0;
  }
  static int handleSvc(uint16_t connHandle, const struct ble_gatt_error *error, const struct ble_gatt_svc *svc,
                       void *arg) {
    static_cast<Impl *>(arg)->onDiscSvc(connHandle, error, svc);
    return 0;
  }
  static int handleChr(uint16_t connHandle, const struct ble_gatt_error *error, const struct ble_gatt_chr *chr,
                       void *arg) {
    static_cast<Impl *>(arg)->onDiscChr(connHandle, error, chr);
    return 0;
  }
  static int handleDsc(uint16_t connHandle, const struct ble_gatt_error *error, uint16_t chrValHandle,
                       const struct ble_gatt_dsc *dsc, void *arg) {
    static_cast<Impl *>(arg)->onDiscDsc(connHandle, error, chrValHandle, dsc);
    return 0;
  }
  static int handleWrite(uint16_t connHandle, const struct ble_gatt_error *error, struct ble_gatt_attr *attr,
                         void *arg) {
    (void)attr;
    static_cast<Impl *>(arg)->onWriteDone(connHandle, error);
    return 0;
  }

  SemaphoreHandle_t m_jobMutex = nullptr;
  SemaphoreHandle_t m_linkSem = nullptr;
  SemaphoreHandle_t m_gattSem = nullptr;
  QueueHandle_t m_rx = nullptr;

  Session *m_session = nullptr;
  Deframer *m_deframer = nullptr;
  std::deque<Session::Event> m_events;
  uint32_t m_acks = 0;

  /**
   * @brief Positions seen during the session in hand, indexed by `LockStatus`, plus
   * the last one that was logged.
   *
   * Measured 2026-12-05: a 60 s watch asked the lock 337 times and it answered
   * `Unknown` 329 of them, and nothing in the log said so - while the internal-heap
   * floor with a log client attached had already fallen to 6,784 B from 16,072 B, and
   * on a DEBUG boot to 468 B. Every answer on the socket is therefore part of the
   * pressure being measured. The evidence stays, at one line of counts per session
   * plus one line each time the position actually changes.
   */
  std::array<uint32_t, 5> m_positionCounts{};
  LockStatus m_lastPosition = LockStatus::Unknown;
  bool m_positionSeen = false;

  uint32_t m_generation = 0;
  volatile uint16_t m_connHandle = BLE_HS_CONN_HANDLE_NONE;
  uint16_t m_writeHandle = 0;
  uint16_t m_notifyHandle = 0;
  uint16_t m_cccdHandle = 0;
  bool m_writeWithResponse = true;
  struct ble_gatt_svc m_service {};
  bool m_serviceFound = false;
  bool m_disconnectSeen = false;
  int m_connectStatus = 0;
  int m_gattStatus = 0;
  ErrorCode m_discoverError = ErrorCode::None;
  ErrorCode m_subscribeError = ErrorCode::None;
  /** True only when the lock accepted the CCCD write; see subscribe(). */
  bool m_notificationsConfirmed = false;

  bool m_scanning = false;
  bool m_scanMatched = false;
  bool m_scanComplete = false;
  ble_addr_t m_peer {};

  bool m_persistent = false;
  CccdMode m_cccdMode = CccdMode::Skip;
  /** Fragments received on the current job; reset by beginJob(). */
  uint16_t m_notifyFragments = 0;
  uint8_t m_ownAddrType = 0xFF;
};

namespace {
bool &hostUp() {
  static bool up = false;
  return up;
}

SemaphoreHandle_t &startMutex() {
  static SemaphoreHandle_t mutex = xSemaphoreCreateMutex();
  return mutex;
}

void onHostReset(int reason) {
  hostUp() = false;
  ESP_LOGE(TAG, "NimBLE host reset, reason=%d", reason);
}

void onHostSync(void) {
  hostUp() = true;
  ESP_LOGI(TAG, "NimBLE host synced with the controller");
}

void hostTask(void *param) {
  (void)param;
  // nimble_port_run() is the whole point of this task: it dequeues an event and
  // runs its callback. A loop that only dequeues silently drops every event the
  // host produces, including the start event that syncs the host with the
  // controller - the host then looks alive but never reaches Stage::Scan.
  nimble_port_run();
}
}  // namespace

Runner::Runner() : m_impl(new Impl()) {}

Runner::~Runner() = default;

bool Runner::startHost() {
  SemaphoreHandle_t guard = startMutex();
  if (guard == nullptr) {
    return false;
  }
  xSemaphoreTake(guard, portMAX_DELAY);
  if (hostUp()) {
    xSemaphoreGive(guard);
    return true;
  }
  if (nimble_port_init() != ESP_OK) {
    ESP_LOGE(TAG, "nimble_port_init failed");
    xSemaphoreGive(guard);
    return false;
  }
  // esp_bt_controller_status_t: 0 idle, 1 initialised, 2 enabled. The host can
  // only sync once the controller answers HCI Reset, so this value says whether
  // to look at the controller or at the host.
  ESP_LOGI(TAG, "NimBLE port initialised, bt_controller_status=%d", (int)esp_bt_controller_get_status());
  ble_hs_cfg.reset_cb = onHostReset;
  ble_hs_cfg.sync_cb = onHostSync;
  nimble_port_freertos_init(hostTask);
  // The host only becomes usable once it has synced with the controller, and a
  // session that fails at Stage::Radio says nothing about why. Wait briefly for
  // the sync callback and say out loud whether it arrived: this is boot-time
  // code, and a few hundred milliseconds here is cheaper than an unexplained
  // radio-unavailable on the first lock request.
  for (int attempt = 0; attempt < 60 && !hostUp(); ++attempt) {
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  if (!hostUp()) {
    // The host is only usable once it has synced with the controller. If it
    // never does, the controller status separates a radio problem from a host
    // problem, so report it instead of leaving "radio-unavailable" as the only
    // evidence.
    ESP_LOGE(TAG, "NimBLE host started but never synced with the controller after 3000 ms; "
                  "bt_controller_status=%d ble_hs_synced=%d nimble_host_task=%s",
             (int)esp_bt_controller_get_status(), ble_hs_synced(),
             xTaskGetHandle("nimble_host") != nullptr ? "present" : "absent");
  }
  xSemaphoreGive(guard);
  return true;
}

bool Runner::hostStarted() {
  return hostUp();
}

Result Runner::run(const Address &address, Action action, const Credentials &credentials, const Budget &budget,
                   const AesKey *cardKey, std::string_view userName, const AesKey *newUserKey) {
  return m_impl->run(address, action, credentials, budget, cardKey, userName, newUserKey);
}

void Runner::setPersistentConnection(bool persistent) {
  m_impl->setPersistent(persistent);
}

bool Runner::persistentConnection() const {
  return m_impl->persistent();
}

void Runner::setCccdMode(CccdMode mode) {
  m_impl->setCccdMode(mode);
}

CccdMode Runner::cccdMode() const {
  return m_impl->cccdMode();
}

bool Runner::linkUp() const {
  return m_impl->linkUp();
}

void Runner::dropLink() {
  m_impl->dropLink();
}

}  // namespace ble
}  // namespace eqiva
