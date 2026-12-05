// Isolated off-door test: idf.py -C test/freertos set-target esp32s3 build qemu monitor
#include "EqivaRequests.hpp"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <cassert>
#include <atomic>
#include <cstdio>

#ifdef NDEBUG
#error "The queue test requires assertions"
#endif

namespace {
EqivaRequests requests;
QueueHandle_t queue;
TaskHandle_t producer;
std::atomic<bool> consumerWoke{false};

void consume(void *) {
  uint32_t seq = 0;
  assert(xQueueReceive(queue, &seq, portMAX_DELAY) == pdTRUE);
  consumerWoke = true;
  // The higher priority consumer preempts xQueueSend, then blocks on
  // admission until the producer can commit the ID that went into the queue.
  assert(requests.snapshot().live(seq));
  xTaskNotifyGive(producer);
  vTaskDelete(nullptr);
}
}  // namespace

extern "C" void app_main() {
  queue = xQueueCreate(1, sizeof(uint32_t));
  assert(queue);
  if (esp_reset_reason() == ESP_RST_SW) {
    uint32_t seq = 0;
    assert(!xQueueReceive(queue, &seq, 0));
    assert(requests.snapshot().target == -1 && requests.snapshot().seq == 0);
    std::puts("EQIVA FreeRTOS admission: PASS");
    return;
  }
  producer = xTaskGetCurrentTaskHandle();
  assert(xTaskCreatePinnedToCore(consume, "consume", 4096, nullptr, uxTaskPriorityGet(nullptr) + 1,
                                 nullptr, xPortGetCoreID()) == pdPASS);
  auto clock = [] { return uint32_t{0}; };
  const auto first = requests.admit(0, clock, [](uint32_t seq) {
    const bool sent = xQueueSend(queue, &seq, 0) == pdTRUE;
    assert(consumerWoke); // worker ran before admission returned
    return sent;
  });
  assert(first.seq && ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000)) == 1);
  const auto send = [](uint32_t seq) { return xQueueSend(queue, &seq, 0) == pdTRUE; };
  const auto second = requests.admit(1, clock, send);
  assert(second.replaced == first.seq);
  assert(!requests.admit(0, clock, send).seq);
  assert(!requests.finish(first.seq, "failed"));
  uint32_t seq = 0;
  assert(xQueueReceive(queue, &seq, 0) == pdTRUE && seq == second.seq);
  assert(requests.snapshot().live(seq) && requests.snapshot().target == 1);
  assert(requests.finish(seq, "verified"));
  assert(requests.admit(0, clock, send).seq);
  esp_restart(); // leave an accepted unlock queued across the simulated reset
}
