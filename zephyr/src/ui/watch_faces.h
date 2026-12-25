#ifndef WATCH_FACES_H
#define WATCH_FACES_H

#include <stdint.h>
#include <stdbool.h>
#include <lvgl.h>
#include "watch_state.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WF_PILOT   = 0,
    WF_DIGITAL = 1,
    WF_ORBITAL = 2,
    WF_COUNT   = 3,
} watch_face_id_t;

typedef enum {
    WF_COMP_WEATHER  = 0,
    WF_COMP_STEPS    = 1,
    WF_COMP_BATTERY  = 2,
    WF_COMP_MEDIA    = 3,
    WF_COMP_CALENDAR = 4,
    WF_COMP_HR       = 5,
} wf_comp_id_t;

typedef void (*wf_changed_cb_t)(uint8_t new_face);
typedef void (*wf_comp_cb_t)(wf_comp_id_t comp);

void wf_init(lv_obj_t *parent, wf_changed_cb_t on_change);
void wf_set_comp_cb(wf_comp_cb_t on_comp);
void wf_set_face(uint8_t face_id);
uint8_t wf_get_face(void);
const char *wf_get_face_name(uint8_t face_id);
uint32_t wf_get_accent_hex(uint8_t theme_idx);

void wf_update_time(int hour, int min, int sec);
void wf_update_date(int year, int mon, int day, int wday);
void wf_update_battery(int pct, bool charging);
void wf_update_steps(uint32_t steps, uint32_t goal);
void wf_update_ble(bool connected);
void wf_update_weather(const ws_weather_t *w, bool metric);
void wf_update_media(const ws_media_t *m);
void wf_update_hr(const ws_hr_t *hr);
void wf_refresh_style(void);
void wf_refresh_format(void);
void wf_set_sliding(bool sliding);

#ifdef __cplusplus
}
#endif

#endif /* WATCH_FACES_H */
