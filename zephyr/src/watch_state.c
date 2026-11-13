#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <string.h>
#include "watch_state.h"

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
    .current_hour = 0,
};

static uint32_t prev_total_steps = 0;
static int prev_day_of_year = -1;

static atomic_t wake_request = ATOMIC_INIT(0);
static atomic_t sleeping_state = ATOMIC_INIT(0);
static atomic_t wrist_wake_atomic = ATOMIC_INIT(1);
static int64_t last_activity_ms;

K_MSGQ_DEFINE(notif_q, sizeof(gb_notification_t), 2, 4);

/* Notification persistent storage for horizontal paging */
static gb_notification_t notif_items[MAX_STORED_NOTIFS];
static uint8_t notif_count = 0;

void ws_get(watch_state_t *out) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    *out = ws;
    k_mutex_unlock(&ws_lock);
}

void ws_set_time(const struct tm *t) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.time = *t;
    ws.time_valid = true;
    ws.current_hour = t->tm_hour;

    /* Detect new day and reset hourly history if day changed */
    if (prev_day_of_year != -1 && prev_day_of_year != t->tm_yday) {
        memset(ws.hourly_steps, 0, sizeof(ws.hourly_steps));
    }
    prev_day_of_year = t->tm_yday;

    k_mutex_unlock(&ws_lock);
}

void ws_set_battery(uint16_t mv, uint8_t pct, bool charging) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.batt_mv = mv;
    ws.batt_pct = pct;
    ws.charging = charging;
    k_mutex_unlock(&ws_lock);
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
    ws.step_goal = goal;
    k_mutex_unlock(&ws_lock);
}

void ws_record_step_increment(uint8_t current_hour, uint32_t total_steps) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    if (total_steps > prev_total_steps) {
        uint32_t delta = total_steps - prev_total_steps;
        if (current_hour < 24) {
            uint32_t current_val = ws.hourly_steps[current_hour];
            if (current_val + delta > 65535) {
                ws.hourly_steps[current_hour] = 65535;
            } else {
                ws.hourly_steps[current_hour] += (uint16_t)delta;
            }
        }
        prev_total_steps = total_steps;
        ws.steps = total_steps;
    } else if (prev_total_steps == 0) {
        prev_total_steps = total_steps;
        ws.steps = total_steps;
    }
    k_mutex_unlock(&ws_lock);
}

void ws_get_hourly_steps(uint16_t out[24]) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    memcpy(out, ws.hourly_steps, sizeof(ws.hourly_steps));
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
    ws.sleep_timeout_sec = sec;
    k_mutex_unlock(&ws_lock);
    ws_activity();
}

uint8_t ws_get_brightness_pct(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    uint8_t b = ws.brightness_pct;
    k_mutex_unlock(&ws_lock);
    return b;
}

void ws_set_brightness_pct(uint8_t pct) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.brightness_pct = pct;
    k_mutex_unlock(&ws_lock);
    ws_activity();
}

bool ws_get_time_format_12h(void) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    bool f = ws.time_format_12h;
    k_mutex_unlock(&ws_lock);
    return f;
}

void ws_set_time_format_12h(bool is_12h) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.time_format_12h = is_12h;
    k_mutex_unlock(&ws_lock);
}

bool ws_get_wrist_wake_en(void) {
    return atomic_get(&wrist_wake_atomic) != 0;
}

void ws_set_wrist_wake_en(bool en) {
    atomic_set(&wrist_wake_atomic, en ? 1 : 0);
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.wrist_wake_en = en;
    k_mutex_unlock(&ws_lock);
}

/* User activity (touch ISR, wrist raise ISR, notification) */
void ws_activity_tagged(const char *source) {
    unsigned int key = irq_lock();
    last_activity_ms = k_uptime_get();
    irq_unlock(key);
    atomic_set(&wake_request, 1);
    k_sem_give(&ui_wake_sem);
    k_sem_give(&sensor_wake_sem);
    printk("[Act] %s (up %lld ms)\n", source ? source : "unknown", k_uptime_get());
}

void ws_activity(void) {
    ws_activity_tagged("unspecified");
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

/* Multi-Notification Management */
void ws_post_notification(const gb_notification_t *n) {
    k_mutex_lock(&ws_lock, K_FOREVER);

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

    k_mutex_unlock(&ws_lock);

    /* Post to queue for waking UI if sleeping */
    if (k_msgq_put(&notif_q, n, K_NO_WAIT) != 0) {
        gb_notification_t discard;
        k_msgq_get(&notif_q, &discard, K_NO_WAIT);
        k_msgq_put(&notif_q, n, K_NO_WAIT);
    }

    ws_activity();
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
}
