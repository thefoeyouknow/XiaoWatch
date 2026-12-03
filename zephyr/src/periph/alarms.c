/*
 * alarms.c - 3-Slot NVS-Persisted Alarm Engine with +5 min Snooze & Deep-Sleep Wake
 */
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <stdio.h>
#include <string.h>

#include "alarms.h"
#include "slot_mode.h"
#include "usonic.h"
#include "watch_state.h"

LOG_MODULE_REGISTER(alarms, LOG_LEVEL_INF);

static K_MUTEX_DEFINE(alm_lock);

static xw_alarm_t g_alarms[ALARM_COUNT] = {
    { .hour = 7,  .min = 0,  .enabled = 0, .repeat = 1 }, /* 07:00 Daily */
    { .hour = 8,  .min = 30, .enabled = 0, .repeat = 0 }, /* 08:30 Once  */
    { .hour = 12, .min = 0,  .enabled = 0, .repeat = 0 }, /* 12:00 Once  */
};

static bool     g_ringing = false;
static bool     g_from_snooze = false;
static bool     g_is_test = false;
static uint8_t  g_ring_idx = 0;
static uint8_t  g_ring_hour = 7;
static uint8_t  g_ring_min = 0;
static int64_t  g_ring_start_ms = 0;

static bool     g_snooze_active = false;
static int64_t  g_snooze_due_ms = 0;
static uint8_t  g_snooze_idx = 0;
static uint8_t  g_snooze_hour = 7;
static uint8_t  g_snooze_min = 0;

static int32_t  g_last_fire_key = -1;
static uint32_t g_alm_gen = 0;

void alarms_format_time(uint8_t hour, uint8_t min, bool is_12h, char *buf, size_t len) {
    if (!buf || len == 0) {
        return;
    }
    if (is_12h) {
        uint8_t h12 = (uint8_t)(hour % 12U);
        if (h12 == 0U) {
            h12 = 12U;
        }
        snprintf(buf, len, "%u:%02u %s", h12, min, (hour >= 12U) ? "PM" : "AM");
    } else {
        snprintf(buf, len, "%02u:%02u", hour, min);
    }
}

void alarms_get(uint8_t idx, xw_alarm_t *out) {
    if (!out) {
        return;
    }
    if (idx >= ALARM_COUNT) {
        idx = 0;
    }
    k_mutex_lock(&alm_lock, K_FOREVER);
    *out = g_alarms[idx];
    k_mutex_unlock(&alm_lock);
}

void alarms_set(uint8_t idx, uint8_t hour, uint8_t min, bool enabled, bool repeat) {
    if (idx >= ALARM_COUNT) {
        return;
    }
    hour %= 24U;
    min %= 60U;

    k_mutex_lock(&alm_lock, K_FOREVER);
    g_alarms[idx].hour = hour;
    g_alarms[idx].min = min;
    g_alarms[idx].enabled = enabled ? 1U : 0U;
    g_alarms[idx].repeat = repeat ? 1U : 0U;
    if (!enabled && g_snooze_active && g_snooze_idx == idx) {
        g_snooze_active = false;
    }
    /* Allow newly edited alarm to fire even if set to the current minute */
    g_last_fire_key = -1;
    g_alm_gen++;
    k_mutex_unlock(&alm_lock);

    slot_mode_schedule_alarms_save();
    LOG_INF("[Alarm] #%u set %02u:%02u (%s, %s)",
            idx + 1U, hour, min, enabled ? "ON" : "OFF", repeat ? "Daily" : "Once");
}

bool alarms_toggle(uint8_t idx) {
    if (idx >= ALARM_COUNT) {
        return false;
    }
    k_mutex_lock(&alm_lock, K_FOREVER);
    g_alarms[idx].enabled = g_alarms[idx].enabled ? 0U : 1U;
    bool en = (g_alarms[idx].enabled != 0U);
    if (!en && g_snooze_active && g_snooze_idx == idx) {
        g_snooze_active = false;
    }
    g_alm_gen++;
    k_mutex_unlock(&alm_lock);

    slot_mode_schedule_alarms_save();
    return en;
}

bool alarms_check_tick(const struct tm *now) {
    int64_t up_ms = k_uptime_get();
    bool fired = false;
    bool need_save = false;

    k_mutex_lock(&alm_lock, K_FOREVER);

    /* 1. Safety timeout: auto-stop unattended ring after 60 s */
    if (g_ringing) {
        if ((up_ms - g_ring_start_ms) >= ((int64_t)ALARM_TIMEOUT_SEC * 1000LL)) {
            g_ringing = false;
            if (!g_is_test && g_ring_idx < ALARM_COUNT && !g_alarms[g_ring_idx].repeat) {
                g_alarms[g_ring_idx].enabled = 0U;
                need_save = true;
            }
            g_alm_gen++;
            k_mutex_unlock(&alm_lock);
            usonic_stop_all();
            if (need_save) {
                slot_mode_schedule_alarms_save();
            }
            LOG_INF("[Alarm] Auto-stopped after %us timeout", ALARM_TIMEOUT_SEC);
            return false;
        }
        k_mutex_unlock(&alm_lock);
        return false;
    }

    /* 2. Check active +5 min snooze deadline */
    if (g_snooze_active && up_ms >= g_snooze_due_ms) {
        g_snooze_active = false;
        g_ringing = true;
        g_from_snooze = true;
        g_is_test = false;
        g_ring_idx = g_snooze_idx;
        g_ring_hour = g_snooze_hour;
        g_ring_min = g_snooze_min;
        g_ring_start_ms = up_ms;
        g_alm_gen++;
        fired = true;
    }

    /* 3. Check RTC HH:MM match across all 3 slots (once per minute) */
    if (!fired && now && now->tm_year >= 120) {
        int32_t key = ((now->tm_year * 400) + now->tm_yday) * 1440 +
                      (now->tm_hour * 60) + now->tm_min;
        if (key != g_last_fire_key) {
            for (uint8_t i = 0; i < ALARM_COUNT; i++) {
                if (g_alarms[i].enabled &&
                    g_alarms[i].hour == (uint8_t)now->tm_hour &&
                    g_alarms[i].min == (uint8_t)now->tm_min) {
                    g_last_fire_key = key;
                    g_ringing = true;
                    g_from_snooze = false;
                    g_is_test = false;
                    g_ring_idx = i;
                    g_ring_hour = g_alarms[i].hour;
                    g_ring_min = g_alarms[i].min;
                    g_ring_start_ms = up_ms;
                    g_alm_gen++;
                    fired = true;
                    break;
                }
            }
        }
    }

    k_mutex_unlock(&alm_lock);

    if (fired) {
        LOG_INF("[Alarm] TRIGGERED #%u (%02u:%02u%s)",
                g_ring_idx + 1U, g_ring_hour, g_ring_min,
                g_from_snooze ? ", snooze" : "");
        ws_activity_tagged("alarm");
    }
    return fired;
}

void alarms_trigger_test(uint8_t idx) {
    if (idx >= ALARM_COUNT) {
        idx = 0;
    }
    k_mutex_lock(&alm_lock, K_FOREVER);
    g_ringing = true;
    g_from_snooze = false;
    g_is_test = true;
    g_ring_idx = idx;
    g_ring_hour = g_alarms[idx].hour;
    g_ring_min = g_alarms[idx].min;
    g_ring_start_ms = k_uptime_get();
    g_alm_gen++;
    k_mutex_unlock(&alm_lock);

    ws_activity_tagged("alarm_test");
}

void alarms_snooze(void) {
    k_mutex_lock(&alm_lock, K_FOREVER);
    g_ringing = false;
    if (!g_is_test) {
        g_snooze_active = true;
        g_snooze_idx = g_ring_idx;
        g_snooze_hour = g_ring_hour;
        g_snooze_min = g_ring_min;
        g_snooze_due_ms = k_uptime_get() + ((int64_t)ALARM_SNOOZE_SEC * 1000LL);
    }
    g_alm_gen++;
    k_mutex_unlock(&alm_lock);

    usonic_stop_all();
    LOG_INF("[Alarm] Snoozed (+%us)", ALARM_SNOOZE_SEC);
}

void alarms_dismiss(void) {
    bool need_save = false;

    k_mutex_lock(&alm_lock, K_FOREVER);
    g_ringing = false;
    g_snooze_active = false;
    if (!g_is_test && g_ring_idx < ALARM_COUNT && !g_alarms[g_ring_idx].repeat) {
        g_alarms[g_ring_idx].enabled = 0U;
        need_save = true;
    }
    g_is_test = false;
    g_alm_gen++;
    k_mutex_unlock(&alm_lock);

    usonic_stop_all();
    if (need_save) {
        slot_mode_schedule_alarms_save();
    }
    LOG_INF("[Alarm] Dismissed");
}

bool alarms_is_ringing(void) {
    k_mutex_lock(&alm_lock, K_FOREVER);
    bool r = g_ringing;
    k_mutex_unlock(&alm_lock);
    return r;
}

void alarms_get_ring_state(alarm_ring_state_t *out) {
    if (!out) {
        return;
    }
    k_mutex_lock(&alm_lock, K_FOREVER);
    out->ringing = g_ringing;
    out->from_snooze = g_from_snooze;
    out->is_test = g_is_test;
    out->snooze_active = g_snooze_active;
    out->alarm_idx = g_ring_idx;
    out->hour = g_ring_hour;
    out->min = g_ring_min;
    if (g_snooze_active) {
        int64_t rem_ms = g_snooze_due_ms - k_uptime_get();
        int64_t rem_m = (rem_ms > 0) ? ((rem_ms + 59999LL) / 60000LL) : 1LL;
        out->snooze_rem_min = (uint8_t)((rem_m > 99) ? 99 : rem_m);
    } else {
        out->snooze_rem_min = 0;
    }
    k_mutex_unlock(&alm_lock);
}

uint32_t alarms_get_gen(void) {
    k_mutex_lock(&alm_lock, K_FOREVER);
    uint32_t g = g_alm_gen;
    k_mutex_unlock(&alm_lock);
    return g;
}

void alarms_format_summary(char *buf, size_t len, bool is_12h) {
    if (!buf || len == 0) {
        return;
    }

    k_mutex_lock(&alm_lock, K_FOREVER);
    if (g_ringing) {
        k_mutex_unlock(&alm_lock);
        snprintf(buf, len, "Ringing!");
        return;
    }
    if (g_snooze_active) {
        int64_t rem_ms = g_snooze_due_ms - k_uptime_get();
        int64_t rem_m = (rem_ms > 0) ? ((rem_ms + 59999LL) / 60000LL) : 1LL;
        k_mutex_unlock(&alm_lock);
        snprintf(buf, len, "Snooze %um", (unsigned)rem_m);
        return;
    }

    int first_idx = -1;
    uint8_t en_cnt = 0;
    uint16_t best_min = 0xFFFFU;
    for (uint8_t i = 0; i < ALARM_COUNT; i++) {
        if (g_alarms[i].enabled) {
            en_cnt++;
            uint16_t m = (uint16_t)g_alarms[i].hour * 60U + g_alarms[i].min;
            if (m < best_min) {
                best_min = m;
                first_idx = i;
            }
        }
    }
    xw_alarm_t chosen = (first_idx >= 0) ? g_alarms[first_idx] : g_alarms[0];
    k_mutex_unlock(&alm_lock);

    if (en_cnt == 0U) {
        snprintf(buf, len, "Off");
        return;
    }
    char tbuf[14];
    alarms_format_time(chosen.hour, chosen.min, is_12h, tbuf, sizeof(tbuf));
    if (en_cnt > 1U) {
        snprintf(buf, len, "%s +%u", tbuf, (unsigned)(en_cnt - 1U));
    } else {
        snprintf(buf, len, "%s", tbuf);
    }
}

void alarms_export_nvs(alarm_nvs_blob_t *out) {
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->magic = XW_ALARM_MAGIC;
    out->version = XW_ALARM_VER;
    k_mutex_lock(&alm_lock, K_FOREVER);
    memcpy(out->items, g_alarms, sizeof(g_alarms));
    k_mutex_unlock(&alm_lock);
}

void alarms_restore_nvs(const alarm_nvs_blob_t *in) {
    if (!in || in->magic != XW_ALARM_MAGIC || in->version != XW_ALARM_VER) {
        return;
    }
    k_mutex_lock(&alm_lock, K_FOREVER);
    for (uint8_t i = 0; i < ALARM_COUNT; i++) {
        g_alarms[i].hour = (in->items[i].hour < 24U) ? in->items[i].hour : 7U;
        g_alarms[i].min = (in->items[i].min < 60U) ? in->items[i].min : 0U;
        g_alarms[i].enabled = in->items[i].enabled ? 1U : 0U;
        g_alarms[i].repeat = in->items[i].repeat ? 1U : 0U;
    }
    g_alm_gen++;
    k_mutex_unlock(&alm_lock);
}
