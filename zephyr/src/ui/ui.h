#ifndef UI_H
#define UI_H

#include <stdint.h>
#include <stdbool.h>
#include <lvgl.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Font declarations */
extern const lv_font_t fontawesome;
extern const lv_font_t Teams;

/* Teams Status Constants */
#define TEAMS_STATUS_AVAILABLE     0
#define TEAMS_STATUS_IN_MEETING    1
#define TEAMS_STATUS_APPEAR_OFFLINE 2
#define TEAMS_STATUS_DND           3

void ui_init(void);
void ui_update_time(int hour, int min, int sec);
void ui_update_date(int year, int mon, int day, int wday);
void ui_update_battery(int pct, bool charging);
void ui_update_steps(uint32_t steps, uint32_t goal);
void ui_update_ble(bool connected);
void ui_show_notification(const char *sender, const char *title, const char *body);
void ui_set_teams_status(uint8_t status);

#ifdef __cplusplus
}
#endif

#endif /* UI_H */
