#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace eqiva {

/**
 * @namespace msg
 * @brief Message type identifiers exchanged on the EQIVA GATT characteristics.
 *
 * Bit 7 of the identifier marks the message as "secure": the body is encrypted
 * and the message carries a trailing 16-bit security counter plus a 4-byte
 * authentication value. The identifiers and their payloads follow the protocol
 * described by the ISC-licensed *keyble* project (oyooyo/keyble), which itself
 * documents them against the original Android application classes.
 */
namespace msg {

inline constexpr uint8_t kAnswerWithSecurity = 0x81;
inline constexpr uint8_t kAnswerWithoutSecurity = 0x01;
inline constexpr uint8_t kCloseConnection = 0x06;
inline constexpr uint8_t kCommand = 0x87;
inline constexpr uint8_t kConnectionInfo = 0x03;
inline constexpr uint8_t kConnectionRequest = 0x02;
inline constexpr uint8_t kFragmentAck = 0x00;
inline constexpr uint8_t kMountOptionsSet = 0x86;
inline constexpr uint8_t kPairingRequest = 0x04;
inline constexpr uint8_t kStatusChangedNotification = 0x05;
inline constexpr uint8_t kStatusInfo = 0x83;
inline constexpr uint8_t kStatusRequest = 0x82;
inline constexpr uint8_t kUserInfo = 0x8F;
inline constexpr uint8_t kUserNameSet = 0x90;

/** @return true when the message body is encrypted and authenticated. */
inline constexpr bool isSecure(uint8_t id) {
  return (id & 0x80U) != 0U;
}

/** @return Stable, log-safe label for a message identifier. */
const char *name(uint8_t id);

}  // namespace msg

/**
 * @brief Mechanical state reported by the lock in STATUS_INFO.
 *
 * The numeric values are the wire values; 0 is what the lock reports when it
 * cannot determine the position, which is not the same as "we have not looked".
 */
enum class LockStatus : uint8_t {
  Unknown = 0,
  Moving = 1,
  Unlocked = 2,
  Locked = 3,
  Opened = 4,
};

/** @return Human readable label for a lock status, for logs and telemetry. */
const char *statusName(LockStatus status);

/**
 * @brief Motor actions accepted by the COMMAND message.
 *
 * OPEN is exposed for diagnostics only: the HomeKit product in this project
 * uses the bolt actions LOCK and UNLOCK.
 */
enum class Command : uint8_t {
  Lock = 0,
  Unlock = 1,
  Open = 2,
};

/** @return Human readable label for a command. */
const char *commandName(Command command);

/**
 * @brief Decoded STATUS_INFO payload.
 *
 * Only the bits with an agreed meaning in the reference implementations are
 * decoded. The raw bytes are kept so a bench run can record evidence without a
 * firmware reflashes when a lock firmware uses bits we do not model yet.
 */
struct StatusInfo {
  static constexpr size_t kMaxRawLen = 16;

  LockStatus status = LockStatus::Unknown;
  bool batteryLow = false;
  bool pairingAllowed = false;
  /** Coarse permission class of the credential that opened the session. */
  uint8_t userRightType = 0;
  /**
   * Bits the lock set that no reference implementation gives a name to:
   * byte 0 in bits 0..15, byte 1 in bits 16..23, byte 2 in bits 24..31.
   * Diagnostics only; never used to derive lock state.
   */
  uint32_t unknownBits = 0;
  std::array<uint8_t, kMaxRawLen> raw{};
  size_t rawLen = 0;
};

/**
 * @brief Stage of a lock session at which a result was produced.
 *
 * Stage plus ErrorCode is the unit of measurement for the bench milestones:
 * timings and failures must be attributable without re-reading protocol traces.
 */
enum class Stage : uint8_t {
  None = 0,
  Radio,          ///< BLE controller/host bring-up
  Scan,           ///< Locating the registered peer by address
  Connect,        ///< GAP connection established or failed
  Discover,       ///< GATT service and characteristic discovery
  Subscribe,      ///< Notification subscription on the receive characteristic
  SessionInit,    ///< CONNECTION_REQUEST / CONNECTION_INFO exchange
  Write,          ///< Writing message fragments to the lock
  Response,       ///< Waiting for the message the lock should send back
  Command,        ///< COMMAND message accepted or rejected by the lock
  Close,          ///< CLOSE_CONNECTION and link teardown
  Disconnect,     ///< Waiting for the GAP disconnect event
  Local,          ///< Our own queue, deadline or memory guard
};

const char *stageName(Stage stage);

/**
 * @brief Failure categories, deliberately separated from ESP-IDF error codes.
 *
 * A link failure is never reported as a mechanical fault: callers map these to
 * HomeKit state only through the state policy, never directly.
 */
enum class ErrorCode : uint8_t {
  None = 0,
  // Radio and resources
  RadioUnavailable,
  NoResources,
  // Peer and link
  PeerNotFound,
  ConnectFailed,
  LinkBusy,          ///< Another central (e.g. the vendor app) holds the lock
  LinkLost,
  // GATT
  ServiceNotFound,
  CharacteristicNotFound,
  SubscribeFailed,
  WriteFailed,
  // Protocol and security
  SessionRejected,
  SecurityReplay,
  AuthenticationFailed,
  UnexpectedMessage,
  Protocol,
  // Credentials and registration
  NotRegistered,
  BadCredential,
  PairingModeExpired,
  PairingRejected,
  NoFreeSlot,
  // Timing and control
  Timeout,
  Busy,
  Expired,
  LocalAbort,
  InvalidArgument,
  /**
   * @brief The lock was asked to move the bolt and the motion did not happen.
   *
   * Split from a link failure on purpose: the session reached the lock, the
   * COMMAND was written, and the lock either reported the bolt still where the
   * command found it, or came to rest in a position nobody asked for. `Result`
   * says which, through `motionSeen`.
   */
  ActuationFailed,
};

const char *errorName(ErrorCode error);

}  // namespace eqiva
