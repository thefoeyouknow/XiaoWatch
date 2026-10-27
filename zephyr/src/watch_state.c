#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <string.h>
#include "watch_state.h"

static K_MUTEX_DEFINE(ws_lock);
static watch_state_t ws = {
    .batt_pct = 0,
    .batt_mv = 0,
};

static atomic_t wake_request = ATOMIC_INIT(0);
static int64_t last_activity_ms;

K_MSGQ_DEFINE(notif_q, sizeof(gb_notification_t), 2, 4);

void ws_get(watch_state_t *out) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    *out = ws;
    k_mutex_unlock(&ws_lock);
}

void ws_set_time(const struct tm *t) {
    k_mutex_lock(&ws_lock, K_FOREVER);
    ws.time = *t;
    ws.time_valid = true;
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

void ws_activity(void) {
    last_activity_ms = k_uptime_get();
    atomic_set(&wake_request, 1);
}

int64_t ws_last_activity_ms(void) {
    return last_activity_ms;
}

bool ws_take_wake_request(void) {
    return atomic_cas(&wake_request, 1, 0);
}

void ws_post_notification(const gb_notification_t *n) {
    if (k_msgq_put(&notif_q, n, K_NO_WAIT) != 0) {
        /* Queue full: drop the oldest so the newest is shown */
        gb_notification_t discard;
        k_msgq_get(&notif_q, &discard, K_NO_WAIT);
        k_msgq_put(&notif_q, n, K_NO_WAIT);
    }
    ws_activity();
}

bool ws_get_notification(gb_notification_t *out) {
    return k_msgq_get(&notif_q, out, K_NO_WAIT) == 0;
}
