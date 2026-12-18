#pragma once

// BLE transmit-power policy, kept free of ESP-IDF headers so the host suite can
// pin the chip tables and snapping rules.
//
// The configured value is a free integer in dBm. Each ESP32 family exposes a
// different set of discrete BLE TX power levels through esp_ble_tx_power_set();
// the value the user enters is snapped to the nearest available level for the
// compiled target, and that snapped value is what gets persisted to NVS and
// pushed to the controller.
//
// Level tables follow the per-target esp_bt.h `esp_power_level_t` enums in
// ESP-IDF v5.5.6. ESP32-S3 uses the ESP32-C3 header/controller sources; C61 and
// H21 share the C6 and H2 tables respectively.

#include <array>
#include <cstddef>

namespace ble_tx_power {

// ESP32, ESP32-S2
inline constexpr std::array<int, 8> kEsp32Levels = {-12, -9, -6, -3, 0, 3, 6, 9};
// ESP32-S3, ESP32-C2, ESP32-C3, ESP32-C5, ESP32-H2, ESP32-H21
inline constexpr std::array<int, 16> kExtendedLevels = {
    -24, -21, -18, -15, -12, -9, -6, -3, 0, 3, 6, 9, 12, 15, 18, 20};
// ESP32-C6, ESP32-C61
inline constexpr std::array<int, 13> kC6Levels = {
    -15, -12, -9, -6, -3, 0, 3, 6, 9, 12, 15, 18, 20};
// ESP32-H4
inline constexpr std::array<int, 16> kH4Levels = {
    -27, -24, -21, -18, -15, -12, -9, -6, -3, 0, 3, 6, 9, 12, 15, 18};

/**
 * @brief Snap an arbitrary requested dBm value to the nearest supported level.
 *
 * Levels are sorted ascending. Exact ties resolve to the lower (quieter) level
 * so the same requested integer always maps to one deterministic, conservative
 * value. Values outside the radio's range clamp to the lowest/highest level.
 */
template <std::size_t N>
constexpr int snapToNearest(int requested, const std::array<int, N>& levels) {
  static_assert(N > 0, "BLE TX power level table must not be empty");
  int best = levels[0];
  long long bestDistance = requested >= best ? static_cast<long long>(requested) - best
                                             : static_cast<long long>(best) - requested;
  for (std::size_t i = 1; i < N; ++i) {
    const int level = levels[i];
    const long long distance = requested >= level ? static_cast<long long>(requested) - level
                                                  : static_cast<long long>(level) - requested;
    if (distance < bestDistance) {
      best = level;
      bestDistance = distance;
    }
  }
  return best;
}

#if defined(CONFIG_IDF_TARGET_ESP32)
inline constexpr auto kSupportedDbm = kEsp32Levels;
// Apply the chip's maximum: the controller used to default the connected state
// to +9 dBm regardless of the runtime DEFAULT setting, so leaving this at +3
// would silently lower range once connection TX power is applied explicitly.
inline constexpr int kDefaultDbm = 9;
#elif defined(CONFIG_IDF_TARGET_ESP32C6) || defined(CONFIG_IDF_TARGET_ESP32C61)
inline constexpr auto kSupportedDbm = kC6Levels;
inline constexpr int kDefaultDbm = 9;
#elif defined(CONFIG_IDF_TARGET_ESP32H4)
inline constexpr auto kSupportedDbm = kH4Levels;
inline constexpr int kDefaultDbm = 9;
#else
// ESP32-S3/C2/C3/C5/H2/H21 (and the host test build without a target macro).
inline constexpr auto kSupportedDbm = kExtendedLevels;
inline constexpr int kDefaultDbm = 9;
#endif

inline constexpr int snapDbm(int requested) {
  return snapToNearest(requested, kSupportedDbm);
}

inline constexpr bool isSupportedDbm(int dbm) {
  for (int level : kSupportedDbm) {
    if (level == dbm) {
      return true;
    }
  }
  return false;
}

}  // namespace ble_tx_power
