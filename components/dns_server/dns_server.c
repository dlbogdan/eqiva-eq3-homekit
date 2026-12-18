
/*
 * SPDX-FileCopyrightText: 2021-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Unlicense OR CC0-1.0
 */

#include <sys/param.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <errno.h>
#include <sys/time.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_check.h"
#include "esp_netif.h"

#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "lwip/err.h"
#include "lwip/sockets.h"
#include "lwip/sys.h"
#include "lwip/netdb.h"
#include "dns_server.h"
#include "dns_lifecycle.h"

#define DNS_PORT (53)
#define DNS_MAX_LEN (256)

/* L2: how long a stop request takes to reach a task parked in `recvfrom`, and how
 * long `stop_dns_server()` waits for the task to report its own exit. The receive
 * timeout is only honoured when lwIP was built with CONFIG_LWIP_SO_RCVTIMEO=y, which
 * none of this repository's profiles do; without it the responder notices a stop at
 * the next query or socket error, and the wait below says so in the log instead of
 * freeing the handle under the task. */
#define DNS_RECV_TIMEOUT_MS (500)
#define DNS_STOP_WAIT_MS (3000)

// A bind that fails is retried, not ignored: see dns_server_task().
#define DNS_BIND_ATTEMPTS (5)
#define DNS_BIND_RETRY_MS (500)

#define QD_TYPE_A (0x0001)

static const char *TAG = "example_dns_redirect_server";

// DNS Header Packet
typedef struct __attribute__((__packed__))
{
    uint16_t id;
    uint16_t flags;
    uint16_t qd_count;
    uint16_t an_count;
    uint16_t ns_count;
    uint16_t ar_count;
} dns_header_t;

// DNS Question Packet
typedef struct {
    uint16_t type;
    uint16_t class;
} dns_question_t;

// DNS Answer Packet
typedef struct __attribute__((__packed__))
{
    uint16_t ptr_offset;
    uint16_t type;
    uint16_t class;
    uint32_t ttl;
    uint16_t addr_len;
    uint32_t ip_addr;
} dns_answer_t;

// DNS server handle
struct dns_server_handle {
    // L2: `started` used to be a plain bool - written by whoever called
    // stop_dns_server(), read twice per iteration by the responder task.
    atomic_bool started;
    // L2: dns_lifecycle_state_t, advanced with compare-exchange so the stop path and
    // the task's own exit path cannot both decide to free the handle.
    atomic_int lifecycle;
    // Given by the task as the last thing it ever does with this handle. The stop
    // path waits on it and only frees the handle afterwards.
    SemaphoreHandle_t exit_signal;
    // Informational (logs, diagnostics). stop_dns_server() never deletes this task:
    // deleting a task blocked in an lwIP socket is what silenced the bench board.
    TaskHandle_t task;
    int num_of_entries;
    dns_entry_pair_t entry[];
};

/**
 * @brief Apply one lifecycle event to the handle (L2).
 *
 * The responder task and the stop caller both report events, so the transition is a
 * compare-exchange: whoever loses the race re-reads the state and applies the event to
 * whatever state it won. Losing a race can only drop a redundant event, never a free.
 */
static void advance_lifecycle(dns_server_handle_t handle, dns_lifecycle_event_t event, unsigned *actions_out)
{
    int expected = atomic_load(&handle->lifecycle);
    for (;;) {
        unsigned actions = DNS_ACTION_NONE;
        const int next = (int)dns_lifecycle_next((dns_lifecycle_state_t)expected, event, &actions);
        if (atomic_compare_exchange_strong(&handle->lifecycle, &expected, next)) {
            if (actions_out != NULL) {
                *actions_out = actions;
            }
            return;
        }
    }
}

/*
    Parse the name from the packet from the DNS name format to a regular .-seperated name
    returns the pointer to the next part of the packet
*/
static char *parse_dns_name(char *raw_name, const char *end, char *parsed_name, size_t capacity)
{
    char *label = raw_name;
    size_t written = 0;
    while (label < end) {
        size_t length = (uint8_t)*label++;
        if (length == 0) {
            parsed_name[written] = '\0';
            return label;
        }
        if (written != 0 && written < capacity - 1) {
            parsed_name[written++] = '.';
        }
        if (length > 63 || length > (size_t)(end - label) || length >= capacity - written) {
            return NULL;
        }
        memcpy(parsed_name + written, label, length);
        written += length;
        label += length;
    }
    return NULL;
}

// Parses the DNS request and prepares a DNS response with the IP of the softAP
static int parse_dns_request(char *req, size_t req_len, char *dns_reply, size_t dns_reply_max_len, dns_server_handle_t h)
{
    if (req_len < sizeof(dns_header_t) || req_len > dns_reply_max_len) {
        return -1;
    }

    // Prepare the reply
    memset(dns_reply, 0, dns_reply_max_len);
    memcpy(dns_reply, req, req_len);

    // Endianness of NW packet different from chip
    dns_header_t *header = (dns_header_t *)dns_reply;
    ESP_LOGD(TAG, "DNS query with header id: 0x%X, flags: 0x%X, qd_count: %d",
             ntohs(header->id), ntohs(header->flags), ntohs(header->qd_count));

    // Not a standard query
    if ((ntohs(header->flags) & 0xF800) != 0 || ntohs(header->qd_count) != 1) {
        return 0;
    }

    // Set question response flag
    header->flags = htons(0x8400 | (ntohs(header->flags) & 0x0100)); // response, authoritative, preserve RD
    header->an_count = header->ns_count = header->ar_count = 0;
    char *cur_qd_ptr = dns_reply + sizeof(dns_header_t);
    char name[128];
    char *fields = parse_dns_name(cur_qd_ptr, dns_reply + req_len, name, sizeof(name));
    if (!fields || (size_t)(dns_reply + req_len - fields) < sizeof(dns_question_t)) {
        return -1;
    }
    dns_question_t question;
    memcpy(&question, fields, sizeof(question));
    // Echo the question only. An EDNS record in the request isn't an answer.
    size_t reply_len = fields + sizeof(question) - dns_reply;
    if (ntohs(question.type) != QD_TYPE_A || ntohs(question.class) != 1) {
        return reply_len; // No IPv6 or HTTPS records on this IPv4 setup AP.
    }
    for (int i = 0; i < h->num_of_entries; ++i) {
        const dns_entry_pair_t *rule = &h->entry[i];
        if (strcmp(rule->name, "*") != 0 && strcmp(rule->name, name) != 0) {
            continue;
        }
        esp_ip4_addr_t ip = rule->ip;
        if (rule->if_key) {
            esp_netif_ip_info_t info;
            if (esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey(rule->if_key), &info) != ESP_OK) {
                continue;
            }
            ip = info.ip;
        }
        if (ip.addr == IPADDR_ANY || reply_len + sizeof(dns_answer_t) > dns_reply_max_len) {
            continue;
        }
        const dns_answer_t answer = {
            .ptr_offset = htons(0xC000 | sizeof(dns_header_t)), .type = question.type,
            .class = question.class, .ttl = 0, .addr_len = htons(sizeof(ip.addr)), .ip_addr = ip.addr
        };
        memcpy(dns_reply + reply_len, &answer, sizeof(answer));
        header->an_count = htons(1);
        return reply_len + sizeof(answer);
    }
    return reply_len;
}

/*
    Sets up a socket and listen for DNS queries,
    replies to all type A queries with the IP of the softAP
*/
void dns_server_task(void *pvParameters)
{
    char rx_buffer[128];
    char addr_str[128];
    int addr_family;
    int ip_protocol;
    dns_server_handle_t handle = pvParameters;
    int bind_attempts = 0;

    while (atomic_load(&handle->started)) {

        struct sockaddr_in dest_addr;
        dest_addr.sin_addr.s_addr = htonl(INADDR_ANY);
        dest_addr.sin_family = AF_INET;
        dest_addr.sin_port = htons(DNS_PORT);
        addr_family = AF_INET;
        ip_protocol = IPPROTO_IP;
        inet_ntoa_r(dest_addr.sin_addr, addr_str, sizeof(addr_str) - 1);

        int sock = socket(addr_family, SOCK_DGRAM, ip_protocol);
        if (sock < 0) {
            ESP_LOGE(TAG, "Unable to create socket: errno %d", errno);
            break;
        }
        ESP_LOGI(TAG, "Socket created");

        int err = bind(sock, (struct sockaddr *)&dest_addr, sizeof(dest_addr));
        if (err < 0) {
            // Upstream falls through to `recvfrom()` on a socket that owns no port,
            // which errors out, closes the socket and breaks this task's outer loop:
            // the device is left with **no redirect for the rest of the boot** while
            // the log still claims the server started. Retrying is the fix, because
            // the ordinary cause is a previous portal's socket still held by the
            // stack. The attempts are bounded: a port that stays taken is a real
            // fault and it is now named instead of answered with silence.
            ESP_LOGE(TAG, "Socket unable to bind, port %d: errno %d", DNS_PORT, errno);
            close(sock);
            if (++bind_attempts < DNS_BIND_ATTEMPTS) {
                ESP_LOGE(TAG, "Retrying the bind in %d ms (attempt %d of %d)",
                         DNS_BIND_RETRY_MS, bind_attempts + 1, DNS_BIND_ATTEMPTS);
                vTaskDelay(pdMS_TO_TICKS(DNS_BIND_RETRY_MS));
                continue;
            }
            ESP_LOGE(TAG, "Could not bind port %d after %d attempts: the captive portal will not redirect",
                     DNS_PORT, DNS_BIND_ATTEMPTS);
            atomic_store(&handle->started, false);
            break;
        }
        ESP_LOGI(TAG, "Socket bound, port %d", DNS_PORT);
        // L2: a bounded receive is what makes a stop request observable at all while
        // the responder is idle. lwIP refuses this option unless it was built with
        // CONFIG_LWIP_SO_RCVTIMEO=y, in which case the loops keep the upstream
        // behaviour and notice the stop flag at the next query instead.
        const struct timeval recv_timeout = {
            .tv_sec = DNS_RECV_TIMEOUT_MS / 1000,
            .tv_usec = (DNS_RECV_TIMEOUT_MS % 1000) * 1000,
        };
        if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &recv_timeout, sizeof(recv_timeout)) < 0) {
            ESP_LOGD(TAG, "SO_RCVTIMEO refused (errno %d): a stop request is noticed at the next query", errno);
        }
        // Probe, 2026-12-06: this is the point where the task died with a 4096 B
        // stack, so its headroom is reported here whether or not a query arrives.
        ESP_LOGI(TAG, "dns_server stack after setup: %lu B of its stack still unused",
                 (unsigned long) uxTaskGetStackHighWaterMark(NULL));

        while (atomic_load(&handle->started)) {
            ESP_LOGI(TAG, "Waiting for data");
            struct sockaddr_in6 source_addr; // Large enough for both IPv4 or IPv6
            socklen_t socklen = sizeof(source_addr);
            int len = recvfrom(sock, rx_buffer, sizeof(rx_buffer) - 1, 0, (struct sockaddr *)&source_addr, &socklen);

            // Error occurred during receiving
            if (len < 0) {
                // L2: with SO_RCVTIMEO honoured this is where an idle responder wakes
                // up every DNS_RECV_TIMEOUT_MS. While the run flag is set that is the
                // stop-flag poll, not a fault; once it is clear the loop ends here, so
                // a stop request lands within the receive window instead of whenever
                // the next query happens to arrive.
                const bool receive_timed_out = errno == EWOULDBLOCK || errno == EAGAIN;
                if (receive_timed_out && atomic_load(&handle->started)) {
                    continue;
                }
                if (receive_timed_out) {
                    close(sock);
                    sock = -1;
                    break;
                }
                ESP_LOGE(TAG, "recvfrom failed: errno %d", errno);
                close(sock);
                // The tail of the outer loop closes the socket again. Without this the
                // same descriptor number is closed twice, and a second close can tear
                // down a socket some other task opened in the meantime.
                sock = -1;
                break;
            }
            // Data received
            else {
                // Get the sender's ip address as string
                if (source_addr.sin6_family == PF_INET) {
                    inet_ntoa_r(((struct sockaddr_in *)&source_addr)->sin_addr.s_addr, addr_str, sizeof(addr_str) - 1);
                } else if (source_addr.sin6_family == PF_INET6) {
                    inet6_ntoa_r(source_addr.sin6_addr, addr_str, sizeof(addr_str) - 1);
                }

                // Null-terminate whatever we received and treat like a string...
                rx_buffer[len] = 0;

                char reply[DNS_MAX_LEN];
                int reply_len = parse_dns_request(rx_buffer, len, reply, DNS_MAX_LEN, handle);

                ESP_LOGI(TAG, "Received %d bytes from %s | DNS reply with len: %d", len, addr_str, reply_len);
                if (reply_len <= 0) {
                    ESP_LOGE(TAG, "Failed to prepare a DNS reply");
                } else {
                    int err = sendto(sock, reply, reply_len, 0, (struct sockaddr *)&source_addr, sizeof(source_addr));
                    if (err < 0) {
                        ESP_LOGE(TAG, "Error occurred during sending: errno %d", errno);
                        break;
                    }
                    // Probe, 2026-12-06: this task overflowed its stack on the bench
                    // (see docs/eqiva/BUILD_RECORD.md), so the headroom is now read
                    // off the device instead of guessed at.
                    ESP_LOGI(TAG, "dns_server stack: %lu B of its stack still unused",
                             (unsigned long) uxTaskGetStackHighWaterMark(NULL));
                }
            }
        }

        if (sock >= 0) {
            ESP_LOGI(TAG, "Shutting down socket");
            shutdown(sock, 0);
            close(sock);
            sock = -1;
        }
    }

    // L2: the task reports its own exit and stop_dns_server() waits for that signal,
    // instead of deleting a task that is on its way out by itself. The old stop path
    // raced this self-delete (deleting a handle that names no task) and, when
    // xTaskCreate had failed and `handle->task` was still NULL, `vTaskDelete(NULL)`
    // deleted the *caller* - which on the bench is what silenced a board mid-teardown
    // with its access point still beaconing.
    //
    // The give is the last read of `handle` in this function: after it, a waiting
    // stop is free to release the semaphore and the handle.
    advance_lifecycle(handle, DNS_EVENT_TASK_EXITED, NULL);
    xSemaphoreGive(handle->exit_signal);
    vTaskDelete(NULL);
}

dns_server_handle_t start_dns_server(dns_server_config_t *config)
{
    dns_server_handle_t handle = calloc(1, sizeof(struct dns_server_handle) + config->num_of_entries * sizeof(dns_entry_pair_t));
    ESP_RETURN_ON_FALSE(handle, NULL, TAG, "Failed to allocate dns server handle");

    atomic_store(&handle->started, true);
    atomic_store(&handle->lifecycle, (int)DNS_LIFECYCLE_IDLE);
    handle->num_of_entries = config->num_of_entries;
    memcpy(handle->entry, config->item, config->num_of_entries * sizeof(dns_entry_pair_t));

    handle->exit_signal = xSemaphoreCreateBinary();
    if (handle->exit_signal == NULL) {
        ESP_LOGE(TAG, "Could not create the responder's exit signal: the captive portal will not redirect");
        free(handle);
        return NULL;
    }

    // 8192, not the example's 4096: measured on the bench on 2026-12-06 this task
    // overflowed its 4096 B stack (canary check, method 2) and panicked the board
    // every boot while unprovisioned - the log shows "Socket created" and no
    // "Socket bound", so it died in the socket setup. The captive portal is the
    // only way to provision a board, so this crash blocks everything else. See
    // docs/eqiva/BUILD_RECORD.md and BENCH.md "Measured on the ProS3, 2026-12-06".
    //
    // The lifecycle only moves to RUNNING once the create has succeeded: a task that
    // exits before this point is reported from IDLE (a no-op) and its exit signal is
    // already given, so a later stop finds a handle whose wait returns at once.
    BaseType_t created;
#ifndef CONFIG_FREERTOS_UNICORE
    created = xTaskCreatePinnedToCore(dns_server_task, "dns_server", 8192, handle, 5, &handle->task, 1);
#else
    created = xTaskCreate(dns_server_task, "dns_server", 8192, handle, 5, &handle->task);
#endif
    if (created != pdPASS) {
        // The example ignores this result. `handle->task` stays NULL, and the old
        // stop path's `vTaskDelete(handle->task)` then deleted the caller (L2). The
        // handle and its semaphore are unwound here and NULL is returned, which is
        // what main.cpp already knows how to report.
        unsigned actions = DNS_ACTION_NONE;
        advance_lifecycle(handle, DNS_EVENT_START_FAILED, &actions);
        ESP_LOGE(TAG, "Could not create the DNS responder task (%d): the captive portal will not redirect",
                 (int)created);
        if (actions & DNS_ACTION_FREE_SEMAPHORE) {
            vSemaphoreDelete(handle->exit_signal);
            handle->exit_signal = NULL;
        }
        if (actions & DNS_ACTION_FREE_HANDLE) {
            free(handle);
        }
        return NULL;
    }
    advance_lifecycle(handle, DNS_EVENT_TASK_CREATED, NULL);
    return handle;
}

/**
 * @brief Ask the responder to stop and release its handle once it has actually left.
 *
 * Cooperative, never a kill (L2): the run flag is cleared, the task notices at its
 * next receive window or query, closes its own socket, gives the exit signal and
 * deletes itself. This function frees nothing until that signal arrives, because the
 * handle is the memory the task's loops are reading and the socket it blocks in is
 * owned by that task.
 *
 * A stop that does not get the signal inside DNS_STOP_WAIT_MS leaves the handle
 * allocated and says so: that is a bounded leak, and it is the difference between a
 * log line and the use-after-free that left the 2026-12-06 bench board alive, mute
 * and unreachable. Calling stop again retries the wait.
 *
 * The handle is consumed by a successful stop, so callers must clear their own copy
 * of the pointer.
 */
void stop_dns_server(dns_server_handle_t handle)
{
    if (handle == NULL) {
        return;
    }

    unsigned actions = DNS_ACTION_NONE;
    advance_lifecycle(handle, DNS_EVENT_STOP_REQUESTED, &actions);
    if (actions & DNS_ACTION_SIGNAL_STOP) {
        atomic_store(&handle->started, false);
    }
    if (!(actions & DNS_ACTION_WAIT_FOR_EXIT)) {
        ESP_LOGW(TAG, "DNS responder stop requested again with nothing outstanding to release");
        return;
    }

    if (xSemaphoreTake(handle->exit_signal, pdMS_TO_TICKS(DNS_STOP_WAIT_MS)) == pdTRUE) {
        actions = DNS_ACTION_NONE;
        advance_lifecycle(handle, DNS_EVENT_WAIT_SUCCEEDED, &actions);
        if (actions & DNS_ACTION_FREE_SEMAPHORE) {
            vSemaphoreDelete(handle->exit_signal);
            handle->exit_signal = NULL;
        }
        if (actions & DNS_ACTION_FREE_HANDLE) {
            free(handle);
            ESP_LOGI(TAG, "DNS responder stopped");
        }
        return;
    }

    advance_lifecycle(handle, DNS_EVENT_WAIT_TIMED_OUT, &actions);
    ESP_LOGE(TAG, "DNS responder is still inside its socket loop after %d ms; its handle is left "
                  "allocated rather than freed under a running task (call stop again to retry)",
             DNS_STOP_WAIT_MS);
}
