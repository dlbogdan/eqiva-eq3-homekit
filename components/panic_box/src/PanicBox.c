#include "panic_box/PanicBox.h"

#include <stdbool.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_debug_helpers.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

typedef struct {
  uint32_t magic;
  uint32_t version;
  uint32_t bootCount;
  uint32_t livePhase;
  panicbox_record_t record;
  panicbox_alloc_t alloc;
} panicbox_rtc_t;

/*
 * RTC slow memory survives every reset but a power cut. RTC_NOINIT_ATTR keeps the
 * startup code from ever touching it; the magic field is what separates a real
 * capture from power-on garbage.
 */
RTC_NOINIT_ATTR static panicbox_rtc_t s_rtc;
static panicbox_snapshot_t s_snap;

/* Bounded string ops - no libc printf machinery near a dying board. */
static bool pb_starts_with(const char *s, const char *prefix) {
  while (*prefix != '\0') {
    if (*s++ != *prefix++) {
      return false;
    }
  }
  return true;
}

/* Copy src into dst (cap includes the NUL), stopping at NUL or at `stop`. */
static void pb_copy_until(char *dst, size_t cap, const char *src, const char *stop) {
  size_t i = 0;
  while (i + 1 < cap && src[i] != '\0' && (stop == NULL || !pb_starts_with(src + i, stop))) {
    dst[i] = src[i];
    ++i;
  }
  dst[i] = '\0';
}

/* Xtensa return addresses carry the window increment in the top two bits. */
static uint32_t pb_norm_pc(uint32_t pc) {
  if (pc & 0x80000000u) {
    pc = (pc & 0x3fffffffu) | 0x40000000u;
  }
  return pc - 3u;
}

static uint32_t pb_backtrace(uint32_t *out, uint32_t max) {
  if (out == NULL || max == 0) {
    return 0;
  }
  esp_backtrace_frame_t frame = {0};
  esp_backtrace_get_start(&frame.pc, &frame.sp, &frame.next_pc);
  uint32_t n = 0;
  if (frame.pc != 0) {
    out[n++] = pb_norm_pc(frame.pc);
  }
  while (n < max && frame.next_pc != 0 && esp_backtrace_get_next_frame(&frame)) {
    if (frame.pc != 0) {
      out[n++] = pb_norm_pc(frame.pc);
    }
  }
  return n;
}

static const char *pb_current_task_name(void) {
  if (xPortInIsrContext()) {
    return NULL;
  }
  TaskHandle_t handle = xTaskGetCurrentTaskHandle();
  if (handle == NULL) {
    return NULL;
  }
  return pcTaskGetName(handle);
}

void panicbox_init(void) {
  if (s_rtc.magic != PANICBOX_MAGIC || s_rtc.version != PANICBOX_VERSION) {
    s_rtc.magic = PANICBOX_MAGIC;
    s_rtc.version = PANICBOX_VERSION;
    s_rtc.bootCount = 0;
    s_rtc.livePhase = PANICBOX_PHASE_NONE;
    memset(&s_rtc.record, 0, sizeof(s_rtc.record));
    memset(&s_rtc.alloc, 0, sizeof(s_rtc.alloc));
  }
  /* Keep last boot's failed allocation visible on the new boot before clearing
   * the live slot. The callback below fills it again for this boot. */
  s_snap.alloc = s_rtc.alloc;
  memset(&s_rtc.alloc, 0, sizeof(s_rtc.alloc));
  ++s_rtc.bootCount;
  s_snap.present = (s_rtc.record.serial != 0) ? 1u : 0u;
  s_snap.bootCount = s_rtc.bootCount;
  s_snap.resetReason = (uint32_t)esp_reset_reason();
  s_snap.lastPhaseAtBoot = s_rtc.livePhase;
  s_snap.record = s_rtc.record;
  heap_caps_register_failed_alloc_callback(panicbox_alloc_failed);
}

void panicbox_set_phase(uint32_t phase) { s_rtc.livePhase = phase; }

static void capture_begin(panicbox_record_t *r, uint32_t cause, uint32_t tick) {
  const uint32_t serial = r->serial + 1;
  memset(r, 0, sizeof(*r));
  r->magic = PANICBOX_MAGIC;
  r->version = PANICBOX_VERSION;
  r->serial = serial;
  r->cause = cause;
  r->phase = s_rtc.livePhase;
  r->tick = tick;
  r->diedOnBoot = s_rtc.bootCount;
}

/* The exact strings IDF's own hooks build before calling esp_system_abort. */
#define PB_OVERFLOW_PREFIX "***ERROR*** A stack overflow in task "
#define PB_OVERFLOW_SUFFIX " has been detected."
#define PB_ASSERT_PREFIX "assert failed: "

void panicbox_capture_abort(const char *details, uint32_t tick, const char *task) {
  panicbox_record_t *r = &s_rtc.record;
  if (details == NULL) {
    return;
  }
  if (pb_starts_with(details, PB_OVERFLOW_PREFIX)) {
    capture_begin(r, PANICBOX_CAUSE_STACK_OVERFLOW, tick);
    pb_copy_until(r->task, sizeof(r->task), details + (sizeof(PB_OVERFLOW_PREFIX) - 1),
                  PB_OVERFLOW_SUFFIX);
  } else if (pb_starts_with(details, PB_ASSERT_PREFIX)) {
    capture_begin(r, PANICBOX_CAUSE_ASSERT, tick);
    if (task != NULL) pb_copy_until(r->task, sizeof(r->task), task, NULL);
    pb_copy_until(r->assertion, sizeof(r->assertion), details + (sizeof(PB_ASSERT_PREFIX) - 1),
                  NULL);
    if (!xPortInIsrContext()) {
      r->backtraceLen = pb_backtrace(r->backtrace, PANICBOX_BACKTRACE_LEN);
    }
  } else {
    capture_begin(r, PANICBOX_CAUSE_OTHER, tick);
    if (task != NULL) pb_copy_until(r->task, sizeof(r->task), task, NULL);
    pb_copy_until(r->assertion, sizeof(r->assertion), details, NULL);
    /* Skip the backtrace for overflowed stacks; abort/assert stacks are sound. */
    if (!xPortInIsrContext()) {
      r->backtraceLen = pb_backtrace(r->backtrace, PANICBOX_BACKTRACE_LEN);
    }
  }
}

void panicbox_alloc_failed(size_t size, uint32_t caps, const char *function_name) {
  panicbox_alloc_t *a = &s_rtc.alloc;
  if (a->bootCount != s_rtc.bootCount) {
    memset(a, 0, sizeof(*a));
    a->bootCount = s_rtc.bootCount;
  }
  ++a->count;
  a->size = (uint32_t)size;
  a->caps = caps;
  pb_copy_until(a->func, sizeof(a->func), function_name != NULL ? function_name : "", NULL);
  const char *task = pb_current_task_name();
  if (task != NULL) {
    pb_copy_until(a->task, sizeof(a->task), task, NULL);
  }
  a->freeDefault = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_DEFAULT);
  a->largestDefault = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT);
  a->lowDefault = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_DEFAULT);
  a->freeInternal = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  a->largestInternal = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  if (!xPortInIsrContext()) {
    a->backtraceLen = pb_backtrace(a->backtrace, PANICBOX_BACKTRACE_LEN);
  }
  s_snap.alloc = *a;
}

void panicbox_snapshot(panicbox_snapshot_t *out) {
  if (out != NULL) {
    *out = s_snap;
  }
}

const char *panicbox_cause_name(uint32_t cause) {
  switch (cause) {
    case PANICBOX_CAUSE_STACK_OVERFLOW: return "stack-overflow";
    case PANICBOX_CAUSE_ASSERT: return "assert";
    case PANICBOX_CAUSE_OTHER: return "abort";
    default: return "none";
  }
}

const char *panicbox_phase_name(uint32_t phase) {
  switch (phase) {
    case PANICBOX_PHASE_START: return "start";
    case PANICBOX_PHASE_CONNECT: return "connect";
    case PANICBOX_PHASE_SCAN: return "scan";
    case PANICBOX_PHASE_LINK: return "link";
    case PANICBOX_PHASE_DISCOVER: return "discover";
    case PANICBOX_PHASE_SUBSCRIBE: return "subscribe";
    case PANICBOX_PHASE_ACTION: return "action";
    case PANICBOX_PHASE_CLOSE: return "close";
    default: return "none";
  }
}
