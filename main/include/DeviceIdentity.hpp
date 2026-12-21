#pragma once

#include <cstddef>
#include <string>
#include <string_view>

// One display name for the device, plus the sanitized identifier derived from
// it for endpoints that cannot carry spaces or arbitrary characters (DNS
// hostname, DHCP hostname, mDNS hostname, MQTT client id/topic prefix and
// Home Assistant discovery name).
namespace device_identity {

inline constexpr size_t kMaxDisplayNameBytes = 64;
// Arduino's NetworkManager keeps the default hostname in a 32-byte buffer
// (`char default_hostname[32]`), so an identifier longer than 31 bytes would be
// silently truncated for Wi-Fi while mDNS/MQTT kept the longer value. Keep every
// surface on the same, safely bounded value.
inline constexpr size_t kMaxIdentifierBytes = 31;

inline bool isAsciiAlnum(unsigned char c) {
  return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

inline bool isAsciiSpace(unsigned char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

// Trim leading/trailing ASCII whitespace and verify the display name is usable:
// non-empty, at most kMaxDisplayNameBytes bytes and free of control characters.
// The raw name is kept (spaces, case, punctuation and UTF-8 are allowed for
// Apple Home and the web UI); only endpoints that need a stricter format use
// makeIdentifier().
inline bool normalizeDisplayName(std::string_view input, std::string* normalized = nullptr) {
  size_t begin = 0;
  size_t end = input.size();
  while (begin < end && isAsciiSpace(static_cast<unsigned char>(input[begin]))) {
    ++begin;
  }
  while (end > begin && isAsciiSpace(static_cast<unsigned char>(input[end - 1]))) {
    --end;
  }
  if (end == begin) {
    return false;
  }
  const std::string_view trimmed = input.substr(begin, end - begin);
  if (trimmed.size() > kMaxDisplayNameBytes) {
    return false;
  }
  for (unsigned char c : trimmed) {
    if (c < 0x20 || c == 0x7f) {
      return false;
    }
  }
  if (normalized) {
    normalized->assign(trimmed.data(), trimmed.size());
  }
  return true;
}

// Build a DNS/MQTT-safe identifier from the display name:
// - ASCII letters and digits are kept as entered (hostnames are case-insensitive);
// - every run of spaces or other unsupported characters becomes one '-';
// - leading/trailing '-' are removed;
// - the result is capped at kMaxIdentifierBytes without leaving a trailing '-'.
// Returns an empty string when no usable ASCII letter/digit remains.
inline std::string makeIdentifier(std::string_view displayName) {
  std::string out;
  out.reserve(displayName.size() < kMaxIdentifierBytes ? displayName.size() : kMaxIdentifierBytes);
  bool pendingSeparator = false;
  for (unsigned char c : displayName) {
    if (isAsciiAlnum(c)) {
      if (pendingSeparator) {
        if (out.size() + 2 > kMaxIdentifierBytes) {
          break;
        }
        out.push_back('-');
        pendingSeparator = false;
      }
      if (out.size() >= kMaxIdentifierBytes) {
        break;
      }
      out.push_back(static_cast<char>(c));
    } else if (!out.empty()) {
      pendingSeparator = true;
    }
  }
  return out;
}

inline std::string identifierOrFallback(std::string_view displayName, std::string_view fallback) {
  std::string identifier = makeIdentifier(displayName);
  if (!identifier.empty()) {
    return identifier;
  }
  identifier = makeIdentifier(fallback);
  if (!identifier.empty()) {
    return identifier;
  }
  return "HomeKey";
}

}  // namespace device_identity
