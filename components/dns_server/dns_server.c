
/*
 * SPDX-FileCopyrightText: 2021-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Unlicense OR CC0-1.0
 */

#include <sys/param.h>
#include <inttypes.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_check.h"
#include "esp_netif.h"

#include "freertos/idf_additions.h"
#include "lwip/err.h"
#include "lwip/sockets.h"
#include "lwip/sys.h"
#include "lwip/netdb.h"
#include "dns_server.h"

#define DNS_PORT (53)
#define DNS_MAX_LEN (256)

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
    bool started;
    TaskHandle_t task;
    int num_of_entries;
    dns_entry_pair_t entry[];
};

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

    while (handle->started) {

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
            handle->started = false;
            break;
        }
        ESP_LOGI(TAG, "Socket bound, port %d", DNS_PORT);
        // Probe, 2026-12-06: this is the point where the task died with a 4096 B
        // stack, so its headroom is reported here whether or not a query arrives.
        ESP_LOGI(TAG, "dns_server stack after setup: %lu B of its stack still unused",
                 (unsigned long) uxTaskGetStackHighWaterMark(NULL));

        while (handle->started) {
            ESP_LOGI(TAG, "Waiting for data");
            struct sockaddr_in6 source_addr; // Large enough for both IPv4 or IPv6
            socklen_t socklen = sizeof(source_addr);
            int len = recvfrom(sock, rx_buffer, sizeof(rx_buffer) - 1, 0, (struct sockaddr *)&source_addr, &socklen);

            // Error occurred during receiving
            if (len < 0) {
                ESP_LOGE(TAG, "recvfrom failed: errno %d", errno);
                close(sock);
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

        if (sock != -1) {
            ESP_LOGE(TAG, "Shutting down socket");
            shutdown(sock, 0);
            close(sock);
        }
    }
    vTaskDelete(NULL);
}

dns_server_handle_t start_dns_server(dns_server_config_t *config)
{
    dns_server_handle_t handle = calloc(1, sizeof(struct dns_server_handle) + config->num_of_entries * sizeof(dns_entry_pair_t));
    ESP_RETURN_ON_FALSE(handle, NULL, TAG, "Failed to allocate dns server handle");

    handle->started = true;
    handle->num_of_entries = config->num_of_entries;
    memcpy(handle->entry, config->item, config->num_of_entries * sizeof(dns_entry_pair_t));

    // 8192, not the example's 4096: measured on the bench on 2026-12-06 this task
    // overflowed its 4096 B stack (canary check, method 2) and panicked the board
    // every boot while unprovisioned - the log shows "Socket created" and no
    // "Socket bound", so it died in the socket setup. The captive portal is the
    // only way to provision a board, so this crash blocks everything else. See
    // docs/eqiva/BUILD_RECORD.md and BENCH.md "Measured on the ProS3, 2026-12-06".
#ifndef CONFIG_FREERTOS_UNICORE
    xTaskCreatePinnedToCore(dns_server_task, "dns_server", 8192, handle, 5, &handle->task, 1);
#else
    xTaskCreate(dns_server_task, "dns_server", 8192, handle, 5, &handle->task);
#endif
    return handle;
}

void stop_dns_server(dns_server_handle_t handle)
{
    if (handle) {
        handle->started = false;
        vTaskDelete(handle->task);
        free(handle);
    }
}
