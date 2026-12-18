#pragma once

// Pure payload packer for AppEventLoop (L12). The event wire format is one
// host-order uint16 length prefix followed by the payload bytes, capped at 256
// bytes. Payloads over the cap are rejected with ESP_ERR_INVALID_SIZE instead
// of being silently truncated (a truncated alpaca/JSON body deserializes into
// an error far from its origin).

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "esp_err.h"

namespace app_event_payload {

inline constexpr size_t kMaxPayload = 256;
inline constexpr size_t kLengthPrefixBytes = sizeof(uint16_t);

/**
 * @brief Pack `size` bytes from `data` into `out`.
 *
 * @param outLength Receives the total packed size (prefix + payload) on success;
 *                  reset to 0 on failure.
 * @return ESP_OK, ESP_ERR_INVALID_SIZE for payloads over kMaxPayload,
 *         ESP_ERR_INVALID_ARG for missing buffers/invalid arguments.
 */
inline esp_err_t pack(const void *data, size_t size, uint8_t *out, size_t outCapacity,
                      size_t *outLength) {
  if (outLength != nullptr) {
    *outLength = 0;
  }
  if (size > kMaxPayload) {
    return ESP_ERR_INVALID_SIZE;
  }
  if (out == nullptr || outLength == nullptr || outCapacity < kLengthPrefixBytes + size) {
    return ESP_ERR_INVALID_ARG;
  }
  if (data == nullptr && size > 0) {
    return ESP_ERR_INVALID_ARG;
  }
  const uint16_t length = static_cast<uint16_t>(size);
  std::memcpy(out, &length, kLengthPrefixBytes);
  if (size > 0) {
    std::memcpy(out + kLengthPrefixBytes, data, size);
  }
  *outLength = kLengthPrefixBytes + size;
  return ESP_OK;
}

}  // namespace app_event_payload
