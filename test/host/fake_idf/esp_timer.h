#pragma once

#include <cstdint>

#include "esp_err.h"

typedef void* esp_timer_handle_t;
typedef void (*esp_timer_cb_t)(void*);

struct esp_timer_create_args_t {
  esp_timer_cb_t callback;
  void* arg;
  const char* name;
};

inline esp_err_t esp_timer_create(const esp_timer_create_args_t*, esp_timer_handle_t* out) {
  *out = reinterpret_cast<esp_timer_handle_t>(0x1);
  return ESP_OK;
}

inline esp_err_t esp_timer_delete(esp_timer_handle_t) { return ESP_OK; }
inline esp_err_t esp_timer_stop(esp_timer_handle_t) { return ESP_OK; }
inline esp_err_t esp_timer_start_once(esp_timer_handle_t, uint64_t) { return ESP_OK; }
inline bool esp_timer_is_active(esp_timer_handle_t) { return false; }
