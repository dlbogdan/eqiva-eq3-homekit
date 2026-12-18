// Host policy table for L9 (GPIO shift-width mask): pins >= 32 get a correct
// 64-bit bit, and pins >= 64 return no mask instead of shifting out of range.

#include "HardwarePolicy.hpp"

#include <cstdio>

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

void testPinBitMask() {
  CHECK(hardwarePolicy::pinBitMask(0) == (uint64_t{1} << 0));
  CHECK(hardwarePolicy::pinBitMask(1) == (uint64_t{1} << 1));
  CHECK(hardwarePolicy::pinBitMask(31) == (uint64_t{1} << 31));
  CHECK(hardwarePolicy::pinBitMask(32) == (uint64_t{1} << 32));
  CHECK(hardwarePolicy::pinBitMask(33) == (uint64_t{1} << 33));
  CHECK(hardwarePolicy::pinBitMask(47) == (uint64_t{1} << 47));
  CHECK(hardwarePolicy::pinBitMask(48) == (uint64_t{1} << 48));
  CHECK(hardwarePolicy::pinBitMask(63) == (uint64_t{1} << 63));
  CHECK(hardwarePolicy::pinBitMask(64) == 0);
  CHECK(hardwarePolicy::pinBitMask(65) == 0);
  CHECK(hardwarePolicy::pinBitMask(255) == 0);
}

void testMomentarySources() {
  // No action pin: the sentinel wins regardless of the enabled flags.
  CHECK(hardwarePolicy::momentarySourcesFor(255, 0) == 0);
  CHECK(hardwarePolicy::momentarySourcesFor(255, 1) == 0);
  CHECK(hardwarePolicy::momentarySourcesFor(255, 2) == 0);
  CHECK(hardwarePolicy::momentarySourcesFor(255, 3) == 0);
  CHECK(!hardwarePolicy::momentaryActiveForSource(255, 3, 1));
  CHECK(!hardwarePolicy::momentaryActiveForSource(255, 3, 2));
  // Upstream dummy-switch override explicitly allows no action pin.
  CHECK(hardwarePolicy::momentarySourcesFor(255, 3, true) == 3);
  CHECK(hardwarePolicy::momentaryActiveForSource(255, 1, 1, true));

  // Pin 252 | 3 would have collided with the old OR-against-255 sentinel.
  CHECK(hardwarePolicy::momentarySourcesFor(252, 3) == 3);
  CHECK(hardwarePolicy::momentarySourcesFor(252, 1) == 1);
  CHECK(hardwarePolicy::momentarySourcesFor(254, 1) == 1);
  CHECK(hardwarePolicy::momentarySourcesFor(255, 3) == 0);

  // Configured pin with each source flag; unknown bits are masked out.
  CHECK(hardwarePolicy::momentarySourcesFor(0, 0) == 0);
  CHECK(hardwarePolicy::momentarySourcesFor(0, 1) == 1);
  CHECK(hardwarePolicy::momentarySourcesFor(0, 2) == 2);
  CHECK(hardwarePolicy::momentarySourcesFor(0, 3) == 3);
  CHECK(hardwarePolicy::momentarySourcesFor(4, 0xFF) == 3);
  CHECK(hardwarePolicy::momentaryActiveForSource(4, 1, 1));
  CHECK(!hardwarePolicy::momentaryActiveForSource(4, 1, 2));
  CHECK(hardwarePolicy::momentaryActiveForSource(4, 2, 2));
  CHECK(!hardwarePolicy::momentaryActiveForSource(4, 0, 3));
  CHECK(!hardwarePolicy::momentaryActiveForSource(4, 3, 0));
}

}  // namespace

int main() {
  testPinBitMask();
  testMomentarySources();
  std::printf("hardware_policy_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
