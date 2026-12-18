// Host tests for the AppEventLoop payload packer (L12): exact boundaries at
// 0/1/256/257 bytes, oversized payloads rejected without writing/truncating,
// and invalid buffer arguments reported instead of corrupting the event.

#include "AppEventPayload.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(x) do { \
  ++g_checks; \
  if (!(x)) { \
    ++g_failures; \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
  } \
} while (0)

uint16_t decodedLength(const uint8_t* buffer) {
  uint16_t length = 0;
  std::memcpy(&length, buffer, sizeof(length));
  return length;
}

void testBoundaries() {
  uint8_t buffer[app_event_payload::kLengthPrefixBytes + app_event_payload::kMaxPayload];
  size_t packed = 123;

  // Zero-length payload: just the length prefix.
  std::memset(buffer, 0xAA, sizeof(buffer));
  CHECK(app_event_payload::pack(nullptr, 0, buffer, sizeof(buffer), &packed) == ESP_OK);
  CHECK(packed == 2);
  CHECK(decodedLength(buffer) == 0);

  // One byte.
  const uint8_t one = 0x5A;
  std::memset(buffer, 0xAA, sizeof(buffer));
  CHECK(app_event_payload::pack(&one, 1, buffer, sizeof(buffer), &packed) == ESP_OK);
  CHECK(packed == 3);
  CHECK(decodedLength(buffer) == 1);
  CHECK(buffer[2] == one);

  // Exact capacity boundary (256 bytes) is accepted and copied verbatim.
  std::vector<uint8_t> payload(256);
  for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<uint8_t>(i);
  std::memset(buffer, 0xAA, sizeof(buffer));
  CHECK(app_event_payload::pack(payload.data(), payload.size(), buffer, sizeof(buffer), &packed) == ESP_OK);
  CHECK(packed == sizeof(buffer));
  CHECK(decodedLength(buffer) == 256);
  CHECK(std::memcmp(buffer + 2, payload.data(), payload.size()) == 0);

  // 257 bytes is rejected as an error and leaves the output untouched.
  payload.push_back(0xEE);
  std::memset(buffer, 0xAA, sizeof(buffer));
  packed = 123;
  CHECK(app_event_payload::pack(payload.data(), payload.size(), buffer, sizeof(buffer), &packed) ==
        ESP_ERR_INVALID_SIZE);
  CHECK(packed == 0);
  bool untouched = true;
  for (uint8_t byte : buffer) {
    if (byte != 0xAA) untouched = false;
  }
  CHECK(untouched);

  // Far oversized also rejected without overflow.
  CHECK(app_event_payload::pack(payload.data(), 4096, buffer, sizeof(buffer), &packed) ==
        ESP_ERR_INVALID_SIZE);
  CHECK(packed == 0);
}

void testInvalidArguments() {
  uint8_t buffer[app_event_payload::kLengthPrefixBytes + app_event_payload::kMaxPayload];
  const uint8_t byte = 1;
  size_t packed = 99;

  CHECK(app_event_payload::pack(&byte, 1, nullptr, sizeof(buffer), &packed) == ESP_ERR_INVALID_ARG);
  CHECK(packed == 0);
  packed = 99;
  CHECK(app_event_payload::pack(&byte, 1, buffer, sizeof(buffer), nullptr) == ESP_ERR_INVALID_ARG);
  CHECK(app_event_payload::pack(nullptr, 1, buffer, sizeof(buffer), &packed) == ESP_ERR_INVALID_ARG);
  CHECK(packed == 0);

  // Too small output capacities, including the off-by-one below 257.
  CHECK(app_event_payload::pack(&byte, 1, buffer, 2, &packed) == ESP_ERR_INVALID_ARG);
  CHECK(packed == 0);
  std::vector<uint8_t> payload(256, 0x11);
  CHECK(app_event_payload::pack(payload.data(), 256, buffer, sizeof(buffer) - 1, &packed) ==
        ESP_ERR_INVALID_ARG);
  CHECK(packed == 0);
  CHECK(app_event_payload::pack(payload.data(), 256, buffer, sizeof(buffer), &packed) == ESP_OK);
  CHECK(packed == sizeof(buffer));
}

}  // namespace

int main() {
  testBoundaries();
  testInvalidArguments();
  std::printf("app_event_payload_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
