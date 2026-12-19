/*
 * Panic box: a black box in RTC memory that outlives a panic.
 *
 * Every panic this board has ever logged is a reason-4 CPU abort inside the BLE
 * status job's window, and the one place the firmware says what killed it is the
 * UART: no one can reach it (sealed door, no coredump partition,
 * CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT with delay 0).
 *
 * This box writes the decisive fact into RTC slow memory *before* the exit. RTC
 * memory survives every reset but a power cut - the reset-reason hint itself
 * rides an RTC register across the same kind of reset
 * (port/soc/esp32s3/reset_reason.c) - so the boot after a panic can serve on
 * /debug/watch what killed the boot before it.
 *
 * The capture point is a single --wrap around esp_system_abort (see
 * main/PanicBoxHooks.cpp for why a wrap and not hook overrides): both of IDF's
 * panic hooks funnel into it - the weak vApplicationStackOverflowHook
 * ("***ERROR*** A stack overflow in task X has been detected.", port.c) and
 * IDF's own __assert_func ("assert failed: func file:line (expr)",
 * newlib/src/assert.c) - and so does __stack_chk_fail ("Stack smashing protect
 * failure!"). The wrapper stores the abort string, infers the cause from its
 * prefix, and lets the board exit exactly the way IDF would.
 *
 * The runner additionally mirrors the job phase as a job progresses
 * (panicbox_set_phase), so even a bare fault with no abort call leaves a
 * "where" behind.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PANICBOX_MAGIC 0x50424B31u /* "PBK1" */
#define PANICBOX_VERSION 3u
#define PANICBOX_TASK_LEN 24u
#define PANICBOX_ASSERT_LEN 192u /* IDF builds assert strings up to 200 B */
#define PANICBOX_FUNC_LEN 24u
#define PANICBOX_BACKTRACE_LEN 8u

/* What ended the boot - inferred from the abort string's prefix. */
enum {
  PANICBOX_CAUSE_NONE = 0,
  PANICBOX_CAUSE_STACK_OVERFLOW = 1, /* the FreeRTOS canary hook caught a task overrun */
  PANICBOX_CAUSE_ASSERT = 2,         /* configASSERT/libc assert: func file:line (expr) */
  PANICBOX_CAUSE_OTHER = 3,          /* any other esp_system_abort caller; raw string */
};

/*
 * Job phases, mirrored by the BLE runner as a job progresses. Two uses: the phase
 * stored with a capture ("died here"), and the phase live at the last mirror
 * before death ("died here" even when nothing could capture - the runner stamps
 * every stage transition, so a board dying mid-job always left its phase
 * stamped).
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
  char assertion[PANICBOX_ASSERT_LEN]; /* abort string, truncated */
  /* Caller stack of the abort/assert, raw PCs processed for addr2line. */
  uint32_t backtraceLen;
  uint32_t backtrace[PANICBOX_BACKTRACE_LEN];
} panicbox_record_t;

/*
 * Last failed heap allocation before this boot end, captured by the heap
 * allocator's failed-allocation hook *before* std::bad_alloc reaches the C++
 * exception stub and aborts. A failed allocation is not always fatal (cJSON
 * handles a null return), so this keeps the latest one and a per-boot count.
 */
typedef struct {
  uint32_t count;         /* failed allocations seen in bootCount */
  uint32_t bootCount;     /* boot in which the failure happened */
  uint32_t size;          /* requested bytes */
  uint32_t caps;          /* requested MALLOC_CAP_* bitmask */
  uint32_t freeDefault;   /* esp_get_free_heap_size() at failure */
  uint32_t largestDefault;
  uint32_t lowDefault;    /* since-boot low water of the default heap */
  uint32_t freeInternal;
  uint32_t largestInternal;
  uint32_t backtraceLen;
  uint32_t backtrace[PANICBOX_BACKTRACE_LEN];
  char func[PANICBOX_FUNC_LEN]; /* heap function that failed */
  char task[PANICBOX_TASK_LEN]; /* task that requested it */
} panicbox_alloc_t;

/* The RAM-side view taken at boot and served on /debug/watch. */
typedef struct {
  uint32_t present;         /* a capture exists (record.serial != 0) */
  uint32_t bootCount;       /* this boot's count */
  uint32_t resetReason;     /* esp_reset_reason() at init */
  uint32_t lastPhaseAtBoot; /* the phase mirrored just before this boot started */
  panicbox_record_t record; /* the last capture; diedOnBoot says which boot */
  panicbox_alloc_t alloc;   /* last failed allocation on this or previous boot */
} panicbox_snapshot_t;

/* Validate/reset the RTC struct, count this boot, snapshot for serving.
 * Call once, as early as possible in setup(). */
void panicbox_init(void);

/* Mirror the job phase. One aligned store to RTC memory; safe from any task. */
void panicbox_set_phase(uint32_t phase);

/* The capture point - called from main/PanicBoxHooks.cpp's
 * __wrap_esp_system_abort with IDF's abort string and the current task name. */
void panicbox_capture_abort(const char *details, uint32_t tick, const char *task);

/* Registered by panicbox_init() as the heap failed-allocation hook. */
void panicbox_alloc_failed(size_t size, uint32_t caps, const char *function_name);

/* The copy init took. */
void panicbox_snapshot(panicbox_snapshot_t *out);

const char *panicbox_cause_name(uint32_t cause);
const char *panicbox_phase_name(uint32_t phase);

#ifdef __cplusplus
}
#endif
