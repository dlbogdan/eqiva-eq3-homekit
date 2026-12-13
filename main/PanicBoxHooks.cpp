/*
 * Panic-box capture points: the two hooks that put a death into RTC memory before
 * the board exits, so the boot after a panic can say which task died, in which job
 * phase, with which assert location.
 *
 * Why this file exists: every panic observed so far (fourteen of them by
 * 2026-12-13, /home/dlbogdan/eq3-watch/panic-hunt.md) is a reason-4 CPU panic
 * inside the BLE status job's window, and the backtrace goes nowhere -
 * CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT prints to UART with delay 0, this board has
 * no coredump partition, and it is sealed inside a door. Verified against ESP-IDF
 * v5.5.5 for the only capture points that exist:
 *
 *  - vApplicationStackOverflowHook is WEAK in the xtensa port
 *    (FreeRTOS-Kernel-SMP/portable/xtensa/port.c:683) and ends with
 *    esp_system_abort(); this strong definition captures first, then exits exactly
 *    the way IDF's does - same message, same call.
 *  - configASSERT(a) is assert(a) (FreeRTOSConfig.h:132), so every FreeRTOS assert -
 *    and every libc assert - goes through __assert_func. Defining it here beats
 *    picolibc's at link time; capture the location, then abort() the way picolibc
 *    would (IDF's abort -> esp_system_abort -> panic, PC in details nobody reads).
 *  - The bare-fault path (panicHandler -> panic_abort -> core reset) has no
 *    hookable entry: panic_print_str, esp_system_abort and panicHandler are all
 *    strong symbols, and esp_restart_noos() does not run shutdown handlers. A fault
 *    panic leaves only the runner's mirrored phase in the box - still a "where".
 */
#include "panic_box/PanicBox.h"

#include <cstdlib>

#include "esp_attr.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" {

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName) {
  (void)xTask;
  panicbox_capture_stack_overflow(pcTaskName, static_cast<uint32_t>(xTaskGetTickCount()));
  // IDF's weak default exits with this exact message through esp_system_abort();
  // reproduce it with plain copies - no libc printf machinery near a dying stack.
  static DRAM_ATTR char msg[160];
  const char *const prefix = "***ERROR*** A stack overflow in task ";
  const char *const name = (pcTaskName != nullptr) ? pcTaskName : "?";
  const char *const suffix = " has been detected.";
  size_t i = 0;
  for (const char *p = prefix; *p != '\0' && i + 1 < sizeof(msg); ++p) msg[i++] = *p;
  for (const char *p = name; *p != '\0' && i + 1 < sizeof(msg); ++p) msg[i++] = *p;
  for (const char *p = suffix; *p != '\0' && i + 1 < sizeof(msg); ++p) msg[i++] = *p;
  msg[i] = '\0';
  esp_system_abort(msg);
}

void __assert_func(const char *file, int line, const char *func, const char *failedexpr) {
  panicbox_capture_assert(file, line, func, failedexpr,
                          static_cast<uint32_t>(xTaskGetTickCountFromISR()));
  // The libc prints the location to stderr and aborts; the print is unreachable on
  // a sealed board, so go straight to IDF's abort() (components/newlib/src/abort.c),
  // which panics with the caller's PC. The location itself is already in the box.
  abort();
}

}  // extern "C"
