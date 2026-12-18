#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "eqiva/crypto.hpp"
#include "eqiva/framing.hpp"
#include "eqiva/message.hpp"
#include "eqiva/types.hpp"

namespace eqiva {

/**
 * @brief Registered identity of this ESP32 on one lock.
 *
 * A lock holds up to a small number of user slots; registration assigns the id
 * and returns the key that then authenticates every session.
 */
struct Credentials {
  /** 255 means "not registered yet / let the lock choose a slot". */
  uint8_t userId = 255;
  AesKey userKey{};
  bool hasUserKey = false;
};

/**
 * @brief One EQIVA application session, transport agnostic.
 *
 * The class owns session nonces, security counters and the key material for a
 * single GATT connection. It emits the framed bytes the transport has to write
 * and turns reassembled messages into events. It performs no I/O and holds no
 * ESP-IDF state, which is what lets the pairing and command flows be tested on
 * a host against reference vectors.
 *
 * Threading: one instance per connection, used from the BLE worker task only.
 */
class Session {
public:
  struct Event {
    enum class Kind : uint8_t {
      Ignored,
      ConnectionInfo,        ///< Session initialised; counters reset.
      StatusInfo,            ///< Authoritative lock state observation.
      StatusChanged,         ///< The lock signals that its state moved; re-read.
      WriteAcknowledged,     ///< FRAGMENT_ACK for one of our multi-part writes.
      PairingAccepted,       ///< New credential is usable; see newUserKey/userId.
      PairingRejected,       ///< Lock refused the credential.
      UserNameAccepted,      ///< USER_INFO reply to USER_NAME_SET.
      SecurityFailure,       ///< Replay, bad authentication value or stray secure message.
      Unexpected,            ///< A message that does not fit the current step.
    };

    Kind kind = Kind::Ignored;
    uint8_t messageId = 0;
    StatusInfo status{};
    message::PairAnswer pairAnswer{};
    /** Valid for PairingAccepted. */
    AesKey newUserKey{};
    uint8_t userId = 255;
    uint8_t ackStatusByte = 0;
    /** Log-safe explanation; never contains key material. */
    std::string detail;
  };

  explicit Session(Credentials credentials);

  /** CONNECTION_REQUEST with a caller-supplied fresh nonce. */
  std::vector<std::vector<uint8_t>> open(const SessionNonce &localNonce);

  /** STATUS_REQUEST; the reply is STATUS_INFO. */
  std::vector<std::vector<uint8_t>> requestStatus(const DeviceTime &when);

  /** LOCK / UNLOCK / OPEN. Accepted means the motor started, not that it finished. */
  std::vector<std::vector<uint8_t>> sendCommand(Command action);

  /** Name the slot that pairing just assigned to us. */
  std::vector<std::vector<uint8_t>> setUserName(std::string_view name);

  /**
   * PAIRING_REQUEST using a Key Card and a caller-supplied new user key.
   *
   * Requires a completed open() first: the lock assigns the user slot in
   * CONNECTION_INFO, and the session nonce is needed to protect the new key.
   * The key is kept as a candidate and only reported as registered when the
   * lock accepts, so a lost reply cannot silently install a half-used key.
   * An empty return means the session is not in a state that allows pairing.
   */
  std::vector<std::vector<uint8_t>> pairWithCard(const AesKey &cardKey, const AesKey &newUserKey);

  /** pairWithCard with a freshly generated user key. */
  std::vector<std::vector<uint8_t>> pairWithCard(const AesKey &cardKey);

  /** CLOSE_CONNECTION; the caller still waits for the GAP disconnect event. */
  std::vector<std::vector<uint8_t>> closeConnection();

  /** Reply to a peer fragment that expects an acknowledgement. */
  std::vector<std::vector<uint8_t>> acknowledgeFragment(uint8_t statusByte);

  /** Handle one fully reassembled message from the lock. */
  Event onMessage(uint8_t messageId, std::span<const uint8_t> body);

  bool noncesExchanged() const {
    return m_noncesExchanged;
  }

  /** Slot the lock assigned in this session; 255 before open() completes. */
  uint8_t assignedUserId() const {
    return m_connectionInfo.userId;
  }

  const Credentials &credentials() const {
    return m_credentials;
  }

  const message::ConnectionInfo &connectionInfo() const {
    return m_connectionInfo;
  }

  uint16_t localCounter() const {
    return m_localCounter;
  }

  uint16_t remoteCounter() const {
    return m_remoteCounter;
  }

  /** True when the outgoing counter can no longer be used safely. */
  bool counterExhausted() const {
    return m_localCounter >= kMaxSecurityCounter;
  }

  static constexpr uint16_t kMaxSecurityCounter = 0xFFFFU;

private:
  std::vector<std::vector<uint8_t>> sendSecure(uint8_t messageId, std::span<const uint8_t> body);
  Event handleSecure(uint8_t messageId, std::span<const uint8_t> body);
  void rejectCandidate();

  Credentials m_credentials;
  message::ConnectionInfo m_connectionInfo{};
  SessionNonce m_localNonce{};
  bool m_noncesExchanged = false;
  uint16_t m_localCounter = 1;
  uint16_t m_remoteCounter = 0;

  // Set while a PAIRING_REQUEST is outstanding, i.e. the session is already
  // encrypting with a key the lock has not confirmed yet. The credentials from
  // before the attempt are kept so a rejection or security failure can restore
  // the working key instead of leaving the session on an unconfirmed one.
  bool m_haveCandidateKey = false;
  Credentials m_previousCredentials{};
};

}  // namespace eqiva
