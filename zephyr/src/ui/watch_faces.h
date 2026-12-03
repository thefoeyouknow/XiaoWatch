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

typedef void (*wf_changed_cb_t)(uint8_t new_face);

void wf_init(lv_obj_t *parent, wf_changed_cb_t on_change);
void wf_set_face(uint8_t face_id);
uint8_t wf_get_face(void);
const char *wf_get_face_name(uint8_t face_id);

void wf_update_time(int hour, int min, int sec);
void wf_update_date(int year, int mon, int day, int wday);
void wf_update_battery(int pct, bool charging);
void wf_update_steps(uint32_t steps, uint32_t goal);
void wf_update_ble(bool connected);
void wf_update_weather(const ws_weather_t *w, bool metric);
void wf_refresh_format(void);
void wf_set_sliding(bool sliding);

#ifdef __cplusplus
}
#endif

#endif /* WATCH_FACES_H */
