#pragma once

// Pure policy helpers for GPIO bit masks (L9). Kept free of ESP-IDF/FreeRTOS
// types so the host suite can pin the table.

#include <cstdint>

namespace hardwarePolicy {

/**
 * @brief Safe 64-bit mask for a GPIO pin number.
 *
 * Returns 0 for pin numbers outside the representable 0..63 range instead of
 * shifting by >= 64 (undefined behaviour); callers treat 0 as "no bit".
 */
inline uint64_t pinBitMask(uint8_t pin) {
  if (pin >= 64U) {
    return 0;
  }
  return uint64_t{1} << pin;
}

/** Mask of the defined momentary sources (HomeKit + HomeKey). */
inline constexpr uint8_t kMomentarySourceMask = 0x03;

/**
 * @brief Resolve the configured momentary re-lock sources (L14).
 *
 * The absent-pin sentinel is 255 (`PIN_UNSET`) and is checked explicitly rather
 * than by OR-ing it with the source flags: `pin | flags == 255` also matches a
 * configured pin in 252..255, which silently disabled the momentary timer.
 * `allowWithoutPin` preserves the upstream dummy-switch override (the fork no
 * longer has that mode and leaves it false). Unknown source bits are masked to
 * the two defined sources.
 */
inline uint8_t momentarySourcesFor(uint8_t gpioActionPin, uint8_t momentaryEnabled,
                                   bool allowWithoutPin = false) {
  if (gpioActionPin == 255 && !allowWithoutPin) {
    return 0;
  }
  return static_cast<uint8_t>(momentaryEnabled & kMomentarySourceMask);
}

/**
 * @brief Whether an unlock from `sourceMask` should arm the momentary timer.
 */
inline bool momentaryActiveForSource(uint8_t gpioActionPin, uint8_t momentaryEnabled,
                                     uint8_t sourceMask, bool allowWithoutPin = false) {
  return (momentarySourcesFor(gpioActionPin, momentaryEnabled, allowWithoutPin) &
          sourceMask) != 0;
}

}  // namespace hardwarePolicy
