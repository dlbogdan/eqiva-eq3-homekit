#pragma once

#include "hal/gpio_types.h"

inline void gpio_reset_pin(gpio_num_t) {}
inline void gpio_set_direction(gpio_num_t, gpio_mode_t) {}
inline void gpio_set_level(gpio_num_t, uint32_t) {}
inline int gpio_get_level(gpio_num_t) { return 0; }
inline void gpio_pullup_en(gpio_num_t) {}
inline void gpio_pullup_dis(gpio_num_t) {}
inline void gpio_pulldown_en(gpio_num_t) {}
inline void gpio_pulldown_dis(gpio_num_t) {}
