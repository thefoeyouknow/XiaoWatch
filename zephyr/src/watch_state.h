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
    uint8_t watch_face;         /* 0 = Pilot, 1 = Digital, 2 = Orbital */
    uint8_t slot_mode;          /* 0 = SD Card + USB MSC, 1 = uSonicSD */
    uint8_t alert_mode;         /* 0 = Haptic+Audio, 1 = Haptic Only, 2 = Silent */
    bool ble_enabled;           /* User BLE radio toggle (persisted via xw/cfg) */
    uint8_t accent_theme;       /* 0=Cyan, 1=Amber, 2=Emerald, 3=Crimson, 4=Ice */
    int8_t dual_tz_offset_h;    /* Secondary travel clock offset (-12..+12, 0=Off) */
    uint8_t night_red_mode;     /* 0=Off, 1=Auto (22:30-06:30), 2=On */
    uint8_t desk_mode;          /* 0=Off, 1=Nightstand (default), 2=Always-On */
} watch_state_t;

void ws_get(watch_state_t *out);
bool ws_get_hms(int *hour, int *min, int *sec);
void ws_set_time(const struct tm *t);
void ws_set_battery(uint16_t mv, uint8_t pct, bool charging);
void ws_set_steps(uint32_t steps, bool imu_ok);
void ws_set_ble(bool connected);

/* Goal & Hourly Step Tracking */
uint32_t ws_get_step_goal(void);
void ws_set_step_goal(uint32_t goal);
void ws_update_hw_steps(uint16_t hw_steps, bool imu_ok);
void ws_record_step_increment(uint8_t current_hour, uint32_t total_steps);
void ws_get_hourly_steps(uint16_t out[24]);
void ws_get_persisted_steps(uint32_t *total_steps, uint16_t hourly_out[24],
                            int16_t *year_out, int16_t *yday_out);
void ws_restore_persisted_steps(uint32_t total_steps, const uint16_t hourly_in[24],
                                int16_t year, int16_t yday);
void ws_mark_steps_saved(uint32_t saved_steps);

/* Settings Controls */
uint32_t ws_cfg_get_gen(void);
uint32_t ws_get_sleep_timeout_sec(void);
void ws_set_sleep_timeout_sec(uint32_t sec);
uint8_t ws_get_brightness_pct(void);
void ws_set_brightness_pct(uint8_t pct);
bool ws_get_time_format_12h(void);
void ws_set_time_format_12h(bool is_12h);
bool ws_get_wrist_wake_en(void);
void ws_set_wrist_wake_en(bool en);
uint8_t ws_get_watch_face(void);
void ws_set_watch_face(uint8_t face);
uint8_t ws_get_slot_mode(void);
void ws_set_slot_mode(uint8_t mode);
uint8_t ws_get_alert_mode(void);
void ws_set_alert_mode(uint8_t mode);
bool ws_get_ble_enabled(void);
void ws_set_ble_enabled(bool en);
uint8_t ws_get_accent_theme(void);
void ws_set_accent_theme(uint8_t theme);
int8_t ws_get_dual_tz_offset_h(void);
void ws_set_dual_tz_offset_h(int8_t offset_h);
uint8_t ws_get_night_red_mode(void);
void ws_set_night_red_mode(uint8_t mode);
bool ws_is_night_red_active(const watch_state_t *s);
uint8_t ws_get_desk_mode(void);
void ws_set_desk_mode(uint8_t mode);
void ws_restore_desk_mode(uint8_t mode);

/* Boot-time restore from NVS (does not re-trigger NVS save) */
void ws_restore_persisted(uint8_t slot_mode, uint8_t watch_face,
                          uint8_t brightness_pct, uint32_t sleep_timeout_sec,
                          bool time_format_12h, bool wrist_wake_en,
                          uint32_t step_goal, uint8_t alert_mode,
                          bool ble_enabled);
void ws_restore_style(uint8_t accent_theme, int8_t dual_tz_offset_h, uint8_t night_red_mode);

/* User activity (touch, wrist raise, notification) - ISR-safe, resets sleep timer and signals wake */
void ws_activity(void);
void ws_activity_tagged(const char *source);
void ws_notify_ui_wake(void);
int64_t ws_last_activity_ms(void);
bool ws_take_wake_request(void);
void ws_clear_wake_state(void);
bool ws_is_sleeping(void);
void ws_set_sleeping(bool sleeping);
void ws_wait_for_ui_wake(k_timeout_t timeout);
void ws_wait_for_sensor_wake(k_timeout_t timeout);

typedef struct {
    uint16_t sleep_enter_mv;
    uint32_t last_sleep_sec;
    uint32_t total_sleep_sec;
    uint32_t wakes_touch;
    uint32_t wakes_imu;
    uint32_t wakes_ble;
    uint32_t imu_filtered;
} ws_power_diag_t;

void ws_record_sleep_enter(uint16_t batt_mv);
void ws_record_sleep_exit(uint32_t sleep_sec, const char *reason);
void ws_record_imu_filtered(void);
void ws_get_power_diag(ws_power_diag_t *out);

/* Multi-Notification Management */
void ws_post_notification(const gb_notification_t *n);
bool ws_get_notification(gb_notification_t *out);
uint8_t ws_notif_count(void);
bool ws_notif_get_at(uint8_t idx, gb_notification_t *out);
void ws_notif_dismiss_at(uint8_t idx);
void ws_notif_clear_all(void);
void ws_notif_update_by_id(uint32_t id, const char *title, const char *body);
bool ws_notif_remove_by_id(uint32_t id);
uint32_t ws_notif_get_gen(void);

/* Gadgetbridge Weather State (stored in Kelvin; displayed Imperial default or Metric) */
typedef struct {
    bool     valid;
    int16_t  temp_k;      /* Current temp in Kelvin (e.g. 295 = 72 F / 22 C) */
    int16_t  hi_k;        /* Daily high in Kelvin */
    int16_t  lo_k;        /* Daily low in Kelvin */
    uint8_t  hum;         /* Relative humidity 0..100% */
    uint8_t  rain;        /* Precip probability / mm */
    uint16_t wind_kph;    /* Wind speed in km/h (converted to mph when Imperial) */
    uint16_t code;        /* OpenWeather condition code (200..804) */
    char     cond[28];    /* Short condition description */
    char     loc[24];     /* City / location name */
} ws_weather_t;

void ws_set_weather(const ws_weather_t *w);
void ws_get_weather(ws_weather_t *out);
uint32_t ws_weather_get_gen(void);

/* Gadgetbridge Media State */
typedef struct {
    bool valid;
    bool playing;
    char track[40];
    char artist[36];
} ws_media_t;

void ws_set_media_info(const char *artist, const char *track);
void ws_set_media_playing(bool playing);
void ws_get_media(ws_media_t *out);
uint32_t ws_media_get_gen(void);

/* Gadgetbridge Incoming Call State */
typedef struct {
    bool active;
    bool incoming;
    char name[36];
    char number[24];
} ws_call_t;

void ws_set_call(bool active, bool incoming, const char *name, const char *number);
void ws_get_call(ws_call_t *out);
uint32_t ws_call_get_gen(void);

/* Gadgetbridge Calendar Events (up to 16 upcoming events) */
#define MAX_CAL_EVENTS 16
typedef struct {
    int64_t  id;
    int64_t  local_ts;      /* Start time in local epoch seconds */
    uint32_t duration_sec;
    bool     all_day;
    char     title[36];
    char     location[28];
} ws_cal_event_t;

void ws_cal_upsert(const ws_cal_event_t *ev);
void ws_cal_delete(int64_t id);
uint8_t ws_cal_count(void);
bool ws_cal_get_at(uint8_t idx, ws_cal_event_t *out);
uint32_t ws_cal_get_gen(void);

/* OTA Transition & Post-Update Bookend Flags */
void ws_set_ota_entering(bool entering);
bool ws_take_ota_entering(void);
void ws_set_just_updated(bool updated);
bool ws_take_just_updated(void);

/* MAX30102 Optical Heart Rate & SpO2 Shared State */
typedef struct {
    bool     present;      /* true if MAX30102 detected on I2C1 (0x57) */
    bool     measuring;    /* true while LEDs are actively sampling */
    bool     contact;      /* true when optical skin contact detected */
    uint8_t  bpm;          /* Last valid heart rate in BPM (0 = none) */
    uint8_t  spo2;         /* Last valid SpO2 % (0 = none) */
    uint8_t  confidence;   /* 0..100% signal quality */
    int64_t  measured_ms;  /* k_uptime_get() of last valid sample */
} ws_hr_t;

void ws_set_hr(const ws_hr_t *hr);
void ws_get_hr(ws_hr_t *out);
bool ws_is_hr_present(void);
uint32_t ws_hr_get_gen(void);
void ws_hr_request_measure(bool enable);
bool ws_hr_is_measure_requested(void);
void ws_hr_request_reprobe(void);
bool ws_hr_take_reprobe_request(void);

#ifdef __cplusplus
}
#endif

#endif /* WATCH_STATE_H */
