// Host policy tests for BLE transmit-power snapping: each chip table's exact
// levels, nearest-level rounding, deterministic tie-breaking (lower level),
// clamping at the ends and a valid default for the compiled target.

#include "BleTxPower.hpp"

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

template <std::size_t N>
void checkExactLevels(const std::array<int, N>& levels) {
  for (int level : levels) {
    CHECK(ble_tx_power::snapToNearest(level, levels) == level);
  }
}

void testEsp32Table() {
  const auto& levels = ble_tx_power::kEsp32Levels;
  CHECK(levels.front() == -12);
  CHECK(levels.back() == 9);
  checkExactLevels(levels);
  CHECK(ble_tx_power::snapToNearest(-10, levels) == -9);
  CHECK(ble_tx_power::snapToNearest(-11, levels) == -12);
  CHECK(ble_tx_power::snapToNearest(1, levels) == 0);
  CHECK(ble_tx_power::snapToNearest(2, levels) == 3);
  CHECK(ble_tx_power::snapToNearest(100, levels) == 9);
  CHECK(ble_tx_power::snapToNearest(-100, levels) == -12);
}

void testExtendedTable() {
  const auto& levels = ble_tx_power::kExtendedLevels;
  CHECK(levels.front() == -24);
  CHECK(levels.back() == 20);
  checkExactLevels(levels);
  CHECK(ble_tx_power::snapToNearest(-30, levels) == -24);
  CHECK(ble_tx_power::snapToNearest(-23, levels) == -24);
  CHECK(ble_tx_power::snapToNearest(-22, levels) == -21);
  CHECK(ble_tx_power::snapToNearest(1, levels) == 0);
  CHECK(ble_tx_power::snapToNearest(17, levels) == 18);
  // 19 is equidistant from 18 and 20: ties go to the lower level.
  CHECK(ble_tx_power::snapToNearest(19, levels) == 18);
  CHECK(ble_tx_power::snapToNearest(30, levels) == 20);
}

void testC6Table() {
  const auto& levels = ble_tx_power::kC6Levels;
  CHECK(levels.front() == -15);
  CHECK(levels.back() == 20);
  checkExactLevels(levels);
  CHECK(ble_tx_power::snapToNearest(-100, levels) == -15);
  CHECK(ble_tx_power::snapToNearest(-14, levels) == -15);
  CHECK(ble_tx_power::snapToNearest(-13, levels) == -12);
  CHECK(ble_tx_power::snapToNearest(19, levels) == 18);
  CHECK(ble_tx_power::snapToNearest(100, levels) == 20);
}

void testH4Table() {
  const auto& levels = ble_tx_power::kH4Levels;
  CHECK(levels.front() == -27);
  CHECK(levels.back() == 18);
  checkExactLevels(levels);
  CHECK(ble_tx_power::snapToNearest(-100, levels) == -27);
  CHECK(ble_tx_power::snapToNearest(-25, levels) == -24);
  CHECK(ble_tx_power::snapToNearest(19, levels) == 18);
  CHECK(ble_tx_power::snapToNearest(100, levels) == 18);
}

void testCompiledTargetDefault() {
  CHECK(ble_tx_power::isSupportedDbm(ble_tx_power::kDefaultDbm));
  CHECK(ble_tx_power::snapDbm(ble_tx_power::kDefaultDbm) == ble_tx_power::kDefaultDbm);
  CHECK(ble_tx_power::isSupportedDbm(ble_tx_power::snapDbm(1000)));
  CHECK(ble_tx_power::isSupportedDbm(ble_tx_power::snapDbm(-1000)));
}

}  // namespace

int main() {
  testEsp32Table();
  testExtendedTable();
  testC6Table();
  testH4Table();
  testCompiledTargetDefault();
  std::printf("ble_tx_power_test: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
