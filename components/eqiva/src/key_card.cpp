#include "eqiva/key_card.hpp"

#include <cctype>

namespace eqiva {
namespace {

constexpr size_t kAddressHexLen = 12;
constexpr size_t kCardKeyHexLen = 32;
constexpr size_t kSerialLen = 10;

bool isHexChar(char c) {
  return std::isxdigit(static_cast<unsigned char>(c)) != 0;
}

uint8_t hexNibble(char c) {
  if (c >= '0' && c <= '9') {
    return static_cast<uint8_t>(c - '0');
  }
  return static_cast<uint8_t>(std::tolower(static_cast<unsigned char>(c)) - 'a' + 10);
}

bool allHex(std::string_view s) {
  for (char c : s) {
    if (!isHexChar(c)) {
      return false;
    }
  }
  return !s.empty();
}

/** Serials use the vendor alphabet [0-9A-Z]; input was upper-cased already. */
bool isSerialChar(char c) {
  return std::isupper(static_cast<unsigned char>(c)) != 0 || std::isdigit(static_cast<unsigned char>(c)) != 0;
}

void hexToBytes(std::string_view hex, uint8_t *out) {
  for (size_t i = 0; i < hex.size() / 2; ++i) {
    out[i] = static_cast<uint8_t>((hexNibble(hex[2 * i]) << 4) | hexNibble(hex[2 * i + 1]));
  }
}

}  // namespace

KeyCardParseResult parseKeyCard(std::string_view input) {
  KeyCardParseResult result;

  // Cards and QR readers differ in separators; only the token order matters.
  std::string s;
  s.reserve(input.size());
  for (char c : input) {
    if (std::isspace(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.' || c == ':') {
      continue;
    }
    s.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
  }

  if (s.empty()) {
    result.error = "The code field is empty.";
    return result;
  }

  if (s.size() >= kAddressHexLen + 2 && s[0] == 'M' && allHex(s.substr(1, kAddressHexLen)) &&
      s[1 + kAddressHexLen] == 'K') {
    const std::string_view tail = std::string_view(s).substr(2 + kAddressHexLen);
    if (tail.size() < kCardKeyHexLen) {
      result.error = "The card key after 'K' is shorter than 32 characters.";
      return result;
    }
    const std::string_view keyHex = tail.substr(0, kCardKeyHexLen);
    if (!allHex(keyHex)) {
      result.error = "The card key must be 32 hexadecimal characters.";
      return result;
    }

    result.card.hasAddress = true;
    hexToBytes(s.substr(1, kAddressHexLen), result.card.address.data());
    result.card.hasCardKey = true;
    hexToBytes(keyHex, result.card.cardKey.data());

    const std::string_view serial = tail.substr(kCardKeyHexLen);
    if (!serial.empty()) {
      if (serial.size() != kSerialLen) {
        result.error = "The serial must be exactly 10 characters when present.";
        return result;
      }
      for (char c : serial) {
        if (!isSerialChar(c)) {
          result.error = "The serial contains a character outside 0-9 and A-Z.";
          return result;
        }
      }
      result.card.serial = std::string(serial);
      result.card.hasSerial = true;
    }

    result.ok = true;
    result.format = KeyCardFormat::FullPayload;
    return result;
  }

  if (s.size() == kCardKeyHexLen + 1 && s[0] == 'K' && allHex(s.substr(1))) {
    s.erase(s.begin());
  }
  if (s.size() == kCardKeyHexLen && allHex(s)) {
    result.card.hasCardKey = true;
    hexToBytes(s, result.card.cardKey.data());
    result.ok = true;
    result.format = KeyCardFormat::CardKeyOnly;
    return result;
  }

  result.error = "Unrecognised code. Use the full Key Card payload "
                 "(M<12 hex>K<32 hex><serial>) or the 32-character card key.";
  return result;
}

std::string formatAddress(const std::array<uint8_t, 6> &address) {
  static const char *kHex = "0123456789abcdef";
  std::string out;
  out.reserve(17);
  for (size_t i = 0; i < address.size(); ++i) {
    if (i != 0) {
      out.push_back(':');
    }
    out.push_back(kHex[(address[i] >> 4) & 0x0FU]);
    out.push_back(kHex[address[i] & 0x0FU]);
  }
  return out;
}

std::string hexLower(std::span<const uint8_t> bytes) {
  static const char *kHex = "0123456789abcdef";
  std::string out;
  out.reserve(bytes.size() * 2);
  for (uint8_t byte : bytes) {
    out.push_back(kHex[(byte >> 4) & 0x0FU]);
    out.push_back(kHex[byte & 0x0FU]);
  }
  return out;
}

}  // namespace eqiva
