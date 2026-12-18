// Keypad GPIO ownership checks against the real KeypadManager and GPIOAllocator,
// compiled with the tiny fake IDF headers under test/host/fake_idf.
//
// Guards M7: KeypadManager must keep its leases for the keypad lifetime, roll
// back every lease if acquisition or driver creation fails, and release them in
// end() after keyboard_button_delete().

#include "GPIOAllocator.hpp"
#include "KeypadManager.hpp"

#include <cstdio>

int fake_keyboard_button_create_result = ESP_OK;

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

espConfig::misc_config_t keypad_config() {
  espConfig::misc_config_t cfg;
  cfg.keypadLayout = KeypadManager::LAYOUT_5X3;
  cfg.keypadDoorbellKey = 255;
  cfg.keypadRowPins = {4, 5, 255, 255, 255};
  cfg.keypadColumnPins = {6, 7, 255, 255};
  cfg.keypadActiveLevel = 0;
  cfg.keypadDebounceTicks = 0;
  return cfg;
}

void check_owner(uint8_t pin, const char* expected) {
  auto owner = GPIOAllocator::instance().owner_of(pin);
  CHECK(owner.has_value());
  if (owner) CHECK(*owner == expected);
  CHECK(GPIOAllocator::instance().status_of(pin).claimed());
}

void check_free(uint8_t pin) {
  CHECK(!GPIOAllocator::instance().status_of(pin).claimed());
  CHECK(!GPIOAllocator::instance().owner_of(pin).has_value());
}

void check_keypad_pins_released() {
  for (uint8_t pin = 4; pin <= 7; ++pin) check_free(pin);
}

}  // namespace

int main() {
  auto& allocator = GPIOAllocator::instance();
  const auto cfg = keypad_config();

  // Active keypad owns all configured rows and columns and the allocator sees
  // the claims when another consumer validates the same pin.
  {
    KeypadManager keypad;
    CHECK(keypad.begin(cfg));
    check_owner(4, "KEYPAD_ROW");
    check_owner(5, "KEYPAD_ROW");
    check_owner(6, "KEYPAD_COL");
    check_owner(7, "KEYPAD_COL");

    auto verdict = allocator.validate(gpio_num_t(4), GPIO_MODE_OUTPUT,
                                      GPIOAllocator::PinRole::GpioOut,
                                      GPIOAllocator::PinConsumer::HomeKit);
    CHECK(!verdict.has_value());
    if (!verdict) CHECK(verdict.error() == GPIOAllocator::ALREADY_OWNED);

    keypad.end();
    check_keypad_pins_released();
  }

  // Partial acquisition failure rolls back rows already claimed and leaves the
  // conflicting owner alone.
  {
    auto blocker = allocator.acquire(gpio_num_t(7), GPIO_MODE_INPUT,
                                     GPIOAllocator::PinRole::GpioIn,
                                     GPIOAllocator::PinConsumer::Nfc, "BLOCKER");
    CHECK(blocker.has_value());
    KeypadManager keypad;
    CHECK(!keypad.begin(cfg));
    check_free(4);
    check_free(5);
    check_free(6);
    check_owner(7, "BLOCKER");
  }
  check_keypad_pins_released();

  // Driver creation failure releases the acquired leases; a retry can succeed.
  {
    fake_keyboard_button_create_result = ESP_FAIL;
    KeypadManager keypad;
    CHECK(!keypad.begin(cfg));
    check_keypad_pins_released();

    fake_keyboard_button_create_result = ESP_OK;
    CHECK(keypad.begin(cfg));
    check_owner(4, "KEYPAD_ROW");
    check_owner(7, "KEYPAD_COL");
    keypad.end();
    check_keypad_pins_released();
  }

  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
