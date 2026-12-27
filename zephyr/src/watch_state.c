#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <string.h>
#include "watch_state.h"
#include "periph/slot_mode.h"
#include "periph/health_log.h"
#include "sensors/rtc_sync.h"

static K_MUTEX_DEFINE(ws_lock);
static K_SEM_DEFINE(ui_wake_sem, 0, 1);
static K_SEM_DEFINE(sensor_wake_sem, 0, 1);

static watch_state_t ws = {
    .batt_pct = 0,
    .batt_mv = 0,
    .step_goal = 10000,
    .sleep_timeout_sec = 15,
    .brightness_pct = 75,
    .time_format_12h = true,
    .wrist_wake_en = true,
    .ble_enabled = true,
    .watch_face = 0,
    .current_hour = 0,
    .desk_mode = 1U,
};

static uint16_t last_hw_steps = 0;
static uint32_t last_saved_steps = 0;
static int16_t steps_year = -1;
static int16_t steps_mon_day = -1; /* (tm_mon << 8) | tm_mday */

static atomic_t wake_request = ATOMIC_INIT(0);
static atomic_t sleeping_state = ATOMIC_INIT(0);
static atomic_t wrist_wake_atomic = ATOMIC_INIT(1);
static int64_t last_activity_ms;
static ws_power_diag_t power_diag;

K_MSGQ_DEFINE(notif_q, sizeof(gb_notification_t), 2, 4);

/* Notification persistent storage for horizontal paging */
static gb_notification_t notif_items[MAX_STORED_NOTIFS];
static uint8_t notif_count = 0;
static atomic_t notif_gen = ATOMIC_INIT(0);

/* Gadgetbridge Weather / Media / Call shared states */
static ws_weather_t ws_weather;
static atomic_t weather_gen = ATOMIC_INIT(0);
static ws_media_t ws_media;
static atomic_t media_gen = ATOMIC_INIT(0);
static ws_call_t ws_call;
static atomic_t call_gen = ATOMIC_INIT(0);
static atomic_t cfg_gen = ATOMIC_INIT(0);

uint32_t ws_cfg_get_gen(void) {
    return (uint32_t)atomic_get(&cfg_gen);
}

void ws_get(watch_state_t *out) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    *out = ws;
    k_mutex_unlock(&ws_lock);
}

bool ws_get_hms(int *hour, int *min, int *sec) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool ok = ws.time_valid;
    if (ok) {
        if (hour) *hour = ws.time.tm_hour;
        if (min)  *min  = ws.time.tm_min;
        if (sec)  *sec  = ws.time.tm_sec;
    }
    k_mutex_unlock(&ws_lock);
    return ok;
}

void ws_set_time(const struct tm *t) {
    bool trusted = rtc_sync_is_time_trusted();
    int16_t md = (int16_t)(((t->tm_mon & 0xFF) << 8) | (t->tm_mday & 0xFF));
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.time = *t;
    ws.time_valid = true;
    ws.current_hour = t->tm_hour;
    uint32_t goal = ws.step_goal;
    if (trusted) {
        steps_year = (int16_t)t->tm_year;
        steps_mon_day = md;
    }
    k_mutex_unlock(&ws_lock);

    /* Don't let an unverified POR fallback date (2026-12-01) wipe NVS steps or emit bogus DAILY.CSV rows */
    if (!trusted) {
        return;
    }

    /* Advance 10-minute ring buffer and detect calendar midnight rollovers */
    uint8_t evts = health_log_on_time(t, goal);
    if (evts & HEALTH_EVT_DAY_ROLLED) {
        k_mutex_lock(&ws_lock, K_FOREVER);
        ws.steps = 0;
        memset(ws.hourly_steps, 0, sizeof(ws.hourly_steps));
        last_saved_steps = 0;
        k_mutex_unlock(&ws_lock);
    }
    if (evts != HEALTH_EVT_NONE) {
        slot_mode_schedule_steps_save();
    }
}

void ws_set_battery(uint16_t mv, uint8_t pct, bool charging) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.batt_mv = mv;
    ws.batt_pct = pct;
    ws.charging = charging;
    k_mutex_unlock(&ws_lock);

    health_log_on_battery(mv, pct, charging);
}

void ws_set_steps(uint32_t steps, bool imu_ok) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.steps = steps;
    ws.imu_ok = imu_ok;
    k_mutex_unlock(&ws_lock);
}

void ws_set_ble(bool connected) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.ble_connected = connected;
    k_mutex_unlock(&ws_lock);
}

/* Goal & Hourly Step Tracking */
uint32_t ws_get_step_goal(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    uint32_t goal = ws.step_goal;
    k_mutex_unlock(&ws_lock);
    return goal;
}

void ws_set_step_goal(uint32_t goal) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool changed = (ws.step_goal != goal);
    ws.step_goal = goal;
    k_mutex_unlock(&ws_lock);
    if (changed) {
        atomic_inc(&cfg_gen);
        slot_mode_schedule_save();
    }
}

void ws_update_hw_steps(uint16_t hw_steps, bool imu_ok) {
    bool should_save = false;
    uint16_t valid_delta = 0U;

    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.imu_ok = imu_ok;
    if (imu_ok) {
        uint16_t delta = (uint16_t)(hw_steps - last_hw_steps);
        if (delta > 0U && delta < 5000U) {
            valid_delta = delta;
            ws.steps += delta;
            uint8_t hr = ws.current_hour % 24U;
            uint32_t cur_hr = ws.hourly_steps[hr] + delta;
            ws.hourly_steps[hr] = (cur_hr > 65535U) ? 65535U : (uint16_t)cur_hr;
            if (ws.steps >= last_saved_steps + 25U) {
                should_save = true;
            }
        }
        last_hw_steps = hw_steps;
    }
    k_mutex_unlock(&ws_lock);

    if (valid_delta > 0U) {
        health_log_add_steps(valid_delta);
    }
    if (should_save) {
        slot_mode_schedule_steps_save();
    }
}

void ws_record_step_increment(uint8_t current_hour, uint32_t total_steps) {
    ARG_UNUSED(current_hour);
    ws_update_hw_steps((uint16_t)total_steps, true);
}

void ws_get_hourly_steps(uint16_t out[24]) {
    health_log_get_today_hourly(out);
}

void ws_get_persisted_steps(uint32_t *total_steps, uint16_t hourly_out[24],
                            int16_t *year_out, int16_t *yday_out) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    if (total_steps) *total_steps = ws.steps;
    if (hourly_out) memcpy(hourly_out, ws.hourly_steps, sizeof(ws.hourly_steps));
    if (year_out) *year_out = steps_year;
    if (yday_out) *yday_out = steps_mon_day;
    k_mutex_unlock(&ws_lock);
}

void ws_restore_persisted_steps(uint32_t total_steps, const uint16_t hourly_in[24],
                                int16_t year, int16_t yday) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.steps = total_steps;
    if (hourly_in) {
        memcpy(ws.hourly_steps, hourly_in, sizeof(ws.hourly_steps));
    }
    steps_year = year;
    steps_mon_day = yday;
    last_saved_steps = total_steps;
    last_hw_steps = 0;
    k_mutex_unlock(&ws_lock);
}

void ws_mark_steps_saved(uint32_t saved_steps) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    last_saved_steps = saved_steps;
    k_mutex_unlock(&ws_lock);
}

/* Settings Controls */
uint32_t ws_get_sleep_timeout_sec(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    uint32_t sec = ws.sleep_timeout_sec;
    k_mutex_unlock(&ws_lock);
    return sec;
}

void ws_set_sleep_timeout_sec(uint32_t sec) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool changed = (ws.sleep_timeout_sec != sec);
    ws.sleep_timeout_sec = sec;
    k_mutex_unlock(&ws_lock);
    ws_activity();
    if (changed) {
        atomic_inc(&cfg_gen);
        slot_mode_schedule_save();
    }
}

uint8_t ws_get_brightness_pct(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    uint8_t b = ws.brightness_pct;
    k_mutex_unlock(&ws_lock);
    return b;
}

void ws_set_brightness_pct(uint8_t pct) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool changed = (ws.brightness_pct != pct);
    ws.brightness_pct = pct;
    k_mutex_unlock(&ws_lock);
    ws_activity();
    if (changed) {
        atomic_inc(&cfg_gen);
        slot_mode_schedule_save();
    }
}

bool ws_get_time_format_12h(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool f = ws.time_format_12h;
    k_mutex_unlock(&ws_lock);
    return f;
}

void ws_set_time_format_12h(bool is_12h) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool changed = (ws.time_format_12h != is_12h);
    ws.time_format_12h = is_12h;
    k_mutex_unlock(&ws_lock);
    if (changed) {
        atomic_inc(&cfg_gen);
        slot_mode_schedule_save();
    }
}

bool ws_get_wrist_wake_en(void) {
    return atomic_get(&wrist_wake_atomic) != 0;
}

void ws_set_wrist_wake_en(bool en) {
    atomic_set(&wrist_wake_atomic, en ? 1 : 0);
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool changed = (ws.wrist_wake_en != en);
    ws.wrist_wake_en = en;
    k_mutex_unlock(&ws_lock);
    if (changed) {
        atomic_inc(&cfg_gen);
        slot_mode_schedule_save();
    }
}

uint8_t ws_get_watch_face(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    uint8_t f = ws.watch_face;
    k_mutex_unlock(&ws_lock);
    return f;
}

void ws_set_watch_face(uint8_t face) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool changed = (ws.watch_face != face);
    ws.watch_face = face;
    k_mutex_unlock(&ws_lock);
    if (changed) {
        atomic_inc(&cfg_gen);
        slot_mode_schedule_save();
    }
}

uint8_t ws_get_slot_mode(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    uint8_t m = ws.slot_mode;
    k_mutex_unlock(&ws_lock);
    return m;
}

void ws_set_slot_mode(uint8_t mode) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.slot_mode = mode;
    k_mutex_unlock(&ws_lock);
}

uint8_t ws_get_alert_mode(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    uint8_t m = ws.alert_mode;
    k_mutex_unlock(&ws_lock);
    return m;
}

void ws_set_alert_mode(uint8_t mode) {
    if (mode > 2U) {
        mode = 0U;
    }
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool changed = (ws.alert_mode != mode);
    ws.alert_mode = mode;
    k_mutex_unlock(&ws_lock);
    if (changed) {
        atomic_inc(&cfg_gen);
        slot_mode_schedule_save();
    }
}

bool ws_get_ble_enabled(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool en = ws.ble_enabled;
    k_mutex_unlock(&ws_lock);
    return en;
}

void ws_set_ble_enabled(bool en) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool changed = (ws.ble_enabled != en);
    ws.ble_enabled = en;
    k_mutex_unlock(&ws_lock);
    if (changed) {
        atomic_inc(&cfg_gen);
        slot_mode_schedule_save();
    }
}

void ws_restore_persisted(uint8_t slot_mode, uint8_t watch_face,
                          uint8_t brightness_pct, uint32_t sleep_timeout_sec,
                          bool time_format_12h, bool wrist_wake_en,
                          uint32_t step_goal, uint8_t alert_mode,
                          bool ble_enabled) {
    atomic_set(&wrist_wake_atomic, wrist_wake_en ? 1 : 0);
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.slot_mode = slot_mode;
    if (watch_face < 3) {
        ws.watch_face = watch_face;
    }
    if (brightness_pct >= 25 && brightness_pct <= 100) {
        ws.brightness_pct = brightness_pct;
    }
    ws.sleep_timeout_sec = sleep_timeout_sec;
    ws.time_format_12h = time_format_12h;
    ws.wrist_wake_en = wrist_wake_en;
    if (step_goal >= 1000 && step_goal <= 50000) {
        ws.step_goal = step_goal;
    }
    ws.alert_mode = (alert_mode <= 2U) ? alert_mode : 0U;
    ws.ble_enabled = ble_enabled;
    k_mutex_unlock(&ws_lock);
}

uint8_t ws_get_accent_theme(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    uint8_t t = ws.accent_theme;
    k_mutex_unlock(&ws_lock);
    return t;
}

void ws_set_accent_theme(uint8_t theme) {
    if (theme >= 5U) theme = 0U;
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool changed = (ws.accent_theme != theme);
    ws.accent_theme = theme;
    k_mutex_unlock(&ws_lock);
    if (changed) {
        atomic_inc(&cfg_gen);
        slot_mode_schedule_save();
    }
}

int8_t ws_get_dual_tz_offset_h(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    int8_t off = ws.dual_tz_offset_h;
    k_mutex_unlock(&ws_lock);
    return off;
}

void ws_set_dual_tz_offset_h(int8_t offset_h) {
    if (offset_h < -12) offset_h = -12;
    if (offset_h > 12) offset_h = 12;
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool changed = (ws.dual_tz_offset_h != offset_h);
    ws.dual_tz_offset_h = offset_h;
    k_mutex_unlock(&ws_lock);
    if (changed) {
        atomic_inc(&cfg_gen);
        slot_mode_schedule_save();
    }
}

uint8_t ws_get_night_red_mode(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    uint8_t m = ws.night_red_mode;
    k_mutex_unlock(&ws_lock);
    return m;
}

void ws_set_night_red_mode(uint8_t mode) {
    if (mode > 2U) mode = 0U;
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool changed = (ws.night_red_mode != mode);
    ws.night_red_mode = mode;
    k_mutex_unlock(&ws_lock);
    if (changed) {
        atomic_inc(&cfg_gen);
        slot_mode_schedule_save();
    }
}

bool ws_is_night_red_active(const watch_state_t *s) {
    if (!s || s->night_red_mode == 0U) {
        return false;
    }
    if (s->night_red_mode == 2U) {
        return true;
    }
    if (!s->time_valid) {
        return false;
    }
    int mins = s->time.tm_hour * 60 + s->time.tm_min;
    return (mins >= (22 * 60 + 30) || mins < (6 * 60 + 30));
}

void ws_restore_style(uint8_t accent_theme, int8_t dual_tz_offset_h, uint8_t night_red_mode) {
    if (accent_theme >= 5U) accent_theme = 0U;
    if (dual_tz_offset_h < -12 || dual_tz_offset_h > 12) dual_tz_offset_h = 0;
    if (night_red_mode > 2U) night_red_mode = 0U;
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.accent_theme = accent_theme;
    ws.dual_tz_offset_h = dual_tz_offset_h;
    ws.night_red_mode = night_red_mode;
    k_mutex_unlock(&ws_lock);
}

uint8_t ws_get_desk_mode(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    uint8_t m = ws.desk_mode;
    k_mutex_unlock(&ws_lock);
    return m;
}

void ws_set_desk_mode(uint8_t mode) {
    if (mode > 2U) mode = 1U;
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool changed = (ws.desk_mode != mode);
    ws.desk_mode = mode;
    k_mutex_unlock(&ws_lock);
    if (changed) {
        atomic_inc(&cfg_gen);
        slot_mode_schedule_save();
    }
}

void ws_restore_desk_mode(uint8_t mode) {
    if (mode > 2U) mode = 1U;
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.desk_mode = mode;
    k_mutex_unlock(&ws_lock);
}

/* User activity (touch ISR, wrist raise ISR, notification) */
void ws_activity_tagged(const char *source) {
    bool was_sleeping = ws_is_sleeping();
    unsigned int key = irq_lock();
    last_activity_ms = k_uptime_get();
    irq_unlock(key);
    atomic_set(&wake_request, 1);
    k_sem_give(&ui_wake_sem);
    k_sem_give(&sensor_wake_sem);
    if (was_sleeping) {
        printk("[Act] %s (up %lld ms)\n", source ? source : "unknown", k_uptime_get());
    }
}

void ws_activity(void) {
    ws_activity_tagged("unspecified");
}

void ws_notify_ui_wake(void) {
    k_sem_give(&ui_wake_sem);
}

int64_t ws_last_activity_ms(void) {
    unsigned int key = irq_lock();
    int64_t ts = last_activity_ms;
    irq_unlock(key);
    return ts;
}

bool ws_take_wake_request(void) {
    return atomic_cas(&wake_request, 1, 0);
}

void ws_clear_wake_state(void) {
    atomic_set(&wake_request, 0);
    k_sem_reset(&ui_wake_sem);
}

bool ws_is_sleeping(void) {
    return atomic_get(&sleeping_state) != 0;
}

void ws_set_sleeping(bool sleeping) {
    atomic_set(&sleeping_state, sleeping ? 1 : 0);
    if (!sleeping) {
        k_sem_give(&sensor_wake_sem);
    }
}

void ws_wait_for_ui_wake(k_timeout_t timeout) {
    k_sem_take(&ui_wake_sem, timeout);
}

void ws_wait_for_sensor_wake(k_timeout_t timeout) {
    k_sem_take(&sensor_wake_sem, timeout);
}

void ws_record_sleep_enter(uint16_t batt_mv) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    power_diag.sleep_enter_mv = batt_mv;
    k_mutex_unlock(&ws_lock);
}

void ws_record_sleep_exit(uint32_t sleep_sec, const char *reason) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    power_diag.last_sleep_sec = sleep_sec;
    power_diag.total_sleep_sec += sleep_sec;
    if (reason && strcmp(reason, "touch") == 0) {
        power_diag.wakes_touch++;
    } else if (reason && strcmp(reason, "imu") == 0) {
        power_diag.wakes_imu++;
    } else {
        power_diag.wakes_ble++;
    }
    k_mutex_unlock(&ws_lock);
}

void ws_record_imu_filtered(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    power_diag.imu_filtered++;
    k_mutex_unlock(&ws_lock);
}

void ws_get_power_diag(ws_power_diag_t *out) {
    if (!out) return;
    k_mutex_lock(&ws_lock, K_FOREVER);
    *out = power_diag;
    k_mutex_unlock(&ws_lock);
}

/* Multi-Notification Management */
void ws_post_notification(const gb_notification_t *n) {
    k_mutex_lock(&ws_lock, K_FOREVER);

    /* Deduplicate by non-zero Gadgetbridge ID OR identical content (ongoing Android status refreshes) */
    bool silent_update = false;
    for (int i = 0; i < notif_count; i++) {
        bool id_match = (n->id != 0U && notif_items[i].id == n->id);
        bool content_match = (strcmp(notif_items[i].sender, n->sender) == 0 &&
                              strcmp(notif_items[i].title, n->title) == 0 &&
                              strcmp(notif_items[i].body, n->body) == 0);
        if (id_match || content_match) {
            notif_items[i] = *n;
            silent_update = true;
            break;
        }
    }

    if (!silent_update) {
        if (notif_count < MAX_STORED_NOTIFS) {
            notif_items[notif_count] = *n;
            notif_count++;
        } else {
            /* Shift older notifications left */
            for (int i = 0; i < MAX_STORED_NOTIFS - 1; i++) {
                notif_items[i] = notif_items[i + 1];
            }
            notif_items[MAX_STORED_NOTIFS - 1] = *n;
        }
    }

    k_mutex_unlock(&ws_lock);
    atomic_inc(&notif_gen);

    /* Only wake the screen & buzz for genuinely NEW notifications; ongoing updates refresh silently */
    if (!silent_update) {
        gb_notification_t discard;
        while (k_msgq_get(&notif_q, &discard, K_NO_WAIT) == 0) {
            /* Drain stale queued popup so rapid bursts never flash stacked popups */
        }
        (void)k_msgq_put(&notif_q, n, K_NO_WAIT);

        ws_activity_tagged("ble_notif");
    }
}

bool ws_get_notification(gb_notification_t *out) {
    return k_msgq_get(&notif_q, out, K_NO_WAIT) == 0;
}

uint8_t ws_notif_count(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    uint8_t c = notif_count;
    k_mutex_unlock(&ws_lock);
    return c;
}

bool ws_notif_get_at(uint8_t idx, gb_notification_t *out) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    if (idx >= notif_count) {
        k_mutex_unlock(&ws_lock);
        return false;
    }
    *out = notif_items[idx];
    k_mutex_unlock(&ws_lock);
    return true;
}

void ws_notif_dismiss_at(uint8_t idx) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    if (idx < notif_count) {
        for (int i = idx; i < notif_count - 1; i++) {
            notif_items[i] = notif_items[i + 1];
        }
        notif_count--;
    }
    k_mutex_unlock(&ws_lock);
}

void ws_notif_clear_all(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    notif_count = 0;
    k_mutex_unlock(&ws_lock);
    atomic_inc(&notif_gen);
}

void ws_notif_update_by_id(uint32_t id, const char *title, const char *body) {
    if (id == 0U) return;
    bool changed = false;
    k_mutex_lock(&ws_lock, K_FOREVER);
    for (int i = 0; i < notif_count; i++) {
        if (notif_items[i].id == id) {
            if (title && title[0]) {
                strncpy(notif_items[i].title, title, sizeof(notif_items[i].title) - 1U);
                notif_items[i].title[sizeof(notif_items[i].title) - 1U] = '\0';
            }
            if (body && body[0]) {
                strncpy(notif_items[i].body, body, sizeof(notif_items[i].body) - 1U);
                notif_items[i].body[sizeof(notif_items[i].body) - 1U] = '\0';
            }
            changed = true;
            break;
        }
    }
    k_mutex_unlock(&ws_lock);
    if (changed) {
        atomic_inc(&notif_gen);
    }
}

bool ws_notif_remove_by_id(uint32_t id) {
    if (id == 0U) return false;
    bool removed = false;
    k_mutex_lock(&ws_lock, K_FOREVER);
    for (int i = 0; i < notif_count; i++) {
        if (notif_items[i].id == id) {
            for (int j = i; j < notif_count - 1; j++) {
                notif_items[j] = notif_items[j + 1];
            }
            notif_count--;
            removed = true;
            break;
        }
    }
    k_mutex_unlock(&ws_lock);
    if (removed) {
        atomic_inc(&notif_gen);
    }
    return removed;
}

uint32_t ws_notif_get_gen(void) {
    return (uint32_t)atomic_get(&notif_gen);
}

void ws_set_weather(const ws_weather_t *w) {
    if (!w) return;
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws_weather = *w;
    k_mutex_unlock(&ws_lock);
    atomic_inc(&weather_gen);
}

void ws_get_weather(ws_weather_t *out) {
    if (!out) return;
    k_mutex_lock(&ws_lock, K_FOREVER);
    *out = ws_weather;
    k_mutex_unlock(&ws_lock);
}

uint32_t ws_weather_get_gen(void) {
    return (uint32_t)atomic_get(&weather_gen);
}

void ws_set_media_info(const char *artist, const char *track) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws_media.valid = true;
    if (artist) {
        strncpy(ws_media.artist, artist, sizeof(ws_media.artist) - 1U);
        ws_media.artist[sizeof(ws_media.artist) - 1U] = '\0';
    }
    if (track) {
        strncpy(ws_media.track, track, sizeof(ws_media.track) - 1U);
        ws_media.track[sizeof(ws_media.track) - 1U] = '\0';
    }
    k_mutex_unlock(&ws_lock);
    atomic_inc(&media_gen);
}

void ws_set_media_playing(bool playing) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws_media.valid = true;
    ws_media.playing = playing;
    k_mutex_unlock(&ws_lock);
    atomic_inc(&media_gen);
}

void ws_get_media(ws_media_t *out) {
    if (!out) return;
    k_mutex_lock(&ws_lock, K_FOREVER);
    *out = ws_media;
    k_mutex_unlock(&ws_lock);
}

uint32_t ws_media_get_gen(void) {
    return (uint32_t)atomic_get(&media_gen);
}

void ws_set_call(bool active, bool incoming, const char *name, const char *number) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws_call.active = active;
    ws_call.incoming = incoming;
    if (name) {
        strncpy(ws_call.name, name, sizeof(ws_call.name) - 1U);
        ws_call.name[sizeof(ws_call.name) - 1U] = '\0';
    } else if (!active) {
        ws_call.name[0] = '\0';
    }
    if (number) {
        strncpy(ws_call.number, number, sizeof(ws_call.number) - 1U);
        ws_call.number[sizeof(ws_call.number) - 1U] = '\0';
    } else if (!active) {
        ws_call.number[0] = '\0';
    }
    k_mutex_unlock(&ws_lock);
    atomic_inc(&call_gen);
    if (active && incoming) {
        ws_activity_tagged("ble_call");
    }
}

void ws_get_call(ws_call_t *out) {
    if (!out) return;
    k_mutex_lock(&ws_lock, K_FOREVER);
    *out = ws_call;
    k_mutex_unlock(&ws_lock);
}

uint32_t ws_call_get_gen(void) {
    return (uint32_t)atomic_get(&call_gen);
}

/* Gadgetbridge Calendar Events */
static ws_cal_event_t cal_events[MAX_CAL_EVENTS];
static uint8_t cal_count = 0U;
static atomic_t cal_gen = ATOMIC_INIT(0);

static void cal_sort_locked(void) {
    for (uint8_t i = 1U; i < cal_count; i++) {
        ws_cal_event_t key = cal_events[i];
        int8_t j = (int8_t)i - 1;
        while (j >= 0 && cal_events[j].local_ts > key.local_ts) {
            cal_events[j + 1] = cal_events[j];
            j--;
        }
        cal_events[j + 1] = key;
    }
}

void ws_cal_upsert(const ws_cal_event_t *ev) {
    if (!ev || ev->title[0] == '\0') return;
    k_mutex_lock(&ws_lock, K_FOREVER);
    for (uint8_t i = 0U; i < cal_count; i++) {
        if (cal_events[i].id == ev->id && ev->id != 0) {
            cal_events[i] = *ev;
            cal_sort_locked();
            k_mutex_unlock(&ws_lock);
            atomic_inc(&cal_gen);
            return;
        }
    }
    if (cal_count < MAX_CAL_EVENTS) {
        cal_events[cal_count++] = *ev;
    } else if (ev->local_ts < cal_events[MAX_CAL_EVENTS - 1U].local_ts) {
        cal_events[MAX_CAL_EVENTS - 1U] = *ev;
    }
    cal_sort_locked();
    k_mutex_unlock(&ws_lock);
    atomic_inc(&cal_gen);
}

void ws_cal_delete(int64_t id) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    for (uint8_t i = 0U; i < cal_count; i++) {
        if (cal_events[i].id == id) {
            for (uint8_t j = i; j + 1U < cal_count; j++) {
                cal_events[j] = cal_events[j + 1U];
            }
            cal_count--;
            break;
        }
    }
    k_mutex_unlock(&ws_lock);
    atomic_inc(&cal_gen);
}

uint8_t ws_cal_count(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    uint8_t c = cal_count;
    k_mutex_unlock(&ws_lock);
    return c;
}

bool ws_cal_get_at(uint8_t idx, ws_cal_event_t *out) {
    if (!out) return false;
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool ok = (idx < cal_count);
    if (ok) {
        *out = cal_events[idx];
    }
    k_mutex_unlock(&ws_lock);
    return ok;
}

uint32_t ws_cal_get_gen(void) {
    return (uint32_t)atomic_get(&cal_gen);
}

static atomic_t ota_entering_flag = ATOMIC_INIT(0);
static atomic_t just_updated_flag = ATOMIC_INIT(0);

void ws_set_ota_entering(bool entering) {
    atomic_set(&ota_entering_flag, entering ? 1 : 0);
}

bool ws_take_ota_entering(void) {
    return atomic_cas(&ota_entering_flag, 1, 0);
}

void ws_set_just_updated(bool updated) {
    atomic_set(&just_updated_flag, updated ? 1 : 0);
}

bool ws_take_just_updated(void) {
    return atomic_cas(&just_updated_flag, 1, 0);
}

/* MAX30102 Optical Heart Rate & SpO2 Shared State */
static ws_hr_t ws_hr;
static atomic_t hr_gen = ATOMIC_INIT(0);
static atomic_t hr_req_active = ATOMIC_INIT(0);
static atomic_t hr_reprobe_req = ATOMIC_INIT(0);

void ws_set_hr(const ws_hr_t *hr) {
    if (!hr) return;
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws_hr = *hr;
    k_mutex_unlock(&ws_lock);
    atomic_inc(&hr_gen);
}

void ws_get_hr(ws_hr_t *out) {
    if (!out) return;
    k_mutex_lock(&ws_lock, K_FOREVER);
    *out = ws_hr;
    k_mutex_unlock(&ws_lock);
}

bool ws_is_hr_present(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool p = ws_hr.present;
    k_mutex_unlock(&ws_lock);
    return p;
}

uint32_t ws_hr_get_gen(void) {
    return (uint32_t)atomic_get(&hr_gen);
}

void ws_hr_request_measure(bool enable) {
    atomic_set(&hr_req_active, enable ? 1 : 0);
    k_sem_give(&sensor_wake_sem);
}

bool ws_hr_is_measure_requested(void) {
    return atomic_get(&hr_req_active) != 0;
}

void ws_hr_request_reprobe(void) {
    atomic_set(&hr_reprobe_req, 1);
    k_sem_give(&sensor_wake_sem);
}

bool ws_hr_take_reprobe_request(void) {
    return atomic_cas(&hr_reprobe_req, 1, 0);
}
