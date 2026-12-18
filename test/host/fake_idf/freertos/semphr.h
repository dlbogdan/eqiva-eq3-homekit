#pragma once

#include "freertos/FreeRTOS.h"

typedef void* SemaphoreHandle_t;

// Host tests that use EqivaStore run single-threaded; the mutex is a no-op
// handle so the production locking calls compile unchanged.
inline SemaphoreHandle_t xSemaphoreCreateMutex() {
  static int dummy = 0;
  return &dummy;
}
inline BaseType_t xSemaphoreTake(SemaphoreHandle_t, TickType_t) { return pdTRUE; }
inline BaseType_t xSemaphoreGive(SemaphoreHandle_t) { return pdTRUE; }
