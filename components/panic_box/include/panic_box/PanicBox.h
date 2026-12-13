/*
 * Panic box: a black box in RTC memory that outlives a panic.
 *
 * Every panic this board has ever logged is a reason-4 CPU abort inside the BLE
 * status job's window, and the panic handler prints the decisive facts - which
 * task, which exception, which backtrace - to a UART nobody can reach: the board
 * is sealed in a door, there is no coredump partition, and
 * CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT reboots with delay 0 keeping nothing.
 *
 * This box writes those facts into RTC slow memory *before* the exit. RTC memory
 * survives every reset but a power cut - the reset-reason hint itself rides an RTC
 * register across the same kind of reset (port/soc/esp32s3/reset_reason.c) - so
 * the boot after a panic can serve what killed the boot before it on /debug/watch.
 *
 * Capture points live in main/PanicBoxHooks.cpp (the two hooks IDF leaves weak or
 * link-time overridable); the job-phase mirror is stamped by the BLE runner as a
 * job progresses, so even a death nothing could hook still leaves a "where".
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PANICBOX_MAGIC 0x50424B31u /* "PBK1" */
#define PANICBOX_VERSION 1u
#define PANICBOX_TASK_LEN 24u
#define PANICBOX_ASSERT_LEN 96u

/* What ended the boot. */
enum {
  PANICBOX_CAUSE_NONE = 0,
  PANICBOX_CAUSE_STACK_OVERFLOW = 1, /* the FreeRTOS canary hook caught a task overrun */
  PANICBOX_CAUSE_ASSERT = 2,         /* __assert_func: file/line/func/expr captured */
};

/*
 * Job phases, mirrored by the BLE runner as a job progresses. Two uses: the phase
 * stored with a capture ("died here"), and the phase live at the last mirror before
 * death ("died here" even when nothing could capture - the runner stamps every
 * stage transition, so a board dying mid-job always left its phase stamped).
 */
enum {
  PANICBOX_PHASE_NONE = 0,
  PANICBOX_PHASE_START = 1,    /* job begun, no BLE call made yet */
  PANICBOX_PHASE_CONNECT = 2,  /* direct connect attempt at the known peer */
  PANICBOX_PHASE_SCAN = 3,     /* scanning for the advertising peer */
  PANICBOX_PHASE_LINK = 4,     /* connecting to the discovered peer */
  PANICBOX_PHASE_DISCOVER = 5, /* GATT service discovery */
  PANICBOX_PHASE_SUBSCRIBE = 6,/* notification subscription */
  PANICBOX_PHASE_ACTION = 7,   /* session init / write / response / command */
  PANICBOX_PHASE_CLOSE = 8,    /* teardown */
};

typedef struct {
  uint32_t magic;
  uint32_t version;
  uint32_t serial;     /* 0 = no capture yet; increments on every capture */
  uint32_t cause;
  uint32_t phase;      /* the live phase at capture */
  uint32_t tick;       /* FreeRTOS tick at capture (0 when unavailable) */
  uint32_t diedOnBoot; /* bootCount of the boot that died */
  char task[PANICBOX_TASK_LEN];
  char assertion[PANICBOX_ASSERT_LEN]; /* "file:line func: expr", truncated */
} panicbox_record_t;

/* The RAM-side view taken at boot and served on /debug/watch. */
typedef struct {
  uint32_t present;         /* a capture exists (record.serial != 0) */
  uint32_t bootCount;       /* this boot's count */
  uint32_t resetReason;     /* esp_reset_reason() at init */
  uint32_t lastPhaseAtBoot; /* the phase mirrored just before this boot started */
  panicbox_record_t record; /* the last capture; diedOnBoot says which boot */
} panicbox_snapshot_t;

/* Validate/reset the RTC struct, count this boot, snapshot for serving.
 * Call once, as early as possible in setup(). */
void panicbox_init(void);

/* Mirror the job phase. One aligned store to RTC memory; safe from any task. */
void panicbox_set_phase(uint32_t phase);

/* Capture points - see main/PanicBoxHooks.cpp for who calls these and why. */
void panicbox_capture_stack_overflow(const char *taskName, uint32_t tick);
void panicbox_capture_assert(const char *file, int line, const char *func, const char *expr,
                             uint32_t tick);

/* The copy init took. */
void panicbox_snapshot(panicbox_snapshot_t *out);

const char *panicbox_cause_name(uint32_t cause);
const char *panicbox_phase_name(uint32_t phase);

#ifdef __cplusplus
}
#endif
