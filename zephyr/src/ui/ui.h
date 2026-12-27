#ifndef UI_H
#define UI_H

#include <stdint.h>
#include <stdbool.h>
#include <zephyr/device.h>
#include <lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

void ui_init(void);
void ui_update_time(int hour, int min, int sec);
void ui_update_date(int year, int mon, int day, int wday);
void ui_update_battery(int pct, bool charging);
void ui_update_steps(uint32_t steps, uint32_t goal);
void ui_update_ble(bool connected);
void ui_show_notification(const char *sender, const char *title, const char *body);
void ui_show_ota_entering(void);
void ui_show_update_complete(const char *ver);
void ui_show_charging_status(uint8_t pct, uint16_t mv, bool full);
void ui_hide_charging_status(void);
void ui_desk_show(void);
void ui_desk_hide(void);
void ui_desk_update(void);
bool ui_desk_is_active(void);
bool ui_desk_was_dismissed(void);
void ui_desk_clear_dismissed(void);
void ui_refresh_notifications(void);
void ui_refresh_activity(void);
void ui_refresh_settings(void);
void ui_refresh_weather(void);
void ui_refresh_media(void);
void ui_refresh_hr(void);
void ui_refresh_calendar(void);
void ui_refresh_style(void);
void ui_refresh_call(void);
void ui_refresh_alarm(void);
bool ui_timer_check_expired(void);
bool ui_timer_is_ringing(void);
void ui_refresh_timer_modal(void);
int64_t ui_timer_remaining_ms(void);
void ui_navigate_to(lv_obj_t *target);
void ui_return_home_instant(void);
bool ui_is_photo_active(void);
bool ui_consume_photo_draw_req(void);
void ui_draw_active_photo(const struct device *disp);
bool ui_is_sliding(void);
bool ui_is_touch_pressed(void);
bool ui_touch_flush(void);
void ui_touch_enable_wake_irq(bool enable);
bool ui_consume_touch_wake_pending(void);
bool ui_consume_touch_had_pts(void);

#ifdef __cplusplus
}
#endif

#endif /* UI_H */
