#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "eqiva/crypto.hpp"

namespace eqiva {

/**
 * @brief Credentials printed on an EQIVA Key Card.
 *
 * The QR payload is `M<12 hex address>K<32 hex card key><10 char serial>`, the
 * form used by the vendor app and by the reference implementations. What is
 * printed as human-readable text on the cards is not fixed across card
 * batches, so parsing accepts the QR payload, a separator-free variant of it,
 * and a bare 32-hex card key. Which fields were actually recovered is reported
 * separately: a card key without an address requires BLE discovery plus an
 * explicit user confirmation before registration.
 */
struct KeyCard {
  std::array<uint8_t, 6> address{};
  AesKey cardKey{};
  std::string serial;

  bool hasAddress = false;
  bool hasCardKey = false;
  bool hasSerial = false;
};

/** Which accepted input shape was recognised. */
enum class KeyCardFormat : uint8_t {
  Unknown = 0,
  FullPayload,   ///< Address, card key and, when present, serial.
  CardKeyOnly,   ///< Bare card key; the lock has to be discovered.
};

struct KeyCardParseResult {
  bool ok = false;
  KeyCard card;
  KeyCardFormat format = KeyCardFormat::Unknown;
  /** Empty on success; otherwise a wizard-safe explanation. */
  std::string error;
};

/**
 * @brief Parse one of the supported Key Card representations.
 *
 * @param input Raw user input or decoded QR payload; may contain spaces,
 *              hyphens or a trailing newline.
 */
KeyCardParseResult parseKeyCard(std::string_view input);

/** @return Lowercase colon separated MAC, e.g. "01:23:45:67:89:ab". */
std::string formatAddress(const std::array<uint8_t, 6> &address);

/** @return Lowercase hex of @p key, no separators. */
std::string hexLower(std::span<const uint8_t> key);

}  // namespace eqiva
