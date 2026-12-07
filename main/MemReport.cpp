#include "MemReport.hpp"

#include <algorithm>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace memdiag {

namespace {
constexpr const char *TAG = "mem";
}

Heap heap() noexcept {
  Heap h;
  h.internalTotal = heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
  h.internalFree = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  h.internalLargest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  h.internalLowWater = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
  h.psramFree = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  h.psramLargest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
  return h;
}

size_t stacks(TaskStack *out, size_t max) noexcept {  if (out == nullptr || max == 0) {
    return 0;
  }
#if !configUSE_TRACE_FACILITY
  static_cast<void>(out);
  static_cast<void>(max);
  return 0;
#else
  // The enumeration buffer is deliberately not on the internal heap: this is
  // called from the request that reports how much internal heap is left, and
  // CONFIG_SPIRAM_USE_MALLOC plus a PSRAM board means the preference is real.
  const size_t requested = kMaxTasks < max ? kMaxTasks : max;
  TaskStatus_t *statuses = static_cast<TaskStatus_t *>(
      heap_caps_malloc_prefer(requested * sizeof(TaskStatus_t), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL));
  if (statuses == nullptr) {
    return 0;
  }

  const UBaseType_t reported = uxTaskGetSystemState(statuses, static_cast<UBaseType_t>(requested), nullptr);
  size_t count = 0;
  for (UBaseType_t i = 0; i < reported && count < max; ++i) {
    const char *name = statuses[i].pcTaskName != nullptr ? statuses[i].pcTaskName : "?";
    std::strncpy(out[count].name, name, kNameLen - 1);
    out[count].name[kNameLen - 1] = '\0';
    out[count].freeBytes = static_cast<uint32_t>(statuses[i].usStackHighWaterMark);
    ++count;
  }
  heap_caps_free(statuses);

  // Least headroom first: the caller wants to know which task is about to
  // overflow, not which one started last.
  std::sort(out, out + count, [](const TaskStack &a, const TaskStack &b) { return a.freeBytes < b.freeBytes; });
  return count;
#endif
}

void reportOwnStackMark(const char *taskName) noexcept {
#if !INCLUDE_uxTaskGetStackHighWaterMark
  static_cast<void>(taskName);
#else
  const unsigned long freeBytes = static_cast<unsigned long>(uxTaskGetStackHighWaterMark(nullptr));
  if (freeBytes < kStackWarnBytes) {
    ESP_LOGW(TAG, "task %s ends with %lu B of its stack unused: that is the margin a deeper call "
                  "path on this task never gets",
             taskName, freeBytes);
  } else {
    ESP_LOGI(TAG, "task %s ends with %lu B of its stack unused", taskName, freeBytes);
  }
#endif
}

}  // namespace memdiag
