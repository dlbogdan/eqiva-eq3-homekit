#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "eqiva/crypto.hpp"
#include "eqiva/types.hpp"

namespace eqiva {

/** Wall-clock time sent to the lock in STATUS_REQUEST; the lock keeps its own clock. */
struct DeviceTime {
  uint8_t year = 0;   ///< Years since 2000.
  uint8_t month = 1;  ///< 1..12
  uint8_t day = 1;    ///< 1..31
  uint8_t hour = 0;   ///< 0..23
  uint8_t minute = 0;
  uint8_t second = 0;
};

/**
 * @brief Plaintext EQIVA message bodies.
 *
 * Functions here build or parse the body of one message. Framing (see
 * framing.hpp) and the security wrapper (see session.hpp) are separate, which
 * is what lets the whole layer be exercised off-target against reference
 * vectors.
 */
namespace message {

/** Maximum user name length accepted by the lock; names are zero padded. */
inline constexpr size_t kUserNameLen = 20;

/**
 * CONNECTION_REQUEST body: requested user id (255 while pairing so the lock
 * assigns a free slot) and our fresh 8-byte session nonce.
 */
std::vector<uint8_t> connectionRequest(uint8_t userId, const SessionNonce &localNonce);

struct ConnectionInfo {
  uint8_t userId = 255;
  SessionNonce remoteNonce{};
  uint8_t bootloaderVersion = 0;
  uint8_t applicationVersion = 0;
};

bool parseConnectionInfo(std::span<const uint8_t> body, ConnectionInfo &out);

/** STATUS_REQUEST body: 6 date/time bytes; the reply is STATUS_INFO. */
std::vector<uint8_t> statusRequest(const DeviceTime &when);

/** Parse a decrypted STATUS_INFO body. Missing trailing bytes read as zero. */
bool parseStatusInfo(std::span<const uint8_t> body, StatusInfo &out);

/** COMMAND body: one action byte. */
std::vector<uint8_t> command(Command action);

/** FRAGMENT_ACK body: the status byte of the fragment being acknowledged. */
std::vector<uint8_t> fragmentAck(uint8_t statusByte);

/** USER_NAME_SET body: user id plus a zero padded UTF-8 name. */
std::vector<uint8_t> userNameSet(uint8_t userId, std::string_view name);

/**
 * @brief Decoded answer to PAIRING_REQUEST.
 *
 * The reference implementations only establish that an answer "with security"
 * (id 0x81) lets registration continue and an answer "without security"
 * (id 0x01) does not. The meaning of the individual bits is not established,
 * so the raw byte and the two bit tests the references expose are kept as
 * evidence rather than interpreted.
 */
struct PairAnswer {
  bool withSecurity = false;
  bool accepted = false;
  bool bit7Clear = false;
  bool bit7ClearAndBit0Set = false;
  uint8_t rawFirstByte = 0;
};

bool parsePairAnswer(std::span<const uint8_t> body, bool withSecurity, PairAnswer &out);

}  // namespace message
}  // namespace eqiva
