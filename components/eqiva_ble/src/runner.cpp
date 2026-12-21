#include "eqiva_ble/runner.hpp"

#include <algorithm>
#include <atomic>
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

/** Sentinel for "no tx power was ever configured" (startHost not called yet). */
constexpr int kTxPowerUnset = -1000;
std::atomic<int> g_txPowerDbm{kTxPowerUnset};

esp_power_level_t blePowerLevelForDbm(int dbm);
void applyHostTxPower(int txPowerDbm);
void applyConnectionTxPower(uint16_t connHandle);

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
/** A lock fragment is one status byte plus at most 15 payload bytes. */
constexpr size_t kMaxFragment = 32;

/**
 * Connection parameters for the link to the lock, matching what Bluedroid
 * (and therefore the working ESPHome reference) negotiates by default.
 *
 * NimBLE's defaults (`nullptr` passed to ble_gap_connect) are 30-50 ms
 * connection interval and a 2.56 s supervision timeout. At the edge of range
 * that is a much weaker link than Bluedroid's 12.5-15 ms / 6 s: fewer
 * retransmission opportunities per second, and the link is declared dead
 * after 2.56 s of loss instead of 6 s. The lock only holds a connection for
 * one session, so the faster interval costs nothing when idle.
 */
constexpr struct ble_gap_conn_params kLinkConnParams = {
    .scan_itvl = 0x0010,            // 10 ms
    .scan_window = 0x0010,          // 10 ms (full duty while initiating)
    .itvl_min = 10,                 // 12.5 ms
    .itvl_max = 12,                 // 15 ms
    .latency = 0,
    .supervision_timeout = 600,     // 6 s (10 ms units)
    .min_ce_len = 0,
    .max_ce_len = 0,
};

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
  // Disconnect events carry BLE_HS_HCI_ERR(code) (0x200 + HCI error), while the
  // HCI error constants themselves are bare. Normalise both to the HCI code.
  const int hci = reason >= 0x200 ? reason - 0x200 : reason;
  switch (hci) {
    case 0x0000:
      return "unspecified";
    case 0x0008:  // BLE_ERR_CONN_SPVN_TMO
      return "supervision timeout";
    case 0x000a:  // BLE_ERR_CONN_LIMIT
      return "connection limit";
    case 0x000c:  // BLE_ERR_CMD_DISALLOWED
      return "command disallowed";
    case 0x000d:  // BLE_ERR_CONN_REJ_RESOURCES
      return "rejected, resources";
    case 0x000e:  // BLE_ERR_CONN_REJ_SECURITY
      return "rejected for security reasons";
    case 0x0013:  // BLE_ERR_REM_USER_CONN_TERM
      return "remote terminated";
    case 0x0014:  // BLE_ERR_RD_CONN_TERM_RESRCS
      return "remote terminated, resources";
    case 0x0015:  // BLE_ERR_RD_CONN_TERM_PWROFF
      return "remote terminated, power off";
    case 0x0016:  // BLE_ERR_CONN_TERM_LOCAL
      return "terminated locally";
    case 0x003e:  // BLE_ERR_CONN_ESTABLISHMENT
      return "connection establishment failed";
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

    // A persistent-link disable requested from another task is applied here,
    // on the worker that owns the NimBLE session, before the next job starts.
    processPendingLinkDrop();
    beginJob();
    panicbox_set_phase(PANICBOX_PHASE_START);
    result.timings.wifiRssi = readWifiRssi();
    const int64_t jobStart = nowUs();
    Stage failure = Stage::None;
    bool usedCachedGatt = false;

    do {
      if (abortRequested()) {
        failure = Stage::Local;
        result.error = ErrorCode::LocalAbort;
        break;
      }
      const bool sameLinkAddress = m_hasLinkAddress && m_linkAddress == address.bytes;
      if (!m_persistent.load() || !linkUp() || !sameLinkAddress) {
        // One GAP connect procedure both listens for the lock's advertisement and
        // initiates the link. The old flow scanned until it heard the lock, then
        // cancelled the scan and asked for a fresh connect - which on this lock waits
        // for a second advertisement interval, measured at 1-6 s on top of the scan.
        // Keeping the initiating scan running means the first advertisement is used
        // to connect instead of only to prove the lock is there.
        if (m_connHandle.load() != BLE_HS_CONN_HANDLE_NONE) {
          // A link left over from an earlier failed/discovered-poorly job cannot be
          // reused and would make ble_gap_connect fail with no free connection slot.
          dropLink();
        }
        clearLink();
        const int64_t connectStart = nowUs();
        panicbox_set_phase(PANICBOX_PHASE_CONNECT);
        if (connectPeer(address, budget.connectMs)) {
          result.timings.connectMs = elapsedMs(connectStart);
          m_linkAddress = address.bytes;
          m_hasLinkAddress = true;
          ESP_LOGI(TAG, "connected (%" PRIu32 " ms)", result.timings.connectMs);
        } else if (abortRequested()) {
          failure = Stage::Local;
          result.error = ErrorCode::LocalAbort;
          break;
        } else {
          const int startRc = m_connectStartRc.load();
          const int connectStatus = m_connectStatus.load();
          if (startRc != 0) {
            // GAP refused to start the only procedure we had: our radio, not the lock.
            failure = Stage::Scan;
            result.error = ErrorCode::RadioUnavailable;
            result.timings.scanMs = elapsedMs(connectStart);
          } else if (connectStatus == 0 || connectStatus == BLE_HS_EAPP || connectStatus == BLE_HS_ETIMEOUT) {
            // The initiating scan listened for the whole budget and never completed a
            // connection: the lock was not advertising or another central held it.
            failure = Stage::Scan;
            result.error = ErrorCode::PeerNotFound;
            result.timings.scanMs = elapsedMs(connectStart);
          } else {
            failure = Stage::Connect;
            result.error = ErrorCode::ConnectFailed;
            result.timings.connectMs = elapsedMs(connectStart);
          }
          break;
        }

        int64_t stageStart = nowUs();
        panicbox_set_phase(PANICBOX_PHASE_DISCOVER);
        if (m_cccdMode.load() == CccdMode::Skip && loadCachedGatt(address)) {
          // The EQIVA service/characteristics live at fixed handles on a given
          // lock. Discovery costs ~250 ms per connection, so remember them for
          // the rest of this boot and skip the two GATT discovery procedures.
          usedCachedGatt = true;
          ESP_LOGI(TAG, "using cached GATT handles write=%u notify=%u", static_cast<unsigned>(m_writeHandle.load()),
                   static_cast<unsigned>(m_notifyHandle.load()));
        } else {
          if (!discoverService(budget)) {
            failure = Stage::Discover;
            result.error = m_discoverError;
            break;
          }
          result.timings.discoverMs = elapsedMs(stageStart);
          rememberGatt(address);

          stageStart = nowUs();
          panicbox_set_phase(PANICBOX_PHASE_SUBSCRIBE);
          if (!subscribe(budget)) {
            failure = Stage::Subscribe;
            result.error = m_subscribeError;
            break;
          }
          result.timings.subscribeMs = elapsedMs(stageStart);
        }
      }

      int8_t rssi = 0;
      const uint16_t connHandle = m_connHandle.load();
      if (connHandle != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_rssi(connHandle, &rssi) == 0) {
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
      if (usedCachedGatt && (failure != Stage::None || result.error != ErrorCode::None)) {
        // A session that failed on cached handles forces the next one to rediscover
        // rather than trusting a possibly stale characteristic map.
        invalidateCachedGatt();
      }
    } while (false);

    if (abortRequested() && failure != Stage::None) {
      failure = Stage::Local;
      result.error = ErrorCode::LocalAbort;
    }

    panicbox_set_phase(PANICBOX_PHASE_CLOSE);
    result.timings.closeMs = teardown(budget);
    result.timings.totalMs = elapsedMs(jobStart);
    result.timings.notifyFragments = m_notifyFragments.load();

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
             static_cast<unsigned>(result.timings.notifyFragments), cccdModeName(m_cccdMode.load()), rawStatus.c_str(),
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
    m_persistent.store(persistent);
    // Never terminate a NimBLE link from the HTTP task: remember the request
    // and let the worker close it at the next job boundary. Re-enabling before
    // the worker runs cancels the pending teardown.
    m_dropLinkRequested.store(!persistent);
  }

  void processPendingLinkDrop() {
    if (!m_dropLinkRequested.exchange(false)) {
      return;
    }
    dropLink();
  }

  void dropLinkNow() {
    m_dropLinkRequested.store(false);
    dropLink();
    clearLink();
  }

  bool persistent() const {
    return m_persistent.load();
  }

  void setCccdMode(CccdMode mode) {
    m_cccdMode.store(mode);
  }

  CccdMode cccdMode() const {
    return m_cccdMode.load();
  }

  bool linkUp() const {
    return m_connHandle.load() != BLE_HS_CONN_HANDLE_NONE && m_writeHandle.load() != 0 &&
           m_notifyHandle.load() != 0;
  }

  // Worker-only (run(), teardown(), processPendingLinkDrop()).
  void dropLink() {
    const uint16_t connHandle = m_connHandle.load();
    if (connHandle == BLE_HS_CONN_HANDLE_NONE) {
      return;
    }
    // NimBLE's controller rejects BLE_ERR_CONN_TERM_LOCAL (0x16) in HCI_Disconnect
    // with BLE_ERR_INV_HCI_CMD_PARMS; BLE_ERR_REM_USER_CONN_TERM (0x13) is the
    // reason the controller and the working Bluedroid/ESPHome path accept.
    const int rc = ble_gap_terminate(connHandle, BLE_ERR_REM_USER_CONN_TERM);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
      ESP_LOGW(TAG, "disconnect request failed: %s", hsErrName(rc));
    }
    waitForDisconnect(3000);
    clearLink();
  }

  void onGapEvent(struct ble_gap_event *event) {
    switch (event->type) {
      case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
          m_connHandle.store(event->connect.conn_handle);
        } else {
          m_connectStatus.store(event->connect.status);
        }
        xSemaphoreGive(m_linkSem);
        break;
      case BLE_GAP_EVENT_DISCONNECT:
        if (event->disconnect.conn.conn_handle == m_connHandle.load()) {
          m_disconnectSeen.store(true);
          // Clear the handles here, not only in teardown(): a lock that hangs up
          // between jobs (or a persistent link that dies idle) must make linkUp()
          // false on the next job, or a new job would try to reuse dead handles.
          m_connHandle.store(BLE_HS_CONN_HANDLE_NONE);
          m_writeHandle.store(0);
          m_notifyHandle.store(0);
          m_cccdHandle.store(0);
          m_serviceFound.store(false);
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
    if (error->status == 0 && svc != nullptr && connHandle == m_connHandle.load()) {
      m_serviceStart.store(svc->start_handle);
      m_serviceEnd.store(svc->end_handle);
      m_serviceFound.store(true);
      return;
    }
    m_gattStatus.store(error->status);
    xSemaphoreGive(m_gattSem);
  }

  void onDiscChr(uint16_t connHandle, const struct ble_gatt_error *error, const struct ble_gatt_chr *chr) {
    if (error->status == 0 && chr != nullptr && connHandle == m_connHandle.load()) {
      char uuidText[BLE_UUID_STR_LEN];
      ESP_LOGI(TAG, "chr def=%u val=%u props=0x%02x uuid=%s", static_cast<unsigned>(chr->def_handle),
               static_cast<unsigned>(chr->val_handle), chr->properties, ble_uuid_to_str(&chr->uuid.u, uuidText));
      const ble_uuid_any_t wantedWrite = uuid128(kWriteUuid);
      const ble_uuid_any_t wantedNotify = uuid128(kNotifyUuid);
      if (ble_uuid_cmp(&chr->uuid.u, &wantedWrite.u) == 0) {
        m_writeHandle.store(chr->val_handle);
        m_writeWithResponse.store((chr->properties & BLE_GATT_CHR_F_WRITE) != 0);
      } else if (ble_uuid_cmp(&chr->uuid.u, &wantedNotify.u) == 0) {
        m_notifyHandle.store(chr->val_handle);
      }
      return;
    }
    m_gattStatus.store(error->status);
    xSemaphoreGive(m_gattSem);
  }

  void onDiscDsc(uint16_t connHandle, const struct ble_gatt_error *error, uint16_t chrValHandle,
                 const struct ble_gatt_dsc *dsc) {
    if (chrValHandle != m_notifyHandle.load()) {
      return;  // descriptors of the write characteristic are not our business
    }
    if (error->status == 0 && dsc != nullptr && connHandle == m_connHandle.load()) {
      char uuidText[BLE_UUID_STR_LEN];
      ESP_LOGI(TAG, "dsc handle=%u uuid=%s", static_cast<unsigned>(dsc->handle),
               ble_uuid_to_str(&dsc->uuid.u, uuidText));
      if (dsc->uuid.u.type == BLE_UUID_TYPE_16 && dsc->uuid.u16.value == BLE_GATT_DSC_CLT_CFG_UUID16) {
        m_cccdHandle.store(dsc->handle);
      }
      return;
    }
    m_gattStatus.store(error->status);
    xSemaphoreGive(m_gattSem);
  }

  void onWriteDone(uint16_t connHandle, const struct ble_gatt_error *error) {
    if (connHandle != m_connHandle.load()) {
      return;
    }
    m_gattStatus.store(error->status);
    xSemaphoreGive(m_gattSem);
  }

private:
  struct Received {
    uint16_t connHandle = 0;
    uint16_t len = 0;
    uint8_t data[kMaxFragment] = {};
  };

  using Predicate = bool (*)(const Session::Event &);

public:
  void requestAbort() {
    m_abortRequested.store(true);
  }

  void clearAbort() {
    m_abortRequested.store(false);
  }

private:
  bool abortRequested() const {
    return m_abortRequested.load();
  }

  void beginJob() {
    m_events.clear();
    m_acks = 0;
    m_notifyFragments.store(0);
    m_disconnectSeen.store(false);
    m_connectStatus.store(0);
    drainQueue();
  }

  void clearLink() {
    m_connHandle.store(BLE_HS_CONN_HANDLE_NONE);
    m_writeHandle.store(0);
    m_notifyHandle.store(0);
    m_cccdHandle.store(0);
    m_serviceFound.store(false);
    m_disconnectSeen.store(false);
    m_hasLinkAddress = false;
    m_linkAddress.fill(0);
  }

  bool loadCachedGatt(const Address &address) {
    if (!m_hasCachedGatt || m_cachedGattAddress != address.bytes || m_cachedWriteHandle == 0 ||
        m_cachedNotifyHandle == 0) {
      return false;
    }
    m_writeHandle.store(m_cachedWriteHandle);
    m_notifyHandle.store(m_cachedNotifyHandle);
    m_writeWithResponse.store(m_cachedWriteWithResponse);
    return true;
  }

  void rememberGatt(const Address &address) {
    const uint16_t write = m_writeHandle.load();
    const uint16_t notify = m_notifyHandle.load();
    if (write == 0 || notify == 0) {
      return;
    }
    m_cachedGattAddress = address.bytes;
    m_cachedWriteHandle = write;
    m_cachedNotifyHandle = notify;
    m_cachedWriteWithResponse = m_writeWithResponse.load();
    m_hasCachedGatt = true;
  }

  void invalidateCachedGatt() {
    m_hasCachedGatt = false;
    m_cachedWriteHandle = 0;
    m_cachedNotifyHandle = 0;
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
    const uint16_t notifyCount = m_notifyFragments.fetch_add(1) + 1;
    ESP_LOGI(TAG, "notify +%u bytes, status=0x%02x, total=%u", static_cast<unsigned>(item.len), item.data[0],
             static_cast<unsigned>(notifyCount));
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

  bool connectPeer(const Address &address, uint32_t timeoutMs) {
    // The peer address comes from the credential, so one GAP initiating-scan
    // procedure can both listen for the lock and connect to it. This is the whole
    // connection strategy: a separate scan first only added a second advertisement
    // wait before the connect procedure could start.
    ble_addr_t peer = toBleAddr(address);
    m_connectStartRc.store(0);
    m_connectStatus.store(0);
    const int64_t start = nowUs();
    bool started = false;
    int refusalRc = 0;
    for (;;) {
      const uint32_t spent = elapsedMs(start);
      const uint32_t remaining = spent < timeoutMs ? timeoutMs - spent : 0;
      if (remaining == 0) {
        break;
      }
      const int rc = ble_gap_connect(ownAddrType(), &peer, static_cast<uint32_t>(remaining), &kLinkConnParams,
                                     handleGap, this);
      if (rc == 0) {
        started = true;
        break;
      }
      refusalRc = rc;
      const GapRefusal refusal = gapRefusalFromHs(rc);
      ESP_LOGW(TAG, "connect could not start: %s (%d)", hsErrName(rc), rc);
      if (!retryable(refusal)) {
        break;
      }
      const uint32_t after = elapsedMs(start);
      if (after >= timeoutMs) {
        break;
      }
      // A previous cancelled procedure can still be unwinding; wait before asking
      // GAP for the next one rather than losing the whole session to rc=15.
      gapIdle(kGapSettleMs);
    }
    if (!started) {
      if (refusalRc != 0) {
        m_connectStartRc.store(refusalRc);
      }
      return false;
    }
    while (m_connHandle.load() == BLE_HS_CONN_HANDLE_NONE) {
      if (abortRequested()) break;
      const uint32_t spent = elapsedMs(start);
      const uint32_t remaining = spent < timeoutMs ? timeoutMs - spent : 0;
      if (remaining == 0) {
        break;
      }
      const uint32_t slice = std::min<uint32_t>(remaining, 100);
      if (xSemaphoreTake(m_linkSem, pdMS_TO_TICKS(slice)) == pdTRUE &&
          m_connHandle.load() != BLE_HS_CONN_HANDLE_NONE) {
        break;
      }
    }
    if (m_connHandle.load() == BLE_HS_CONN_HANDLE_NONE) {
      ble_gap_conn_cancel();
      // INFO, not debug: at the board's log level 3 a debug line is not a record,
      // and this is the only place the lock's own reason for refusing a link
      // appears. The 21:46:47 session on 2026-12-06 spent 9,698 ms and ended
      // `connect/connect-failed` with no reason of any kind because of this.
      const int connectStatus = m_connectStatus.load();
      const bool accepted = connectStatus != 0 && connectStatus != BLE_HS_EAPP && connectStatus != BLE_HS_ETIMEOUT;
      ESP_LOGI(TAG, "connect to %s within %" PRIu32 " ms failed: %s", formatAddress(address.bytes).c_str(), timeoutMs,
               accepted ? hsErrName(connectStatus) : "no response");
      // Let the cancelled procedure finish before anything else is asked of GAP.
      gapIdle(kGapSettleMs);
      return false;
    }
    // IDF documents that connection TX power is a per-handle setting: it must
    // be set after the connection exists. The startup DEFAULT call alone does
    // not reliably cover the connected state (see applyHostTxPower()).
    applyConnectionTxPower(m_connHandle.load());
    return true;
  }

  /** Wait for the completion of the GATT operation started last. */
  bool waitGatt(uint32_t timeoutMs) {
    const int64_t start = nowUs();
    for (;;) {
      if (abortRequested()) return false;
      const uint32_t spent = elapsedMs(start);
      if (spent >= timeoutMs) return false;
      const uint32_t slice = std::min<uint32_t>(timeoutMs - spent, 100);
      if (xSemaphoreTake(m_gattSem, pdMS_TO_TICKS(slice)) == pdTRUE) return true;
    }
  }

  void resetGattWait() {
    m_gattStatus.store(0);
    while (xSemaphoreTake(m_gattSem, 0) == pdTRUE) {
    }
  }

  bool discoverService(const Budget &budget) {
    m_serviceFound.store(false);
    m_discoverError = ErrorCode::None;
    const ble_uuid_any_t service = uuid128(kServiceUuid);

    resetGattWait();
    if (ble_gattc_disc_svc_by_uuid(m_connHandle.load(), &service.u, handleSvc, this) != 0) {
      m_discoverError = ErrorCode::ServiceNotFound;
      return false;
    }
    if (!waitGatt(budget.discoverMs) || !m_serviceFound.load()) {
      m_discoverError = ErrorCode::ServiceNotFound;
      return false;
    }

    resetGattWait();
    if (ble_gattc_disc_all_chrs(m_connHandle.load(), m_serviceStart.load(), m_serviceEnd.load(), handleChr, this) != 0) {
      m_discoverError = ErrorCode::CharacteristicNotFound;
      return false;
    }
    if (!waitGatt(budget.discoverMs)) {
      m_discoverError = ErrorCode::Timeout;
      return false;
    }
    if (m_writeHandle.load() == 0 || m_notifyHandle.load() == 0) {
      ESP_LOGE(TAG, "EQIVA characteristics missing: write=%u notify=%u", m_writeHandle.load(),
               m_notifyHandle.load());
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
    m_cccdHandle.store(0);

    if (m_cccdMode.load() == CccdMode::Skip) {
      // Measured on a real lock: it answers with plain ATT Handle Notifications
      // whether or not the CCCD was ever written, and writing it is the one ATT
      // operation that makes it hang up (ATT_INSUFFICIENT_AUTHEN, then GAP reason
      // 0x20e). So this stage does nothing by default, and `notify=N` on the
      // session line is what proves the replies still arrived.
      return true;
    }

    resetGattWait();
    const int dscRc =
        ble_gattc_disc_all_dscs(m_connHandle.load(), m_notifyHandle.load(), m_serviceEnd.load(), handleDsc, this);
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
    if (m_gattStatus.load() != 0) {
      // Discovery ends with ATT_ATTR_NOT_FOUND on some stacks even when the
      // descriptors were delivered; the dump above is the evidence, not this.
      ESP_LOGD(TAG, "descriptor discovery terminated with %s", attErrName(m_gattStatus.load()));
    }
    const uint16_t cccdHandle = m_cccdHandle.load();
    if (cccdHandle == 0) {
      ESP_LOGW(TAG, "no CCCD below the notify characteristic (val=%u service=%u..%u); the lock probably "
                    "notifies without one",
               static_cast<unsigned>(m_notifyHandle.load()), static_cast<unsigned>(m_serviceStart.load()),
               static_cast<unsigned>(m_serviceEnd.load()));
      return true;
    }

    const uint8_t notifyOn[2] = {0x01, 0x00};
    resetGattWait();
    const int rc = ble_gattc_write_flat(m_connHandle.load(), cccdHandle, notifyOn, sizeof(notifyOn), handleWrite, this);
    if (rc == 0) {
      if (waitGatt(budget.subscribeMs)) {
        if (m_gattStatus.load() == 0) {
          ESP_LOGI(TAG, "notifications enabled through CCCD handle %u", static_cast<unsigned>(cccdHandle));
          return true;
        }
        ESP_LOGW(TAG, "lock refused the CCCD write at handle %u: %s", static_cast<unsigned>(cccdHandle),
                 attErrName(m_gattStatus.load()));
      } else {
        ESP_LOGW(TAG, "CCCD write at handle %u unanswered after %" PRIu16 " ms; link_up=%d",
                 static_cast<unsigned>(cccdHandle), budget.subscribeMs, linkUp() ? 1 : 0);
      }
    } else {
      ESP_LOGW(TAG, "CCCD write at handle %u not started: rc=%s link_up=%d", static_cast<unsigned>(cccdHandle),
               hsErrName(rc), linkUp() ? 1 : 0);
    }

    // A lock that refuses the CCCD often hangs up right afterwards. Give that
    // frame a moment to arrive, so "the lock dropped the link over this" and
    // "the lock let us go but will not notify" stay two different verdicts.
    vTaskDelay(pdMS_TO_TICKS(150));
    if (!linkUp()) {
      ESP_LOGW(TAG, "lock dropped the link right after the CCCD attempt (handle %u)",
               static_cast<unsigned>(cccdHandle));
      m_subscribeError = ErrorCode::SubscribeFailed;
      return false;
    }

    // The reference's shape: try a notification enable nobody waits for, then go
    // straight into the session.
    const int nrc = ble_gattc_write_no_rsp_flat(m_connHandle.load(), cccdHandle, notifyOn, sizeof(notifyOn));
    ESP_LOGW(TAG, "notifications unconfirmed (write command rc=%s); continuing into the session, which proves "
                  "whether the lock notifies anyway",
             hsErrName(nrc));
    return true;
  }

  bool writeFragment(const std::vector<uint8_t> &fragment) {
    const uint16_t connHandle = m_connHandle.load();
    const uint16_t writeHandle = m_writeHandle.load();
    if (connHandle == BLE_HS_CONN_HANDLE_NONE) {
      return false;
    }
    if (m_writeWithResponse.load()) {
      resetGattWait();
      if (ble_gattc_write_flat(connHandle, writeHandle, fragment.data(), fragment.size(), handleWrite, this) != 0) {
        return false;
      }
      return waitGatt(3000) && m_gattStatus.load() == 0;
    }
    return ble_gattc_write_no_rsp_flat(connHandle, writeHandle, fragment.data(), fragment.size()) == 0;
  }

  /** Take one notification from the queue and advance protocol state. */
  bool pumpInbound(uint32_t waitMs, Result &result) {
    if (abortRequested()) {
      result.error = ErrorCode::LocalAbort;
      return false;
    }
    Received item;
    const uint32_t slice = std::min<uint32_t>(waitMs, 100);
    if (xQueueReceive(m_rx, &item, pdMS_TO_TICKS(slice)) != pdTRUE) {
      return true;  // nothing arrived yet; the caller keeps waiting
    }
    if (item.connHandle != m_connHandle.load()) {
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
          result.error = abortRequested() ? ErrorCode::LocalAbort : ErrorCode::WriteFailed;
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
      if (abortRequested()) {
        result.error = ErrorCode::LocalAbort;
        return false;
      }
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
      if (abortRequested()) {
        result.error = ErrorCode::LocalAbort;
        return false;
      }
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
      if (abortRequested()) {
        result.error = ErrorCode::LocalAbort;
        return false;
      }
      if (!writeFragment(fragments[index])) {
        result.error = abortRequested() ? ErrorCode::LocalAbort : ErrorCode::WriteFailed;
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
    while (!m_disconnectSeen.load()) {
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
    (void)budget;
    const int64_t start = nowUs();
    if (m_connHandle.load() != BLE_HS_CONN_HANDLE_NONE && !m_persistent.load()) {
      // Terminate the BLE link directly instead of writing CLOSE_CONNECTION and
      // waiting for the lock to hang up. Measured: the lock took 500-850 ms to
      // send its disconnect after CLOSE_CONNECTION, while HCI Disconnect frees
      // the single connection slot within one link-layer event. What releases
      // the lock is the link teardown, not the courtesy message.
      dropLink();
    } else if (m_disconnectSeen.load()) {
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

  // NimBLE host callbacks and the worker task share the link/discovery state.
  // Atomics keep every field below free of C++ data races; the worker still
  // owns session and GATT sequencing decisions.
  std::atomic<uint16_t> m_connHandle{BLE_HS_CONN_HANDLE_NONE};
  std::atomic<uint16_t> m_writeHandle{0};
  std::atomic<uint16_t> m_notifyHandle{0};
  std::atomic<uint16_t> m_cccdHandle{0};
  std::atomic<bool> m_writeWithResponse{true};
  // Address of the currently held persistent link (worker-only). A persistent
  // link may only be reused for the same lock address.
  bool m_hasLinkAddress = false;
  std::array<uint8_t, 6> m_linkAddress{};
  // Per-boot GATT characteristic map, keyed by lock address; survives the link
  // deliberately so the next connection can skip service/characteristic discovery.
  bool m_hasCachedGatt = false;
  std::array<uint8_t, 6> m_cachedGattAddress{};
  uint16_t m_cachedWriteHandle = 0;
  uint16_t m_cachedNotifyHandle = 0;
  bool m_cachedWriteWithResponse = true;
  std::atomic<uint16_t> m_serviceStart{0};
  std::atomic<uint16_t> m_serviceEnd{0};
  std::atomic<bool> m_serviceFound{false};
  std::atomic<bool> m_disconnectSeen{false};
  std::atomic<int> m_connectStatus{0};
  std::atomic<int> m_connectStartRc{0};
  std::atomic<int> m_gattStatus{0};
  ErrorCode m_discoverError = ErrorCode::None;
  ErrorCode m_subscribeError = ErrorCode::None;

  std::atomic<bool> m_persistent{false};
  std::atomic<CccdMode> m_cccdMode{CccdMode::Skip};
  std::atomic<bool> m_abortRequested{false};
  std::atomic<bool> m_dropLinkRequested{false};
  /** Fragments received on the current job; reset by beginJob(). */
  std::atomic<uint16_t> m_notifyFragments{0};
  uint8_t m_ownAddrType = 0xFF;
};

namespace {
std::atomic<bool> &hostUp() {
  static std::atomic<bool> up{false};
  return up;
}

SemaphoreHandle_t &startMutex() {
  static SemaphoreHandle_t mutex = xSemaphoreCreateMutex();
  return mutex;
}

void onHostReset(int reason) {
  hostUp().store(false);
  ESP_LOGE(TAG, "NimBLE host reset, reason=%d", reason);
}

void onHostSync(void) {
  hostUp().store(true);
  ESP_LOGI(TAG, "NimBLE host synced with the controller");
}

// Map a snapped dBm value to the esp_power_level_t enum of the compiled chip.
// The level enumerations differ in range and index between ESP32 generations;
// the dBm tables in main/include/BleTxPower.hpp decide which values reach here.
esp_power_level_t blePowerLevelForDbm(int dbm) {
#if defined(CONFIG_IDF_TARGET_ESP32)
  switch (dbm) {
    case -12: return ESP_PWR_LVL_N12;
    case -9: return ESP_PWR_LVL_N9;
    case -6: return ESP_PWR_LVL_N6;
    case -3: return ESP_PWR_LVL_N3;
    case 0: return ESP_PWR_LVL_N0;
    case 3: return ESP_PWR_LVL_P3;
    case 6: return ESP_PWR_LVL_P6;
    case 9: return ESP_PWR_LVL_P9;
  }
#elif defined(CONFIG_IDF_TARGET_ESP32C6) || defined(CONFIG_IDF_TARGET_ESP32C61)
  switch (dbm) {
    case -15: return ESP_PWR_LVL_N15;
    case -12: return ESP_PWR_LVL_N12;
    case -9: return ESP_PWR_LVL_N9;
    case -6: return ESP_PWR_LVL_N6;
    case -3: return ESP_PWR_LVL_N3;
    case 0: return ESP_PWR_LVL_N0;
    case 3: return ESP_PWR_LVL_P3;
    case 6: return ESP_PWR_LVL_P6;
    case 9: return ESP_PWR_LVL_P9;
    case 12: return ESP_PWR_LVL_P12;
    case 15: return ESP_PWR_LVL_P15;
    case 18: return ESP_PWR_LVL_P18;
    case 20: return ESP_PWR_LVL_P20;
  }
#elif defined(CONFIG_IDF_TARGET_ESP32H4)
  switch (dbm) {
    case -27: return ESP_PWR_LVL_N27;
    case -24: return ESP_PWR_LVL_N24;
    case -21: return ESP_PWR_LVL_N21;
    case -18: return ESP_PWR_LVL_N18;
    case -15: return ESP_PWR_LVL_N15;
    case -12: return ESP_PWR_LVL_N12;
    case -9: return ESP_PWR_LVL_N9;
    case -6: return ESP_PWR_LVL_N6;
    case -3: return ESP_PWR_LVL_N3;
    case 0: return ESP_PWR_LVL_N0;
    case 3: return ESP_PWR_LVL_P3;
    case 6: return ESP_PWR_LVL_P6;
    case 9: return ESP_PWR_LVL_P9;
    case 12: return ESP_PWR_LVL_P12;
    case 15: return ESP_PWR_LVL_P15;
    case 18: return ESP_PWR_LVL_P18;
  }
#else
  // ESP32-S3/C2/C3/C5/H2/H21.
  switch (dbm) {
    case -24: return ESP_PWR_LVL_N24;
    case -21: return ESP_PWR_LVL_N21;
    case -18: return ESP_PWR_LVL_N18;
    case -15: return ESP_PWR_LVL_N15;
    case -12: return ESP_PWR_LVL_N12;
    case -9: return ESP_PWR_LVL_N9;
    case -6: return ESP_PWR_LVL_N6;
    case -3: return ESP_PWR_LVL_N3;
    case 0: return ESP_PWR_LVL_N0;
    case 3: return ESP_PWR_LVL_P3;
    case 6: return ESP_PWR_LVL_P6;
    case 9: return ESP_PWR_LVL_P9;
    case 12: return ESP_PWR_LVL_P12;
    case 15: return ESP_PWR_LVL_P15;
    case 18: return ESP_PWR_LVL_P18;
    case 20: return ESP_PWR_LVL_P20;
  }
#endif
  return ESP_PWR_LVL_P3;
}

/**
 * @brief Apply the configured TX power to every central-side power type.
 *
 * `ESP_BLE_PWR_TYPE_DEFAULT` only fills in types that have not been set, and
 * IDF's controller headers note that connection TX power is per connection
 * handle and only set after the link exists. SCAN and INIT are set explicitly
 * here (INIT via the enhanced API where the chip has it) and the connection
 * handle is set from applyConnectionTxPower() once GAP reports the link up.
 */
void applyHostTxPower(int txPowerDbm) {
  g_txPowerDbm.store(txPowerDbm);
#ifdef CONFIG_BT_ENABLED
  const esp_power_level_t level = blePowerLevelForDbm(txPowerDbm);
  const esp_err_t defaultErr = esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_DEFAULT, level);
  const esp_err_t scanErr = esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_SCAN, level);
#if !defined(CONFIG_IDF_TARGET_ESP32)
  const esp_err_t initErr = esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_INIT, 0, level);
#else
  const esp_err_t initErr = ESP_OK;  // classic ESP32 has no separate INIT power type
#endif
  if (defaultErr == ESP_OK && scanErr == ESP_OK && initErr == ESP_OK) {
    ESP_LOGI(TAG, "BLE TX power: %d dBm (level %d) applied to default/scan/init", txPowerDbm, (int)level);
  } else {
    ESP_LOGW(TAG, "BLE TX power %d dBm not fully applied: default=%s scan=%s init=%s", txPowerDbm,
             esp_err_to_name(defaultErr), esp_err_to_name(scanErr), esp_err_to_name(initErr));
  }
#endif
}

void applyConnectionTxPower(uint16_t connHandle) {
#ifdef CONFIG_BT_ENABLED
  const int dbm = g_txPowerDbm.load();
  if (dbm == kTxPowerUnset) {
    return;
  }
  if (connHandle > 8) {
    ESP_LOGW(TAG, "connection handle %u outside TX power table, leaving power unchanged",
             static_cast<unsigned>(connHandle));
    return;
  }
  const esp_power_level_t level = blePowerLevelForDbm(dbm);
  // ESP_BLE_PWR_TYPE_CONN_HDL0..8 are consecutive and equal to the handle.
  const esp_ble_power_type_t type =
      static_cast<esp_ble_power_type_t>(static_cast<int>(ESP_BLE_PWR_TYPE_CONN_HDL0) + connHandle);
  const esp_err_t err = esp_ble_tx_power_set(type, level);
  if (err == ESP_OK) {
    ESP_LOGI(TAG, "BLE connection TX power: %d dBm (level %d, handle %u)", dbm, (int)level,
             static_cast<unsigned>(connHandle));
  } else {
    ESP_LOGW(TAG, "BLE connection TX power %d dBm not applied (handle %u): %s", dbm,
             static_cast<unsigned>(connHandle), esp_err_to_name(err));
  }
#endif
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

bool Runner::startHost(int txPowerDbm) {
  SemaphoreHandle_t guard = startMutex();
  if (guard == nullptr) {
    return false;
  }
  xSemaphoreTake(guard, portMAX_DELAY);
  if (hostUp().load()) {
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
  applyHostTxPower(txPowerDbm);
  ble_hs_cfg.reset_cb = onHostReset;
  ble_hs_cfg.sync_cb = onHostSync;
  nimble_port_freertos_init(hostTask);
  // The host only becomes usable once it has synced with the controller, and a
  // session that fails at Stage::Radio says nothing about why. Wait briefly for
  // the sync callback and say out loud whether it arrived: this is boot-time
  // code, and a few hundred milliseconds here is cheaper than an unexplained
  // radio-unavailable on the first lock request.
  for (int attempt = 0; attempt < 60 && !hostUp().load(); ++attempt) {
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  if (!hostUp().load()) {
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
  return hostUp().load();
}

Result Runner::run(const Address &address, Action action, const Credentials &credentials, const Budget &budget,
                   const AesKey *cardKey, std::string_view userName, const AesKey *newUserKey) {
  return m_impl->run(address, action, credentials, budget, cardKey, userName, newUserKey);
}

void Runner::requestAbort() {
  m_impl->requestAbort();
}

void Runner::clearAbort() {
  m_impl->clearAbort();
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

void Runner::processPendingLinkDrop() {
  m_impl->processPendingLinkDrop();
}

void Runner::dropHeldLink() {
  m_impl->dropLinkNow();
}

}  // namespace ble
}  // namespace eqiva
