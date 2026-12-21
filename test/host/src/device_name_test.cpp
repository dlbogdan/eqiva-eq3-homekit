// Host checks for the unified device name helpers: display-name validation and
// identifier sanitization (spaces/unsupported characters -> hyphens, bounded
// length, fallback).

#include "DeviceIdentity.hpp"

#include <cstdio>
#include <string>

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(expr) do { \
  ++g_checks; \
  if (!(expr)) { \
    ++g_failures; \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
  } \
} while (0)

void testDisplayNameValidation() {
  std::string normalized;
  CHECK(!device_identity::normalizeDisplayName("", &normalized));
  CHECK(!device_identity::normalizeDisplayName("   \t\n", &normalized));
  CHECK(device_identity::normalizeDisplayName("  Front Door  ", &normalized));
  CHECK(normalized == "Front Door");
  CHECK(!device_identity::normalizeDisplayName("Front\vDoor", &normalized));
  CHECK(!device_identity::normalizeDisplayName(std::string(65, 'a'), &normalized));
  CHECK(device_identity::normalizeDisplayName(std::string(64, 'a'), &normalized));
  CHECK(normalized.size() == 64);
  CHECK(!device_identity::normalizeDisplayName("Front\nDoor", &normalized));
  CHECK(!device_identity::normalizeDisplayName(std::string("Front\0Door", 10), &normalized));
  CHECK(device_identity::normalizeDisplayName("Porte d'entrée", &normalized));
  CHECK(normalized == "Porte d'entrée");
}

void testIdentifierSanitization() {
  CHECK(device_identity::makeIdentifier("Front Door") == "Front-Door");
  CHECK(device_identity::makeIdentifier("  Front   Door  ") == "Front-Door");
  CHECK(device_identity::makeIdentifier("Front-Door") == "Front-Door");
  CHECK(device_identity::makeIdentifier("Front--Door") == "Front-Door");
  CHECK(device_identity::makeIdentifier("Front_Door") == "Front-Door");
  CHECK(device_identity::makeIdentifier("Front/Door#1") == "Front-Door-1");
  CHECK(device_identity::makeIdentifier("HomeKey-ESP32") == "HomeKey-ESP32");
  CHECK(device_identity::makeIdentifier("!!!") == "");
  CHECK(device_identity::makeIdentifier("   ") == "");
  CHECK(device_identity::makeIdentifier("Café Door") == "Caf-Door");
  CHECK(device_identity::makeIdentifier("Front\tDoor") == "Front-Door");
  // A hyphen cannot become the first or last character (HomeSpan rejects it).
  CHECK(device_identity::makeIdentifier("-Front-") == "Front");
  CHECK(device_identity::makeIdentifier("-") == "");

  const std::string longName(40, 'a');
  const std::string id = device_identity::makeIdentifier(longName);
  CHECK(id.size() == device_identity::kMaxIdentifierBytes);
  const std::string longWithSpace = std::string(30, 'a') + " " + std::string(10, 'b');
  const std::string truncated = device_identity::makeIdentifier(longWithSpace);
  CHECK(truncated.size() <= device_identity::kMaxIdentifierBytes);
  CHECK(!truncated.empty() && truncated.back() != '-');
  const std::string limitWithSpace = std::string(30, 'a') + " bbbbb";
  const std::string atLimit = device_identity::makeIdentifier(limitWithSpace);
  CHECK(atLimit.size() <= device_identity::kMaxIdentifierBytes);
  CHECK(!atLimit.empty() && atLimit.back() != '-');

  CHECK(device_identity::identifierOrFallback("!!!", "HK-A1B2C3D4") == "HK-A1B2C3D4");
  CHECK(device_identity::identifierOrFallback("Front Door", "HK-A1B2C3D4") == "Front-Door");
  CHECK(device_identity::identifierOrFallback("!!!", "!!!") == "HomeKey");
}

}  // namespace

int main() {
  testDisplayNameValidation();
  testIdentifierSanitization();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
