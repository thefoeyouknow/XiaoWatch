/*
 * watch_state.h - Thread-safe shared state between sensor/BLE threads and the UI thread.
 *
 * LVGL (v8.4 in Zephyr 3.7) is NOT thread-safe. Only the UI thread may call lv_* functions.
 * Producer threads publish data here; the UI thread polls it and updates widgets.
 */
#ifndef WATCH_STATE_H
#define WATCH_STATE_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "ble/gadgetbridge.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    struct tm time;
    bool time_valid;
    uint16_t batt_mv;
    uint8_t batt_pct;
    bool charging;
    uint32_t steps;
    bool imu_ok;
    bool ble_connected;
} watch_state_t;

void ws_get(watch_state_t *out);
void ws_set_time(const struct tm *t);
void ws_set_battery(uint16_t mv, uint8_t pct, bool charging);
void ws_set_steps(uint32_t steps, bool imu_ok);
void ws_set_ble(bool connected);

/* User activity (touch, wrist raise, notification) - resets the sleep timer and requests wake. */
void ws_activity(void);
int64_t ws_last_activity_ms(void);
bool ws_take_wake_request(void);

/* Notification hand-off from BLE thread to UI thread. */
void ws_post_notification(const gb_notification_t *n);
bool ws_get_notification(gb_notification_t *out);

#ifdef __cplusplus
}
#endif

#endif /* WATCH_STATE_H */
