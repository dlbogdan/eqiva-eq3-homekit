/*
 * Shutdown lifecycle of the captive-portal DNS responder.
 *
 * Finding L2 in CODE_REVIEW.md. The example this component comes from stops the
 * responder with `handle->started = false; vTaskDelete(handle->task); free(handle);`
 * and the task deletes *itself* when its loops end (`vTaskDelete(NULL)`). Three
 * separate faults follow from that:
 *
 *  - a stop landing as the task exits deletes a task handle that no longer names a
 *    task (`delete-none`), and the handle is then freed while the dying task may
 *    still be reading it;
 *  - if `xTaskCreate` failed, `handle->task` is NULL and `vTaskDelete(NULL)` deletes
 *    the **caller** instead. Measured on the bench on 2026-12-06: the caller was
 *    `ap_off_task`, and the board went silent for the rest of the capture with the
 *    access point still beaconing (see `ap_off_task` in main/main.cpp and
 *    docs/eqiva/BENCH.md). `vTaskDelete` therefore does not appear in the stop path
 *    at all any more;
 *  - `started` was a plain `bool` written by one task and read by another.
 *
 * Shutdown is cooperative instead: stop asks, waits for the task's own exit signal,
 * and frees only after that signal arrives. If the wait expires the handle is
 * deliberately left allocated - a logged, bounded leak is recoverable, a task
 * reading freed memory is not, and `stop_dns_server()` can be called again.
 *
 * This header carries only that decision: no IDF, no FreeRTOS, no sockets, so the
 * host suite (test/host/src/dns_lifecycle_test.cpp) checks the same table the
 * firmware runs, including the invariant that no transition frees the handle while a
 * task may still be inside its loop.
 */

#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum dns_lifecycle_state {
    /** Handle allocated, no task has been created for it yet. */
    DNS_LIFECYCLE_IDLE = 0,
    /** Task created and not asked to stop. */
    DNS_LIFECYCLE_RUNNING,
    /** Stop asked; the task has not reported its exit yet. */
    DNS_LIFECYCLE_STOPPING,
    /** The task ended on its own (e.g. the bind failed) without being asked. */
    DNS_LIFECYCLE_TASK_EXITED,
    /** Handle returned to the allocator. Terminal. */
    DNS_LIFECYCLE_FREED
} dns_lifecycle_state_t;

typedef enum dns_lifecycle_event {
    /** `xTaskCreate` returned pdPASS. */
    DNS_EVENT_TASK_CREATED = 0,
    /** `xTaskCreate` failed, so the handle has to be unwound by the starter. */
    DNS_EVENT_START_FAILED,
    /** Someone called `stop_dns_server()`; calling it twice is allowed. */
    DNS_EVENT_STOP_REQUESTED,
    /** The task's exit signal was observed within the wait bound. */
    DNS_EVENT_WAIT_SUCCEEDED,
    /** The wait bound expired: the task is still inside its loops. */
    DNS_EVENT_WAIT_TIMED_OUT,
    /** The task gave its exit signal (also covers the self-exit paths). */
    DNS_EVENT_TASK_EXITED
} dns_lifecycle_event_t;

typedef enum dns_lifecycle_action {
    DNS_ACTION_NONE = 0,
    /** Clear the run flag and let the socket loops notice it. */
    DNS_ACTION_SIGNAL_STOP = 1 << 0,
    /** Wait for the task's exit signal before touching anything else. */
    DNS_ACTION_WAIT_FOR_EXIT = 1 << 1,
    /** Destroy the exit signal - only ever legal after the wait succeeded. */
    DNS_ACTION_FREE_SEMAPHORE = 1 << 2,
    /** Return the handle to the allocator - same condition. */
    DNS_ACTION_FREE_HANDLE = 1 << 3,
    /** The task is still running: keep the handle alive and say so in the log. */
    DNS_ACTION_KEEP_HANDLE = 1 << 4
} dns_lifecycle_action_t;

/**
 * @brief One step of the shutdown lifecycle: where `state` goes on `event`, and what
 * the caller has to do about it.
 *
 * @param state Current state.
 * @param event Event being applied.
 * @param actions_out Optional out: OR of `dns_lifecycle_action_t` for this step.
 * @return The state to move to. Unknown (state, event) pairs are no-ops: the
 * responder's lifetime is a small graph, and a stale event from a racing thread must
 * not invent a free.
 */
static inline dns_lifecycle_state_t dns_lifecycle_next(dns_lifecycle_state_t state,
                                                      dns_lifecycle_event_t event,
                                                      unsigned *actions_out)
{
    unsigned actions = DNS_ACTION_NONE;
    dns_lifecycle_state_t next = state;

    switch (state) {
    case DNS_LIFECYCLE_IDLE:
        switch (event) {
        case DNS_EVENT_TASK_CREATED:
            next = DNS_LIFECYCLE_RUNNING;
            break;
        case DNS_EVENT_START_FAILED:
            // Nothing ran, so the starter owns everything it allocated. This is the
            // only place a free happens outside a completed wait.
            next = DNS_LIFECYCLE_FREED;
            actions = DNS_ACTION_FREE_SEMAPHORE | DNS_ACTION_FREE_HANDLE;
            break;
        default:
            break; // No task exists: stopping, waiting or reporting an exit is meaningless.
        }
        break;

    case DNS_LIFECYCLE_RUNNING:
        switch (event) {
        case DNS_EVENT_STOP_REQUESTED:
            next = DNS_LIFECYCLE_STOPPING;
            actions = DNS_ACTION_SIGNAL_STOP | DNS_ACTION_WAIT_FOR_EXIT;
            break;
        case DNS_EVENT_TASK_EXITED:
            // The bind failed or the socket died: the task is gone, the caller still
            // owns the handle and can free it later without waiting for anything.
            next = DNS_LIFECYCLE_TASK_EXITED;
            break;
        default:
            break;
        }
        break;

    case DNS_LIFECYCLE_STOPPING:
        switch (event) {
        case DNS_EVENT_STOP_REQUESTED:
            // A repeated stop is fine and cheap: the free only ever follows a
            // successful wait, so no number of stops can free the handle twice.
            actions = DNS_ACTION_SIGNAL_STOP | DNS_ACTION_WAIT_FOR_EXIT;
            break;
        case DNS_EVENT_WAIT_SUCCEEDED:
            next = DNS_LIFECYCLE_FREED;
            actions = DNS_ACTION_FREE_SEMAPHORE | DNS_ACTION_FREE_HANDLE;
            break;
        case DNS_EVENT_WAIT_TIMED_OUT:
            actions = DNS_ACTION_KEEP_HANDLE;
            break;
        case DNS_EVENT_TASK_EXITED:
            // The waiter is still blocked on the signal; the give resolves it and the
            // WAIT_SUCCEEDED step does the freeing.
            break;
        default:
            break;
        }
        break;

    case DNS_LIFECYCLE_TASK_EXITED:
        switch (event) {
        case DNS_EVENT_STOP_REQUESTED:
            next = DNS_LIFECYCLE_STOPPING;
            // The signal was already given, so the wait returns immediately.
            actions = DNS_ACTION_SIGNAL_STOP | DNS_ACTION_WAIT_FOR_EXIT;
            break;
        case DNS_EVENT_TASK_EXITED:
            break; // Idempotent: a second report changes nothing.
        default:
            break;
        }
        break;

    case DNS_LIFECYCLE_FREED:
        // Terminal. Reaching this state at all means the caller still holds a handle
        // that stop_dns_server() already returned to the allocator - callers must
        // clear their own pointer (main.cpp keeps `dns_server` and never stops it).
        break;

    default:
        break;
    }

    if (actions_out) {
        *actions_out = actions;
    }
    return next;
}

#ifdef __cplusplus
}
#endif
