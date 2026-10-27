#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <stdio.h>
#include <string.h>
#include "gadgetbridge.h"
#include "ble_nus.h"

LOG_MODULE_REGISTER(gadgetbridge, LOG_LEVEL_INF);

static gb_notif_cb_t notification_callback = NULL;
static char rx_buffer[512];
static size_t rx_idx = 0;

void gadgetbridge_init(gb_notif_cb_t notif_cb) {
    notification_callback = notif_cb;
    rx_idx = 0;
}

/* Very simple JSON string value extractor */
static bool get_json_str(const char *json, const char *key, char *out, size_t max_len) {
    char pattern[32];
    snprintf(pattern, sizeof(pattern), "\"%s\":\"", key);
    char *start = strstr(json, pattern);
    if (!start) return false;
    start += strlen(pattern);
    char *end = strchr(start, '\"');
    if (!end) return false;
    size_t len = end - start;
    if (len >= max_len) len = max_len - 1;
    strncpy(out, start, len);
    out[len] = '\0';
    return true;
}

static void parse_gb_json(const char *json) {
    LOG_INF("GB JSON: %s", json);

    char type[32];
    if (get_json_str(json, "t", type, sizeof(type))) {
        if (strcmp(type, "notify") == 0) {
            gb_notification_t n = {0};
            get_json_str(json, "sender", n.sender, sizeof(n.sender));
            get_json_str(json, "title", n.title, sizeof(n.title));
            get_json_str(json, "body", n.body, sizeof(n.body));
            if (notification_callback) {
                notification_callback(&n);
            }
        }
    }
}

void gadgetbridge_process_rx(const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        char c = (char)data[i];
        if (c == '\n' || c == '\r') {
            if (rx_idx > 0) {
                rx_buffer[rx_idx] = '\0';
                parse_gb_json(rx_buffer);
                rx_idx = 0;
            }
        } else {
            if (rx_idx < sizeof(rx_buffer) - 1) {
                rx_buffer[rx_idx++] = c;
            } else {
                rx_idx = 0; /* Overflow reset */
            }
        }
    }
}

void gadgetbridge_tx_status(int battery_pct, bool charging) {
    char buf[64];
    int len = snprintf(buf, sizeof(buf), "{\"t\":\"status\",\"bat\":%d,\"chg\":%d}\n",
                       battery_pct, charging ? 1 : 0);
    if (len > 0) {
        ble_nus_send((const uint8_t *)buf, len);
    }
}

void gadgetbridge_tx_version(void) {
    const char *ver = "{\"t\":\"version\",\"fw\":\"v2.0.0-zephyr\",\"hw\":\"Xiao-nRF52840\"}\n";
    ble_nus_send((const uint8_t *)ver, strlen(ver));
}

void gadgetbridge_tx_activity(uint32_t steps) {
    char buf[64];
    int len = snprintf(buf, sizeof(buf), "{\"t\":\"act\",\"steps\":%u}\n", steps);
    if (len > 0) {
        ble_nus_send((const uint8_t *)buf, len);
    }
}

void gadgetbridge_tx_music_cmd(const char *command) {
    char buf[64];
    int len = snprintf(buf, sizeof(buf), "{\"t\":\"music\",\"n\":\"%s\"}\n", command);
    if (len > 0) {
        ble_nus_send((const uint8_t *)buf, len);
    }
}
