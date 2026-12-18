#pragma once

#include <cstdint>

typedef int gpio_num_t;

typedef enum {
  GPIO_MODE_DISABLE = 0,
  GPIO_MODE_INPUT = 1,
  GPIO_MODE_OUTPUT = 2,
  GPIO_MODE_INPUT_OUTPUT = 3,
  GPIO_MODE_OUTPUT_OD = 4,
  GPIO_MODE_INPUT_OUTPUT_OD = 5,
} gpio_mode_t;

#define GPIO_NUM_NC ((gpio_num_t)-1)
#define GPIO_NUM_MAX 48

#define GPIO_IS_VALID_GPIO(pin) ((pin) >= 0 && (pin) < GPIO_NUM_MAX)
#define GPIO_IS_VALID_OUTPUT_GPIO(pin) GPIO_IS_VALID_GPIO(pin)
