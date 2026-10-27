#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <stdio.h>
#include "ui.h"

LOG_MODULE_REGISTER(ui, LOG_LEVEL_INF);

/* Circular 240x240 UI Elements */
static lv_obj_t *tv;
static lv_obj_t *tile_clock;
static lv_obj_t *tile_notifs;
static lv_obj_t *tile_activity;
static lv_obj_t *tile_settings;

/* Clock Widgets */
static lv_obj_t *lbl_time;
static lv_obj_t *lbl_battery;
static lv_obj_t *lbl_steps;
static lv_obj_t *lbl_teams;
static lv_obj_t *notif_popup = NULL;

void ui_init(void) {
    LOG_INF("Initializing XiaoWatch LVGL 240x240 UI...");

    /* Set active screen background to rich dark navy */
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_hex(0x001B44), 0);
    lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, 0);

    /* Create 4-direction Tileview */
    tv = lv_tileview_create(lv_scr_act());
    lv_obj_set_style_bg_color(tv, lv_color_hex(0x001B44), 0);
    lv_obj_set_style_bg_opa(tv, LV_OPA_COVER, 0);

    /* Center Tile: Clock */
    tile_clock = lv_tileview_add_tile(tv, 0, 0, LV_DIR_ALL);

    /* Top Tile: Notifications */
    tile_notifs = lv_tileview_add_tile(tv, 0, 1, LV_DIR_BOTTOM);

    /* Right Tile: Activity */
    tile_activity = lv_tileview_add_tile(tv, 1, 0, LV_DIR_LEFT);

    /* Left Tile: Settings */
    tile_settings = lv_tileview_add_tile(tv, 2, 0, LV_DIR_RIGHT);

    /* --- Clock Tile Design --- */
    lbl_time = lv_label_create(tile_clock);
    lv_obj_set_style_text_font(lbl_time, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(lbl_time, lv_color_white(), 0);
    lv_label_set_text(lbl_time, "12:00:00");
    lv_obj_align(lbl_time, LV_ALIGN_CENTER, 0, -20);

    /* Battery Label */
    lbl_battery = lv_label_create(tile_clock);
    lv_obj_set_style_text_font(lbl_battery, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_battery, lv_palette_main(LV_PALETTE_GREEN), 0);
    lv_label_set_text(lbl_battery, "BAT: 100%");
    lv_obj_align(lbl_battery, LV_ALIGN_CENTER, 0, 25);

    /* Step Count Label */
    lbl_steps = lv_label_create(tile_clock);
    lv_obj_set_style_text_font(lbl_steps, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_steps, lv_palette_main(LV_PALETTE_BLUE), 0);
    lv_label_set_text(lbl_steps, "Steps: 0");
    lv_obj_align(lbl_steps, LV_ALIGN_CENTER, 0, 50);

    /* Teams Status Indicator */
    lbl_teams = lv_label_create(tile_clock);
    lv_obj_set_style_text_font(lbl_teams, &Teams, 0);
    lv_obj_set_style_text_color(lbl_teams, lv_palette_main(LV_PALETTE_GREEN), 0);
    lv_label_set_text(lbl_teams, "9"); /* Teams icon */
    lv_obj_align(lbl_teams, LV_ALIGN_TOP_MID, 0, 30);

    /* Notifications Tile */
    lv_obj_t *lbl_n = lv_label_create(tile_notifs);
    lv_obj_set_style_text_color(lbl_n, lv_color_white(), 0);
    lv_label_set_text(lbl_n, "No Notifications");
    lv_obj_align(lbl_n, LV_ALIGN_CENTER, 0, 0);

    LOG_INF("UI Initialized");
}

void ui_update_time(int hour, int min, int sec) {
    if (!lbl_time) return;
    char buf[32];
    snprintf(buf, sizeof(buf), "%02d:%02d:%02d", hour, min, sec);
    lv_label_set_text(lbl_time, buf);
}

void ui_update_battery(int pct, bool charging) {
    if (!lbl_battery) return;
    char buf[32];
    if (charging) {
        snprintf(buf, sizeof(buf), "CHG: %d%%", pct);
    } else {
        snprintf(buf, sizeof(buf), "BAT: %d%%", pct);
    }
    lv_label_set_text(lbl_battery, buf);
}

void ui_update_steps(uint32_t steps, uint32_t goal) {
    if (!lbl_steps) return;
    char buf[32];
    snprintf(buf, sizeof(buf), "Steps: %u", steps);
    lv_label_set_text(lbl_steps, buf);
}

void ui_show_notification(const char *sender, const char *title, const char *body) {
    if (notif_popup) {
        lv_obj_del(notif_popup);
    }
    notif_popup = lv_obj_create(lv_layer_top());
    lv_obj_set_size(notif_popup, 210, 110);
    lv_obj_align(notif_popup, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(notif_popup, lv_color_hex(0x202020), 0);
    lv_obj_set_style_border_color(notif_popup, lv_palette_main(LV_PALETTE_BLUE), 0);
    lv_obj_set_style_radius(notif_popup, 12, 0);

    lv_obj_t *s = lv_label_create(notif_popup);
    lv_obj_set_style_text_color(s, lv_palette_main(LV_PALETTE_LIGHT_BLUE), 0);
    lv_label_set_text(s, sender ? sender : "Notification");
    lv_obj_align(s, LV_ALIGN_TOP_LEFT, 5, 5);

    lv_obj_t *b = lv_label_create(notif_popup);
    lv_obj_set_style_text_color(b, lv_color_white(), 0);
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(b, 190);
    lv_label_set_text(b, body ? body : "");
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, 5, 25);
}

void ui_set_teams_status(uint8_t status) {
    if (!lbl_teams) return;
    lv_color_t color;
    switch (status) {
        case TEAMS_STATUS_AVAILABLE:
            color = lv_palette_main(LV_PALETTE_GREEN);
            break;
        case TEAMS_STATUS_IN_MEETING:
            color = lv_palette_main(LV_PALETTE_RED);
            break;
        case TEAMS_STATUS_DND:
            color = lv_palette_main(LV_PALETTE_PURPLE);
            break;
        default:
            color = lv_palette_main(LV_PALETTE_GREY);
            break;
    }
    lv_obj_set_style_text_color(lbl_teams, color, 0);
}
