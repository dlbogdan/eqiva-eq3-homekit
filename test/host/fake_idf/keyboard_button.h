#pragma once

#include <cstdint>

#include "esp_err.h"

typedef void* keyboard_btn_handle_t;

struct keyboard_btn_key_data_t {
  uint8_t output_index;
  uint8_t input_index;
};

struct keyboard_btn_report_t {
  uint8_t key_pressed_num;
  keyboard_btn_key_data_t key_data[1];
};

typedef void (*keyboard_btn_cb_t)(keyboard_btn_handle_t, keyboard_btn_report_t, void*);

struct keyboard_btn_cb_config_t {
  int event;
  keyboard_btn_cb_t callback;
  void* user_data;
};

enum { KBD_EVENT_PRESSED = 0 };

struct keyboard_btn_config_t {
  const int* output_gpios;
  const int* input_gpios;
  uint32_t output_gpio_num;
  uint32_t input_gpio_num;
  uint8_t active_level;
  uint8_t debounce_ticks;
  uint16_t ticks_interval;
};

// Set by the test before KeypadManager::begin() to exercise the driver-create
// failure rollback path.
extern int fake_keyboard_button_create_result;

inline esp_err_t keyboard_button_create(const keyboard_btn_config_t* cfg,
                                        keyboard_btn_handle_t* handle) {
  if (fake_keyboard_button_create_result != ESP_OK) {
    return fake_keyboard_button_create_result;
  }
  if (!cfg || !handle || cfg->output_gpio_num == 0 || cfg->input_gpio_num == 0) {
    return ESP_FAIL;
  }
  *handle = reinterpret_cast<keyboard_btn_handle_t>(0x1);
  return ESP_OK;
}

inline esp_err_t keyboard_button_delete(keyboard_btn_handle_t) { return ESP_OK; }

inline esp_err_t keyboard_button_register_cb(keyboard_btn_handle_t,
                                             const keyboard_btn_cb_config_t&,
                                             void*) {
  return ESP_OK;
}
