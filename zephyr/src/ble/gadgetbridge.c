/*
 * gadgetbridge.c - Bangle.js protocol subset for Gadgetbridge.
 *
 * Gadgetbridge sends JavaScript lines over NUS, e.g.:
 *   \x10setTime(1730000000);E.setTimeZone(-5.0);(s=>{...})(...)\n
 *   \x10GB({"t":"notify","id":1,"src":"Teams","title":"Bob","body":"hi"})\n
 * The watch replies with JSON lines: {"t":"status","bat":80}\n
 *
 * Reference: https://www.espruino.com/Gadgetbridge
 */
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "gadgetbridge.h"
#include "ble_nus.h"
#include "sensors/rtc_sync.h"
#include "periph/health_log.h"
#include "watch_state.h"

LOG_MODULE_REGISTER(gadgetbridge, LOG_LEVEL_INF);

static gb_notif_cb_t notification_callback = NULL;
static char rx_buffer[1024];
static size_t rx_idx = 0;

static struct k_sem *actfetch_wake_sem = NULL;
static atomic_t actfetch_pending = ATOMIC_INIT(0);
static int64_t actfetch_since_sec = 0;
static K_MUTEX_DEFINE(actfetch_lock);

void gadgetbridge_init(gb_notif_cb_t notif_cb) {
    notification_callback = notif_cb;
    rx_idx = 0;
}

/* JSON string value extractor that understands \" \\ \n escapes. */
static bool get_json_str(const char *json, const char *key, char *out, size_t max_len) {
    char pattern[32];
    snprintf(pattern, sizeof(pattern), "\"%s\":\"", key);
    const char *p = strstr(json, pattern);
    if (!p) return false;
    p += strlen(pattern);

    size_t o = 0;
    while (*p && *p != '"' && o < max_len - 1) {
        if (*p == '\\' && p[1]) {
            p++;
            switch (*p) {
            case 'n': out[o++] = ' '; break;
            case 't': out[o++] = ' '; break;
            case 'u': /* \uXXXX: no glyphs for non-ASCII; substitute */
                out[o++] = '?';
                for (int i = 0; i < 4 && p[1]; i++) p++;
                break;
            default: out[o++] = *p; break;
            }
            p++;
        } else {
            out[o++] = *p++;
        }
    }
    out[o] = '\0';
    return true;
}

static bool get_json_int64(const char *json, const char *key, int64_t *out) {
    char pattern[32];
    snprintf(pattern, sizeof(pattern), "\"%s\":", key);
    const char *p = strstr(json, pattern);
    if (!p) return false;
    *out = strtoll(p + strlen(pattern), NULL, 10);
    return true;
}

static bool get_json_int(const char *json, const char *key, long *out) {
    int64_t v = 0;
    if (!get_json_int64(json, key, &v)) return false;
    *out = (long)v;
    return true;
}

/* Parse "E.setTimeZone(-5.5)" into minutes offset without using floats. */
static bool parse_tz_minutes(const char *line, int *tz_min) {
    const char *p = strstr(line, "setTimeZone(");
    if (!p) return false;
    p += strlen("setTimeZone(");
    int sign = 1;
    if (*p == '-') { sign = -1; p++; } else if (*p == '+') { p++; }
    int hours = 0;
    while (*p >= '0' && *p <= '9') { hours = hours * 10 + (*p - '0'); p++; }
    int frac_min = 0;
    if (*p == '.') {
        p++;
        /* Up to two decimal digits of an hour: .5 -> 30, .75 -> 45 */
        int d1 = (*p >= '0' && *p <= '9') ? (*p++ - '0') : 0;
        int d2 = (*p >= '0' && *p <= '9') ? (*p++ - '0') : 0;
        frac_min = (d1 * 10 + d2) * 60 / 100;
    }
    *tz_min = sign * (hours * 60 + frac_min);
    return true;
}

static int s_tz_min = 0;

static void handle_set_time(const char *line) {
    const char *p = strstr(line, "setTime(");
    if (!p) return;
    long long epoch = strtoll(p + strlen("setTime("), NULL, 10);
    if (epoch > 100000000000LL) {
        epoch /= 1000LL; /* Convert ms to seconds if needed */
    }
    if (epoch < 1600000000LL) {
        LOG_WRN("Ignoring implausible setTime(%lld)", epoch);
        return;
    }

    if (parse_tz_minutes(line, &s_tz_min)) {
        health_log_set_tz_min((int16_t)s_tz_min);
    }

    time_t local = (time_t)(epoch + (long long)s_tz_min * 60);
    struct tm tm_local;
    gmtime_r(&local, &tm_local);

    int ret = rtc_sync_set_time(&tm_local);
    ws_set_time(&tm_local);
    LOG_INF("Time synced from Gadgetbridge: %04d-%02d-%02d %02d:%02d:%02d (tz %+d min, rtc %d)",
            tm_local.tm_year + 1900, tm_local.tm_mon + 1, tm_local.tm_mday,
            tm_local.tm_hour, tm_local.tm_min, tm_local.tm_sec, s_tz_min, ret);
}

static void handle_gb_json(const char *json) {
    char type[24];
    if (!get_json_str(json, "t", type, sizeof(type))) return;

    if (strcmp(type, "notify") == 0) {
        gb_notification_t n = {0};
        long id = 0;
        if (!get_json_str(json, "src", n.sender, sizeof(n.sender))) {
            get_json_str(json, "sender", n.sender, sizeof(n.sender));
        }
        get_json_str(json, "title", n.title, sizeof(n.title));
        get_json_str(json, "body", n.body, sizeof(n.body));
        if (get_json_int(json, "id", &id)) n.id = (uint32_t)id;
        LOG_INF("Notification [%s] %s: %s", n.sender, n.title, n.body);
        if (notification_callback) {
            notification_callback(&n);
        }
    } else if (strcmp(type, "actfetch") == 0) {
        int64_t ts = 0;
        (void)get_json_int64(json, "ts", &ts);
        if (ts > 100000000000LL) {
            ts /= 1000LL; /* Normalize ms -> UTC seconds */
        }
        k_mutex_lock(&actfetch_lock, K_FOREVER);
        actfetch_since_sec = ts;
        k_mutex_unlock(&actfetch_lock);
        atomic_set(&actfetch_pending, 1);
        if (actfetch_wake_sem) {
            k_sem_give(actfetch_wake_sem);
        }
        LOG_INF("GB actfetch requested (since=%lld)", ts);
    } else if (strcmp(type, "find") == 0 || strcmp(type, "vibrate") == 0) {
        ws_activity(); /* Wake the screen */
    } else {
        LOG_DBG("Unhandled GB message type '%s'", type);
    }
}

static void process_line(const char *line) {
    LOG_INF("GB RX line: %s", line);
    if (strstr(line, "setTime(")) {
        handle_set_time(line);
    } else if (strstr(line, "setTimeZone(")) {
        if (parse_tz_minutes(line, &s_tz_min)) {
            health_log_set_tz_min((int16_t)s_tz_min);
            LOG_INF("GB Timezone set to %+d minutes", s_tz_min);
        }
    }
    const char *gb = strstr(line, "GB(");
    if (gb) {
        handle_gb_json(gb + 3);
    } else if (line[0] == '{') {
        handle_gb_json(line);
    } else if (strstr(line, "echo(")) {
        /* Bangle.js prompt response for Gadgetbridge initialization handshake */
        const char *prompt = "\r\n>";
        ble_nus_send((const uint8_t *)prompt, strlen(prompt));
    }
}

void gadgetbridge_process_rx(const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        char c = (char)data[i];
        if (c == 0x03) {
            /* Ctrl-C break from Espruino: reply with prompt */
            const char *prompt = "\r\n>";
            ble_nus_send((const uint8_t *)prompt, strlen(prompt));
            rx_idx = 0;
            continue;
        }
        if (c == '\n') {
            if (rx_idx > 0) {
                rx_buffer[rx_idx] = '\0';
                process_line(rx_buffer);
                rx_idx = 0;
            }
        } else if ((unsigned char)c < 0x20 && c != '\r') {
            /* Skip \x10 (Espruino "echo off") and control chars */
            continue;
        } else if (c != '\r') {
            if (rx_idx < sizeof(rx_buffer) - 1) {
                rx_buffer[rx_idx++] = c;
            } else {
                LOG_WRN("GB RX overflow, dropping line");
                rx_idx = 0;
            }
        }
    }
}

static void gb_send(const char *buf, int len) {
    if (len > 0) {
        ble_nus_send((const uint8_t *)buf, (size_t)len);
    }
}

void gadgetbridge_tx_status(int battery_pct, bool charging) {
    char buf[64];
    /* Trailing space before \n is a mandatory workaround for Gadgetbridge line substring bug */
    gb_send(buf, snprintf(buf, sizeof(buf), "{\"t\":\"status\",\"bat\":%d,\"chg\":%d} \n",
                          battery_pct, charging ? 1 : 0));
}

void gadgetbridge_tx_version(void) {
    char buf[80];
    /* Match exact working version response from Arduino baseline */
    gb_send(buf, snprintf(buf, sizeof(buf),
                          "{\"t\":\"ver\",\"fw\":\"1.1.023\",\"hw\":\"BANGLEJS\"} \n"));
}

/*
 * Gadgetbridge BangleJSDeviceSupport.handleActivity() stores each rt:0 packet
 * as a timestamped sample and sums all samples for the day — stp MUST be the
 * incremental delta since the previous "act" packet, NEVER the daily total.
 */
int gadgetbridge_tx_activity(uint32_t step_delta) {
    char buf[64];
    int len = snprintf(buf, sizeof(buf),
                       "{\"t\":\"act\",\"stp\":%u,\"hrm\":0,\"rt\":0} \n", step_delta);
    if (len <= 0) {
        return -EINVAL;
    }
    return ble_nus_send((const uint8_t *)buf, (size_t)len);
}

void gadgetbridge_tx_music_cmd(const char *command) {
    char buf[64];
    gb_send(buf, snprintf(buf, sizeof(buf), "{\"t\":\"music\",\"n\":\"%s\"} \n", command));
}

void gadgetbridge_set_actfetch_sem(struct k_sem *sem) {
    actfetch_wake_sem = sem;
}

void gadgetbridge_service_actfetch(void) {
    if (!atomic_cas(&actfetch_pending, 1, 0)) {
        return;
    }
    if (!ble_nus_is_connected()) {
        return;
    }

    int64_t cursor_sec = 0;
    k_mutex_lock(&actfetch_lock, K_FOREVER);
    cursor_sec = actfetch_since_sec;
    k_mutex_unlock(&actfetch_lock);

    const char *start_msg = "{\"t\":\"actfetch\",\"state\":\"start\"} \n";
    gb_send(start_msg, (int)strlen(start_msg));
    k_msleep(25);

    uint32_t sent = 0U;
    int64_t next_sec = 0;
    uint16_t steps = 0U;
    while (ble_nus_is_connected() &&
           health_log_next_actfetch(cursor_sec, &next_sec, &steps)) {
        char buf[96];
        int len = snprintf(buf, sizeof(buf),
                           "{\"t\":\"act\",\"ts\":%lld,\"stp\":%u,\"hrm\":0,\"mov\":0} \n",
                           next_sec * 1000LL, steps);
        if (len > 0) {
            (void)ble_nus_send((const uint8_t *)buf, (size_t)len);
        }
        cursor_sec = next_sec;
        sent++;
        k_msleep(25);
    }

    if (ble_nus_is_connected()) {
        const char *end_msg = "{\"t\":\"actfetch\",\"state\":\"end\"} \n";
        gb_send(end_msg, (int)strlen(end_msg));
    }
    LOG_INF("GB actfetch complete (%u buckets sent)", sent);
}
