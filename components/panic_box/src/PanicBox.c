#include "panic_box/PanicBox.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_system.h"

typedef struct {
  uint32_t magic;
  uint32_t version;
  uint32_t bootCount;
  uint32_t livePhase;
  panicbox_record_t record;
} panicbox_rtc_t;

/*
 * RTC slow memory survives every reset but a power cut. RTC_NOINIT_ATTR keeps the
 * startup code from ever touching it; the magic field is what separates a real
 * capture from power-on garbage.
 */
RTC_NOINIT_ATTR static panicbox_rtc_t s_rtc;
static panicbox_snapshot_t s_snap;

/* Bounded appends - no libc beyond memset on the capture paths. */
static size_t append_str(char *dst, size_t cap, size_t used, const char *s) {
  if (s == NULL) {
    s = "?";
  }
  while (used + 1 < cap && s[0] != '\0') {
    dst[used] = s[0];
    ++used;
    ++s;
  }
  return used;
}

static size_t append_ch(char *dst, size_t cap, size_t used, char c) {
  if (used + 1 < cap) {
    dst[used] = c;
    ++used;
  }
  return used;
}

static size_t append_u32(char *dst, size_t cap, size_t used, uint32_t v) {
  char tmp[11];
  size_t n = 0;
  do {
    tmp[n++] = (char)('0' + (v % 10));
    v /= 10;
  } while (v > 0 && n < sizeof(tmp));
  while (n > 0) {
    --n;
    used = append_ch(dst, cap, used, tmp[n]);
  }
  return used;
}

void panicbox_init(void) {
  if (s_rtc.magic != PANICBOX_MAGIC || s_rtc.version != PANICBOX_VERSION) {
    s_rtc.magic = PANICBOX_MAGIC;
    s_rtc.version = PANICBOX_VERSION;
    s_rtc.bootCount = 0;
    s_rtc.livePhase = PANICBOX_PHASE_NONE;
    memset(&s_rtc.record, 0, sizeof(s_rtc.record));
  }
  ++s_rtc.bootCount;
  s_snap.present = (s_rtc.record.serial != 0) ? 1u : 0u;
  s_snap.bootCount = s_rtc.bootCount;
  s_snap.resetReason = (uint32_t)esp_reset_reason();
  s_snap.lastPhaseAtBoot = s_rtc.livePhase;
  s_snap.record = s_rtc.record;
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

void panicbox_capture_stack_overflow(const char *taskName, uint32_t tick) {
  panicbox_record_t *r = &s_rtc.record;
  capture_begin(r, PANICBOX_CAUSE_STACK_OVERFLOW, tick);
  size_t i = 0;
  for (; i + 1 < sizeof(r->task) && taskName != NULL && taskName[i] != '\0'; ++i) {
    r->task[i] = taskName[i];
  }
  r->task[i] = '\0';
}

void panicbox_capture_assert(const char *file, int line, const char *func, const char *expr,
                             uint32_t tick) {
  panicbox_record_t *r = &s_rtc.record;
  capture_begin(r, PANICBOX_CAUSE_ASSERT, tick);
  size_t used = 0;
  const size_t cap = sizeof(r->assertion);
  used = append_str(r->assertion, cap, used, file);
  used = append_ch(r->assertion, cap, used, ':');
  used = append_u32(r->assertion, cap, used, (uint32_t)line);
  used = append_ch(r->assertion, cap, used, ' ');
  used = append_str(r->assertion, cap, used, func);
  used = append_ch(r->assertion, cap, used, ':');
  used = append_ch(r->assertion, cap, used, ' ');
  used = append_str(r->assertion, cap, used, expr);
  r->assertion[used] = '\0';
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
