/*
 * ui.c - XiaoWatch Pilot Face Implementation for Zephyr OS & LVGL v8
 * Faithfully ported from Arduino XiaoWatch v1.1.023
 *
 * Target: Seeed Round GC9A01A 240x240 Display
 * Features:
 *   - Outer 12 radial ticks (white)
 *   - 12 Hour numbers (montserrat_20, white)
 *   - Analog Hands: Hour (blue), Minute (green), Second (red)
 *   - Complication 9 o'clock: Day of Week (green)
 *   - Complication 3 o'clock: Month & Date Box (green border, white number)
 *   - Complication 12 o'clock: Digital Clock (grey, centered on colon)
 *   - Complication 6 o'clock: 5-Segment Battery Gauge (dynamic colors)
 *   - Center/Subdial: Steps Counter and Teams presence / BLE status
 *   - Modal Notification Card for incoming Gadgetbridge alerts
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <stdio.h>
#include <math.h>
#include "ui.h"

LOG_MODULE_REGISTER(ui, LOG_LEVEL_INF);

#ifndef PI
#define PI 3.14159265358979323846f
#endif

/* UI Objects */
static lv_obj_t *tv;
static lv_obj_t *tile_clock;
static lv_obj_t *tile_notifs;
static lv_obj_t *tile_activity;
static lv_obj_t *tile_settings;

/* Analog Face Elements */
static lv_obj_t *g_line_hour;
static lv_obj_t *g_line_min;
static lv_obj_t *g_line_sec;
static lv_point_t p_hour[2];
static lv_point_t p_min[2];
static lv_point_t p_sec[2];

/* Date Complications */
static lv_obj_t *g_label_dotw;
static lv_obj_t *g_label_month;
static lv_obj_t *g_cont_date_box;
static lv_obj_t *g_label_date_num;

/* Digital Clock Complication */
static lv_obj_t *g_digital_colon;
static lv_obj_t *g_digital_clock;
static lv_obj_t *g_digital_minutes;

/* Battery Complication (5 segments) */
static lv_obj_t *g_bat_outline;
static lv_obj_t *g_bat_nub;
static lv_obj_t *g_bat_bars[5];

/* Steps & Status Complications */
static lv_obj_t *g_label_steps;
static lv_obj_t *lbl_teams;
static lv_obj_t *g_label_ble;

/* Notification Popup */
static lv_obj_t *notif_modal = NULL;

static const char *const day_names[7] = {
    "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"
};

static const char *const month_names[12] = {
    "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
    "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"
};

/* --- Build Battery Display (5 Segment Bars) --- */
static void build_battery_display(lv_obj_t *parent) {
    g_bat_outline = lv_obj_create(parent);
    lv_obj_set_size(g_bat_outline, 34, 18);
    lv_obj_align(g_bat_outline, LV_ALIGN_CENTER, 0, 62);
    lv_obj_set_style_bg_color(g_bat_outline, lv_color_black(), 0);
    lv_obj_set_style_border_color(g_bat_outline, lv_color_white(), 0);
    lv_obj_set_style_border_width(g_bat_outline, 2, 0);
    lv_obj_set_style_pad_all(g_bat_outline, 2, 0);
    lv_obj_set_style_radius(g_bat_outline, 2, 0);
    lv_obj_clear_flag(g_bat_outline, LV_OBJ_FLAG_SCROLLABLE);

    /* Battery Nub */
    g_bat_nub = lv_obj_create(parent);
    lv_obj_set_size(g_bat_nub, 4, 8);
    lv_obj_align_to(g_bat_nub, g_bat_outline, LV_ALIGN_OUT_RIGHT_MID, 0, 0);
    lv_obj_set_style_bg_color(g_bat_nub, lv_color_white(), 0);
    lv_obj_set_style_border_width(g_bat_nub, 0, 0);
    lv_obj_clear_flag(g_bat_nub, LV_OBJ_FLAG_SCROLLABLE);

    /* 5 Internal Segments */
    for (int i = 0; i < 5; i++) {
        g_bat_bars[i] = lv_obj_create(g_bat_outline);
        lv_obj_set_size(g_bat_bars[i], 4, 10);
        lv_obj_set_pos(g_bat_bars[i], i * 6, 0);
        lv_obj_set_style_border_width(g_bat_bars[i], 0, 0);
        lv_obj_set_style_radius(g_bat_bars[i], 0, 0);
        lv_obj_set_style_bg_color(g_bat_bars[i], lv_color_hex(0x444444), 0);
        lv_obj_clear_flag(g_bat_bars[i], LV_OBJ_FLAG_SCROLLABLE);
    }
}

/* --- Build Pilot Face (Ticks, Numbers, Complications, Hands) --- */
static void build_pilot_face(lv_obj_t *parent) {
    /* 1. Dial Ticks (12 radial tick marks) */
    static lv_point_t tick_points[12][2];
    static lv_style_t style_tick;
    lv_style_init(&style_tick);
    lv_style_set_line_width(&style_tick, 3);
    lv_style_set_line_color(&style_tick, lv_color_white());

    for (int i = 0; i < 12; i++) {
        float angle = (i * 30.0f - 90.0f) * (PI / 180.0f);
        tick_points[i][0].x = 120 + (int16_t)(cosf(angle) * 119.0f);
        tick_points[i][0].y = 120 + (int16_t)(sinf(angle) * 119.0f);
        tick_points[i][1].x = 120 + (int16_t)(cosf(angle) * 110.0f);
        tick_points[i][1].y = 120 + (int16_t)(sinf(angle) * 110.0f);

        lv_obj_t *line = lv_line_create(parent);
        lv_line_set_points(line, tick_points[i], 2);
        lv_obj_add_style(line, &style_tick, 0);
    }

    /* 2. Hour Numbers 1..12 */
    for (int i = 1; i <= 12; i++) {
        float angle = (i * 30.0f - 90.0f) * (PI / 180.0f);
        int x = 120 + (int)(cosf(angle) * 100.0f);
        int y = 120 + (int)(sinf(angle) * 100.0f);

        lv_obj_t *label = lv_label_create(parent);
        lv_label_set_text_fmt(label, "%d", i);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(label, lv_color_white(), 0);
        lv_obj_set_pos(label, x - ((i >= 10) ? 12 : 6), y - 10);
    }

    /* 3. Day of Week at 9 o'clock (Left Mid) */
    g_label_dotw = lv_label_create(parent);
    lv_label_set_text(g_label_dotw, "---");
    lv_obj_set_style_text_font(g_label_dotw, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_label_dotw, lv_color_hex(0x00FF00), 0);
    lv_obj_align(g_label_dotw, LV_ALIGN_LEFT_MID, 45, 0);

    /* 4. Month + Date Box at 3 o'clock (Right Mid) */
    g_label_month = lv_label_create(parent);
    lv_label_set_text(g_label_month, "---");
    lv_obj_set_style_text_font(g_label_month, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_label_month, lv_color_hex(0x00FF00), 0);
    lv_obj_align(g_label_month, LV_ALIGN_RIGHT_MID, -65, 0);

    g_cont_date_box = lv_obj_create(parent);
    lv_obj_set_size(g_cont_date_box, 30, 24);
    lv_obj_align(g_cont_date_box, LV_ALIGN_RIGHT_MID, -30, 0);
    lv_obj_set_style_bg_opa(g_cont_date_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_cont_date_box, 2, 0);
    lv_obj_set_style_border_color(g_cont_date_box, lv_color_hex(0x00FF00), 0);
    lv_obj_set_style_radius(g_cont_date_box, 4, 0);
    lv_obj_clear_flag(g_cont_date_box, LV_OBJ_FLAG_SCROLLABLE);

    g_label_date_num = lv_label_create(g_cont_date_box);
    lv_obj_set_style_text_font(g_label_date_num, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_label_date_num, lv_color_white(), 0);
    lv_obj_center(g_label_date_num);
    lv_label_set_text(g_label_date_num, "--");

    /* 5. Digital Clock Complication (y=55) */
    g_digital_colon = lv_label_create(parent);
    lv_obj_set_style_text_font(g_digital_colon, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_digital_colon, lv_color_hex(0x888888), 0);
    lv_label_set_text(g_digital_colon, ":");
    lv_obj_align(g_digital_colon, LV_ALIGN_TOP_MID, 0, 55);

    g_digital_clock = lv_label_create(parent);
    lv_obj_set_style_text_font(g_digital_clock, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_digital_clock, lv_color_hex(0x888888), 0);
    lv_label_set_text(g_digital_clock, "12");
    lv_obj_align_to(g_digital_clock, g_digital_colon, LV_ALIGN_OUT_LEFT_MID, 0, 0);

    g_digital_minutes = lv_label_create(parent);
    lv_obj_set_style_text_font(g_digital_minutes, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(g_digital_minutes, lv_color_hex(0x888888), 0);
    lv_label_set_text(g_digital_minutes, "00");
    lv_obj_align_to(g_digital_minutes, g_digital_colon, LV_ALIGN_OUT_RIGHT_MID, 0, 0);

    /* 6. Teams Status Icon (Top Center, above digital time) */
    lbl_teams = lv_label_create(parent);
    lv_obj_set_style_text_font(lbl_teams, &Teams, 0);
    lv_obj_set_style_text_color(lbl_teams, lv_palette_main(LV_PALETTE_GREEN), 0);
    lv_label_set_text(lbl_teams, "9");
    lv_obj_align(lbl_teams, LV_ALIGN_TOP_MID, 0, 24);

    /* 7. Steps & BLE Status Indicator (Between center and battery) */
    g_label_steps = lv_label_create(parent);
    lv_obj_set_style_text_font(g_label_steps, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(g_label_steps, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(g_label_steps, "Steps: 0");
    lv_obj_align(g_label_steps, LV_ALIGN_CENTER, 0, 40);

    g_label_ble = lv_label_create(parent);
    lv_obj_set_style_text_font(g_label_ble, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(g_label_ble, lv_color_hex(0x666666), 0);
    lv_label_set_text(g_label_ble, "BLE: ADV");
    lv_obj_align(g_label_ble, LV_ALIGN_CENTER, 0, -22);

    /* 8. 5-Segment Battery Gauge at 6 o'clock */
    build_battery_display(parent);

    /* 9. Analog Hands */
    /* Hour Hand (Blue, 6px wide, length 60) */
    static lv_style_t style_hour;
    lv_style_init(&style_hour);
    lv_style_set_line_width(&style_hour, 6);
    lv_style_set_line_color(&style_hour, lv_color_hex(0x2196F3));
    lv_style_set_line_rounded(&style_hour, true);
    g_line_hour = lv_line_create(parent);
    lv_obj_add_style(g_line_hour, &style_hour, 0);

    /* Minute Hand (Green, 4px wide, length 90) */
    static lv_style_t style_min;
    lv_style_init(&style_min);
    lv_style_set_line_width(&style_min, 4);
    lv_style_set_line_color(&style_min, lv_color_hex(0x00E676));
    lv_style_set_line_rounded(&style_min, true);
    g_line_min = lv_line_create(parent);
    lv_obj_add_style(g_line_min, &style_min, 0);

    /* Second Hand (Red, 2px wide, length 110) */
    static lv_style_t style_sec;
    lv_style_init(&style_sec);
    lv_style_set_line_width(&style_sec, 2);
    lv_style_set_line_color(&style_sec, lv_color_hex(0xFF1744));
    g_line_sec = lv_line_create(parent);
    lv_obj_add_style(g_line_sec, &style_sec, 0);

    /* Center Pivot Dot */
    lv_obj_t *pivot = lv_obj_create(parent);
    lv_obj_set_size(pivot, 8, 8);
    lv_obj_set_style_radius(pivot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(pivot, lv_color_white(), 0);
    lv_obj_set_style_border_width(pivot, 0, 0);
    lv_obj_align(pivot, LV_ALIGN_CENTER, 0, 0);
    lv_obj_clear_flag(pivot, LV_OBJ_FLAG_SCROLLABLE);
}

void ui_init(void) {
    LOG_INF("Initializing XiaoWatch Authentic Pilot Face...");

    /* Active screen in solid black */
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), 0);
    lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, 0);

    /* Create 4-direction Tileview */
    tv = lv_tileview_create(lv_scr_act());
    lv_obj_set_style_bg_color(tv, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(tv, LV_OPA_COVER, 0);

    /* Center Tile: Pilot Clock */
    tile_clock = lv_tileview_add_tile(tv, 0, 0, LV_DIR_ALL);
    build_pilot_face(tile_clock);

    /* Top Tile: Notifications */
    tile_notifs = lv_tileview_add_tile(tv, 0, 1, LV_DIR_BOTTOM);
    lv_obj_t *lbl_n = lv_label_create(tile_notifs);
    lv_obj_set_style_text_color(lbl_n, lv_color_white(), 0);
    lv_label_set_text(lbl_n, "No Notifications\n\nSwipe DOWN to Clock");
    lv_obj_align(lbl_n, LV_ALIGN_CENTER, 0, 0);

    /* Right Tile: Activity */
    tile_activity = lv_tileview_add_tile(tv, 1, 0, LV_DIR_LEFT);
    lv_obj_t *lbl_a = lv_label_create(tile_activity);
    lv_obj_set_style_text_color(lbl_a, lv_color_hex(0x00E5FF), 0);
    lv_label_set_text(lbl_a, "Activity & Health\n\nDaily Goal: 10,000\nSwipe LEFT to Clock");
    lv_obj_align(lbl_a, LV_ALIGN_CENTER, 0, 0);

    /* Left Tile: Settings */
    tile_settings = lv_tileview_add_tile(tv, 2, 0, LV_DIR_RIGHT);
    lv_obj_t *lbl_s = lv_label_create(tile_settings);
    lv_obj_set_style_text_color(lbl_s, lv_color_white(), 0);
    lv_label_set_text(lbl_s, "XiaoWatch v2.0\nZephyr RTOS\nSeeed nRF52840\n\nSwipe RIGHT to Clock");
    lv_obj_align(lbl_s, LV_ALIGN_CENTER, 0, 0);

    LOG_INF("Pilot Face UI Initialized successfully");
}

void ui_update_time(int hour, int min, int sec) {
    if (!g_line_sec || !g_line_min || !g_line_hour) return;

    /* Update Second Hand */
    float s_angle = (sec * 6.0f - 90.0f) * (PI / 180.0f);
    p_sec[0].x = 120;
    p_sec[0].y = 120;
    p_sec[1].x = 120 + (int16_t)(cosf(s_angle) * 110.0f);
    p_sec[1].y = 120 + (int16_t)(sinf(s_angle) * 110.0f);
    lv_line_set_points(g_line_sec, p_sec, 2);

    /* Update Minute Hand */
    float m_angle = (min * 6.0f - 90.0f) * (PI / 180.0f);
    p_min[0].x = 120;
    p_min[0].y = 120;
    p_min[1].x = 120 + (int16_t)(cosf(m_angle) * 90.0f);
    p_min[1].y = 120 + (int16_t)(sinf(m_angle) * 90.0f);
    lv_line_set_points(g_line_min, p_min, 2);

    /* Update Hour Hand */
    float h_val = (hour % 12) + (min / 60.0f);
    float h_angle = (h_val * 30.0f - 90.0f) * (PI / 180.0f);
    p_hour[0].x = 120;
    p_hour[0].y = 120;
    p_hour[1].x = 120 + (int16_t)(cosf(h_angle) * 60.0f);
    p_hour[1].y = 120 + (int16_t)(sinf(h_angle) * 60.0f);
    lv_line_set_points(g_line_hour, p_hour, 2);

    /* Update Digital Clock (12-hour format) */
    if (g_digital_clock && g_digital_colon && g_digital_minutes) {
        char buf_h[8];
        char buf_m[8];
        int h12 = (hour % 12) ? (hour % 12) : 12;
        snprintf(buf_h, sizeof(buf_h), "%d", h12);
        snprintf(buf_m, sizeof(buf_m), "%02d", min);
        lv_label_set_text(g_digital_clock, buf_h);
        lv_label_set_text(g_digital_minutes, buf_m);
        lv_obj_align_to(g_digital_clock, g_digital_colon, LV_ALIGN_OUT_LEFT_MID, 0, 0);
        lv_obj_align_to(g_digital_minutes, g_digital_colon, LV_ALIGN_OUT_RIGHT_MID, 0, 0);
    }
}

void ui_update_date(int year, int mon, int day, int wday) {
    if (g_label_dotw && wday >= 0 && wday < 7) {
        lv_label_set_text(g_label_dotw, day_names[wday]);
    }
    if (g_label_month && mon >= 1 && mon <= 12) {
        lv_label_set_text(g_label_month, month_names[mon - 1]);
    }
    if (g_label_date_num) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%d", day);
        lv_label_set_text(g_label_date_num, buf);
    }
}

void ui_update_battery(int pct, bool charging) {
    if (!g_bat_outline) return;

    /* Outline color: Cyan when charging, White when discharging */
    lv_color_t outline_color = charging ? lv_color_hex(0x00FFFF) : lv_color_white();
    lv_obj_set_style_border_color(g_bat_outline, outline_color, 0);
    if (g_bat_nub) {
        lv_obj_set_style_bg_color(g_bat_nub, outline_color, 0);
    }

    /* Bar color based on charge status / percentage */
    lv_color_t bar_color;
    if (charging) {
        bar_color = lv_color_hex(0x00FF00); /* Green charging */
    } else if (pct > 80) {
        bar_color = lv_color_hex(0x00FF00); /* Green (>=80%) */
    } else if (pct < 20) {
        bar_color = lv_color_hex(0xFF1744); /* Red (<20%) */
    } else {
        bar_color = lv_color_white();       /* White (20-80%) */
    }

    /* 5 Segment bars */
    for (int i = 0; i < 5; i++) {
        if (!g_bat_bars[i]) continue;
        if (pct > (i * 20)) {
            lv_obj_set_style_bg_color(g_bat_bars[i], bar_color, 0);
        } else {
            lv_obj_set_style_bg_color(g_bat_bars[i], lv_color_hex(0x444444), 0);
        }
    }
}

void ui_update_steps(uint32_t steps, uint32_t goal) {
    if (!g_label_steps) return;
    char buf[32];
    snprintf(buf, sizeof(buf), "Steps: %u", steps);
    lv_label_set_text(g_label_steps, buf);
}

void ui_update_ble(bool connected) {
    if (!g_label_ble) return;
    if (connected) {
        lv_obj_set_style_text_color(g_label_ble, lv_color_hex(0x00E676), 0);
        lv_label_set_text(g_label_ble, "BLE: SYNC");
    } else {
        lv_obj_set_style_text_color(g_label_ble, lv_color_hex(0x888888), 0);
        lv_label_set_text(g_label_ble, "BLE: ADV");
    }
}

static void notif_dismiss_cb(lv_event_t *e) {
    if (notif_modal) {
        lv_obj_del(notif_modal);
        notif_modal = NULL;
    }
}

void ui_show_notification(const char *sender, const char *title, const char *body) {
    if (notif_modal) {
        lv_obj_del(notif_modal);
        notif_modal = NULL;
    }

    notif_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(notif_modal, 210, 140);
    lv_obj_align(notif_modal, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(notif_modal, lv_color_hex(0x1A1A24), 0);
    lv_obj_set_style_border_color(notif_modal, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_border_width(notif_modal, 2, 0);
    lv_obj_set_style_radius(notif_modal, 14, 0);
    lv_obj_add_event_cb(notif_modal, notif_dismiss_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_from = lv_label_create(notif_modal);
    lv_obj_set_style_text_color(lbl_from, lv_color_hex(0x00E5FF), 0);
    lv_obj_set_style_text_font(lbl_from, &lv_font_montserrat_14, 0);
    lv_label_set_text(lbl_from, sender ? sender : "Notification");
    lv_obj_align(lbl_from, LV_ALIGN_TOP_LEFT, 2, 2);

    lv_obj_t *lbl_subj = lv_label_create(notif_modal);
    lv_obj_set_style_text_color(lbl_subj, lv_color_white(), 0);
    lv_obj_set_style_text_font(lbl_subj, &lv_font_montserrat_12, 0);
    lv_label_set_long_mode(lbl_subj, LV_LABEL_LONG_DOT);
    lv_obj_set_width(lbl_subj, 180);
    lv_label_set_text(lbl_subj, title ? title : "");
    lv_obj_align(lbl_subj, LV_ALIGN_TOP_LEFT, 2, 22);

    lv_obj_t *lbl_msg = lv_label_create(notif_modal);
    lv_obj_set_style_text_color(lbl_msg, lv_color_hex(0xCCCCCC), 0);
    lv_obj_set_style_text_font(lbl_msg, &lv_font_montserrat_12, 0);
    lv_label_set_long_mode(lbl_msg, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(lbl_msg, 180);
    lv_label_set_text(lbl_msg, body ? body : "");
    lv_obj_align(lbl_msg, LV_ALIGN_TOP_LEFT, 2, 42);

    lv_obj_t *lbl_tap = lv_label_create(notif_modal);
    lv_obj_set_style_text_color(lbl_tap, lv_color_hex(0x666666), 0);
    lv_obj_set_style_text_font(lbl_tap, &lv_font_montserrat_12, 0);
    lv_label_set_text(lbl_tap, "Tap card to dismiss");
    lv_obj_align(lbl_tap, LV_ALIGN_BOTTOM_MID, 0, -2);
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
