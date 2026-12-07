#pragma once

#include <cstddef>
#include <cstdint>

/**
 * Heap and per-task-stack accounting, read on request rather than assumed.
 *
 * Why this exists: every task stack in this tree is a number someone chose. The
 * only evidence for it is the high-water mark, and the cost of choosing wrong
 * showed up on 2026-12-05 as a panic at 1,068 bytes of internal free
 * (docs/eqiva/BENCH.md "Memory"). The figures here are what the stack sizes get
 * set against, and they are reported by `/eqiva/status` so a bench run captures
 * them without a serial monitor.
 */
namespace memdiag {

/** FreeRTOS keeps configMAX_TASK_NAME_LEN - 1 = 15 characters of a task name. */
constexpr size_t kNameLen = 16;

/**
 * More than this firmware creates: the app's own tasks plus the ones FreeRTOS,
 * Wi-Fi, LwIP, HomeSpan, mDNS, MQTT and the NFC manager start. The caller passes
 * a fixed array so that asking how much RAM is left does not have to allocate
 * any; if the count ever reaches this, `taskStacksReported` on /eqiva/status
 * stops at it and says so.
 */
constexpr size_t kMaxTasks = 32;

struct Heap {
  /** Internal heap the allocator was handed at boot, not the linker segment. */
  uint32_t internalTotal = 0;
  uint32_t internalFree = 0;
  uint32_t internalLargest = 0;
  /** Since-boot minimum: the number that decides whether a session fits. */
  uint32_t internalLowWater = 0;
  /** Zero on targets with no PSRAM, which is most of them. */
  uint32_t psramFree = 0;
  uint32_t psramLargest = 0;
};

Heap heap() noexcept;

/**
 * Below this much free, a task is one deeper call path from a corrupt stack, and
 * the only reliable sign is a panic with a backtrace that points somewhere else.
 * The first milestone in docs/eqiva/BENCH.md already names 1 KiB for the BLE
 * worker; it is the same line for every other task.
 */
constexpr uint32_t kStackWarnBytes = 1024;

struct TaskStack {
  char name[kNameLen];
  /**
   * Least free the task has ever had since it was created, in bytes: ESP-IDF's
   * `uxTaskGetStackHighWaterMark()` scans the fill pattern byte by byte, unlike
   * upstream FreeRTOS which counts words.
   */
  uint32_t freeBytes = 0;
};

/**
 * Fills up to `max` entries, least headroom first, so `out[0]` is the task
 * closest to overflowing.
 *
 * @return entries written. Zero means no data, which includes the kernel having
 *         been built without CONFIG_FREERTOS_USE_TRACE_FACILITY - that case is
 *         "not available", not "no tasks".
 */
size_t stacks(TaskStack *out, size_t max) noexcept;

/**
 * Logs the calling task's own high-water mark, and raises a warning when that
 * mark is under kStackWarnBytes.
 *
 * Needed because `stacks()` only reports the living: the setup-AP tasks, the
 * captive-portal save, the OTA task and the HomeSpan command task exist for a
 * few seconds and then delete themselves or restart the board, so nothing can
 * ask them afterwards. Their stacks are the largest single pile of internal RAM
 * this firmware takes on demand - six tasks at 8,192 bytes - and no one has
 * ever seen how much of them is used.
 */
void reportOwnStackMark(const char *taskName) noexcept;

}  // namespace memdiag
