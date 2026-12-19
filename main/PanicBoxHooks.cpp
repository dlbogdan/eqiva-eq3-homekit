/*
 * Panic-box capture point: one --wrap around IDF's esp_system_abort.
 *
 * Why a wrap and not hook overrides (the first attempt, 124b638, silently linked
 * nothing): IDF links its component libraries as plain archives - no
 * --whole-archive anywhere in build.ninja - and libfreertos.a/libnewlib.a come
 * before libmain.a in the link. Every reference to vApplicationStackOverflowHook
 * (weak in port.c) and to __assert_func (strong in IDF's own
 * newlib/src/assert.c) was already satisfied before the linker ever looked at
 * main's archive member holding the overrides, so that member was never
 * extracted: the map shows zero references to PanicBoxHooks.cpp.obj, the ELF's
 * hook symbol is port.c's weak one (W), and panics #15-#17 went uncaptured
 * (phase=scan, no cause) even though the box's phase mirror worked.
 *
 * --wrap is order-independent: at link time every reference to esp_system_abort
 * resolves to __wrap_esp_system_abort here, whatever the archive order does -
 * and the reference to the wrapper is what forces this object to be extracted.
 * IDF's own hooks then run untouched and funnel through us:
 *
 *  - vApplicationStackOverflowHook (weak, xtensa port.c:683) builds
 *    "***ERROR*** A stack overflow in task X has been detected."
 *  - IDF's __assert_func (newlib/src/assert.c) builds
 *    "assert failed: func file:line (expr)" (cache-off safe, with the caller's
 *    return address in place of DROM strings)
 *  - __stack_chk_fail (esp_system/stack_check.c) passes
 *    "Stack smashing protect failure!"
 *
 * panicbox_capture_abort parks the string in RTC memory (cause inferred from
 * the prefix), then __real_esp_system_abort exits the board exactly the way IDF
 * would. The wrapper is plain flash code - the same safety class IDF's own hooks
 * are (they strcat/itoa from flash before calling esp_system_abort), so the
 * cache is on in every context that reaches here.
 */
#include "panic_box/PanicBox.h"

#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" {

/* The original, resolved by the linker to IDF's definition. */
void __real_esp_system_abort(const char *details) __attribute__((noreturn));

void __attribute__((noreturn)) __wrap_esp_system_abort(const char *details) {
  TaskHandle_t handle = xTaskGetCurrentTaskHandle();
  const char *task = handle != nullptr ? pcTaskGetName(handle) : nullptr;
  panicbox_capture_abort(details, static_cast<uint32_t>(xTaskGetTickCountFromISR()), task);
  __real_esp_system_abort(details);
}

}  // extern "C"
