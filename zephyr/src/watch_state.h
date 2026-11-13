/*
 * watch_state.h - Thread-safe shared state between sensor/BLE threads and the UI thread.
 *
 * LVGL (v8.4 in Zephyr 3.7) is NOT thread-safe. Only the UI thread may call lv_* functions.
 * Producer threads publish data here; the UI thread polls it and updates widgets.
 */
#ifndef WATCH_STATE_H
#define WATCH_STATE_H

#include <zephyr/kernel.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "ble/gadgetbridge.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_STORED_NOTIFS 8

typedef struct {
    struct tm time;
    bool time_valid;
    uint16_t batt_mv;
    uint8_t batt_pct;
    bool charging;
    uint32_t steps;
    bool imu_ok;
    bool ble_connected;

    /* Goal & Hourly History */
    uint32_t step_goal;
    uint16_t hourly_steps[24];
    uint8_t current_hour;

    /* Settings */
    uint32_t sleep_timeout_sec; /* 0 = never / always-on */
    uint8_t brightness_pct;     /* 25, 50, 75, 100 */
    bool time_format_12h;       /* true = 12h, false = 24h */
    bool wrist_wake_en;         /* tilt to wake enabled */
} watch_state_t;

void ws_get(watch_state_t *out);
void ws_set_time(const struct tm *t);
void ws_set_battery(uint16_t mv, uint8_t pct, bool charging);
void ws_set_steps(uint32_t steps, bool imu_ok);
void ws_set_ble(bool connected);

/* Goal & Hourly Step Tracking */
uint32_t ws_get_step_goal(void);
void ws_set_step_goal(uint32_t goal);
void ws_record_step_increment(uint8_t current_hour, uint32_t total_steps);
void ws_get_hourly_steps(uint16_t out[24]);

/* Settings Controls */
uint32_t ws_get_sleep_timeout_sec(void);
void ws_set_sleep_timeout_sec(uint32_t sec);
uint8_t ws_get_brightness_pct(void);
void ws_set_brightness_pct(uint8_t pct);
bool ws_get_time_format_12h(void);
void ws_set_time_format_12h(bool is_12h);
bool ws_get_wrist_wake_en(void);
void ws_set_wrist_wake_en(bool en);

/* User activity (touch, wrist raise, notification) - ISR-safe, resets sleep timer and signals wake */
void ws_activity(void);
void ws_activity_tagged(const char *source);
int64_t ws_last_activity_ms(void);
bool ws_take_wake_request(void);
void ws_clear_wake_state(void);
bool ws_is_sleeping(void);
void ws_set_sleeping(bool sleeping);
void ws_wait_for_ui_wake(k_timeout_t timeout);
void ws_wait_for_sensor_wake(k_timeout_t timeout);

/* Multi-Notification Management */
void ws_post_notification(const gb_notification_t *n);
bool ws_get_notification(gb_notification_t *out);
uint8_t ws_notif_count(void);
bool ws_notif_get_at(uint8_t idx, gb_notification_t *out);
void ws_notif_dismiss_at(uint8_t idx);
void ws_notif_clear_all(void);

#ifdef __cplusplus
}
#endif

#endif /* WATCH_STATE_H */
