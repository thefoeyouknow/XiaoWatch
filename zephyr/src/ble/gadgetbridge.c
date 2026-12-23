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
#include "periph/usonic.h"
#include "watch_state.h"

LOG_MODULE_REGISTER(gadgetbridge, LOG_LEVEL_INF);

static gb_notif_cb_t notification_callback = NULL;
static char rx_buffer[1024];
static size_t rx_idx = 0;
static bool rx_truncated = false;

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

static int16_t normalize_temp_k(long v) {
    /* Gadgetbridge WeatherSpec sends Kelvin (e.g. 295); some bridges send Celsius (-40..60) */
    if (v > 150 && v < 400) {
        return (int16_t)v;
    }
    if (v >= -80 && v <= 100) {
        return (int16_t)(v + 273);
    }
    return 0;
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
    } else if (strcmp(type, "notify~") == 0) {
        long id = 0;
        if (get_json_int(json, "id", &id) && id != 0) {
            char title[64] = {0};
            char body[128] = {0};
            get_json_str(json, "title", title, sizeof(title));
            get_json_str(json, "body", body, sizeof(body));
            ws_notif_update_by_id((uint32_t)id, title[0] ? title : NULL, body[0] ? body : NULL);
            LOG_INF("Notification updated (id=%ld)", id);
        }
    } else if (strcmp(type, "notify-") == 0) {
        long id = 0;
        if (get_json_int(json, "id", &id) && id != 0) {
            (void)ws_notif_remove_by_id((uint32_t)id);
            LOG_INF("Notification removed from phone (id=%ld)", id);
        }
    } else if (strcmp(type, "weather") == 0) {
        ws_weather_t w = {0};
        long v = 0;
        if (get_json_int(json, "temp", &v)) {
            w.temp_k = normalize_temp_k(v);
            w.valid = (w.temp_k > 0);
        }
        if (get_json_int(json, "hi", &v))   w.hi_k = normalize_temp_k(v);
        if (get_json_int(json, "lo", &v))   w.lo_k = normalize_temp_k(v);
        if (get_json_int(json, "hum", &v))  w.hum = (uint8_t)((v < 0) ? 0 : (v > 100 ? 100 : v));
        if (get_json_int(json, "rain", &v)) w.rain = (uint8_t)((v < 0) ? 0 : (v > 100 ? 100 : v));
        if (get_json_int(json, "wind", &v)) w.wind_kph = (uint16_t)((v < 0) ? 0 : v);
        if (get_json_int(json, "code", &v)) w.code = (uint16_t)((v < 0) ? 0 : v);
        get_json_str(json, "txt", w.cond, sizeof(w.cond));
        get_json_str(json, "loc", w.loc, sizeof(w.loc));
        if (w.valid) {
            ws_set_weather(&w);
            LOG_INF("Weather synced: %dK (%d..%dK) hum=%u%% '%s' [%s]",
                    w.temp_k, w.lo_k, w.hi_k, w.hum, w.cond, w.loc);
        }
    } else if (strcmp(type, "musicinfo") == 0) {
        char artist[36] = {0};
        char track[40] = {0};
        get_json_str(json, "artist", artist, sizeof(artist));
        get_json_str(json, "track", track, sizeof(track));
        ws_set_media_info(artist, track);
        LOG_INF("Media info: '%s' - '%s'", track, artist);
    } else if (strcmp(type, "musicstate") == 0) {
        char st[16] = {0};
        if (get_json_str(json, "state", st, sizeof(st))) {
            ws_set_media_playing(strcmp(st, "play") == 0);
            LOG_INF("Media state: %s", st);
        }
    } else if (strcmp(type, "call") == 0) {
        char cmd[16] = {0};
        char name[36] = {0};
        char number[24] = {0};
        get_json_str(json, "cmd", cmd, sizeof(cmd));
        get_json_str(json, "name", name, sizeof(name));
        get_json_str(json, "number", number, sizeof(number));
        if (strcmp(cmd, "incoming") == 0) {
            ws_set_call(true, true, name, number);
            LOG_INF("Incoming call: %s (%s)", name[0] ? name : "Unknown", number);
        } else if (strcmp(cmd, "end") == 0 || strcmp(cmd, "start") == 0 ||
                   strcmp(cmd, "accept") == 0) {
            ws_set_call(false, false, NULL, NULL);
            LOG_INF("Call state cleared (%s)", cmd);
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
    } else if (strcmp(type, "calendar") == 0) {
        ws_cal_event_t ev;
        memset(&ev, 0, sizeof(ev));
        int64_t id = 0, ts = 0, dur = 0;
        (void)get_json_int64(json, "id", &id);
        (void)get_json_int64(json, "timestamp", &ts);
        (void)get_json_int64(json, "durationInSeconds", &dur);
        if (ts > 100000000000LL) {
            ts /= 1000LL;
        }
        ev.id = id;
        ev.all_day = (strstr(json, "\"allDay\":true") != NULL) ||
                     (strstr(json, "\"allDay\":1") != NULL);
        /* Android/Gadgetbridge all-day events are encoded at 00:00:00 UTC of the event date */
        ev.local_ts = ev.all_day ? ts : (ts + ((int64_t)s_tz_min * 60LL));
        ev.duration_sec = (dur > 0) ? (uint32_t)dur : 0U;
        get_json_str(json, "title", ev.title, sizeof(ev.title));
        get_json_str(json, "location", ev.location, sizeof(ev.location));
        ws_cal_upsert(&ev);
        LOG_INF("GB calendar event: '%s' (id=%lld)", ev.title, (long long)ev.id);
    } else if (strcmp(type, "calendar-") == 0) {
        int64_t id = 0;
        if (get_json_int64(json, "id", &id)) {
            ws_cal_delete(id);
            LOG_INF("GB calendar deleted (id=%lld)", (long long)id);
        }
    } else if (strcmp(type, "force_calendar_sync_start") == 0) {
        gadgetbridge_tx_force_calendar_sync();
        LOG_INF("GB calendar sync start -> replied with ids:[]");
    } else if (strcmp(type, "find") == 0) {
        if (strstr(json, "\"n\":false")) {
            usonic_stop_all();
        } else {
            ws_activity_tagged("gb_find");
            usonic_play_pattern(USONIC_PAT_FIND);
        }
    } else if (strcmp(type, "vibrate") == 0) {
        ws_activity_tagged("gb_vibe");
        usonic_play_pattern(USONIC_PAT_FIND);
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
            rx_truncated = false;
            continue;
        }
        if (c == '\n') {
            if (rx_idx > 0) {
                rx_buffer[rx_idx] = '\0';
                if (rx_truncated) {
                    LOG_INF("GB RX long line truncated at %u B (processing head)", (unsigned)rx_idx);
                }
                process_line(rx_buffer);
                rx_idx = 0;
                rx_truncated = false;
            }
        } else if ((unsigned char)c < 0x20 && c != '\r') {
            /* Skip \x10 (Espruino "echo off") and control chars */
            continue;
        } else if (c != '\r') {
            if (rx_idx < sizeof(rx_buffer) - 1) {
                rx_buffer[rx_idx++] = c;
            } else {
                /* Keep the head of long payloads (e.g. weather with multi-day forecast arrays) */
                rx_truncated = true;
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

void gadgetbridge_tx_notify_action(uint32_t id, const char *action) {
    if (id == 0U || !action) return;
    char buf[72];
    gb_send(buf, snprintf(buf, sizeof(buf), "{\"t\":\"notify\",\"id\":%u,\"n\":\"%s\"} \n",
                          id, action));
}

void gadgetbridge_tx_find_phone(bool ring) {
    char buf[48];
    gb_send(buf, snprintf(buf, sizeof(buf), "{\"t\":\"findPhone\",\"n\":%s} \n",
                          ring ? "true" : "false"));
}

void gadgetbridge_tx_call_action(const char *action) {
    if (!action) return;
    char buf[64];
    gb_send(buf, snprintf(buf, sizeof(buf), "{\"t\":\"call\",\"n\":\"%s\"} \n", action));
}

void gadgetbridge_tx_force_calendar_sync(void) {
    const char *msg = "{\"t\":\"force_calendar_sync\",\"ids\":[]} \n";
    gb_send(msg, (int)strlen(msg));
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
